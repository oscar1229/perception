// SPDX-License-Identifier: GPL-3.0-or-later
// Scope CPU access to the decoder allocation for optical correction or fallback uploads.
#include "video/mapped_drm_frame.hpp"
#include "video/drm_layout.hpp"
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <cerrno>
#include <stdexcept>
#include <system_error>

namespace eis {

int MappedDrmFrame::Mapping::sync(uint64_t flags) const {
    dma_buf_sync access{flags | DMA_BUF_SYNC_READ};
    int rc;
    do {
        rc = ioctl(fd, DMA_BUF_IOCTL_SYNC, &access);
    } while (rc < 0 && (errno == EINTR || errno == EAGAIN));
    return rc;
}

MappedDrmFrame::Mapping::~Mapping() {
    if (synced)
        sync(DMA_BUF_SYNC_END);
    if (addr != MAP_FAILED)
        munmap(addr, size);
}

MappedDrmFrame::MappedDrmFrame(const AVFrame &src, Planes planes) {
    if (src.format != AV_PIX_FMT_DRM_PRIME || !src.data[0] || src.width <= 0 || src.height <= 0)
        throw std::runtime_error("Not a DRM video frame");
    const auto &d = *reinterpret_cast<const AVDRMFrameDescriptor *>(src.data[0]);
    const auto &l = d.layers[0];
    constexpr uint32_t nv12 = MKTAG('N', 'V', '1', '2'), yu12 = MKTAG('Y', 'U', '1', '2');
    if (d.nb_layers != 1 || d.nb_objects < 1 || d.nb_objects > AV_DRM_MAX_PLANES ||
        !((l.format == nv12 && l.nb_planes == 2) || (l.format == yu12 && l.nb_planes == 3)))
        throw std::runtime_error("Unsupported DRM plane layout; use processing.zero_copy=false");
    const bool luma_only = planes == Planes::Luma;
    view_.format = luma_only ? AV_PIX_FMT_GRAY8 : (l.format == nv12 ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P);
    view_.width = src.width;
    view_.height = src.height;
    view_.color_range = src.color_range;
    view_.colorspace = src.colorspace;
    const int plane_count = luma_only ? 1 : l.nb_planes;
    for (int i = 0; i < plane_count; ++i) {
        const auto &p = l.planes[i];
        if (p.object_index < 0 || p.object_index >= d.nb_objects)
            throw std::runtime_error("Invalid DRM object index");
        const auto &o = d.objects[p.object_index];
        const size_t w = i ? ((size_t(src.width) + 1) / 2) * (l.format == nv12 ? 2 : 1) : src.width;
        const size_t h = i ? (size_t(src.height) + 1) / 2 : src.height;
        if (!plane_fits(o, p, w, h))
            throw std::runtime_error("Cannot map non-linear or invalid DRM planes; use processing.zero_copy=false");
        auto &m = maps_[p.object_index];
        if (m.fd < 0) {
            m.fd = o.fd;
            m.size = o.size;
            m.addr = mmap(nullptr, m.size, PROT_READ, MAP_SHARED, m.fd, 0);
            if (m.addr == MAP_FAILED || m.sync(DMA_BUF_SYNC_START) < 0)
                throw std::system_error(errno, std::generic_category(), "Read DMA-BUF");
            m.synced = true;
        }
        view_.data[i] = static_cast<uint8_t *>(m.addr) + p.offset;
        view_.linesize[i] = int(p.pitch);
    }
}

const AVFrame &MappedDrmFrame::view() const {
    return view_;
}

} // namespace eis
