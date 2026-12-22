// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MAPPED_DRM_FRAME_HPP
#define MAPPED_DRM_FRAME_HPP

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext_drm.h>
}
#include <sys/mman.h>
#include <array>
#include <cstdint>

namespace eis {
// Borrow a CPU-readable view without a plane copy. src must outlive this scope.
class MappedDrmFrame {
    struct Mapping {
        int fd = -1;
        size_t size = 0;
        void *addr = MAP_FAILED;
        bool synced = false;

        int sync(uint64_t flags) const;
        ~Mapping();
    };
    std::array<Mapping, AV_DRM_MAX_PLANES> maps_{};
    AVFrame view_{};

public:
    MappedDrmFrame(const MappedDrmFrame &) = delete;
    MappedDrmFrame &operator=(const MappedDrmFrame &) = delete;
    enum class Planes { All, Luma };
    explicit MappedDrmFrame(const AVFrame &src, Planes planes = Planes::All);

    // The view points into mapped memory and expires with this object.
    const AVFrame &view() const;
};

} // namespace eis

#endif  // MAPPED_DRM_FRAME_HPP
