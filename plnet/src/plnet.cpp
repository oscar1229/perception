#include "plnet/plnet.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <opencv2/imgproc.hpp>
#include <stdexcept>
#include <unordered_map>

#ifdef HAVE_SPACEMIT_EP
#include <spacemit_ort_env.h>
#endif


namespace {

// ------------------------------------------------------------------ host steps
// Everything between and after the two ONNX models that is not dense network
// compute: a float32 C++ port of hawp/fsl/onnx_host.py, which export_onnx
// --verify-image checks against WireframeDetector.forward_test /
// SuperPoint.forward in torch.
//
// stage 0 -> keypoint_heatmap + simple_nms (points)
//         -> detect_junctions + hafm_decoding + match_junctions + line_features
// stage 1 outputs the line score directly
//
// Junction / line coordinates are in feature-map pixels (H/4, W/4).
namespace host {

// configs/plnet.yaml and the constructors of WireframeDetector / SuperPoint.
constexpr int kNmsRadius = 4;               // SuperPoint nms_radius
constexpr int kTopkJunctions = 300;         // WireframeDetector.topk_junctions
constexpr float kJunctionThreshold = 0.008f;  // PARSING_HEAD.JUNCTION_HM_THRESHOLD
constexpr float kJ2LThreshold = 10.f;       // PARSING_HEAD.J2L_THRESHOLD, squared pixels
constexpr float kHafmScale = 2.f;           // HAFM.DIS_TH
constexpr int kNumLoiPoints = 32;           // LOI_POOLING.NUM_POINTS (2 end points unused)

// A [C, H, W] float tensor (batch 1, NCHW), not owned.
struct Map {
    const float* data;
    int c, h, w;
    const float* channel(int k) const { return data + (size_t)k * h * w; }
};

struct Junctions {
    std::vector<float> xy;     // [K, 2]
    std::vector<float> score;  // [K], descending
    int size() const { return (int)score.size(); }
};

struct JunctionPairs {
    std::vector<int> pairs;     // [M, 2] unique (min, max) junction indices, sorted
    std::vector<int> proposal;  // [M] first proposal mapped to each pair
    size_t size() const { return proposal.size(); }
};
namespace {

constexpr float kPi = 3.14159265358979323846f;

// F.max_pool2d(kernel=2r+1, stride=1, padding=r) on an [h, w] map.
// Separable (rows, then columns) with -inf padding, so the inner loops have no
// bounds checks and run over contiguous x, which GCC vectorizes with RVV.
// max only ever returns one of its inputs, so the result is exactly that of
// the window scan regardless of the order the window is visited in.
std::vector<float> max_pool(const std::vector<float>& x, int h, int w, int radius) {
    const float ninf = -std::numeric_limits<float>::infinity();
    const int k = 2 * radius + 1;
    // Row pass into rows[radius .. radius + h); radius rows of -inf above and
    // below are the vertical padding of the column pass.
    std::vector<float> rows((size_t)(h + 2 * radius) * w, ninf);
    std::vector<float> line(w + 2 * radius, ninf);
    for (int y = 0; y < h; ++y) {
        std::copy_n(&x[(size_t)y * w], w, &line[radius]);
        float* r = &rows[(size_t)(y + radius) * w];
        std::copy_n(line.data(), w, r);
        for (int d = 1; d < k; ++d) {
            const float* s = &line[d];
            for (int i = 0; i < w; ++i) r[i] = s[i] > r[i] ? s[i] : r[i];
        }
    }
    std::vector<float> out((size_t)h * w);
    for (int y = 0; y < h; ++y) {
        float* o = &out[(size_t)y * w];
        std::copy_n(&rows[(size_t)y * w], w, o);
        for (int d = 1; d < k; ++d) {
            const float* s = &rows[(size_t)(y + d) * w];
            for (int i = 0; i < w; ++i) o[i] = s[i] > o[i] ? s[i] : o[i];
        }
    }
    return out;
}

// WireframeDetector.bilinear_sampling, [N, C] row major. The corners are clamped
// and the weights use the clamped corners (x1 - px, px - x0), so near the border
// they differ from grid_sample; kept as in the model.

// torch.linspace(0, 1, kNumLoiPoints) without its two end points.
std::vector<float> loi_tspan() {
    const int n = kNumLoiPoints;
    const float step = 1.f / (n - 1);
    std::vector<float> span(n - 2);
    for (int i = 1; i < n - 1; ++i) {
        span[i - 1] = i < n / 2 ? i * step : 1.f - (n - 1 - i) * step;
    }
    return span;
}


}  // namespace

// [64, h, w] keypoint probabilities (softmax done by the model) -> [8h * 8w]
// heatmap (depth-to-space).
std::vector<float> keypoint_heatmap(const Map& prob) {
    const int h = prob.h, w = prob.w;
    std::vector<float> out(h * 8 * w * 8);
    for (int c = 0; c < 64; ++c) {
        const int dy = c / 8, dx = c % 8;
        const float* ch = prob.channel(c);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) out[(y * 8 + dy) * (w * 8) + (x * 8 + dx)] = ch[y * w + x];
        }
    }
    return out;
}


