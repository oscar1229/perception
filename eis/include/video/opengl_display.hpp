// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OPENGL_DISPLAY_HPP
#define OPENGL_DISPLAY_HPP

#include "video/display.hpp"
#include <memory>

namespace eis {

class OpenGLDisplay : public Display {
public:
    explicit OpenGLDisplay(const Config &config, bool pace_playback = true);
    ~OpenGLDisplay() override;

    bool supports_dma_buf() const override;
    bool is_open() override;
    bool present(const AVFrame &source, const std::vector<Eigen::Matrix3d> &rows, double fov, double pts_ms,
                StageTimes *times) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace eis

#endif  // OPENGL_DISPLAY_HPP
