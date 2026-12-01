#include <algorithm>
#include <cmath>
#include <exception>
#include <thread>
#include "algo/bf/bf_algo.h"
#include "algo/bf/bf_array.h"
#include "algo/utils/math_utils.h"

/* ------------------------------------------------------------------------------ */
/* ---------------------------------- DCRCB ------------------------------------- */
/* ------------------------------------------------------------------------------ */

vuprs::BF_DCRCB::BF_DCRCB()
{
}

vuprs::BF_DCRCB::~BF_DCRCB()
{
}

void vuprs::BF_DCRCB::Prepare(int freq_num, int element_num)
{
    (void)element_num;
    this->gamma.resize(freq_num);
    this->U.resize(freq_num);
    this->U_H.resize(freq_num);
    this->zs.resize(freq_num);
    this->invR_lambdaI_inv_mul_ps.resize(freq_num);
    this->ps_hat.resize(freq_num);
    this->invR_ps_hat.resize(freq_num);
    this->w.resize(freq_num);
    /* Solver cache: one solver per worker chunk (max = thread count). */
    const size_t worker_count = std::max<size_t>(size_t{1}, std::thread::hardware_concurrency());
    if (this->eig_solver_cache.size() != worker_count)
        this->eig_solver_cache.resize(worker_count);
}

void vuprs::BF_DCRCB::CalculateOneFrequency(int freq_idx,
                                            int chunk_id,
                                            const vuprs::BeamFormingArray &array,
                                            const Eigen::MatrixXcd &steering_vectors,
                                            const vuprs::aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                            const Eigen::VectorXd &signal_frequency_list,
                                            Eigen::MatrixXcd *result_weight_vectors)
{
    const Eigen::VectorXcd ps = steering_vectors.col(freq_idx);
    const Eigen::MatrixXcd &R = covariance_matrices[freq_idx];
    RUNTIME_CHECK(chunk_id >= 0 && chunk_id < static_cast<int>(this->eig_solver_cache.size()),
                  "bf", " Invalid chunk id.");
    Eigen::SelfAdjointEigenSolver<Eigen::MatrixXcd> &solver = this->eig_solver_cache[chunk_id];
    try
    {
        /* Read */
        double freq = signal_frequency_list(freq_idx);
        double e0 = array.CalculateSteeringVectorErrorRadius(freq);
        int M = static_cast<int>(array.size());
        double denominator = (double)M - e0 / 2.0; /* = (M - e0/2) */
        RUNTIME_CHECK(denominator > 0.0, "bf", " Invalid steering error radius.");
        double rho = (double)M / (denominator * denominator); /* M / (M - e0 / 2)^2 */
        double sqrt_M_rho = std::sqrt((double)M * rho);       /* sqrt(M * rho) */

        /* STEP 1: Eigenvalue decomposition for covariance matrix R. */
        /* Reuse the per-chunk solver to avoid per-bin allocations (one solver per worker chunk, never shared by two tasks). */
        solver.compute(R);
        RUNTIME_CHECK(solver.info() == Eigen::Success, "bf", "Failed to solving eigenvalues");
        gamma[freq_idx] = solver.eigenvalues();
        U[freq_idx] = solver.eigenvectors();
        U_H[freq_idx] = U[freq_idx].adjoint();
        const Eigen::VectorXd &g = gamma[freq_idx];
        double min_eig = g.minCoeff();
        double max_eig = g.maxCoeff();
        zs[freq_idx] = U_H[freq_idx] * ps;

        /* STEP 2: Solve f(lambda) = rho with a scalar loop (no temporaries, no pow). */
        const Eigen::VectorXd inv_gamma = g.cwiseInverse(); /* gamma.^-1 (element wise) */
        const Eigen::VectorXd zs2 = zs[freq_idx].cwiseAbs2();
        auto func_lambda = [&inv_gamma, &zs2, rho, M](double val) -> double
        {
            double s1 = 0.0, s2 = 0.0;
            for (int m = 0; m < M; ++m)
            {
                double p = 1.0 / (inv_gamma(m) + val);
                double z2 = zs2(m);
                s1 += z2 * p;
                s2 += z2 * p * p;
            }
            return s2 / (s1 * s1) - rho;
        };
        /* - Generate range. The lower bound is a pole of f(lambda); nudge it inward. */
        vuprs::IterationConfig iter;
        iter.region_lo = -(1.0 / max_eig);                                              /* -1/max(eig) */
        iter.region_hi = ((1.0 / min_eig) - sqrt_M_rho / max_eig) / (sqrt_M_rho - 1.0); /* (1/min(eig) - sqrt(M*rho)/max(eig)) / (sqrt(M*rho) - 1) */
        iter.func = func_lambda;
        iter.region_lo = std::nextafter(iter.region_lo, iter.region_hi);
        RUNTIME_CHECK(std::isfinite(iter.region_lo) && std::isfinite(iter.region_hi) && iter.region_hi > iter.region_lo,
                      "bf", " Invalid lambda region.");
        /* - Iteration */
        double lambda; /* result lambda */
        RUNTIME_CHECK(vuprs::BisectionIteration1D(iter, &lambda), "bf", " Lambda iteration failed.");

        /** STEP 3: Get ps_hat. */
        /* - Apply (gamma.^-1 + lambda .* I).^-1 without materializing it: (U * D * U.H) * x = U * (D .* (U.H * x)). - */
        Eigen::VectorXd inv_gamma_lambda = (inv_gamma.array() + lambda).inverse().matrix();
        Eigen::VectorXcd tmp = U_H[freq_idx] * ps;
        for (int m = 0; m < M; ++m)
            tmp(m) *= inv_gamma_lambda(m);
        invR_lambdaI_inv_mul_ps[freq_idx] = U[freq_idx] * tmp;
        double ps_hat_denominator = (ps.adjoint() * invR_lambdaI_inv_mul_ps[freq_idx])(0, 0).real();
        RUNTIME_CHECK(std::abs(ps_hat_denominator) > 0.0, "bf", " Invalid ps_hat denominator.");
        ps_hat[freq_idx] = invR_lambdaI_inv_mul_ps[freq_idx] * (denominator / ps_hat_denominator);

        /* STEP 4: Get w. R.^-1 * ps_hat = U * (gamma.^-1 .* (U.H * ps_hat)). */
        Eigen::VectorXcd tmp_w = U_H[freq_idx] * ps_hat[freq_idx];
        for (int m = 0; m < M; ++m)
            tmp_w(m) *= inv_gamma(m);
        invR_ps_hat[freq_idx] = U[freq_idx] * tmp_w;
        double w_denominator = (ps_hat[freq_idx].adjoint() * invR_ps_hat[freq_idx])(0, 0).real();
        RUNTIME_CHECK(std::abs(w_denominator) > 0.0, "bf", " Invalid weight denominator.");
        w[freq_idx] = invR_ps_hat[freq_idx] / w_denominator;
        /* Dump */
        (*result_weight_vectors).col(freq_idx) = w[freq_idx];
    }
    catch (const std::exception &)
    {
        /* DCRCB failed: fall back to MVDR with diagonal loading. */
        (*result_weight_vectors).col(freq_idx) = vuprs::MVDRWithDiagonalLoading(solver, ps, R);
    }
}