// Greedy NMS as in the lightglue SuperPoint pipeline: visit candidates by
// descending score, keep one unless an already kept point lies within radius
// (Chebyshev distance, same window as max_pool), then mark its window as
// suppressed. Not identical to simple_nms: a point suppressed only by a
// neighbour that is itself suppressed survives simple_nms but not this.
// Exact shortcuts, they do not change what decode_keypoints ends up with:
//   - only scores > threshold are candidates; lower ones are visited after all
//     of them and are dropped by the threshold anyway;
//   - stop once max_keypoints points outside the border are kept; those are the
//     top-k by score that the later sort would select.
// Border points still take part in suppression, as in simple_nms.
std::vector<float> greedy_nms(const std::vector<float>& scores, int h, int w, int radius,
                                float threshold, int border, int max_keypoints) {
    std::vector<int> order;
    order.reserve(scores.size() / 8);
    for (int i = 0; i < h * w; ++i) {
        if (scores[i] > threshold) order.push_back(i);
    }
    // Ties broken by index so the result does not depend on the sort.
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return scores[a] > scores[b] || (scores[a] == scores[b] && a < b);
    });

    std::vector<float> out(scores.size(), 0.f);
    std::vector<uint8_t> suppressed(scores.size(), 0);
    int kept_inside = 0;
    for (int idx : order) {
        if (suppressed[idx]) continue;
        out[idx] = scores[idx];
        const int x = idx % w, y = idx / w;
        for (int yy = std::max(0, y - radius); yy <= std::min(h - 1, y + radius); ++yy) {
            uint8_t* row = suppressed.data() + (size_t)yy * w;
            std::fill(row + std::max(0, x - radius), row + std::min(w - 1, x + radius) + 1, 1);
        }
        const bool inside = x >= border && x < w - border && y >= border && y < h - border;
        if (inside && max_keypoints >= 0 && ++kept_inside >= max_keypoints) break;
    }
    return out;
}

std::vector<float> simple_nms(const std::vector<float>& scores, int h, int w, int radius) {
    std::vector<char> max_mask(scores.size());
    const std::vector<float> pooled = max_pool(scores, h, w, radius);
    for (size_t i = 0; i < scores.size(); ++i) max_mask[i] = scores[i] == pooled[i];

    for (int pass = 0; pass < 2; ++pass) {
        std::vector<float> mask_f(scores.size());
        for (size_t i = 0; i < scores.size(); ++i) mask_f[i] = max_mask[i] ? 1.f : 0.f;
        const std::vector<float> supp = max_pool(mask_f, h, w, radius);
        std::vector<float> supp_scores(scores.size());
        for (size_t i = 0; i < scores.size(); ++i) {
            supp_scores[i] = supp[i] > 0.f ? 0.f : scores[i];
        }
        const std::vector<float> new_pooled = max_pool(supp_scores, h, w, radius);
        for (size_t i = 0; i < scores.size(); ++i) {
            const bool new_max = supp_scores[i] == new_pooled[i];
            max_mask[i] = max_mask[i] || (new_max && !(supp[i] > 0.f));
        }
    }
    std::vector<float> out(scores.size(), 0.f);
    for (size_t i = 0; i < scores.size(); ++i) {
        if (max_mask[i]) out[i] = scores[i];
    }
    return out;
}

Junctions detect_junctions(const Map& head) {
    // The model already applied the activations: channel 5 is jloc (the 2-class
    // softmax), channels 6:8 are joff (sigmoid).
    const int h = head.h, w = head.w;
    std::vector<float> jloc(head.channel(5), head.channel(5) + h * w);
    const std::vector<float> pooled = max_pool(jloc, h, w, 1);
    for (int i = 0; i < h * w; ++i) {
        if (jloc[i] != pooled[i]) jloc[i] = 0.f;
    }

    int kept = 0;
    for (float v : jloc) {
        if (v > kJunctionThreshold) ++kept;
    }
    const int k = std::min(kTopkJunctions, kept);
    std::vector<int> index(h * w);
    for (int i = 0; i < h * w; ++i) index[i] = i;
    std::partial_sort(index.begin(), index.begin() + k, index.end(),
                    [&](int a, int b) { return jloc[a] > jloc[b]; });

    Junctions out;
    out.xy.resize(k * 2);
    out.score.resize(k);
    for (int i = 0; i < k; ++i) {
        const int p = index[i];
        out.xy[i * 2] = (p % w) + head.channel(6)[p] - 0.5f + 0.5f;
        out.xy[i * 2 + 1] = (p / w) + head.channel(7)[p] - 0.5f + 0.5f;
        out.score[i] = jloc[p];
    }
    return out;
}

