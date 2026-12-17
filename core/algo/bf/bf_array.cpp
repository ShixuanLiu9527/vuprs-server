#include <algorithm>
#include <cmath>
#include <fstream>
#include "config.h"
#include "logger/check.h"
#include "misc/file_processing.h"
#include "misc/string_parse.h"
#include "fpga/fpga_data_conversion.h"
#include "algo/bf/bf_array.h"
#include "algo/utils/math_utils.h"

namespace
{
    /** @brief Dolph-Chebyshev window normalized to maximum 1 (symmetric, direct DFT). */
    std::vector<double> DolphChebyshevWindow(int length, double attenuation_db)
    {
        RUNTIME_CHECK(length > 0, "bf", " Invalid Chebyshev window length.");
        if (length == 1)
            return {1.0};
        const double order = static_cast<double>(length - 1);
        const double ratio = std::pow(10.0, std::abs(attenuation_db) / 20.0);
        const double beta = std::cosh(std::acosh(ratio) / order);
        std::vector<double> p(length);
        for (int k = 0; k < length; ++k)
        {
            const double x = beta * std::cos(PI * k / length);
            if (x > 1.0)
                p[k] = std::cosh(order * std::acosh(x));
            else if (x < -1.0)
                p[k] = (length % 2 ? 1.0 : -1.0) * std::cosh(order * std::acosh(-x));
            else
                p[k] = std::cos(order * std::acos(x));
        }
        std::vector<double> raw(length, 0.0), window(length, 0.0);
        if (length % 2)
        {
            const int half = (length + 1) / 2;
            for (int m = 0; m < half; ++m)
            {
                double sum = 0.0;
                for (int k = 0; k < length; ++k)
                    sum += p[k] * std::cos(2.0 * PI * k * m / length);
                raw[m] = sum;
            }
            for (int i = 0; i < length; ++i)
                window[i] = raw[std::abs(i - length / 2)];
        }
        else
        {
            for (int m = 0; m < length; ++m)
            {
                double sum = 0.0;
                for (int k = 0; k < length; ++k)
                {
                    const double phase = PI * k / length - 2.0 * PI * k * m / length;
                    sum += p[k] * std::cos(phase);
                }
                raw[m] = sum;
            }
            const int half = length / 2;
            for (int i = 0; i < half; ++i)
                window[i] = raw[half - i];
            for (int i = half; i < length; ++i)
                window[i] = raw[i - half + 1];
        }
        const double max_value = *std::max_element(window.begin(), window.end());
        RUNTIME_CHECK(max_value > 0.0, "bf", " Invalid Chebyshev window.");
        for (double &value : window)
            value /= max_value;
        return window;
    }
}

/* --------------------------------------------------------------------------------------------------------------- */
/* ------------------------------------------- Beam Forming Element ---------------------------------------------- */
/* --------------------------------------------------------------------------------------------------------------- */

beamedge::BeamFormingElement::BeamFormingElement()
{
}

void beamedge::BeamFormingElement::UpdataTimeDelay(double target_alt, double target_az, double wave_velocity)
{
    this->time_delay = -beamedge::AltAz2PointingVector(target_alt, target_az).dot(this->position_vector) / wave_velocity;
}

void beamedge::BeamFormingElement::AddWindowForSignal()
{
    RUNTIME_CHECK(!this->adc_channel.empty(), "bf", "Cannot do FFT in an empty element");
    RUNTIME_CHECK(this->element_signal_time_domain.size() > 0, "bf", "Signal is empty");
    /* Add window */
    beamedge::stdVector2eigenVector<Eigen::dcomplex>(this->element_signal_time_domain, &this->windowed_signal_eigen);
    Eigen::dcomplex mean = this->windowed_signal_eigen.mean(); /* - average */
    this->windowed_signal_eigen.array() -= mean;
    beamedge::AddWindow<Eigen::dcomplex>(&this->windowed_signal_eigen, beamedge::WindowType::SIG_WINDOW__HAMMING);
}

