#ifndef BEAM_FORMING_ALGO_H
#define BEAM_FORMING_ALGO_H

#include <algorithm>
#include <cmath>
#include <vector>
#include <Eigen/Dense>
#include "logger/check.h"
#include "misc/aligned_vec.h"

namespace beamedge
{
    class BeamFormingArray;

    /** @brief CBF weight = steering / M. */
    inline Eigen::VectorXcd CBFWeight(const Eigen::VectorXcd &steering, int element_count)
    {
        return steering / static_cast<double>(element_count);
    }

    /**
     * @brief MVDR weight with diagonal loading (condition-number cap 1e3).
     *
     * @param solver preallocated eigensolver, reused across calls.
     * @param steering steering vector.
     * @param covariance covariance matrix.
     */
    inline Eigen::VectorXcd MVDRWithDiagonalLoading(Eigen::SelfAdjointEigenSolver<Eigen::MatrixXcd> &solver,
                                                    const Eigen::VectorXcd &steering,
                                                    const Eigen::MatrixXcd &covariance)
    {
        solver.compute(covariance);
        RUNTIME_CHECK(solver.info() == Eigen::Success, "bf", " MVDR: eigen decomposition failed.");
        const Eigen::VectorXd &eigenvalues = solver.eigenvalues();
        const double lambda_max = eigenvalues.maxCoeff();
        const double lambda_min = eigenvalues.minCoeff();
        const double load = std::max(0.0, lambda_max / 1e3 - lambda_min);
        const Eigen::VectorXd inv_loaded = (eigenvalues.array() + load).inverse().matrix();
        const Eigen::VectorXcd z = solver.eigenvectors().adjoint() * steering;
        const Eigen::VectorXcd numerator =
            solver.eigenvectors() * (inv_loaded.array() * z.array()).matrix();
        const double denominator =
            (z.array().conjugate() * inv_loaded.array() * z.array()).sum().real();
        RUNTIME_CHECK(std::abs(denominator) > 0.0, "bf", " MVDR: invalid weight denominator.");
        return numerator / denominator;
    }

    /**
     * @brief Pluggable beam forming algorithm.
     *
     * @note An algorithm only owns its private caches; the array, signal data,
     * @note covariance matrices and scan state live in the persistent BeamFormingEngine.
     * @note Swapping the algorithm therefore keeps the covariance matrix warm.
     */
    class BeamFormingAlgo
    {
    public:
        virtual ~BeamFormingAlgo() = default;

        /**
         * @brief Prepare per-frequency (and per-worker) caches.
         *
         * @param freq_num frequency bin count (= signal points / 2 + 1).
         * @param element_num array element count (M).
         */
        virtual void Prepare(int freq_num, int element_num) = 0;

        /**
         * @brief Calculate the weight vector for one frequency bin.
         *
         * @param freq_idx frequency bin index.
         * @param chunk_id unique worker chunk id (for per-worker caches, -1 if none).
         * @param array beam forming array (element count & steering error radius).
         * @param steering_vectors M x F steering vectors.
         * @param covariance_matrices F covariance matrices (each M x M).
         * @param signal_frequency_list F bin frequencies (Hz).
         * @param result_weight_vectors [output] M x F weight vectors.
         */
        virtual void CalculateOneFrequency(int freq_idx,
                                           int chunk_id,
                                           const BeamFormingArray &array,
                                           const Eigen::MatrixXcd &steering_vectors,
                                           const aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                           const Eigen::VectorXd &signal_frequency_list,
                                           Eigen::MatrixXcd *result_weight_vectors) = 0;

        /** @brief True when the FIR bank bypasses beamforming and outputs one raw channel. */
        virtual bool BypassBeamforming() const { return false; }

        /** @brief Selected raw ADC channel index for pass-through; valid only when BypassBeamforming() is true. */
        virtual int BypassChannelIndex() const { return -1; }
    };

    /** @brief Pass-through strategy: no weight solve, outputs the selected raw ADC channel on its FIR bank. */
    class BF_None : public BeamFormingAlgo
    {
    public:
        explicit BF_None(int channel_index = 0) : channel_index_(channel_index) {}