std::vector<float> hafm_decoding(const Map& head) {
    // Channels 0:3 are md, 3 is dis, 4 is res, all already sigmoided by the model.
    const int h = head.h, w = head.w;
    const float* md = head.channel(0);
    const float* dis = head.channel(3);
    const float* res = head.channel(4);

    std::vector<float> lines(3 * h * w * 4);
    for (int s = 0; s < 3; ++s) {
        const float sign = (float)s - 1.f;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const int i = y * w + x;
                const float dist = std::clamp(dis[i] + res[i] * sign, 0.f, 1.f);
                const float angle = (md[i] - 0.5f) * kPi * 2.f;
                const float y_st = std::tan(md[h * w + i] * kPi / 2.f);
                const float y_ed = std::tan(-md[2 * h * w + i] * kPi / 2.f);
                const float cs = std::cos(angle), ss = std::sin(angle), d = dist * kHafmScale;
                float* line = &lines[(s * h * w + i) * 4];
                line[0] = std::clamp((cs - ss * y_st) * d + x, 0.f, w - 1.f);
                line[1] = std::clamp((ss + cs * y_st) * d + y, 0.f, h - 1.f);
                line[2] = std::clamp((cs - ss * y_ed) * d + x, 0.f, w - 1.f);
                line[3] = std::clamp((ss + cs * y_ed) * d + y, 0.f, h - 1.f);
            }
        }
    }
    return lines;
}

JunctionPairs match_junctions(const std::vector<float>& proposals, const Junctions& junctions) {
    JunctionPairs out;
    const int num_juncs = junctions.size();
    if (num_juncs == 0) return out;
    const size_t num_lines = proposals.size() / 4;

    // Junctions bucketed into a grid whose cell is at least the match radius, so
    // every junction within the threshold of an end point is in the 3x3 cells
    // around it. Exact: the end point's global nearest junction is only accepted
    // when it is within the threshold, and then it is in those cells. The margin
    // keeps float rounding at cell borders from breaking that guarantee.
    const float cell_size = std::sqrt(kJ2LThreshold) * 1.01f;
    float x_min = std::numeric_limits<float>::infinity(), x_max = -x_min;
    float y_min = x_min, y_max = x_max;
    for (int j = 0; j < num_juncs; ++j) {
        const float jx = junctions.xy[j * 2], jy = junctions.xy[j * 2 + 1];
        x_min = std::min(x_min, jx); x_max = std::max(x_max, jx);
        y_min = std::min(y_min, jy); y_max = std::max(y_max, jy);
    }
    const int cols = std::max(1, (int)std::ceil((x_max - x_min) / cell_size));
    const int rows = std::max(1, (int)std::ceil((y_max - y_min) / cell_size));
    std::vector<std::vector<int>> grid(rows * cols);
    for (int j = 0; j < num_juncs; ++j) {
        const float jx = junctions.xy[j * 2], jy = junctions.xy[j * 2 + 1];
        const int cx = std::min((int)((jx - x_min) / cell_size), cols - 1);
        const int cy = std::min((int)((jy - y_min) / cell_size), rows - 1);
        grid[cy * cols + cx].push_back(j);
    }

    auto nearest_in_range = [&](float px, float py) -> std::pair<int, float> {
        const int cx = std::clamp((int)((px - x_min) / cell_size), 0, cols - 1);
        const int cy = std::clamp((int)((py - y_min) / cell_size), 0, rows - 1);
        int best = -1;
        float best_dist = std::numeric_limits<float>::infinity();
        // Unroll 3x3 to avoid nested loop overhead and branch mispredicts.
        const int y0 = std::max(0, cy - 1), y1 = std::min(rows - 1, cy + 1);
        const int x0 = std::max(0, cx - 1), x1 = std::min(cols - 1, cx + 1);
        for (int ny = y0; ny <= y1; ++ny) {
            const std::vector<int>* row[3] = {&grid[ny * cols + x0],
                                        x0 < cx ? &grid[ny * cols + cx] : nullptr,
                                        cx < x1 ? &grid[ny * cols + x1] : nullptr};
            for (int i = 0; i < 3; ++i) {
                if (!row[i]) continue;
                for (int j : *row[i]) {
                    const float jx = junctions.xy[j * 2], jy = junctions.xy[j * 2 + 1];
                    const float d = (px - jx) * (px - jx) + (py - jy) * (py - jy);
                    if (d < best_dist || (d == best_dist && j < best)) {
                        best_dist = d;
                        best = j;
                    }
                }
            }
        }
        return {best, best_dist};
    };

    std::vector<int> keep, idx_min, idx_max;
    keep.reserve(num_lines);
    for (size_t l = 0; l < num_lines; ++l) {
        const float* line = &proposals[l * 4];
        auto [best1, dis1] = nearest_in_range(line[0], line[1]);
        auto [best2, dis2] = nearest_in_range(line[2], line[3]);
        if (best1 >= 0 && best2 >= 0 && best1 != best2 && dis1 < kJ2LThreshold && dis2 < kJ2LThreshold) {
            keep.push_back((int)l);
            idx_min.push_back(std::min(best1, best2));
            idx_max.push_back(std::max(best1, best2));
        }
    }

    // torch.unique(pairs, axis=0, return_index=True): sorted, first occurrence kept.
    struct FirstSeen {
        int min_idx, max_idx, order, proposal;
    };
    std::vector<FirstSeen> seen;
    seen.reserve(keep.size());
    std::unordered_map<uint64_t, int> position;
    for (size_t i = 0; i < keep.size(); ++i) {
        const uint64_t key = ((uint64_t)idx_min[i] << 32) | (uint32_t)idx_max[i];
        if (position.emplace(key, (int)seen.size()).second) {
            seen.push_back({idx_min[i], idx_max[i], (int)seen.size(), keep[i]});
        }
    }
    std::sort(seen.begin(), seen.end(), [](const FirstSeen& a, const FirstSeen& b) {
        return a.min_idx < b.min_idx || (a.min_idx == b.min_idx && a.max_idx < b.max_idx);
    });
    out.pairs.resize(seen.size() * 2);
    out.proposal.resize(seen.size());
    for (size_t i = 0; i < seen.size(); ++i) {
        out.pairs[i * 2] = seen[i].min_idx;
        out.pairs[i * 2 + 1] = seen[i].max_idx;
        out.proposal[i] = seen[i].proposal;
    }
    return out;
}