bool beamedge::BeamFormingElement::RunDFT()
{
    this->AddWindowForSignal();
    int N = this->windowed_signal_eigen.rows();
    RUNTIME_CHECK(N > 0, "bf", "Failed to allocate FFTW memory (data size = 0)");
    this->fft_manager.SetParameters(N, true);
    if (this->element_signal_frequency_domain_eigen.rows() != N)
    {
        this->element_signal_frequency_domain_eigen.resize(N, 1);
    }
    this->fft_manager.DoDFT(this->windowed_signal_eigen.data(), this->element_signal_frequency_domain_eigen.data());
    beamedge::CutTheFirstHalf(&this->element_signal_frequency_domain_eigen);
    return true;
}

bool beamedge::BeamFormingElement::empty() const
{
    return this->adc_channel.empty();
}

/* --------------------------------------------------------------------------------------------------------------- */
/* -------------------------------------------- Beam Forming Array ----------------------------------------------- */
/* --------------------------------------------------------------------------------------------------------------- */

beamedge::BeamFormingArray::BeamFormingArray()
{
    this->fs = 0.0;
    this->sampling_time = 0.0;
    this->signal_point_counts = 0;
    this->wave_velocity = DEFAULT_WAVE_VELOCITY;
    this->thread_pool = std::make_shared<beamedge::ThreadPool>(beamedge::DefaultThreadPoolSize());
}

void beamedge::BeamFormingArray::SetThreadPool(std::shared_ptr<beamedge::ThreadPool> pool)
{
    RUNTIME_CHECK(pool != nullptr, "bf", "Thread pool cannot be NULL");
    this->thread_pool = std::move(pool);
}

beamedge::BeamFormingArrayBase::~BeamFormingArrayBase()
{
    beamedge::aligned_vector<beamedge::BeamFormingElement>().swap(this->element_array);
}

double beamedge::BeamFormingArray::CalculateSteeringVectorErrorRadius(double signal_frequency) const
{
    RUNTIME_CHECK(!this->empty(), "bf", "Array is empty");
    PARAM_CHECK(this->wave_velocity > 0.0, "bf", "Wave velocity must be positive.");
    /* All elements share the same position error radius, so their error terms are identical:
     * e0 = 4 * sum_m sin^2(pi * f * tau) = 4 * M * sin^2(pi * f * tau),
     * tau = max_pos_err / c.
     */
    double timedelay_err = this->max_element_position_error / this->wave_velocity;
    double s = std::sin(PI * signal_frequency * timedelay_err);
    return 4.0 * (double)this->element_array.size() * s * s;
}

