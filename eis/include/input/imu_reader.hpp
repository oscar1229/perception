// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef IMU_READER_HPP
#define IMU_READER_HPP

#include <Eigen/Core>
#include <optional>

namespace eis {

struct ImuSample {
    double time_ms;
    Eigen::Vector3d gyro_rad_s;
    Eigen::Vector3d accel;
};

class ImuReader {
public:
    virtual ~ImuReader() = default;
    virtual std::optional<ImuSample> read_through(double cutoff_ms) = 0;
};

} // namespace eis

#endif  // IMU_READER_HPP