size_t line_feature_dim(const Map& loi, const Map& thin, const Map& aux) {
    return (size_t)loi.c * 2 + (thin.c + aux.c) * (kNumLoiPoints - 2);
}


// Feature map in HWC layout [h, w, c] — channels for the same pixel are
// contiguous, so bilinear interpolation reads four neighbours sequentially.
struct MapHWC {
    const float* data;  // [h, w, c]
    int c, h, w;
    const float* at(int y, int x) const { return data + ((size_t)y * w + x) * c; }
};

// Convert a CHW Map to an owning HWC buffer.
// Blocked transpose: for a strip of 16 pixels, walk the channels so each read
// is a short contiguous run of one plane and each write fills a contiguous
// pixel row of the output. The naive pixel-outer / channel-inner order reads
// with a stride of h*w floats for every element (128 planes of 35 KB each).
std::vector<float> to_hwc(const Map& src) {
    const int hw = src.h * src.w, c = src.c;
    constexpr int kBlock = 16;
    std::vector<float> dst((size_t)c * hw);
    for (int p0 = 0; p0 < hw; p0 += kBlock) {
        const int n = std::min(kBlock, hw - p0);
        for (int ch = 0; ch < c; ++ch) {
            const float* s = src.channel(ch) + p0;
            float* d = dst.data() + (size_t)p0 * c + ch;
            for (int i = 0; i < n; ++i) d[(size_t)i * c] = s[i];
        }
    }
    return dst;
}

// bilinear_sampling with HWC layout: [n] points -> out[p * out_stride + 0..c-1].
void bilinear_sampling_hwc(const MapHWC& map, const float* x, const float* y, size_t n,
                            float* out, int out_stride) {
    // Weights match the original CHW bilinear_sampling exactly: clamp first, then
    // derive weights from the clamped coordinates (not from the original px,py).
    for (size_t p = 0; p < n; ++p) {
        const float px = x[p], py = y[p];
        const float x0 = std::clamp(std::floor(px), 0.f, (float)(map.w - 1));
        const float y0 = std::clamp(std::floor(py), 0.f, (float)(map.h - 1));
        const float x1 = std::clamp(x0 + 1.f, 0.f, (float)(map.w - 1));
        const float y1 = std::clamp(y0 + 1.f, 0.f, (float)(map.h - 1));
        const float w00 = (y1 - py) * (x1 - px), w10 = (py - y0) * (x1 - px);
        const float w01 = (y1 - py) * (px - x0), w11 = (py - y0) * (px - x0);
        const float* p00 = map.at((int)y0, (int)x0);
        const float* p01 = map.at((int)y0, (int)x1);
        const float* p10 = map.at((int)y1, (int)x0);
        const float* p11 = map.at((int)y1, (int)x1);
        float* row = out + p * out_stride;
        for (int ch = 0; ch < map.c; ++ch)
            row[ch] = p00[ch] * w00 + p10[ch] * w10 + p01[ch] * w01 + p11[ch] * w11;
    }
}

