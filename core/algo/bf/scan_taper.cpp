#include <algorithm>
#include <cmath>
#include "algo/bf/scan_taper.h"
#include "misc/clamp.h"
#include "logger/check.h"

namespace
{
    constexpr double SCAN_TAPER_PI = 3.14159265358979323846;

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
            const double x = beta * std::cos(SCAN_TAPER_PI * k / length);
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
                    sum += p[k] * std::cos(2.0 * SCAN_TAPER_PI * k * m / length);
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
                    const double phase = SCAN_TAPER_PI * k / length -
                                         2.0 * SCAN_TAPER_PI * k * m / length;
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

bool beamedge::ParseScanTaperType(const std::string &name, ScanTaperType *type)
{
    if (type == nullptr)
        return false;
    if (name == "none")
    {
        *type = ScanTaperType::NONE;
        return true;
    }
    if (name == "chebyshev")
    {
        *type = ScanTaperType::CHEBYSHEV;
        return true;
    }
    return false;
}

const char *beamedge::ScanTaperTypeName(ScanTaperType type)
{
    switch (type)
    {
    case ScanTaperType::NONE:
        return "none";
    case ScanTaperType::CHEBYSHEV:
        return "chebyshev";
    default:
        return "unknown";
    }
}

Eigen::VectorXd beamedge::BuildScanTaperWeights(const std::vector<Eigen::Vector3d> &element_positions,
                                                ScanTaperType type,
                                                double sidelobe_level_db)
{
    const size_t element_count = element_positions.size();
    if (element_count == 0)
        return Eigen::VectorXd();
    Eigen::VectorXd weights = Eigen::VectorXd::Ones(static_cast<Eigen::Index>(element_count));
    if (type == ScanTaperType::CHEBYSHEV)
    {
        RUNTIME_CHECK(std::isfinite(sidelobe_level_db) &&
                          sidelobe_level_db >= MIN_SCAN_TAPER_SIDELOBE_DB &&
                          sidelobe_level_db <= MAX_SCAN_TAPER_SIDELOBE_DB,
                      "bf", " Invalid scan taper sidelobe level.");
        const std::vector<double> window =
            DolphChebyshevWindow(static_cast<int>(element_count), sidelobe_level_db);
        std::vector<double> radii(element_count, 0.0);
        double r_min = 0.0, r_max = 0.0;
        for (size_t i = 0; i < element_count; ++i)
        {
            radii[i] = element_positions[i].norm();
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
            const double position =
                beamedge::Clamp(radius_norm, 0.0, 1.0) * static_cast<double>(half_length - 1);
            const int index = static_cast<int>(std::floor(position));
            const int next_index = std::min(index + 1, half_length - 1);
            const double fraction = position - static_cast<double>(index);
            weights(static_cast<Eigen::Index>(i)) =
                (1.0 - fraction) * window[half_start + index] + fraction * window[half_start + next_index];
        }
    }
    else
    {
        RUNTIME_CHECK(type == ScanTaperType::NONE, "bf", " Invalid scan taper type.");
    }
    const double sum = weights.sum();
    RUNTIME_CHECK(weights.allFinite() && sum > 0.0, "bf", " Invalid scan taper weights.");
    weights /= sum;
    return weights;
}
