// PLNet demo: keypoint + line detection on one image (mode: detect), or
// AirSLAM-style point-line matching on two images (mode: match).
//
//   ./build/plnet_demo                      # all options from cpp/config.yaml
//   ./build/plnet_demo --config my.yaml
//   ./build/plnet_demo --mode detect --image0 a.jpg --runs 10
//
// detect -> <output_dir>/plnet_result.jpg
// match  -> <output_dir>/{plnet_features,point_matches,line_matches}.jpg
// dump   -> <output_dir>/features{0,1}.txt (raw detections, all lines)
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>  // NOLINT(build/c++17)
#include <fstream>
#include <iostream>
#include <limits>
#include <opencv2/imgcodecs.hpp>
#include <stdexcept>
#include <string>
#include <vector>

#include "draw.h"
#include "options.h"
#include "plnet/line_matcher.h"
#include "plnet/plnet.h"

namespace {

namespace fs = std::filesystem;

// AirSLAM keeps lines with score >= line_threshold and length >= line_length,
// the length measured in the resized (model input) image.
std::vector<Line> filter_lines(const std::vector<Line>& lines, float min_score, float min_length,
                                float sx, float sy) {
    std::vector<Line> kept;
    for (const Line& l : lines) {
        const float dx = (l.x2 - l.x1) / sx, dy = (l.y2 - l.y1) / sy;
        if (l.score >= min_score && dx * dx + dy * dy >= min_length * min_length) kept.push_back(l);
    }
    return kept;
}

View detect(PLNet& plnet, const std::string& path, const Args& args) {
    View view;
    view.color = cv::imread(path, cv::IMREAD_COLOR);
    const cv::Mat gray = cv::imread(path, cv::IMREAD_GRAYSCALE);
    if (view.color.empty() || gray.empty()) throw std::runtime_error("cannot read " + path);
    // The first Session::Run pays one-time kernel / workspace setup (several times
    // the steady state on SpaceMIT EP), so warmup runs are timed apart.
    for (int r = 0; r < args.warmup; ++r) view.warmup_ms += plnet.detect(gray).timing.total;
    for (int r = 0; r < args.runs; ++r) {
        view.features = plnet.detect(gray);
        view.timings.push_back(view.features.timing);
    }
    const float sx = (float)gray.cols / plnet.input_width();
    const float sy = (float)gray.rows / plnet.input_height();
    view.lines = filter_lines(view.features.lines, args.line_threshold, args.line_length, sx, sy);
    view.points_on_lines = assign_points_to_lines(view.lines, view.features.keypoints);
    return view;
}

size_t count_points_on_lines(const View& v) {
    size_t n = 0;
    for (const auto& pts : v.points_on_lines) n += pts.size();
    return n;
}

// One row of the timing table: mean / min / max of one stage over the timed runs.
void print_stage(const char* name, const std::vector<PLNetTiming>& runs,
                    double PLNetTiming::*field) {
    double sum = 0, lo = std::numeric_limits<double>::infinity(), hi = 0;
    for (const PLNetTiming& t : runs) {
        const double v = t.*field;
        sum += v;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    std::printf("  %-12s %9.2f %9.2f %9.2f\n", name, sum / runs.size(), lo, hi);
}

void print_view(int index, const View& v, const Args& args) {
    std::printf("image%d: %zu keypoints, %zu lines (of %zu) with score >= %.2f and length >= %.0f,"
                            " %zu point-line assignments, %d junction pairs\n",
                            index, v.features.keypoints.size(), v.lines.size(), v.features.lines.size(),
                            args.line_threshold, args.line_length, count_points_on_lines(v),
                            v.features.timing.num_pairs);
    std::printf("image%d timing (ms), %d timed run(s) after %d warmup run(s)",
                            index, args.runs, args.warmup);
    if (args.warmup > 0) std::printf(", warmup %.2f ms/run", v.warmup_ms / args.warmup);
    std::printf("\n  %-12s %9s %9s %9s\n", "stage", "mean", "min", "max");
    print_stage("preprocess", v.timings, &PLNetTiming::preprocess);
    print_stage("stage0", v.timings, &PLNetTiming::stage0);
    print_stage("host", v.timings, &PLNetTiming::host);
    print_stage("stage1", v.timings, &PLNetTiming::stage1);
    print_stage("postprocess", v.timings, &PLNetTiming::postprocess);
    print_stage("total", v.timings, &PLNetTiming::total);
}

// Raw detections (all lines, unfiltered), for comparison with the PyTorch model.
void dump_features(const std::string& path, const PLNetResult& result) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write " + path);
    out << "keypoints: " << result.keypoints.size() << "\n";
    for (const Keypoint& k : result.keypoints) out << k.x << " " << k.y << " " << k.score << "\n";
    out << "lines: " << result.lines.size() << "\n";
    for (const Line& l : result.lines) {
        out << l.x1 << " " << l.y1 << " " << l.x2 << " " << l.y2 << " " << l.score << "\n";
    }
    std::cout << "saved " << path << "\n";
}

void run_matching(const Args& args, const View& v0, const View& v1) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    const std::vector<PointMatch> mnn =
            match_points_mnn(v0.features.descriptors, v1.features.descriptors, args.mnn_threshold);
    const std::vector<PointMatch> inliers =
            reject_outliers_fundamental(v0.features.keypoints, v1.features.keypoints, mnn, args.ransac_px);
    const std::vector<int> line_matches =
            match_lines(v0.points_on_lines, v1.points_on_lines, inliers,
                    v0.features.keypoints.size(), v1.features.keypoints.size());
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

