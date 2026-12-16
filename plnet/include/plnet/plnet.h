// PLNet inference with onnxruntime, using the two models written by
// hawp/fsl/export_onnx.py. The models hold only the dense network, so that
// they run well on an NPU; the rest of forward_test is host code:
//   plnet_s0_<H>x<W>.onnx  image -> keypoint probabilities, L2-normalized
//                          descriptors, activated line head (8 channels) and
//                          three LOI feature maps
//   host                   keypoint depth-to-space + NMS + descriptor sampling,
//                          junction NMS + top-k, HAFM line decoding,
//                          line/junction matching, LOI feature sampling
//   plnet_s1_<H>x<W>.onnx  LOI features [M, 496] -> line score [M] (an MLP);
//                          M is dynamic, any image runs in one call
//   host                   sort, top-k, rescale
// The host steps are implemented in src/plnet.cpp.
#ifndef PLNET_H
#define PLNET_H

#include <onnxruntime_cxx_api.h>

#include <opencv2/core.hpp>
#include <string>
#include <vector>

struct PLNetConfig {
    std::string stage0_path;
    std::string stage1_path;
    // auto: SpaceMIT EP when built with it, else CPU. cpu: CPU execution provider.
    // spacemit: SpaceMIT EP, fails if the library was not linked.
    std::string provider = "auto";
    int num_threads = 8;  // CPU EP intra-op threads, or SpaceMIT EP internal threads
    // Semicolon-separated AI core ids (X100/A100: 8-15), empty = no binding.
    std::string affinity;
    float keypoint_threshold = 0.005f;  // SuperPoint.default_config
    int remove_borders = 4;             // SuperPoint.default_config, in input pixels
    int max_keypoints = 1000;           // -1 keeps all; demo default caps at 1000
    std::string nms_mode = "greedy";    // greedy (default) | maxpool (original)
    int max_lines = 1000;               // forward_test keeps at most 1000 lines
};

struct Keypoint {
    float x, y, score;  // original image pixels
};

struct Line {
    float x1, y1, x2, y2, score;  // original image pixels
};

struct Junction {
    float x, y, score;  // original image pixels
};

// Wall time of the stages of one detect() call, in milliseconds. The stages run
// one after another and cover the whole call, so they add up to total.
struct PLNetTiming {
    double preprocess = 0;   // resize + normalize + input tensor
    double stage0 = 0;       // plnet_s0 model (Session::Run)
    double host = 0;         // keypoint/junction decoding, line proposals, LOI features
    double stage1 = 0;       // plnet_s1 model (Session::Run), 0 when there are no pairs
    double postprocess = 0;  // sort, top-k, rescale of the scored lines
    double total = 0;        // whole detect() call
    int num_pairs = 0;       // junction pairs scored by stage 1 (M)
};

struct PLNetResult {
    std::vector<Keypoint> keypoints;
    cv::Mat descriptors;      // [num_keypoints, 256] CV_32F, L2-normalized rows
    std::vector<Line> lines;  // sorted by descending score
    std::vector<Junction> junctions;
    PLNetTiming timing;
};

class PLNet {
    public:
    explicit PLNet(const PLNetConfig& config);

    // gray: 8-bit single-channel image of any size; it is resized to the model input.
    PLNetResult detect(const cv::Mat& gray);

    int input_height() const { return input_h_; }
    int input_width() const { return input_w_; }
    // Execution provider actually used: "CPUExecutionProvider" or "SpaceMITExecutionProvider".
    const std::string& provider() const { return provider_; }

    private:
    std::vector<float> preprocess(const cv::Mat& gray) const;
    // Runs stage 1 on rows x feature_dim_ features; returns the line score [rows].
    std::vector<float> run_stage1(const std::vector<float>& features, int64_t rows);

    PLNetConfig config_;
    std::string provider_;
    Ort::Env env_;
    Ort::SessionOptions options_;
    Ort::Session stage0_;
    Ort::Session stage1_;
    Ort::MemoryInfo memory_info_;
    int input_h_ = 0;
    int input_w_ = 0;
    int64_t feature_dim_ = 0;
};

#endif  // PLNET_H
