#include "algo/inference/post_processing.h"

Eigen::VectorXd beamedge::softmax(const Eigen::VectorXd &vec)
{
    double max_val = vec.maxCoeff();
    Eigen::ArrayXd exp_vals = (vec.array() - max_val).exp();
    return (exp_vals / exp_vals.sum()).matrix();
}
