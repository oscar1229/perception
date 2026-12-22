// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef VULKAN_DISPLAY_HPP
#define VULKAN_DISPLAY_HPP

#include "video/display.hpp"
#include <memory>

namespace eis {

class VulkanDisplay : public Display {
public:
    explicit VulkanDisplay(const Config &config, bool profile = false, bool pace_playback = true);
    ~VulkanDisplay() override;

    // Device-level capability. Individual DRM frames may still require a CPU upload.
    bool supports_dma_buf() const override;
    bool is_open() override;
    bool present(const AVFrame &source, const std::vector<Eigen::Matrix3d> &rows, double fov, double pts_ms,
                StageTimes *times) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace eis

#endif  // VULKAN_DISPLAY_HPP
