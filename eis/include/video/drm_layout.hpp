// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DRM_LAYOUT_HPP
#define DRM_LAYOUT_HPP

extern "C" {
#include <libavutil/hwcontext_drm.h>
}

#include <cstdint>

namespace eis {

// Bound every row within the linear object before CPU mapping or EGL import.
bool plane_fits(const AVDRMObjectDescriptor &object, const AVDRMPlaneDescriptor &plane,
                uint64_t row_bytes, uint64_t rows);

// Single-object NV12 import can use per-plane offsets and padded strides.
bool valid_nv12(const AVDRMFrameDescriptor &descriptor, int width, int height);

// Size in bytes for Vulkan's packed YU12 sampler. Zero requires the mapped upload path.
uint64_t packed_yu12_size(const AVDRMFrameDescriptor &descriptor, int width, int height);

#ifdef __linux__
// Wait for the decoder's exclusive DMA-BUF writer before either backend reads the frame.
void wait_for_producer(int fd);
#endif

} // namespace eis

#endif  // DRM_LAYOUT_HPP