// loi_features with HWC layout: [m lines, map.c*(kNumLoiPoints-2)] written at out_offset.
void loi_features_hwc(const MapHWC& map, const float* lines, size_t m,
                        float* out, int out_stride, int out_offset) {
    const std::vector<float> t = loi_tspan();
    const size_t num_t = t.size();
    std::vector<float> x(num_t), y(num_t), sampled(num_t * map.c);
    for (size_t l = 0; l < m; ++l) {
        const float* line = lines + l * 4;
        for (size_t i = 0; i < num_t; ++i) {
            x[i] = line[0] * t[i] + line[2] * (1.f - t[i]) - 0.5f;
            y[i] = line[1] * t[i] + line[3] * (1.f - t[i]) - 0.5f;
        }
        bilinear_sampling_hwc(map, x.data(), y.data(), num_t, sampled.data(), map.c);
        // [T, C] -> [C, T] transpose (same as the CHW version)
        float* row = out + l * out_stride + out_offset;
        for (int ch = 0; ch < map.c; ++ch)
            for (size_t i = 0; i < num_t; ++i)
                row[(size_t)ch * num_t + i] = sampled[i * map.c + ch];
    }
}

// HWC version of line_features, takes pre-converted HWC maps.
void line_features_hwc(const MapHWC& loi, const MapHWC& thin, const MapHWC& aux,
                        const float* lines_adjusted, const float* lines_init,
                        size_t m, float* out) {
    const int dim = loi.c * 2 + (thin.c + aux.c) * (kNumLoiPoints - 2);
    const int num_t = kNumLoiPoints - 2;
    std::vector<float> x1(m), y1(m), x2(m), y2(m);
    for (size_t l = 0; l < m; ++l) {
        x1[l] = lines_adjusted[l * 4] - 0.5f;
        y1[l] = lines_adjusted[l * 4 + 1] - 0.5f;
        x2[l] = lines_adjusted[l * 4 + 2] - 0.5f;
        y2[l] = lines_adjusted[l * 4 + 3] - 0.5f;
    }
    bilinear_sampling_hwc(loi, x1.data(), y1.data(), m, out, dim);
    bilinear_sampling_hwc(loi, x2.data(), y2.data(), m, out + loi.c, dim);
    loi_features_hwc(thin, lines_adjusted, m, out, dim, 2 * loi.c);
    loi_features_hwc(aux, lines_init, m, out, dim, 2 * loi.c + thin.c * num_t);
}

}  // namespace host

// ------------------------------------------------------------------ PLNet

// Tensor names fixed by hawp/fsl/export_onnx.py.
const char* const kStage0Inputs[] = {"input"};
const char* const kStage0Outputs[] = {"scores",       "descriptors",       "lines",
                                        "loi_features", "loi_features_thin", "loi_features_aux"};
enum Stage0Output { kScores, kDescriptors, kLines, kLoi, kLoiThin, kLoiAux, kNumStage0Outputs };
const char* const kStage1Inputs[] = {"line_features"};
const char* const kStage1Outputs[] = {"score"};

constexpr int kDescriptorStride = 8;  // SuperPoint descriptors are at 1/8 resolution
constexpr int kLineHeadChannels = 8;  // md(3), dis, res, jloc, joff(2), activated

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

std::vector<int64_t> shape_of(const Ort::Value& value) {
    return value.GetTensorTypeAndShapeInfo().GetShape();
}

host::Map map_of(const Ort::Value& value, const char* name) {
    const auto s = shape_of(value);
    if (s.size() != 4 || s[0] != 1) throw std::runtime_error(std::string("bad shape of ") + name);
    return {value.GetTensorData<float>(), (int)s[1], (int)s[2], (int)s[3]};
}

// config.provider (auto / cpu / spacemit, case-insensitive, full ORT names also
// accepted) -> ORT provider name.
std::string resolve_provider(std::string p) {
    std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return std::tolower(c); });
    if (p == "auto") {
#ifdef HAVE_SPACEMIT_EP
        p = "spacemit";
#else
        p = "cpu";
#endif
    }
    if (p == "cpu" || p == "cpuexecutionprovider") return "CPUExecutionProvider";
    if (p == "spacemit" || p == "spacemitexecutionprovider") {
#ifdef HAVE_SPACEMIT_EP
        return "SpaceMITExecutionProvider";
#else
        throw std::runtime_error("provider spacemit requested, but plnet was built without "
                                "libspacemit_ep (not found under ONNXRUNTIME_ROOT/lib)");
#endif
    }
    throw std::invalid_argument("unknown provider '" + p + "' (auto | cpu | spacemit)");
}