bool beamedge::BeamFormingArrayBase::LoadArrayFromJson(const std::string &filename)
{
    std::ifstream f;
    f.open(filename);
    RUNTIME_CHECK(f.is_open(), "bf", "Cannot open file: " + filename);
    nlohmann::json json_data;
    try
    {
        f >> json_data;
    }
    catch (const std::exception &e)
    {
        RUNTIME_CHECK(false, "bf", " Failed to load array data from: " + filename);
    }
    RUNTIME_CHECK(json_data.contains("beam_forming_array"), "bf", "Missing keys.");
    RUNTIME_CHECK(json_data["beam_forming_array"].contains("array"), "bf", "Missing key.");
    RUNTIME_CHECK(json_data["beam_forming_array"].contains("info"), "bf", "Missing key.");
    RUNTIME_CHECK(json_data["beam_forming_array"]["array"].is_array(), "bf", "array_data is not array.");
    auto array_data = json_data["beam_forming_array"]["array"];
    auto info = json_data["beam_forming_array"]["info"];
    int array_size = array_data.size();
    this->element_array.clear();
    this->element_array.reserve(array_size);
    for (int i = 0; i < array_size; i++)
    {
        RUNTIME_CHECK(array_data[i].contains("position-x"), "bf", "Missing key position_x");
        RUNTIME_CHECK(array_data[i].contains("position-y"), "bf", "Missing key position_y");
        RUNTIME_CHECK(array_data[i].contains("position-z"), "bf", "Missing key position_z");
        RUNTIME_CHECK(array_data[i].contains("adc-channel"), "bf", "Missing key adc_channel");
        double x = 0, y = 0, z = 0;
        std::string adc_channel;
        beamedge::BeamFormingElement one_element;
        beamedge::__JsonStringParseFLOAT<double>(&x, array_data[i], "position-x", true);
        beamedge::__JsonStringParseFLOAT<double>(&y, array_data[i], "position-y", true);
        beamedge::__JsonStringParseFLOAT<double>(&z, array_data[i], "position-z", true);
        one_element.position_vector(0, 0) = x;
        one_element.position_vector(1, 0) = y;
        one_element.position_vector(2, 0) = z;
        beamedge::__JsonParseString(&adc_channel, array_data[i], "adc-channel", true);
        one_element.adc_channel = adc_channel;
        RUNTIME_CHECK(IS_ADC_CHANNEL_NAME(adc_channel), "bf", " Invalid ADC channel name in file: " + filename);
        this->element_array.push_back(std::move(one_element));
    }
    /* Every ADC channel must be present exactly once: after sorting, element index == ADC channel index. */
    RUNTIME_CHECK(this->element_array.size() == ADC_CHANNEL_NUMBER,
                  "bf", " Array must contain exactly " + std::to_string(ADC_CHANNEL_NUMBER) + " channels.");
    std::vector<bool> channel_seen(ADC_CHANNEL_NUMBER, false);
    for (const auto &element : this->element_array)
    {
        int channel_index = beamedge::FindValueInVec(beamedge::ADC_CHANNEL_ADDR_MAP, element.adc_channel);
        RUNTIME_CHECK(channel_index >= 0, "bf", " Invalid ADC channel name in file: " + filename);
        RUNTIME_CHECK(!channel_seen[channel_index], "bf", " Duplicate ADC channel name in file: " + filename);
        channel_seen[channel_index] = true;
    }
    /* Sort into ADC channel order (A1..A8, B1..B8). */
    std::stable_sort(this->element_array.begin(),
                     this->element_array.end(),
                     [](const beamedge::BeamFormingElement &lhs, const beamedge::BeamFormingElement &rhs)
                     {
                         return beamedge::FindValueInVec(beamedge::ADC_CHANNEL_ADDR_MAP, lhs.adc_channel) <
                                beamedge::FindValueInVec(beamedge::ADC_CHANNEL_ADDR_MAP, rhs.adc_channel);
                     });
    for (size_t i = 0; i < this->element_array.size(); i++)
    {
        RUNTIME_CHECK(this->element_array[i].adc_channel == beamedge::ADC_CHANNEL_ADDR_MAP[i],
                      "bf", " Array element order mismatch after sorting.");
    }
    beamedge::__JsonStringParseFLOAT<double>(&this->max_element_position_error,
                                             info,
                                             "max-element-position-error-radius",
                                             true);
    std::string scan_taper_type = "none";
    double scan_taper_sidelobe_db = 30.0;
    if (info.contains("scan-taper-type"))
        beamedge::__JsonParseString(&scan_taper_type, info, "scan-taper-type", true);
    if (info.contains("scan-taper-sidelobe-level-db"))
        beamedge::__JsonStringParseFLOAT<double>(&scan_taper_sidelobe_db,
                                                 info,
                                                 "scan-taper-sidelobe-level-db",
                                                 true);
    RUNTIME_CHECK(scan_taper_type == "chebyshev" || scan_taper_type == "none",
                  "bf", " Invalid scan taper type (valid: chebyshev, none).");
    RUNTIME_CHECK(std::isfinite(scan_taper_sidelobe_db) &&
                      scan_taper_sidelobe_db >= 10.0 && scan_taper_sidelobe_db <= 80.0,
                  "bf", " Invalid scan taper sidelobe level (valid: [10, 80] dB).");
    this->scan_taper_type = scan_taper_type;
    this->scan_taper_sidelobe_db = scan_taper_sidelobe_db;
    this->RebuildScanTaperWeights();
    return true;
}

