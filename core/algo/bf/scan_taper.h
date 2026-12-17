#ifndef BEAMEDGE_SCAN_TAPER_H
#define BEAMEDGE_SCAN_TAPER_H

#include <string>
#include <vector>
#include <Eigen/Dense>

namespace beamedge
{
    /** @brief Spatial amplitude taper used by CBF scan mode. */
    enum class ScanTaperType
    {
        NONE,
        CHEBYSHEV
    };

    constexpr ScanTaperType DEFAULT_SCAN_TAPER_TYPE = ScanTaperType::CHEBYSHEV;
    constexpr double DEFAULT_SCAN_TAPER_SIDELOBE_DB = 30.0;
    constexpr double MIN_SCAN_TAPER_SIDELOBE_DB = 10.0;
    constexpr double MAX_SCAN_TAPER_SIDELOBE_DB = 80.0;

    /** @brief Parse protocol/name string ("none" or "chebyshev") into ScanTaperType. */
    bool ParseScanTaperType(const std::string &name, ScanTaperType *type);

    /** @brief Protocol/name string for a ScanTaperType. */
    const char *ScanTaperTypeName(ScanTaperType type);

    /**
     * @brief Build normalized scan amplitude weights (sum = 1) in element order.
     *
     * @note Chebyshev uses a Dolph-Chebyshev amplitude window mapped by normalized
     * @note element distance from the array center (center high, edge low).
     *
     * @param element_positions element positions in element/ADC channel order.
     * @param type taper type.
     * @param sidelobe_level_db Chebyshev target sidelobe attenuation, dB.
     *
     * @retval normalized weights, size = element_positions.size().
     *
     * @throw std::runtime_error when the taper parameters are invalid.
     */
    Eigen::VectorXd BuildScanTaperWeights(const std::vector<Eigen::Vector3d> &element_positions,
                                          ScanTaperType type,
                                          double sidelobe_level_db);
}

#endif