/* ------------------------------------------------------------------------------ */
/* ------------------------------------ CBF ------------------------------------- */
/* ------------------------------------------------------------------------------ */

vuprs::BF_CBF::BF_CBF()
{
}

vuprs::BF_CBF::~BF_CBF()
{
}

void vuprs::BF_CBF::Prepare(int freq_num, int element_num)
{
    (void)freq_num;
    (void)element_num;
}

void vuprs::BF_CBF::CalculateOneFrequency(int freq_idx,
                                          int chunk_id,
                                          const vuprs::BeamFormingArray &array,
                                          const Eigen::MatrixXcd &steering_vectors,
                                          const vuprs::aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                          const Eigen::VectorXd &signal_frequency_list,
                                          Eigen::MatrixXcd *result_weight_vectors)
{
    (void)chunk_id; /* CBF has no per-worker cache */
    (void)covariance_matrices;
    (void)signal_frequency_list;
    (*result_weight_vectors).col(freq_idx) = vuprs::CBFWeight(steering_vectors.col(freq_idx),
                                                              static_cast<int>(array.size()));
}

/* ------------------------------------------------------------------------------ */
/* ------------------------------------ MVDR ------------------------------------ */
/* ------------------------------------------------------------------------------ */

vuprs::BF_MVDR::BF_MVDR()
{
}

vuprs::BF_MVDR::~BF_MVDR()
{
}

void vuprs::BF_MVDR::Prepare(int freq_num, int element_num)
{
    (void)freq_num;
    (void)element_num;
    /* Solver cache: one solver per worker chunk (max = thread count). */
    const size_t worker_count = std::max<size_t>(size_t{1}, std::thread::hardware_concurrency());
    if (this->eig_solver_cache.size() != worker_count)
        this->eig_solver_cache.resize(worker_count);
}

void vuprs::BF_MVDR::CalculateOneFrequency(int freq_idx,
                                           int chunk_id,
                                           const vuprs::BeamFormingArray &array,
                                           const Eigen::MatrixXcd &steering_vectors,
                                           const vuprs::aligned_vector<Eigen::MatrixXcd> &covariance_matrices,
                                           const Eigen::VectorXd &signal_frequency_list,
                                           Eigen::MatrixXcd *result_weight_vectors)
{
    (void)array;
    (void)signal_frequency_list;
    RUNTIME_CHECK(chunk_id >= 0 && chunk_id < static_cast<int>(this->eig_solver_cache.size()),
                  "bf", " Invalid chunk id.");
    Eigen::SelfAdjointEigenSolver<Eigen::MatrixXcd> &solver = this->eig_solver_cache[chunk_id];
    (*result_weight_vectors).col(freq_idx) = vuprs::MVDRWithDiagonalLoading(solver,
                                                                            steering_vectors.col(freq_idx),
                                                                            covariance_matrices[freq_idx]);
}
