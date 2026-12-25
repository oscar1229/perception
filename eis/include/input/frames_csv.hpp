// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FRAMES_CSV_HPP
#define FRAMES_CSV_HPP

#include <cstdint>
#include <filesystem>  // NOLINT(build/c++17) Required by the C++17 path API.
#include <fstream>
#include <optional>

namespace eis {

struct FrameStamp {
    int64_t frame;
    int64_t exposure_ns;
    double pts_ms;
};

class FrameCsvReader {
public:
    explicit FrameCsvReader(const std::filesystem::path &path);

    int64_t first_exposure_ns() const { return first_exposure_ns_; }
    std::optional<FrameStamp> next();

private:
    std::optional<FrameStamp> read_row();

    std::ifstream file_;
    std::optional<FrameStamp> pending_;
    int64_t first_exposure_ns_ = 0;
    std::optional<int64_t> previous_frame_, previous_exposure_;
};

} // namespace eis

#endif  // FRAMES_CSV_HPP
