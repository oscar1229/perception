/**
 * @file config.h
 * @brief Typed view of config/config.yaml.
 *
 * Method-specific sections are required only when selected.
 * Relative paths inside the config are resolved from the working directory
 * (run the demo from cpp/).
 */

#ifndef CONFIG_H
#define CONFIG_H

#include <map>
#include <optional>
#include <string>

struct PipelineConfig {
    std::string extractor;  ///< superpoint | aliked | traqpoint | none (with slim)
    std::string matcher;    ///< lightglue | mnn | dual_softmax | slim
};

struct IoConfig {
    std::string left_image;
    std::string right_image;
    std::string output_dir;  ///< <output_dir>/<extractor>_<matcher>/ or <output_dir>/slim/
};

struct RuntimeConfig {
    std::string provider;
    int num_threads = 0;  ///< 0 lets ONNX Runtime decide
};

struct SuperPointConfig {
    std::string model;
    int num_keypoints = 0;
    int nms_radius = 0;
    int remove_borders = 0;
};

struct AlikedConfig {
    std::string model;
};

struct TraqPointConfig {
    std::string model;
    int num_keypoints = 0;
};

struct LightGlueConfig {
    std::map<std::string, std::string> models;  ///< extractor name -> LightGlue model path
    double filter_threshold = 0.0;
};

struct MnnConfig {
    std::optional<double> min_similarity;  ///< YAML null -> disabled
    std::optional<double> ratio_thresh;    ///< YAML null -> disabled
};

struct DualSoftmaxConfig {
    double filter_threshold = 0.01;
    double inv_temperature = 20.0;
};

struct SlimConfig {
    std::string frame_encoder_model;
    std::string pair_backbone_model;
    std::string coarse_model;
    std::string refine_model;
    int max_coarse_matches = 6000;
    int max_fine_matches = 6000;
    float fine_temperature = 0.009168278f;
    float coarse_threshold = 0.1f;
    float fine_threshold = 0.03f;
    bool refine = true;
    int refine_batch_size = 128;
};

struct HomographyConfig {
    double reproj_thresh = 0.0;
    double confidence = 0.0;
    int max_iters = 0;
};

struct Config {
    PipelineConfig pipeline;
    IoConfig io;
    RuntimeConfig runtime;
    SuperPointConfig superpoint;
    AlikedConfig aliked;
    TraqPointConfig traqpoint;
    LightGlueConfig lightglue;
    MnnConfig mnn;
    DualSoftmaxConfig dual_softmax;
    SlimConfig slim;
    HomographyConfig homography;
};

/// Load the YAML config; throws std::runtime_error on missing sections or keys.
Config load_config(const std::string& config_path);

#endif  // CONFIG_H
