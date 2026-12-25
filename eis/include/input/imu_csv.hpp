// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef IMU_CSV_HPP
#define IMU_CSV_HPP

#include "input/imu_reader.hpp"
#include <cstdint>
#include <filesystem>  // NOLINT(build/c++17) Required by the C++17 path API.
#include <fstream>
#include <optional>

namespace eis {

class ImuCsvReader : public ImuReader {
public:
    ImuCsvReader(const std::filesystem::path &path, int64_t epoch_ns);

    std::optional<ImuSample> read_through(double cutoff_ms) override;

private:
    std::optional<ImuSample> read_row();

    std::ifstream file_;
    int64_t epoch_ns_;
    std::optional<ImuSample> pending_;
    std::optional<double> previous_time_;
    bool ended_ = false;
};

} // namespace eis

#endif  // IMU_CSV_HPP