        void Prepare(int, int) override {}

        void CalculateOneFrequency(int, int, const BeamFormingArray &,
                                   const Eigen::MatrixXcd &,
                                   const aligned_vector<Eigen::MatrixXcd> &,
                                   const Eigen::VectorXd &,
                                   Eigen::MatrixXcd *) override {}

        bool BypassBeamforming() const override { return true; }
        int BypassChannelIndex() const override { return this->channel_index_; }

    private:
        int channel_index_;
    };

    class BF_DCRCB : public BeamFormingAlgo
    {
    private:
        /* Note: To reduce the overhead of memory copying */
        aligned_vector<Eigen::VectorXd> gamma;                                         /* matrix gamma (Note: not diag) */
        aligned_vector<Eigen::MatrixXcd> U;                                            /* matrix U, R = U * gamma * U.H */
        aligned_vector<Eigen::MatrixXcd> U_H;                                          /* matrix U.H, R = U * gamma * U.H */
        aligned_vector<Eigen::VectorXcd> zs;                                           /* zs = U.H @ ps */
        aligned_vector<Eigen::VectorXcd> invR_lambdaI_inv_mul_ps;                      /* ((R.-1 + lambda * I).-1) * ps */
        aligned_vector<Eigen::VectorXcd> ps_hat;                                       /* (M - e0 / 2) * [((R.-1 + lambda * I).-1) * ps] / [ps.H * ((R.-1 + lambda * I).-1) * ps] */
        aligned_vector<Eigen::VectorXcd> invR_ps_hat;                                  /* R.-1 * ps.hat */
        aligned_vector<Eigen::VectorXcd> w;                                            /* result weight = (R.-1 * ps_hat) / (ps_hat.H * R.-1 * ps_hat) */
        std::vector<Eigen::SelfAdjointEigenSolver<Eigen::MatrixXcd>> eig_solver_cache; /* One preallocated solver per worker chunk */

    public:
        BF_DCRCB();
        ~BF_DCRCB() override;

        void Prepare(int freq_num, int element_num) override;

        void CalculateOneFrequency(int freq_idx,
                                   int chunk_id,
                                   const BeamFormingArray &array,
                                   const Eigen::MatrixXcd &steering_vectors,
                                   const aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                   const Eigen::VectorXd &signal_frequency_list,
                                   Eigen::MatrixXcd *result_weight_vectors) override;

        EIGEN_MAKE_ALIGNED_OPERATOR_NEW
    };

    class BF_CBF : public BeamFormingAlgo
    {
    public:
        BF_CBF();
        ~BF_CBF() override;

        void Prepare(int freq_num, int element_num) override;

        void CalculateOneFrequency(int freq_idx,
                                   int chunk_id,
                                   const BeamFormingArray &array,
                                   const Eigen::MatrixXcd &steering_vectors,
                                   const aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                   const Eigen::VectorXd &signal_frequency_list,
                                   Eigen::MatrixXcd *result_weight_vectors) override;

        EIGEN_MAKE_ALIGNED_OPERATOR_NEW
    };

    /** @brief MVDR with diagonal loading (condition-number cap 1e3). */
    class BF_MVDR : public BeamFormingAlgo
    {
    private:
        std::vector<Eigen::SelfAdjointEigenSolver<Eigen::MatrixXcd>> eig_solver_cache; /* One preallocated solver per worker chunk */

    public:
        BF_MVDR();
        ~BF_MVDR() override;

        void Prepare(int freq_num, int element_num) override;

        void CalculateOneFrequency(int freq_idx,
                                   int chunk_id,
                                   const BeamFormingArray &array,
                                   const Eigen::MatrixXcd &steering_vectors,
                                   const aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                   const Eigen::VectorXd &signal_frequency_list,
                                   Eigen::MatrixXcd *result_weight_vectors) override;

        EIGEN_MAKE_ALIGNED_OPERATOR_NEW
    };
}

#endif
