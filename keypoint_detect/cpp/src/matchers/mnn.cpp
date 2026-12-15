/**
 * @file matchers/mnn.cpp
 * @brief Mutual nearest neighbor matching on descriptor cosine similarity.
 */

#include "matchers/mnn.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
constexpr int kMinCandidatesForRatio = 2;
}  // namespace

Mnn::Mnn(std::optional<double> min_similarity, std::optional<double> ratio_thresh)
    : min_similarity_(min_similarity), ratio_thresh_(ratio_thresh) {
    if (min_similarity_ && (*min_similarity_ < -1.0 || *min_similarity_ > 1.0)) {
        throw std::invalid_argument("min_similarity must be in [-1, 1], got " +
                                    std::to_string(*min_similarity_));
    }
    if (ratio_thresh_ && (*ratio_thresh_ <= 0.0 || *ratio_thresh_ > 1.0)) {
        throw std::invalid_argument("ratio_thresh must be in (0, 1], got " +
                                    std::to_string(*ratio_thresh_));
    }
}

Matches Mnn::match(const Features& feats0, const Features& feats1) const {
    if (feats0.descriptor_dim() != feats1.descriptor_dim()) {
        throw std::invalid_argument("Descriptor dims differ: " +
                                    std::to_string(feats0.descriptor_dim()) + " vs " +
                                    std::to_string(feats1.descriptor_dim()));
    }
    if (feats0.size() == 0 || feats1.size() == 0) {
        return {cv::Mat(0, 2, CV_32S), {}};
    }

    // Cosine similarity: descriptors are already L2-normalized, so sim = desc0 @ desc1.T.
    cv::Mat similarity = feats0.descriptors * feats1.descriptors.t();

    std::vector<int> nn01, nn10;
    std::vector<bool> valid01, valid10;
    find_nn(similarity, nn01, valid01);
    find_nn(similarity.t(), nn10, valid10);

    std::vector<cv::Vec2i> kept;
    std::vector<float> scores;
    for (int i = 0; i < feats0.size(); ++i) {
        const int match = nn01[static_cast<size_t>(i)];
        const bool mutual = valid01[static_cast<size_t>(i)] &&
                            valid10[static_cast<size_t>(match)] &&
                            nn10[static_cast<size_t>(match)] == i;
        if (mutual) {
            kept.emplace_back(i, match);
            scores.push_back(similarity.at<float>(i, match));
        }
    }
    Matches matches;
    matches.indices = cv::Mat(static_cast<int>(kept.size()), 2, CV_32S, kept.data()).clone();
    if (kept.empty()) {
        matches.indices = cv::Mat(0, 2, CV_32S);
    }
    matches.scores = std::move(scores);
    return matches;
}

void Mnn::find_nn(const cv::Mat& similarity, std::vector<int>& nn,
                    std::vector<bool>& valid) const {
    const int rows = similarity.rows;
    const int cols = similarity.cols;
    nn.resize(static_cast<size_t>(rows));
    valid.assign(static_cast<size_t>(rows), true);

    for (int row = 0; row < rows; ++row) {
        const float* row_ptr = similarity.ptr<float>(row);
        const int best = static_cast<int>(std::max_element(row_ptr, row_ptr + cols) - row_ptr);
        nn[static_cast<size_t>(row)] = best;
        const float best_sim = row_ptr[best];

        if (min_similarity_ && best_sim < *min_similarity_) {
            valid[static_cast<size_t>(row)] = false;
        }
        if (ratio_thresh_ && cols >= kMinCandidatesForRatio) {
            // For unit vectors: squared distance = 2 * (1 - cosine similarity).
            float second_sim = -std::numeric_limits<float>::infinity();
            for (int col = 0; col < cols; ++col) {
                if (col != best) second_sim = std::max(second_sim, row_ptr[col]);
            }
            const float dist_best = 2.0f * (1.0f - best_sim);
            const float dist_second = 2.0f * (1.0f - second_sim);
            const float ratio = static_cast<float>(*ratio_thresh_);
            if (dist_best > ratio * ratio * dist_second) {
                valid[static_cast<size_t>(row)] = false;
            }
        }
    }
}
