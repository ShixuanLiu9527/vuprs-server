#ifndef POST_PROCESSING_H
#define POST_PROCESSING_H

#include <math.h>
#include <Eigen/Dense>

namespace beamedge
{
    Eigen::VectorXd softmax(const Eigen::VectorXd &vec);
}

#endif
