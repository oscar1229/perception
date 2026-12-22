// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OPTICAL_FRAME_HPP
#define OPTICAL_FRAME_HPP

#include <Eigen/Geometry>
#include <optional>

struct AVFrame;

namespace eis {

class OpticalCorrection;

// A frame with no pose or no CPU-readable luma breaks the pair. The caller can
// still present the original AVFrame using its IMU target and GPU input path.
std::optional<Eigen::Quaterniond> correct_frame(OpticalCorrection &optical, const AVFrame &source,
        const std::optional<Eigen::Quaterniond> &imu_pose, const Eigen::Quaterniond &target,
        int &mapping_failures);

} // namespace eis

#endif  // OPTICAL_FRAME_HPP
