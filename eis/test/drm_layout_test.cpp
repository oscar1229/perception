// SPDX-License-Identifier: GPL-3.0-or-later
#include "video/drm_layout.hpp"

#include <stdexcept>

namespace {

void check(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return uint32_t(a) | (uint32_t(b) << 8) | (uint32_t(c) << 16) | (uint32_t(d) << 24);
}

} // namespace

int main() {
    AVDRMFrameDescriptor descriptor{};
    descriptor.nb_objects = 1;
    descriptor.objects[0].fd = 1;
    descriptor.objects[0].size = 8'225'568;
    descriptor.objects[0].format_modifier = 0;
    descriptor.nb_layers = 1;
    descriptor.layers[0].format = fourcc('N', 'V', '1', '2');
    descriptor.layers[0].nb_planes = 2;
    descriptor.layers[0].planes[0] = {0, 0, 2704};
    descriptor.layers[0].planes[1] = {0, 5'483'712, 2704};

    check(eis::valid_nv12(descriptor, 2704, 2028), "K3 NV12 layout should be accepted");
    check(!eis::packed_yu12_size(descriptor, 2704, 2028), "NV12 cannot use the YU12 sampler");
    descriptor.layers[0].planes[1].offset++;
    check(!eis::valid_nv12(descriptor, 2704, 2028), "Chroma plane exceeds the DMA-BUF");

    // EGL accepts padding and a nonzero starting offset on a single linear allocation.
    descriptor.objects[0].size = 96;
    descriptor.layers[0].planes[0] = {0, 4, 12};
    descriptor.layers[0].planes[1] = {0, 64, 12};
    check(eis::valid_nv12(descriptor, 7, 5), "Padded NV12 with odd dimensions should fit");
    descriptor.layers[0].planes[1].pitch = 7;
    check(!eis::valid_nv12(descriptor, 7, 5), "UV needs two bytes per chroma sample");
    descriptor.layers[0].planes[1].pitch = 12;
    descriptor.objects[0].format_modifier = 1;
    check(!eis::valid_nv12(descriptor, 7, 5), "Non-linear NV12 cannot use the linear import");
    descriptor.objects[0].format_modifier = 0;

    check(!eis::plane_fits(descriptor.objects[0], descriptor.layers[0].planes[0], 8, 0),
            "Empty planes cannot be mapped");
    descriptor.layers[0].planes[1].offset = -1;
    check(!eis::valid_nv12(descriptor, 7, 5), "Negative plane offset");

    descriptor.objects[0].size = 48;
    descriptor.layers[0].format = fourcc('Y', 'U', '1', '2');
    descriptor.layers[0].nb_planes = 3;
    descriptor.layers[0].planes[0] = {0, 0, 8};
    descriptor.layers[0].planes[1] = {0, 32, 4};
    descriptor.layers[0].planes[2] = {0, 40, 4};
    check(eis::packed_yu12_size(descriptor, 8, 4) == 48, "Packed YU12 size changed");
    check(!eis::valid_nv12(descriptor, 8, 4), "YU12 cannot use the NV12 shader");
    descriptor.layers[0].planes[2].offset++;
    check(!eis::packed_yu12_size(descriptor, 8, 4), "YU12 planes must be contiguous");
}