void beamedge::BeamFormingArrayBase::RebuildScanTaperWeights()
{
    const size_t element_count = this->element_array.size();
    this->scan_taper_weights = Eigen::VectorXd::Ones(static_cast<Eigen::Index>(element_count));
    if (element_count == 0)
        return;
    if (this->scan_taper_type == "chebyshev")
    {
        const std::vector<double> window =
            DolphChebyshevWindow(static_cast<int>(element_count), this->scan_taper_sidelobe_db);
        std::vector<double> radii(element_count, 0.0);
        double r_min = 0.0, r_max = 0.0;
        for (size_t i = 0; i < element_count; ++i)
        {
            radii[i] = this->element_array[i].position_vector.norm();
            if (i == 0)
            {
                r_min = radii[i];
                r_max = radii[i];
            }
            else
            {
                r_min = std::min(r_min, radii[i]);
                r_max = std::max(r_max, radii[i]);
            }
        }
        /* Map the Chebyshev amplitude envelope from array center (high) to edge (low). */
        const int half_start = static_cast<int>(element_count / 2);
        const int half_length = static_cast<int>(element_count) - half_start;
        for (size_t i = 0; i < element_count; ++i)
        {
            const double radius_norm = (r_max > r_min) ? (radii[i] - r_min) / (r_max - r_min) : 0.0;
            const double position = std::max(0.0, std::min(1.0, radius_norm)) * static_cast<double>(half_length - 1);
            const int index = static_cast<int>(std::floor(position));
            const int next_index = std::min(index + 1, half_length - 1);
            const double fraction = position - static_cast<double>(index);
            this->scan_taper_weights(static_cast<Eigen::Index>(i)) =
                (1.0 - fraction) * window[half_start + index] + fraction * window[half_start + next_index];
        }
    }
    const double sum = this->scan_taper_weights.sum();
    if (sum > 0.0)
        this->scan_taper_weights /= sum;
    else
        this->scan_taper_weights.setConstant(1.0 / static_cast<double>(element_count));
}

void beamedge::BeamFormingArray::UpdateTimeDelay(double target_alt, double target_az, double wave_velocity)
{
    this->wave_velocity = wave_velocity;
    int array_size = this->element_array.size();
    this->time_delay_vector.resize(array_size, 1);
    for (int i = 0; i < array_size; i++)
    {
        this->element_array[i].UpdataTimeDelay(target_alt, target_az, wave_velocity);
        this->time_delay_vector(i, 0).real(this->element_array[i].time_delay);
        this->time_delay_vector(i, 0).imag(0.0);
    }
}

void beamedge::BeamFormingArray::InputElementSignal(beamedge::SignalData &&adc_data)
{
    RUNTIME_CHECK(!this->element_array.empty(), "bf", "Cannot input signal to an empty array.");
    RUNTIME_CHECK(adc_data._channel_data.size() == this->element_array.size(),
                  "bf", " Signal channel count & array element count mismatch.");

    this->fs = adc_data.fs;
    this->sampling_time = adc_data.sampling_time;
    this->signal_point_counts = adc_data.signal_points;
    for (size_t i = 0; i < this->element_array.size(); i++)
    {
        /* element i <-> ADC channel i (sorted at load), so buffers can be handed off by index. */
        adc_data._channel_data[i].swap(this->element_array[i].element_signal_time_domain);
        this->element_array[i].fs = adc_data.fs;
        this->element_array[i].sampling_time = adc_data.sampling_time;
    }
}

bool beamedge::BeamFormingArrayBase::empty() const
{
    return this->element_array.empty();
}

Eigen::VectorXcd beamedge::BeamFormingArray::GetSteeringVector(double frequency) const
{
    return (-this->time_delay_vector * std::complex<double>(0, 1) * 2.0 * PI * frequency).array().exp().matrix();
}

