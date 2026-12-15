#include "matchers/dual_softmax.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

DualSoftmax::DualSoftmax(float filter_threshold, float inv_temperature)
    : filter_threshold_(filter_threshold), inv_temperature_(inv_temperature) {
    if (!std::isfinite(filter_threshold) || filter_threshold < 0 || filter_threshold > 1 ||
        !std::isfinite(inv_temperature) || inv_temperature <= 0) {
        throw std::invalid_argument("DualSoftmax requires threshold in [0,1] and positive inverse temperature");
    }
}

Matches DualSoftmax::match(const Features& feats0, const Features& feats1) const {
    if (feats0.size() == 0 || feats1.size() == 0) return {cv::Mat(0, 2, CV_32S), {}};
    const cv::Mat& d0 = feats0.descriptors;
    const cv::Mat& d1 = feats1.descriptors;
    if (d0.type() != CV_32F || d1.type() != CV_32F || d0.dims != 2 || d1.dims != 2 ||
        d0.rows != feats0.size() || d1.rows != feats1.size() || d0.cols != d1.cols || d0.cols <= 0 ||
        !cv::checkRange(d0) || !cv::checkRange(d1)) {
        throw std::invalid_argument("DualSoftmax expects finite CV_32F [N,D] and [M,D] descriptors matching the keypoints");
    }
    const int rows = d0.rows, cols = d1.rows;
    cv::Mat similarity;
    cv::gemm(d0, d1, 1.0, cv::noArray(), 0.0, similarity, cv::GEMM_2_T);
    similarity *= inv_temperature_;
    cv::Mat row_probability(rows, cols, CV_32F);
    const float lowest = -std::numeric_limits<float>::infinity();
    std::vector<float> col_max(static_cast<size_t>(cols), lowest);
    std::vector<float> col_sum(static_cast<size_t>(cols), 0);
    for (int i = 0; i < rows; ++i) {
        const float* source = similarity.ptr<float>(i);
        float* destination = row_probability.ptr<float>(i);
        const float maximum = *std::max_element(source, source + cols);
        float sum = 0;
        for (int j = 0; j < cols; ++j) {
            destination[j] = std::exp(source[j] - maximum);
            sum += destination[j];
            col_max[j] = std::max(col_max[j], source[j]);
        }
        for (int j = 0; j < cols; ++j) destination[j] /= sum;
    }
    // Reuse the similarity buffer for the column softmax to limit memory to two N*M arrays.
    for (int i = 0; i < rows; ++i) {
        float* column_exp = similarity.ptr<float>(i);
        for (int j = 0; j < cols; ++j) {
            column_exp[j] = std::exp(column_exp[j] - col_max[j]);
            col_sum[j] += column_exp[j];
        }
    }
    std::vector<float> best_rows(static_cast<size_t>(rows), lowest);
    std::vector<float> best_cols(static_cast<size_t>(cols), lowest);
    for (int i = 0; i < rows; ++i) {
        const float* column_exp = similarity.ptr<float>(i);
        float* probability = row_probability.ptr<float>(i);
        for (int j = 0; j < cols; ++j) {
            probability[j] *= column_exp[j] / col_sum[j];
            best_rows[i] = std::max(best_rows[i], probability[j]);
            best_cols[j] = std::max(best_cols[j], probability[j]);
        }
    }
    Matches result{cv::Mat(0, 2, CV_32S), {}};
    for (int i = 0; i < rows; ++i) {
        const float* probability = row_probability.ptr<float>(i);
        for (int j = 0; j < cols; ++j) {
            // Keep all tied mutual maxima, as in the original Python implementation.
            if (probability[j] >= filter_threshold_ && probability[j] == best_rows[i] &&
                probability[j] == best_cols[j]) {
                int pair[] = {i, j};
                result.indices.push_back(cv::Mat(1, 2, CV_32S, pair));
                result.scores.push_back(probability[j]);
            }
        }
    }
    return result;
}
