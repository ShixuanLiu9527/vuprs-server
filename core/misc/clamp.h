#ifndef BEAMEDGE_CLAMP_H
#define BEAMEDGE_CLAMP_H

namespace beamedge
{
    /** @brief Clamp value into [lo, hi]. */
    template <typename T>
    inline T Clamp(const T &value, const T &lo, const T &hi)
    {
        return value < lo ? lo : (value > hi ? hi : value);
    }
}

#endif
