/**
 * @file pipeline.cpp
 * @brief Extractor / matcher factories and homography estimation.
 */

#include "pipeline.h"

#include <stdexcept>
#include <string>

#include <opencv2/calib3d.hpp>

#include "features/aliked.h"
#include "features/superpoint.h"
#include "features/traqpoint.h"
#include "matchers/dual_softmax.h"
#include "matchers/lightglue.h"
#include "matchers/mnn.h"
#include "matchers/slim.h"

namespace {
constexpr size_t kMinHomographyPairs = 4;
}  // namespace

std::unique_ptr<FeatureExtractor> create_extractor(const Config& cfg) {
    const std::string& name = cfg.pipeline.extractor;
    std::unique_ptr<FeatureExtractor> extractor;
    std::string model_path;
    if (name == "superpoint") {
        extractor = std::make_unique<SuperPoint>(cfg.superpoint.num_keypoints,
                                                cfg.superpoint.nms_radius,
                                                cfg.superpoint.remove_borders);
        model_path = cfg.superpoint.model;
    } else if (name == "aliked") {
        extractor = std::make_unique<Aliked>();
        model_path = cfg.aliked.model;
    } else if (name == "traqpoint") {
        extractor = std::make_unique<TraqPoint>(cfg.traqpoint.num_keypoints);
        model_path = cfg.traqpoint.model;
    } else {
        throw std::invalid_argument("Unknown extractor '" + name +
                                    "', expected one of: superpoint, aliked, traqpoint");
    }
    extractor->load_model(model_path, cfg.runtime.provider, cfg.runtime.num_threads);
    return extractor;
}

std::unique_ptr<Matcher> create_matcher(const Config& cfg) {
    const std::string& name = cfg.pipeline.matcher;
    if (name == "mnn") {
        return std::make_unique<Mnn>(cfg.mnn.min_similarity, cfg.mnn.ratio_thresh);
    }
    if (name == "dual_softmax") {
        return std::make_unique<DualSoftmax>(static_cast<float>(cfg.dual_softmax.filter_threshold),
                                            static_cast<float>(cfg.dual_softmax.inv_temperature));
    }
    if (name == "lightglue") {
        const auto model = cfg.lightglue.models.find(cfg.pipeline.extractor);
        if (model == cfg.lightglue.models.end()) {
            throw std::runtime_error("config: no lightglue.models entry for extractor '" +
                                    cfg.pipeline.extractor + "'");
        }
        auto lightglue = std::make_unique<LightGlue>(cfg.lightglue.filter_threshold);
        lightglue->load_model(model->second, cfg.runtime.provider, cfg.runtime.num_threads);
        return lightglue;
    }
    throw std::invalid_argument("Unknown matcher '" + name +
                                "', expected one of: lightglue, mnn, dual_softmax");
}

std::unique_ptr<SlimMatcher> create_slim_matcher(const Config& cfg) {
    if (cfg.pipeline.extractor != "none" || cfg.pipeline.matcher != "slim") {
        throw std::invalid_argument("SLiM requires pipeline.extractor: none and pipeline.matcher: slim");
    }
    return std::make_unique<SlimMatcher>(cfg.slim, cfg.runtime);
}

PointPairs matched_points(const Features& feats0, const Features& feats1, const Matches& matches) {
    PointPairs pairs;
    pairs.pts0.reserve(static_cast<size_t>(matches.size()));
    pairs.pts1.reserve(static_cast<size_t>(matches.size()));
    for (int i = 0; i < matches.size(); ++i) {
        pairs.pts0.push_back(feats0.keypoints[static_cast<size_t>(matches.indices.at<int>(i, 0))]);
        pairs.pts1.push_back(feats1.keypoints[static_cast<size_t>(matches.indices.at<int>(i, 1))]);
    }
    return pairs;
}

PointPairs select_pairs(const PointPairs& pairs, const std::vector<bool>& keep) {
    PointPairs selected;
    for (size_t i = 0; i < pairs.pts0.size(); ++i) {
        if (keep[i]) {
            selected.pts0.push_back(pairs.pts0[i]);
            selected.pts1.push_back(pairs.pts1[i]);
        }
    }
    return selected;
}

Homography estimate_homography(const PointPairs& pairs, const HomographyConfig& cfg) {
    if (pairs.pts0.size() < kMinHomographyPairs) {
        throw std::runtime_error("Only " + std::to_string(pairs.pts0.size()) +
                                " matches; need at least " +
                                std::to_string(kMinHomographyPairs) + " for a homography");
    }
    cv::Mat mask;
    Homography result;
    result.H = cv::findHomography(pairs.pts1, pairs.pts0, cv::USAC_MAGSAC, cfg.reproj_thresh,
                                    mask, cfg.max_iters, cfg.confidence);
    if (result.H.empty()) {
        throw std::runtime_error("MAGSAC++ failed to estimate a homography");
    }
    result.inliers.resize(pairs.pts0.size());
    for (size_t i = 0; i < result.inliers.size(); ++i) {
        result.inliers[i] = mask.at<uchar>(static_cast<int>(i)) != 0;
    }
    return result;
}