// SpaceMIT EP owns its own thread pool, so ORT's pool stays at one thread and
// the thread count goes into the provider options. The two sessions run one
// after the other, so they share one global pool instead of each reserving the
// AI cores.
Ort::SessionOptions make_options(const PLNetConfig& config, const std::string& provider) {
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    if (provider == "SpaceMITExecutionProvider") {
        options.SetIntraOpNumThreads(1);
        options.SetInterOpNumThreads(1);
#ifdef HAVE_SPACEMIT_EP
        std::unordered_map<std::string, std::string> ep_opts;
        ep_opts["SPACEMIT_EP_INTRA_THREAD_NUM"] = std::to_string(config.num_threads);
        ep_opts["SPACEMIT_EP_USE_GLOBAL_INTRA_THREAD"] = "1";
        if (!config.affinity.empty()) ep_opts["SPACEMIT_EP_INTRA_THREAD_AFFINITY"] = config.affinity;
        Ort::Status status = Ort::SessionOptionsSpaceMITEnvInit(options, ep_opts);
        if (!status.IsOK()) throw std::runtime_error("SpaceMIT EP init failed: " + status.GetErrorMessage());
#endif
    } else {
        options.SetIntraOpNumThreads(config.num_threads);
    }
    return options;
}

// SuperPoint.forward after its two heads: depth-to-space, simple_nms,
// threshold, remove borders, optional top-k, then sample_descriptors.
void decode_keypoints(const host::Map& prob, const host::Map& desc_map,
                        const PLNetConfig& config, float sx, float sy, PLNetResult& result) {
    const int h = prob.h * kDescriptorStride, w = prob.w * kDescriptorStride;
    const int border = config.remove_borders;
    const std::vector<float> heatmap = host::keypoint_heatmap(prob);
    const std::vector<float> scores =
            config.nms_mode == "greedy"
                    ? host::greedy_nms(heatmap, h, w, host::kNmsRadius, config.keypoint_threshold, border,
                                config.max_keypoints)
                    : host::simple_nms(heatmap, h, w, host::kNmsRadius);
    std::vector<Keypoint> kps;  // input pixels, row-major order as torch.nonzero
    for (int y = border; y < h - border; ++y) {
        for (int x = border; x < w - border; ++x) {
            const float s = scores[y * w + x];
            if (s > config.keypoint_threshold) kps.push_back({(float)x, (float)y, s});
        }
    }
    if (config.max_keypoints >= 0 && (int)kps.size() > config.max_keypoints) {
        std::stable_sort(kps.begin(), kps.end(),
                        [](const Keypoint& a, const Keypoint& b) { return a.score > b.score; });
        kps.resize(config.max_keypoints);
    }

    // descriptors are L2-normalized over channels by the model.
    const int c = desc_map.c, dh = desc_map.h, dw = desc_map.w;
    const float st = kDescriptorStride;
    const int N = (int)kps.size();
    result.descriptors.create(N, c, CV_32F);

    // Channel-major descriptor sampling: pre-compute bilinear weights and four
    // neighbour offsets for all keypoints, then iterate channels in the outer
    // loop so each [dh x dw] plane (40x56 = ~8.7 KB) stays hot in L1 cache
    // instead of jumping by dh*dw every channel for every keypoint.
    // sample_descriptors maps to [-1, 1]; grid_sample maps back with (size - 1).
    std::vector<int> off00(N), off01(N), off10(N), off11(N);
    std::vector<float> w00v(N), w01v(N), w10v(N), w11v(N);
    std::vector<float> norm_sq(N, 0.f);
    for (int i = 0; i < N; ++i) {
        const float px = (kps[i].x - st / 2 + 0.5f) / (dw * st - st / 2 - 0.5f) * (dw - 1);
        const float py = (kps[i].y - st / 2 + 0.5f) / (dh * st - st / 2 - 0.5f) * (dh - 1);
        const int x0 = (int)std::floor(px), y0 = (int)std::floor(py);
        const int x1 = x0 + 1, y1 = y0 + 1;
        const int x0c = std::clamp(x0, 0, dw - 1), x1c = std::clamp(x1, 0, dw - 1);
        const int y0c = std::clamp(y0, 0, dh - 1), y1c = std::clamp(y1, 0, dh - 1);
        const float wx = px - x0, wy = py - y0;
        w00v[i] = (1.f - wx) * (1.f - wy);
        w01v[i] = wx * (1.f - wy);
        w10v[i] = (1.f - wx) * wy;
        w11v[i] = wx * wy;
        off00[i] = y0c * dw + x0c;
        off01[i] = y0c * dw + x1c;
        off10[i] = y1c * dw + x0c;
        off11[i] = y1c * dw + x1c;
    }
    for (int ch = 0; ch < c; ++ch) {
        const float* plane = desc_map.channel(ch);  // dh*dw contiguous floats
        for (int i = 0; i < N; ++i) {
            const float val = plane[off00[i]] * w00v[i] + plane[off01[i]] * w01v[i]
                        + plane[off10[i]] * w10v[i] + plane[off11[i]] * w11v[i];
            result.descriptors.ptr<float>(i)[ch] = val;
            norm_sq[i] += val * val;
        }
    }
    for (int i = 0; i < N; ++i) {
        const float inv = 1.f / std::max(std::sqrt(norm_sq[i]), 1e-12f);
        float* row = result.descriptors.ptr<float>(i);
        for (int ch = 0; ch < c; ++ch) row[ch] *= inv;
        result.keypoints.push_back({kps[i].x * sx, kps[i].y * sy, kps[i].score});
    }
}

