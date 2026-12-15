/**
 * @file test/main.cpp
 * @brief Usage example: match two images and estimate a homography.
 *
 * All settings come from ../config/config.yaml (pipeline, models, thresholds);
 * edit that file to switch methods. Run from the cpp/ directory:
 *
 *     ./build/demo
 */

#include <chrono>
#include <iomanip>
#include <filesystem>  // NOLINT(build/c++17)
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "config.h"
#include "features/superpoint.h"
#include "matchers/slim.h"
#include "pipeline.h"
#include "visualization.h"

namespace {

constexpr const char* kConfigPath = "../config/config.yaml";

cv::Mat read_image(const std::string& path) {
    cv::Mat image = cv::imread(path, cv::IMREAD_COLOR);
    if (image.empty()) throw std::runtime_error("Could not read image: " + path);
    return image;
}

void save_image(const std::filesystem::path& path, const cv::Mat& image) {
    if (!cv::imwrite(path.string(), image)) {
        throw std::runtime_error("Could not write image: " + path.string());
    }
}

struct FrameResult {
    PointPairs pairs;
    Homography homography;
};

FrameResult run_descriptor_pipeline(const Config& cfg, const cv::Mat& image0, const cv::Mat& image1) {
    const auto extractor = create_extractor(cfg);
    const auto matcher = create_matcher(cfg);
    // Reference features: extracted once, outside the timed loop, as they would be
    // on the frame that produced them.
    const Features ref_feats = extractor->extract(image0);

    // Warm-up phase: run the per-frame pipeline 3 times to stabilize performance
    std::cout << "Warming up (extractor + matcher)..." << std::endl;
    Features warmup_feats1;
    for (int i = 0; i < 3; ++i) {
        warmup_feats1 = extractor->extract(image1);
        const Matches m = matcher->match(ref_feats, warmup_feats1);
        estimate_homography(matched_points(ref_feats, warmup_feats1, m), cfg.homography);
    }
    std::cout << "Warm-up complete." << std::endl;
    std::cout << "Descriptor dim: " << warmup_feats1.descriptor_dim() << std::endl;

    // Measurement phase: run 5 times and average.
    // One frame = extract the new image -> match against the reference -> H.
    // Reprojection and image saving are display-only and stay outside the loop.
    constexpr int num_runs = 5;
    double sum_pre = 0.0, sum_copy = 0.0, sum_inf = 0.0, sum_post = 0.0;
    double sum_xform = 0.0, sum_extract = 0.0, sum_match = 0.0;
    double sum_pairs = 0.0, sum_homography = 0.0, sum_pipeline = 0.0;
    Features feats1;
    Matches matches;
    PointPairs pairs;
    Homography homography;

    for (int i = 0; i < num_runs; ++i) {
        const auto t0 = std::chrono::high_resolution_clock::now();
        feats1 = extractor->extract(image1);
        const auto t1 = std::chrono::high_resolution_clock::now();
        matches = matcher->match(ref_feats, feats1);
        const auto t2 = std::chrono::high_resolution_clock::now();
        pairs = matched_points(ref_feats, feats1, matches);
        const auto t3 = std::chrono::high_resolution_clock::now();
        homography = estimate_homography(pairs, cfg.homography);
        const auto t4 = std::chrono::high_resolution_clock::now();

        sum_extract += std::chrono::duration<double, std::milli>(t1 - t0).count();
        sum_match += std::chrono::duration<double, std::milli>(t2 - t1).count();
        sum_pairs += std::chrono::duration<double, std::milli>(t3 - t2).count();
        sum_homography += std::chrono::duration<double, std::milli>(t4 - t3).count();
        sum_pipeline += std::chrono::duration<double, std::milli>(t4 - t0).count();

        // Stage timings of the one extract() this frame actually performs.
        sum_pre += feats1.preprocess_ms;
        sum_copy += feats1.input_copy_ms;
        sum_inf += feats1.inference_ms;
        sum_post += feats1.postprocess_ms;
        sum_xform += feats1.transform_ms;
    }

    const double n = static_cast<double>(num_runs);
    const double avg_extract = sum_extract / n;
    const double avg_match = sum_match / n;
    const double avg_pipeline = sum_pipeline / n;

    std::cout << "\n=== Performance (avg of " << num_runs << " runs) ===" << std::endl;
    std::cout << "Per frame (one extract, " << cfg.pipeline.extractor << "):" << std::endl;
    std::cout << "  preprocess        : " << sum_pre / n << " ms" << std::endl;
    std::cout << "  input copy        : " << sum_copy / n << " ms" << std::endl;
    std::cout << "  Session::Run      : " << sum_inf / n << " ms" << std::endl;
    std::cout << "  postprocess       : " << sum_post / n << " ms" << std::endl;
    std::cout << "  coord transform   : " << sum_xform / n << " ms" << std::endl;
    std::cout << "  sum of stages     : "
                << (sum_pre + sum_copy + sum_inf + sum_post + sum_xform) / n << " ms" << std::endl;
    std::cout << "  extract() wall    : " << avg_extract << " ms" << std::endl;

    std::cout << "\nPer frame pipeline (new image vs cached reference, up to the homography):"
                << std::endl;
    std::cout << "  extract x1        : " << avg_extract << " ms" << std::endl;
    std::cout << "  match             : " << avg_match << " ms" << std::endl;
    std::cout << "  matched_points    : " << sum_pairs / n << " ms" << std::endl;
    std::cout << "  homography        : " << sum_homography / n << " ms" << std::endl;
    std::cout << "  total             : " << avg_pipeline << " ms" << std::endl;
    std::cout << "FPS (per frame)    : " << (1000.0 / avg_pipeline) << std::endl;
    std::cout << "(reference features are cached; reprojection + saving are not timed)"
                << std::endl;

    if (const auto* sp = dynamic_cast<const SuperPoint*>(extractor.get())) {
        const auto profile = sp->postprocess_profile();
        std::cout << "\npostprocess breakdown (" << cfg.pipeline.extractor << "):" << std::endl;
        std::cout << "  copy score map    : " << profile.copy_ms << " ms" << std::endl;
        std::cout << "  greedy NMS        : " << profile.nms_ms << " ms" << std::endl;
        std::cout << "  collect + sort    : " << profile.pick_ms << " ms" << std::endl;
        std::cout << "  descriptor sample : " << profile.desc_ms << " ms" << std::endl;
        std::cout << "    shape           : " << profile.shape << std::endl;
        std::cout << "    gather          : " << profile.gather_ms << " ms" << std::endl;
        std::cout << "    transpose       : " << profile.transpose_ms << " ms" << std::endl;
        std::cout << "    L2 norm         : " << profile.norm_ms << " ms" << std::endl;
    }

    return {std::move(pairs), std::move(homography)};
}

FrameResult run_slim(const Config& cfg, const cv::Mat& image0, const cv::Mat& image1) {
    const auto matcher = create_slim_matcher(cfg);
    const cv::Size size = matcher->input_size();
    std::cout << "SLiM model input (W x H): " << size.width << " x " << size.height
                << ", candidate capacity/image: " << matcher->candidate_capacity() << std::endl;

    std::cout << "Warming up (SLiM + homography)..." << std::endl;
    for (int i = 0; i < 3; ++i) {
        estimate_homography(matcher->match(image0, image1), cfg.homography);
    }
    std::cout << "Warm-up complete." << std::endl;

    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    constexpr int num_runs = 5;
    struct Stage {
        const char* name;
        double SlimProfile::*time;
    };
    const Stage stages[] = {
        {"preprocess (both images)", &SlimProfile::preprocess_ms},
        {"frame_encoder ONNX (x2)", &SlimProfile::encoder_ms},
        {"pair_backbone ONNX", &SlimProfile::backbone_ms},
        {"feature tensor copies", &SlimProfile::feature_copy_ms},
        {"candidate selection", &SlimProfile::candidate_ms},
        {"coarse ONNX", &SlimProfile::coarse_ms},
        {"coarse top-k + filter", &SlimProfile::coarse_filter_ms},
        {"fine scores + dual-softmax", &SlimProfile::fine_score_ms},
        {"fine top-k + filter", &SlimProfile::fine_filter_ms},
        {"refine ONNX (all batches)", &SlimProfile::refine_ms},
        {"original-coordinate mapping", &SlimProfile::transform_ms},
    };
    FrameResult result;
    SlimProfile profile, sums;
    double sum_match = 0.0, sum_homography = 0.0, sum_total = 0.0;
    std::size_t total_refine_batches = 0;
    for (int i = 0; i < num_runs; ++i) {
        const auto start = Clock::now();
        result.pairs = matcher->match(image0, image1, &profile);
        const auto matched = Clock::now();
        result.homography = estimate_homography(result.pairs, cfg.homography);
        const auto end = Clock::now();
        sum_match += Milliseconds(matched - start).count();
        sum_homography += Milliseconds(end - matched).count();
        sum_total += Milliseconds(end - start).count();
        for (const auto& stage : stages) sums.*stage.time += profile.*stage.time;
        total_refine_batches += profile.refine_batches;
    }
    const auto print_ms = [&](const char* name, double sum) {
        std::cout << "  " << std::left << std::setw(29) << name << std::right
                    << ": " << sum / num_runs << " ms\n";
    };
    std::cout << "\n=== Performance (avg of " << num_runs << " runs) ===\n"
                << "SLiM matcher breakdown (per image pair, no reference feature cache):\n";
    double sum_stages = 0.0;
    for (const auto& stage : stages) {
        const double sum = sums.*stage.time;
        sum_stages += sum;
        if (stage.time == &SlimProfile::refine_ms && total_refine_batches == 0) {
            std::cout << "  " << std::left << std::setw(29) << stage.name << std::right
                        << ": " << (cfg.slim.refine ? "skipped (no fine matches)" : "disabled") << '\n';
        } else {
            print_ms(stage.name, sum);
        }
    }
    print_ms("other (tensor setup, etc.)", sum_match - sum_stages);
    print_ms("match (SLiM)", sum_match);
    print_ms("homography", sum_homography);
    print_ms("total", sum_total);
    std::cout << "Pairs/s                        : " << (1000.0 * num_runs / sum_total) << '\n'
                << "(reprojection + saving are not timed)\n"
                << "SLiM counts (last run): candidates L/R=" << profile.left_candidates
                << '/' << profile.right_candidates << ", coarse pairs=" << profile.coarse_pairs
                << ", fine matches=" << result.pairs.pts0.size()
                << ", refine batches=" << profile.refine_batches << std::endl;
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 2) throw std::invalid_argument("Usage: demo [config.yaml]");
        const Config cfg = load_config(argc == 2 ? argv[1] : kConfigPath);
        const cv::Mat image0 = read_image(cfg.io.left_image);
        const cv::Mat image1 = read_image(cfg.io.right_image);
        std::cout << "Extractor: " << cfg.pipeline.extractor
                    << ", matcher: " << cfg.pipeline.matcher << std::endl;