void beamedge::BeamFormingArray::GetSteeringVectorMatrix(Eigen::MatrixXcd *matrix) const
{
    Eigen::VectorXcd _j_omega = -2.0 * PI * beamedge::GenerateComplexFrequencyList(this->signal_point_counts, this->fs); /* -j * omega */
    *matrix = (this->time_delay_vector * _j_omega.transpose()).array().exp().matrix();                                   /* exp(-jwT{i}) */
}

void beamedge::BeamFormingArray::GetArraySignalMatrix(Eigen::MatrixXcd *signal_matrix, double *fs, bool frequency_domain)
{
    uint64_t data_size = this->signal_point_counts;
    uint64_t element_size = this->element_array.size();
    RUNTIME_CHECK(data_size > 0, "bf", "Cannot get array signal matrix (no data input in advance)");
    RUNTIME_CHECK(element_size > 0, "bf", "Cannot get array signal matrix from an empty array");
    if (frequency_domain)
        signal_matrix->resize(this->element_array.size(), data_size / 2 + 1); /* M x (N/2 + 1) */
    else
        signal_matrix->resize(element_size, data_size); /* M x N */
    if (frequency_domain)
    {
        std::vector<std::future<void>> futures;
        futures.reserve(element_size);
        for (uint64_t i = 0; i < element_size; i++)
        {
            futures.emplace_back(this->thread_pool->enqueue(
                [this, i, &signal_matrix]()
                {
                    this->element_array[i].RunDFT();
                    signal_matrix->row(i) = this->element_array[i].element_signal_frequency_domain_eigen.transpose();
                }));
        }
        beamedge::WaitForAllFutures(futures);
    }
    else
    {
        for (uint64_t i = 0; i < element_size; i++)
        {
            signal_matrix->row(i) = Eigen::Map<Eigen::RowVectorXcd>(
                this->element_array[i].element_signal_time_domain.data(),
                this->element_array[i].element_signal_time_domain.size());
        }
    }
    if (fs != nullptr)
        *fs = this->fs;
}

double beamedge::BeamFormingArray::GetMaxAbsoluteTimeDelay() const
{
    return this->time_delay_vector.array().abs().matrix().maxCoeff();
}

Eigen::MatrixXd beamedge::BeamFormingArrayBase::GetTimeDelay(const std::vector<double> &alt,
                                                             const std::vector<double> &az,
                                                             double wave_velocity) const
{
    PARAM_CHECK(!this->empty(), "bf", " Array is empty.");
    PARAM_CHECK(alt.size() == az.size(), "bf", " Size of alt and az should be the same.");

    int k = alt.size();
    int M = this->element_array.size();
    Eigen::MatrixXd res(M, k);
    Eigen::Vector3d pointing_vector;
    Eigen::MatrixXd element_position_matrix(M, 3);
    for (int i = 0; i < M; i++)
    {
        element_position_matrix.row(i) = this->element_array[i].position_vector.transpose();
    }
    for (int i = 0; i < k; i++)
    {
        pointing_vector = beamedge::AltAz2PointingVector(alt[i], az[i]);
        res.col(i) = element_position_matrix * pointing_vector / wave_velocity;
    }
    return res;
}

/* --------------------------------------------------------------------------------------------------------------- */
/* ------------------------------------------------ Tool functions ----------------------------------------------- */
/* --------------------------------------------------------------------------------------------------------------- */

bool beamedge::SaveToCSV(const Eigen::VectorXd &data, const std::string &filename)
{
    std::vector<double> _data;
    beamedge::eigenVector2stdVector<double>(data, &_data);
    return beamedge::SaveToCSV(_data, filename);
}

bool beamedge::SaveToCSV_complex(const Eigen::VectorXcd &data, const std::string &filename)
{
    std::vector<std::complex<double>> _data;
    beamedge::eigenVector2stdVector<std::complex<double>>(data, &_data);
    return beamedge::SaveToCSV_complex(_data, filename);
}
