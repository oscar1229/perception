// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DISPLAY_HPP
#define DISPLAY_HPP

#include <Eigen/Core>
#include <vector>

struct AVFrame;

namespace eis {

struct Config;
struct StageTimes;

// Own SDL video for the lifetime of a preview. Use only on the window thread.
class VideoSubsystem {
public:
    VideoSubsystem();
    ~VideoSubsystem();
    VideoSubsystem(const VideoSubsystem &) = delete;
    VideoSubsystem &operator=(const VideoSubsystem &) = delete;

    // Set the resize flag without clearing a pending swapchain rebuild.
    bool poll_events(bool *resized = nullptr);

private:
    bool open_ = true;
};

// One preview backend per playback. All calls run on the window thread.
class Display {
public:
    virtual ~Display() = default;
    // Individual frames may still require a mapped upload.
    virtual bool supports_dma_buf() const = 0;
    virtual bool is_open() = 0;
    // Borrow the decoded frame and row rotations until submission. False means the window closed.
    virtual bool present(const AVFrame &source, const std::vector<Eigen::Matrix3d> &rows, double fov, double pts_ms,
                        StageTimes *times) = 0;
};

} // namespace eis

#endif  // DISPLAY_HPP
