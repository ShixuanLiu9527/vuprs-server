#include <fstream>
#include "algo/bf/fir.h"
#include "fpga/fpga_data_conversion.h"
#include "misc/string_parse.h"
#include "logger/check.h"

beamedge::FIRCalculator::FIRCalculator()
{
    this->fir_length = 0;
    this->fir_minimum_length = 0;
    this->fir_maximum_length = 0;
    this->freq_range_l = 0.0;
    this->freq_range_u = 1000000.0;
    this->last_signal_points = 0;
    this->config_done = false;
    this->thread_pool = std::make_shared<beamedge::ThreadPool>(beamedge::DefaultThreadPoolSize());
}

void beamedge::FIRCalculator::SetThreadPool(std::shared_ptr<beamedge::ThreadPool> pool)
{
    RUNTIME_CHECK(pool != nullptr, "bf", "Thread pool cannot be NULL");
    this->thread_pool = std::move(pool);
}

beamedge::FIRCalculator::~FIRCalculator()
{
}

uint32_t beamedge::FIRCalculator::FIRLength() const
{
    return this->fir_length;
}

uint32_t beamedge::FIRCalculator::FIRMinimumLength() const
{
    return this->fir_minimum_length;
}

uint32_t beamedge::FIRCalculator::FIRMaximumLength() const
{
    return this->fir_maximum_length;
}

bool beamedge::FIRCalculator::IsValidLength(uint32_t length, uint32_t minimum_length, uint32_t maximum_length)
{
    return minimum_length <= maximum_length &&
           length >= minimum_length && length <= maximum_length &&
           length > 0 && (length & (length - 1)) == 0;
}

bool beamedge::FIRCalculator::ConfigFIRFromJsonFile(const std::string &json_filename, uint32_t maximum_length)
{
    std::ifstream f;
    f.open(json_filename);
    RUNTIME_CHECK(f.is_open(), "bf", " Cannot open file: " + json_filename);
    nlohmann::json json_data;
    try
    {
        f >> json_data;
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "bf", " Failed to load FIR config from: " + json_filename);
    }
    beamedge::__JsonStringParseINT<uint32_t>(&this->fir_length, json_data, "length", true);
    beamedge::__JsonStringParseINT<uint32_t>(&this->fir_minimum_length, json_data, "minimum-length", true);
    this->fir_maximum_length = maximum_length;
    RUNTIME_CHECK(beamedge::FIRCalculator::IsValidLength(this->fir_length,
                                                      this->fir_minimum_length,
                                                      this->fir_maximum_length),
                  "bf", " FIR length out of range or not a power of two.");
    this->config_done = true;
    return true;
}

void beamedge::FIRCalculator::SetFrequencyRange(double lo, double hi)
{
    PARAM_CHECK(lo < hi, "bf", " Lower >= Upper.");
    this->freq_range_l = lo;
    this->freq_range_u = hi;
}

bool beamedge::FIRCalculator::SolveCoeffUseExpectedFrequencyResponse(const Eigen::MatrixXcd &response,
                                                                  double fs)
{
    PARAM_CHECK(this->config_done, "bf", " Config not complete.");
    int M = response.rows();          /* M */
    int N_2_plus_1 = response.cols(); /* N/2+1 */
    int N = (N_2_plus_1 - 1) * 2;     /* N */
    PARAM_CHECK(static_cast<uint32_t>(M) == ADC_CHANNEL_NUMBER, "bf", " FIR banks must match ADC channel count.");
    PARAM_CHECK(N >= static_cast<int>(this->fir_length), "bf", " Too little response for solving.");
    this->fir_coefficient.resize(M);
    for (auto &val : this->fir_coefficient)
        val.resize(this->fir_length);
    this->max_abs_coefficient = 0.0;
    std::vector<std::future<void>> futures;
    futures.reserve(M);
    if (this->fft_managers.size() != static_cast<size_t>(M))
    {
        this->fft_managers.resize(M);
    }
    for (auto &manager : this->fft_managers)
    {
        manager.SetParameters(N, false); /* set to: N & ifft */
    }
    /* Raised-cosine bandpass transition (same width as the simulation default). */
    const double bandpass_transition = FIR_BANDPASS_TRANSITION_BINS * fs / static_cast<double>(N);
    for (int i = 0; i < M; i++)
    {
        futures.emplace_back(this->thread_pool->enqueue(
            [&, i]()
            {
                Eigen::VectorXcd Hd = response.row(i).transpose();
                /* Response row i is already the coefficient bank of ADC channel i. */
                Eigen::VectorXcd h(N, 1);
                std::vector<double> h_real_vec;
                /* add filter */
                beamedge::ApplyBandpassWindow(&Hd,
                                           this->freq_range_l,
                                           this->freq_range_u,
                                           fs,
                                           N,
                                           bandpass_transition);
                /* N/2+1 to N */
                beamedge::CompleteConjugateSymmetric(&Hd);
                /* IFFT */
                this->fft_managers[i].DoDFT(Hd.data(), h.data());
                h /= (double)N;
                /* Get Real */
                Eigen::VectorXd h_real = h.real();
                /* IFFT shift */
                beamedge::ifftshift(&h_real);
                /* resize to L */
                Eigen::Index start = (N - this->fir_length) / 2;
                Eigen::VectorXd h_cut = h_real.segment(start, this->fir_length);
                /* Add window */
                beamedge::AddWindow<double>(&h_cut, beamedge::WindowType::SIG_WINDOW__HANN);
                h_cut.array() -= h_cut.mean(); /* Delete DC gain */
                /* convert to std::vector */
                beamedge::eigenVector2stdVector<double>(h_cut, &h_real_vec);
                /* Note: FIR multiplies c[k] by x[n-k]; keep the natural (non-reversed) order. */
                /* dump */
                double channel_max = h_cut.array().abs().maxCoeff();
                {
                    std::unique_lock<std::mutex> lock(this->mtx); /* LOCK */
                    this->max_abs_coefficient = std::max(channel_max, this->max_abs_coefficient);
                    this->fir_coefficient[i] = h_real_vec;
                }
            }));
    }
    beamedge::WaitForAllFutures(futures);
    return true;
}

void beamedge::FIRCalculator::GetZeroFIRBankCoefficient(std::vector<std::vector<double>> *dst, uint32_t channel_number) const
{
    PARAM_CHECK(this->config_done, "bf", " Config not complete.");
    PARAM_CHECK(this->fir_length > 0, "bf", " FIR length = 0");
    dst->resize(channel_number, std::vector<double>(this->fir_length, 0.0));
}

void beamedge::FIRCalculator::GetFIRBankCoefficient(std::vector<std::vector<double>> *dst) const
{
    *dst = this->fir_coefficient;
}

double beamedge::FIRCalculator::MaxAbsoluteFIRCoefficient() const
{
    return this->max_abs_coefficient;
}
