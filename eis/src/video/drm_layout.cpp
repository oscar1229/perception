// SPDX-License-Identifier: GPL-3.0-or-later
// Check the actual FFmpeg DRM plane layout before selecting a GPU import path.
#include "video/drm_layout.hpp"

#include <limits>
#ifdef __linux__
#include <cerrno>
#include <poll.h>
#include <stdexcept>
#endif

namespace eis {
namespace {

constexpr uint32_t kNv12 = 'N' | ('V' << 8) | ('1' << 16) | ('2' << 24);
constexpr uint32_t kYu12 = 'Y' | ('U' << 8) | ('1' << 16) | ('2' << 24);

bool single_linear_layer(const AVDRMFrameDescriptor &d, uint32_t format, int planes) {
    return d.nb_objects == 1 && d.nb_layers == 1 && d.objects[0].fd >= 0 &&
            d.objects[0].format_modifier == 0 && d.layers[0].format == format &&
            d.layers[0].nb_planes == planes;
}

} // namespace

bool plane_fits(const AVDRMObjectDescriptor &object, const AVDRMPlaneDescriptor &p,
                uint64_t row_bytes, uint64_t rows) {
    if (object.fd < 0 || object.format_modifier != 0 || !rows || !row_bytes ||
        p.offset < 0 || p.pitch <= 0 || p.pitch > std::numeric_limits<int32_t>::max() ||
        uint64_t(p.pitch) < row_bytes || uint64_t(p.offset) > object.size ||
        row_bytes > object.size - p.offset)
        return false;
    return rows - 1 <= (object.size - p.offset - row_bytes) / uint64_t(p.pitch);
}

bool valid_nv12(const AVDRMFrameDescriptor &d, int width, int height) {
    if (width <= 0 || height <= 0 || !single_linear_layer(d, kNv12, 2))
        return false;

    const auto &y = d.layers[0].planes[0];
    const auto &uv = d.layers[0].planes[1];
    constexpr auto limit = std::numeric_limits<int32_t>::max(); // EGLint offsets
    return y.object_index == 0 && uv.object_index == 0 && y.offset <= limit && uv.offset <= limit &&
            plane_fits(d.objects[0], y, width, height) &&
            plane_fits(d.objects[0], uv, uint64_t(width) + width % 2, height / 2 + height % 2);
}

uint64_t packed_yu12_size(const AVDRMFrameDescriptor &d, int width, int height) {
    if (width <= 0 || height <= 0 || !single_linear_layer(d, kYu12, 3))
        return 0;

    uint64_t offset = 0;
    for (int i = 0; i < 3; ++i) {
        const auto &plane = d.layers[0].planes[i];
        const int pitch = i ? width / 2 + width % 2 : width;
        const int rows = i ? height / 2 + height % 2 : height;
        if (plane.object_index != 0 || plane.offset < 0 || uint64_t(plane.offset) != offset ||
            plane.pitch != pitch)
            return 0;
        offset += uint64_t(pitch) * rows;
    }
    // The shader reads complete 32-bit words, including the final partial row.
    const uint64_t bytes = (offset + 3) & ~uint64_t(3);
    return bytes <= d.objects[0].size && bytes <= std::numeric_limits<int32_t>::max() ? bytes : 0;
}

#ifdef __linux__
void wait_for_producer(int fd) {
    pollfd descriptor{fd, POLLIN, 0};
    int result;
    do {
        result = poll(&descriptor, 1, -1);
    } while (result < 0 && errno == EINTR);
    if (result <= 0 || !(descriptor.revents & POLLIN) ||
        (descriptor.revents & (POLLERR | POLLNVAL | POLLHUP)))
        throw std::runtime_error("Waiting for decoder DMA-BUF failed");
}
#endif

} // namespace eis