    size_t num_line_matches = 0;
    for (int m : line_matches) num_line_matches += m >= 0;
    std::printf("point matches: %zu MNN (similarity >= %.2f), %zu after MAGSAC++ F-matrix (%.1f px)\n",
                            mnn.size(), args.mnn_threshold, inliers.size(), args.ransac_px);
    std::printf("line matches : %zu\n", num_line_matches);
    std::printf("matching time: %.2f ms\n", ms);

    save(args.output_dir, "plnet_features.jpg", draw_features(v0, v1));
    save(args.output_dir, "point_matches.jpg", draw_point_matches(v0, v1, inliers));
    save(args.output_dir, "line_matches.jpg", draw_line_matches(v0, v1, line_matches));
}

void require_file(const std::string& path) {
    if (!fs::is_regular_file(path)) throw std::runtime_error("file not found: " + path);
}

int run(const Args& args) {
    const bool match = args.mode == "match";
    std::vector<std::string> images = {args.image0};
    if (match) images.push_back(args.image1);
    // Fail before the (slow) model load and inference, not after.
    for (const std::string& path : images) require_file(path);
    require_file(args.config.stage0_path);
    require_file(args.config.stage1_path);
    fs::create_directories(args.output_dir);
    std::cout << "mode: " << args.mode << "\n";
    for (size_t i = 0; i < images.size(); ++i) std::cout << "image" << i << ": " << images[i] << "\n";
    std::cout << "output: " << args.output_dir << "\n";

    using Clock = std::chrono::steady_clock;
    const auto t_load = Clock::now();
    PLNet plnet(args.config);
    const double load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t_load).count();
    std::printf("provider: %s, threads %d", plnet.provider().c_str(), args.config.num_threads);
    if (!args.config.affinity.empty()) std::printf(", affinity %s", args.config.affinity.c_str());
    std::printf("\nmodel load: %.1f ms (stage0 + stage1 sessions)\n", load_ms);
    std::vector<View> views;
    for (size_t i = 0; i < images.size(); ++i) {
        views.push_back(detect(plnet, images[i], args));
        print_view((int)i, views.back(), args);
        if (args.dump) {
            const std::string name = "features" + std::to_string(i) + ".txt";
            dump_features((fs::path(args.output_dir) / name).string(), views.back().features);
        }
    }

    if (match) {
        run_matching(args, views[0], views[1]);
    } else {
        cv::Mat canvas = views[0].color.clone();
        draw_view(canvas, views[0], 0);
        save(args.output_dir, "plnet_result.jpg", canvas);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(parse_args(argc, argv));
    } catch (const Ort::Exception& e) {
        std::cerr << "onnxruntime error: " << e.what() << "\n";
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        print_usage(argv[0]);
    }
    return 1;
}