// End of forward_test: sort by score, keep positive scores (at most max_lines),
// rescale from feature-map pixels to the original image.
void decode_lines(const std::vector<float>& lines, const std::vector<float>& scores,
                    int max_lines, float sx, float sy, PLNetResult& result) {
    std::vector<int> order(scores.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                    [&scores](int a, int b) { return scores[a] > scores[b]; });
    const int num_positive = (int)std::count_if(scores.begin(), scores.end(),
                                                [](float v) { return v > 0.f; });
    const int num = std::min(num_positive, max_lines);
    for (int k = 0; k < num; ++k) {
        const float* p = &lines[order[k] * 4];
        result.lines.push_back({p[0] * sx, p[1] * sy, p[2] * sx, p[3] * sy, scores[order[k]]});
    }
}

}  // namespace

PLNet::PLNet(const PLNetConfig& config)
        : config_(config),
            provider_(resolve_provider(config.provider)),
            env_(ORT_LOGGING_LEVEL_WARNING, "plnet"),
            options_(make_options(config, provider_)),
            stage0_(env_, config.stage0_path.c_str(), options_),
            stage1_(env_, config.stage1_path.c_str(), options_),
            memory_info_(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)) {
    const auto shape0 = stage0_.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
    if (shape0.size() != 4 || shape0[0] != 1 || shape0[1] != 1 || shape0[2] <= 0 ||
            shape0[3] <= 0) {
        throw std::runtime_error("stage 0 must take a static [1,1,H,W] input: " +
                                config.stage0_path);
    }
    if (stage0_.GetOutputCount() != kNumStage0Outputs) {
        throw std::runtime_error("stage 0 has " + std::to_string(stage0_.GetOutputCount()) +
                                " outputs, expected " + std::to_string(kNumStage0Outputs) +
                                "; re-export it with hawp/fsl/export_onnx.py: " + config.stage0_path);
    }
    input_h_ = (int)shape0[2];
    input_w_ = (int)shape0[3];

    const auto shape1 = stage1_.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
    if (stage1_.GetInputCount() != 1 || shape1.size() != 2 || shape1[0] > 0 || shape1[1] <= 0) {
        throw std::runtime_error("stage 1 must take one [M, D] input with a dynamic number of rows "
                                "(line_features); re-export it with hawp/fsl/export_onnx.py: " +
                                config.stage1_path);
    }
    feature_dim_ = shape1[1];
}

// cv2.resize + /255, as build_test_dataset does for PointLine.
std::vector<float> PLNet::preprocess(const cv::Mat& gray) const {
    cv::Mat resized, as_float;
    cv::resize(gray, resized, cv::Size(input_w_, input_h_), 0, 0, cv::INTER_LINEAR);
    resized.convertTo(as_float, CV_32F, 1.0 / 255.0);
    return std::vector<float>(as_float.begin<float>(), as_float.end<float>());
}

std::vector<float> PLNet::run_stage1(const std::vector<float>& features, int64_t rows) {
    const std::array<int64_t, 2> shape{rows, feature_dim_};
    Ort::Value input = Ort::Value::CreateTensor<float>(
            memory_info_, const_cast<float*>(features.data()), features.size(), shape.data(),
            shape.size());
    std::vector<Ort::Value> out =
            stage1_.Run(Ort::RunOptions{nullptr}, kStage1Inputs, &input, 1, kStage1Outputs, 1);
    const auto out_shape = shape_of(out[0]);
    if (out_shape.size() != 1 || out_shape[0] != rows) {
        throw std::runtime_error("stage 1 must output score [M]");
    }
    const float* data = out[0].GetTensorData<float>();
    return std::vector<float>(data, data + rows);
}