        const bool standalone = cfg.pipeline.matcher == "slim";
        const auto [pairs, homography] = standalone
            ? run_slim(cfg, image0, image1)
            : run_descriptor_pipeline(cfg, image0, image1);
        const std::string pipeline_name = standalone ? "slim" : cfg.pipeline.extractor + "_" + cfg.pipeline.matcher;
        std::cout << "\n" << cfg.pipeline.matcher << " matches: " << pairs.pts0.size() << std::endl;
        const PointPairs inliers = select_pairs(pairs, homography.inliers);
        std::cout << "After MAGSAC++: " << inliers.pts0.size() << std::endl;

        // Save visualizations to <output_dir>/<pipeline_name>/.
        const std::filesystem::path out_dir = std::filesystem::path(cfg.io.output_dir) /
                                                pipeline_name;
        std::filesystem::create_directories(out_dir);
        save_image(out_dir / "matches.jpg",
                    draw_matches(image0, image1, inliers.pts0, inliers.pts1));
        save_image(out_dir / "keypoints.jpg",
                    draw_keypoint_pair(image0, image1, inliers.pts0, inliers.pts1));
        cv::Mat warped;
        cv::warpPerspective(image1, warped, homography.H, image0.size());
        save_image(out_dir / "warped_right.jpg", warped);
        std::cout << "Saved to " << out_dir.string() << "/" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
