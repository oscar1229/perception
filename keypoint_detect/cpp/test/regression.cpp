#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "features/aliked.h"
#include "features/superpoint.h"
#include "features/traqpoint.h"
#include "matchers/lightglue.h"
#include "matchers/mnn.h"
#include "matchers/slim.h"
#include "../src/matchers/slim_output.h"

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Function>
void rejects(Function function, const std::string& message) {
    try {
        function();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

class Probe : public SuperPoint {
public:
    Probe() : SuperPoint(512, 4, 4) {}
    using FeatureExtractor::inference;
    mutable std::atomic<int> active{0};
    mutable std::atomic<bool> overlap{false};

protected:
    InputTensor preprocess(const cv::Mat& image) const override {
        if (active.fetch_add(1) != 0) overlap = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return SuperPoint::preprocess(image);
    }
    RawFeatures postprocess(const std::vector<Ort::Value>& outputs) const override {
        RawFeatures result = SuperPoint::postprocess(outputs);
        --active;
        return result;
    }
};

class AlikedPreprocessor : public Aliked {
public:
    AlikedPreprocessor() { input_w_ = input_h_ = 512; }
    using Aliked::preprocess;
    using Aliked::keypoints_to_original;
};

Features prefix(const Features& source, int count) {
    Features result;
    result.keypoints.assign(source.keypoints.begin(), source.keypoints.begin() + count);
    result.keypoints_norm = source.keypoints_norm.rowRange(0, count);
    result.descriptors = source.descriptors.rowRange(0, count);
    return result;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("Usage: regression case keypoint-root");
        const std::string test = argv[1], root = argv[2];
        const char* configured_provider = std::getenv("KEYPOINT_TEST_PROVIDER");
        const std::string provider = configured_provider ? configured_provider : "CPUExecutionProvider";
        const std::string model = root + "/models/superpoint/superpoint_512x512.q.onnx";
        const cv::Mat image = cv::imread(root + "/assets/1.jpg");
        require(!image.empty(), "test image is missing");
        if (test == "channels") {
            Aliked aliked;
            rejects([&] { aliked.load_model(model, "CPUExecutionProvider", 1); },
                    "ALIKED accepted a grayscale model");
            rejects([&] { aliked.extract(image); }, "extract succeeded after a rejected load");
            TraqPoint traqpoint;
            rejects([&] { traqpoint.load_model(model, "CPUExecutionProvider", 1); },
                    "TraqPoint accepted a grayscale model");
        } else if (test == "aliked_resize") {
            AlikedPreprocessor extractor;
            for (const cv::Size size : {cv::Size(2048, 1), cv::Size(1, 2048), cv::Size(2048, 7)}) {
                auto input = extractor.preprocess(cv::Mat(size, CV_8UC3, cv::Scalar::all(255)));
                const int width = size.width == 1 ? 1 : 512;
                const int height = size.height == 2048 ? 512 : (size.height == 7 ? 2 : 1);
                const cv::Mat plane(512, 512, CV_32F, input.data.data());
                require(cv::countNonZero(plane) == width * height, "wrong letterbox content area");
                cv::Mat corner(1, 2, CV_32F);
                corner.at<float>(0, 0) = (512 - width) / 2 + width;
                corner.at<float>(0, 1) = (512 - height) / 2 + height;
                const auto original = extractor.keypoints_to_original(corner, input.meta);
                require(cv::norm(original[0] - cv::Point2d(size.width, size.height)) < 1e-6,
                        "letterbox coordinates do not map back to original dimensions");
            }
        } else if (test == "slim_outputs") {
            float values[6] = {};
            int32_t integers[6] = {};
            std::vector<Ort::Value> outputs;
            outputs.push_back(OrtModel::make_tensor(values, {2, 3}));
            require(slim_detail::float_matrix_output(outputs, "coarse", 2, 3) == values,
                    "valid FP32 matrix rejected");
            auto rejects_matrix = [&](const char* stage, const std::string& actual) {
                try {
                    slim_detail::float_matrix_output(outputs, stage, 3, 2);
                } catch (const std::runtime_error& error) {
                    const std::string message(error.what());
                    require(message.find(stage) != std::string::npos && message.find(actual) != std::string::npos,
                            "missing output contract diagnostic: " + message);
                    return;
                }
                throw std::runtime_error("incompatible matrix accepted");
            };
            rejects_matrix("refine", "[2,3]");
            outputs.front() = OrtModel::make_tensor(values, {2, 2});
            rejects_matrix("coarse", "[2,2]");
            outputs.front() = OrtModel::make_tensor(integers, {3, 2});
            rejects_matrix("refine", "type 6 [3,2]");
            outputs.clear();
            rejects_matrix("coarse", "0 outputs");
        } else if (test == "slim_budget") {
            const auto models = root + "/models/slim/slim_";
            SlimConfig config;
            config.frame_encoder_model = models + "frame_encoder_640x640.fp16.onnx";
            config.pair_backbone_model = models + "pair_backbone_640x640.fp16.onnx";
            config.coarse_model = models + "coarse_640x640_k512.fp16.onnx";
            config.refine = false;
            const cv::Mat right = cv::imread(root + "/assets/3.jpg");
            PointPairs top16;
            for (int limit : {16, 32}) {
                config.max_fine_matches = limit;
                SlimProfile profile;
                SlimMatcher matcher(config, {provider, 4});
                const auto pairs = matcher.match(image, right, &profile);
                require(profile.coarse_pairs > 32, "sample must have more coarse pairs than fine budget");
                require(pairs.pts0.size() == static_cast<size_t>(limit) && pairs.pts1.size() == pairs.pts0.size(),
                        "global fine budget was lost");
                if (limit == 16) top16 = pairs;
                else require(std::equal(top16.pts0.begin(), top16.pts0.end(), pairs.pts0.begin()) &&
                            std::equal(top16.pts1.begin(), top16.pts1.end(), pairs.pts1.begin()),
                            "smaller budget did not retain the highest ranked pairs");
            }
        } else if (test == "buffer") {
            Probe extractor;
            extractor.load_model(model, provider, 1);
            rejects([&] { extractor.inference({}); }, "short input was accepted");
        } else if (test == "concurrency") {
            Probe extractor;
            extractor.load_model(model, provider, 1);
            std::atomic<bool> start{false};
            auto extract = [&] {
                while (!start.load()) std::this_thread::yield();
                return extractor.extract(image);
            };
            auto first = std::async(std::launch::async, extract);
            auto second = std::async(std::launch::async, extract);
            start = true;
            const Features a = first.get(), b = second.get();
            require(!extractor.overlap, "extract calls shared mutable state concurrently");
            require(extractor.break_copy_ms_ >= 0 && !extractor.break_desc_shape_.empty(),
                    "legacy profiling fields are unavailable after extraction");
            require(a.keypoints == b.keypoints &&
                    cv::norm(a.descriptors, b.descriptors, cv::NORM_INF) == 0,
                    "concurrent extraction produced inconsistent results");
        } else if (test == "empty") {
            SuperPoint extractor(512, 4, 4);
            extractor.load_model(model, provider, 1);
            const Features empty = extractor.extract(cv::Mat::zeros(512, 512, CV_8UC3));
            require(empty.size() == 0, "blank image produced keypoints");
            LightGlue matcher(0.0);
            matcher.load_model(root + "/models/superpoint/lightglue_for_superpoint_512_depth1.fp16.onnx",
                                provider, 1);
            require(matcher.match(empty, empty).size() == 0, "empty features produced matches");
        } else if (test == "lightglue") {
            SuperPoint extractor(512, 4, 4);
            extractor.load_model(model, provider, 1);
            const Features features = extractor.extract(image);
            require(features.size() >= 257, "test image has too few keypoints");
            LightGlue matcher(0.0);
            matcher.load_model(root + "/models/superpoint/lightglue_for_superpoint_512_depth1.fp16.onnx",
                                provider, 1);
            for (const int count : {128, 257}) {
                const Features first = prefix(features, 128), second = prefix(features, count);
                const Matches matches = matcher.match(first, second);
                const Matches expected = Mnn(std::nullopt, std::nullopt).match(first, second);
                require(matches.scores == expected.scores && matches.size() == expected.size() &&
                        cv::norm(matches.indices, expected.indices, cv::NORM_INF) == 0,
                        "underfilled inputs must match MNN on real descriptors");
                require(matches.size() > 0, "identical feature prefixes produced no matches");
                for (int row = 0; row < matches.size(); ++row) {
                    require(matches.indices.at<int>(row, 0) < first.size() &&
                            matches.indices.at<int>(row, 1) < second.size(),
                            "padding leaked into matches");
                }
            }
            Features invalid = prefix(features, 128);
            invalid.descriptors = cv::Mat::zeros(128, 64, CV_32F);
            rejects([&] { matcher.match(prefix(features, 128), invalid); },
                    "invalid second descriptor dimension was accepted");
        } else {
            throw std::invalid_argument("Unknown test " + test);
        }
        std::cout << "PASS " << test << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