PLNetResult PLNet::detect(const cv::Mat& gray) {
    if (gray.empty() || gray.type() != CV_8UC1) {
        throw std::invalid_argument("PLNet::detect expects a non-empty CV_8UC1 image");
    }
    PLNetResult result;
    const auto t_start = Clock::now();
    auto t = t_start;
    std::vector<float> input = preprocess(gray);
    const std::array<int64_t, 4> input_shape{1, 1, input_h_, input_w_};
    Ort::Value input_tensor = Ort::Value::CreateTensor<float>(
            memory_info_, input.data(), input.size(), input_shape.data(), input_shape.size());
    result.timing.preprocess = ms_since(t);

    t = Clock::now();
    std::vector<Ort::Value> out0 = stage0_.Run(Ort::RunOptions{nullptr}, kStage0Inputs,
                                                &input_tensor, 1, kStage0Outputs, kNumStage0Outputs);
    result.timing.stage0 = ms_since(t);

    t = Clock::now();
    const host::Map head = map_of(out0[kLines], "lines");
    const host::Map loi = map_of(out0[kLoi], "loi_features");
    const host::Map thin = map_of(out0[kLoiThin], "loi_features_thin");
    const host::Map aux = map_of(out0[kLoiAux], "loi_features_aux");
    if (head.c != kLineHeadChannels) throw std::runtime_error("line head must have 8 channels");
    const int64_t dim = (int64_t)host::line_feature_dim(loi, thin, aux);
    if (dim != feature_dim_) {
        throw std::runtime_error("stage 1 expects " + std::to_string(feature_dim_) +
                                " features, stage 0 gives " + std::to_string(dim));
    }
    const float kp_sx = (float)gray.cols / input_w_, kp_sy = (float)gray.rows / input_h_;
    const float line_sx = (float)gray.cols / head.w, line_sy = (float)gray.rows / head.h;

    decode_keypoints(map_of(out0[kScores], "scores"), map_of(out0[kDescriptors], "descriptors"),
                    config_, kp_sx, kp_sy, result);
    const host::Junctions juncs = host::detect_junctions(head);
    for (int i = 0; i < juncs.size(); ++i) {
        result.junctions.push_back(
                {juncs.xy[i * 2] * line_sx, juncs.xy[i * 2 + 1] * line_sy, juncs.score[i]});
    }
    const std::vector<float> proposals = host::hafm_decoding(head);
    const host::JunctionPairs pairs = host::match_junctions(proposals, juncs);
    const int64_t m = (int64_t)pairs.size();
    result.timing.num_pairs = (int)m;
    if (m == 0) {
        result.timing.host = ms_since(t);
        result.timing.total = ms_since(t_start);
        return result;
    }

    // lines_adjusted = juncs[pairs], lines_init = proposals[first proposal of the pair].
    std::vector<float> adjusted(m * 4), init(m * 4);
    for (int64_t i = 0; i < m; ++i) {
        const int a = pairs.pairs[i * 2], b = pairs.pairs[i * 2 + 1];
        adjusted[i * 4] = juncs.xy[a * 2];
        adjusted[i * 4 + 1] = juncs.xy[a * 2 + 1];
        adjusted[i * 4 + 2] = juncs.xy[b * 2];
        adjusted[i * 4 + 3] = juncs.xy[b * 2 + 1];
        std::copy_n(&proposals[pairs.proposal[i] * 4], 4, &init[i * 4]);
    }
    // Convert LOI feature maps to HWC once for all line pairs; the channel-major
    // traversal inside bilinear_sampling_hwc keeps each [dh x dw] plane hot in L1.
    const std::vector<float> loi_buf = host::to_hwc(loi);
    const std::vector<float> thin_buf = host::to_hwc(thin);
    const std::vector<float> aux_buf = host::to_hwc(aux);
    const host::MapHWC loi_hwc{loi_buf.data(), loi.c, loi.h, loi.w};
    const host::MapHWC thin_hwc{thin_buf.data(), thin.c, thin.h, thin.w};
    const host::MapHWC aux_hwc{aux_buf.data(), aux.c, aux.h, aux.w};
    std::vector<float> features(m * dim);
    host::line_features_hwc(loi_hwc, thin_hwc, aux_hwc, adjusted.data(), init.data(), m, features.data());

    result.timing.host = ms_since(t);

    t = Clock::now();
    const std::vector<float> scores = run_stage1(features, m);
    result.timing.stage1 = ms_since(t);

    t = Clock::now();
    decode_lines(adjusted, scores, config_.max_lines, line_sx, line_sy, result);
    result.timing.postprocess = ms_since(t);
    result.timing.total = ms_since(t_start);
    return result;
}
