#ifndef ALIGNED_EIGEN_VECTOR
#define ALIGNED_EIGEN_VECTOR

#include <Eigen/Dense>
#include <vector>

namespace beamedge
{
    /** @brief BeamEdge aligned Eigen vector. */
    template <typename T>
    using aligned_vector = std::vector<T, Eigen::aligned_allocator<T>>;
}

#endif
