# 关键点检测与匹配 (C++ / ONNX Runtime)

基于 ONNX Runtime 的 C++ 关键点检测与匹配示例。描述子流程先提取特征再匹配；SLiM 直接匹配两张图像。两条流程都使用 MAGSAC++ 估计单应性并保存可视化结果。

### Pipeline 配对

| 方法 | `pipeline.extractor` | `pipeline.matcher` | 模型说明 |
|---|---|---|---|
| SuperPoint | `superpoint` | `lightglue`、`mnn` | LightGlue 使用 SuperPoint 专用权重 |
| ALIKED n16rot | `aliked` | `lightglue`、`mnn` | `aliked.model` 选择 n16rot（128 维），LightGlue 使用 ALIKED n16rot 权重 |
| ALIKED t16 | `aliked` | `mnn` | `aliked.model` 选择 t16（64 维），未提供对应 LightGlue 权重 |
| TraqPoint | `traqpoint` | `dual_softmax`（推荐）、`mnn` | 无对应 LightGlue 权重 |
| SLiM | `none` | `slim` | 直接接收两张 BGR 图像，不加载独立提取器 |

表中列出参考实现推荐的配对。`dual_softmax` 本身是通用描述子匹配器，并不依赖提取器专用权重。`none` 和 `slim` 必须一起使用。


## 不同组合的输出效果

以下图片使用仓库中的 `assets/1.jpg` 和 `assets/3.jpg`，通过 `cpp/build/demo` 生成。每个组合展示匹配结果、关键点和透视变换后的右图。README 图片按比例缩小至最长边 1000 像素，并进行 JPEG 压缩。

| 组合 | 匹配结果 | 关键点 | 透视变换 |
|---|---|---|---|
| SuperPoint + LightGlue | ![matches](assets/effects/superpoint_lightglue/matches.jpg) | ![keypoints](assets/effects/superpoint_lightglue/keypoints.jpg) | ![warped](assets/effects/superpoint_lightglue/warped_right.jpg) |
| SuperPoint + MNN | ![matches](assets/effects/superpoint_mnn/matches.jpg) | ![keypoints](assets/effects/superpoint_mnn/keypoints.jpg) | ![warped](assets/effects/superpoint_mnn/warped_right.jpg) |
| ALIKED n16rot + LightGlue | ![matches](assets/effects/aliked_lightglue/matches.jpg) | ![keypoints](assets/effects/aliked_lightglue/keypoints.jpg) | ![warped](assets/effects/aliked_lightglue/warped_right.jpg) |
| ALIKED n16rot + MNN | ![matches](assets/effects/aliked_mnn/matches.jpg) | ![keypoints](assets/effects/aliked_mnn/keypoints.jpg) | ![warped](assets/effects/aliked_mnn/warped_right.jpg) |
| TraqPoint + Dual Softmax | ![matches](assets/effects/traqpoint_dual_softmax/matches.jpg) | ![keypoints](assets/effects/traqpoint_dual_softmax/keypoints.jpg) | ![warped](assets/effects/traqpoint_dual_softmax/warped_right.jpg) |
| TraqPoint + MNN | ![matches](assets/effects/traqpoint_mnn/matches.jpg) | ![keypoints](assets/effects/traqpoint_mnn/keypoints.jpg) | ![warped](assets/effects/traqpoint_mnn/warped_right.jpg) |
| SLiM | ![matches](assets/effects/slim/matches.jpg) | ![keypoints](assets/effects/slim/keypoints.jpg) | ![warped](assets/effects/slim/warped_right.jpg) |


## 目录结构

```text
.
├── README.md
├── assets/                      # 测试图像
├── config/
│   └── config.yaml              # 流程配对、模型路径、运行参数和阈值
├── models/                      # 下载脚本纳入 Git，ONNX 权重不纳入 Git
│   ├── superpoint/download.sh   # SuperPoint 与配套 LightGlue 权重
│   ├── aliked/download.sh       # ALIKED 与配套 LightGlue 权重
│   ├── traqpoint/download.sh    # TraqPoint 权重（含 SHA-256 校验）
│   └── slim/download.sh         # SLiM 的 encoder、backbone、coarse、refine 四个模型
└── cpp/
    ├── CMakeLists.txt
    ├── include/
    │   ├── config.h             # 配置结构和加载接口
    │   ├── pipeline.h           # 提取器 / 匹配器工厂和单应性估计
    │   ├── ort_model.h          # ONNX Runtime 会话封装
    │   ├── visualization.h      # 可视化接口
    │   ├── features/           # SuperPoint、ALIKED、TraqPoint 提取器接口
    │   └── matchers/           # LightGlue、MNN、双向 softmax、SLiM 匹配接口
    ├── src/                    # 对应实现，编译为静态库 keypoint
    └── test/
        └── main.cpp            # 调用示例，编译为 demo
```

## 依赖

| 依赖 | 版本要求 |
|---|---|
| OpenCV | 5.x，需要 core、imgproc、imgcodecs、geometry 模块 |
| EP Runtime |  |
| yaml-cpp |  |
| 编译器 | 支持 C++17 或更高 |

**关于 ALIKED 模型**：截至 SpaceMIT EP Runtime 2.0.9（含），原始 ALIKED 模型中的 Deformable Convolution 算子仍无法在 SpaceMIT EP 上推理。本项目默认使用 `without_dfc` 版本，以 GridSample 替代 Deformable Convolution，使模型可在 SpaceMIT EP 上运行。

## 编译与运行

从 `keypoint_detect/` 目录执行以下命令，在已配置 Bianbu / SpaceMIT 软件源的 K3 板上安装依赖，编译并运行默认的 SLiM 流程。

```bash
sudo apt update
sudo apt install build-essential cmake opencv-spacemit spacemit-onnxruntime libyaml-cpp-dev curl
bash models/slim/download.sh
cd cpp
cmake -S . -B build -DOpenCV_DIR=/opt/opencv-spacemit/lib/cmake/opencv5 -DONNXRUNTIME_DIR=/usr
cmake --build build -j4
./build/demo ../config/config.yaml
```

使用独立安装包时，在 `cpp/` 下指定实际的 OpenCV 5 配置目录和 ONNX Runtime 安装根目录，并使用单独的构建目录。

```bash
cmake -S . -B build/standalone \
    -DOpenCV_DIR=/root/c_envs/opencv/opencv5_install/lib/cmake/opencv5 \
    -DONNXRUNTIME_DIR=/root/c_envs/spacemit_ort/spacemit-ort.riscv64.2.0.8
cmake --build build/standalone -j4
./build/standalone/demo ../config/config.yaml
```

切换算法时，在 `keypoint_detect/` 下运行相应的 `models/<提取器>/download.sh`，并按配对表修改 `config/config.yaml`。demo 从 `cpp/` 解析相对路径。默认输出目录为 `cpp/output/<提取器>_<匹配器>/` 或 `cpp/output/slim/`，其中 `matches.jpg` 显示内点连线，`keypoints.jpg` 显示两图内点，`warped_right.jpg` 显示对齐到左图的右图。

## 推理性能

描述子流程缓存参考帧，每帧计时包括新图特征提取、描述子匹配和 MAGSAC++ 单应性估计，读图和结果保存均在计时区间外。下表使用 SpaceMIT X100、SpaceMIT EP、4 线程和 Release 构建。除 TraqPoint 为单次测量外，其余结果为预热 3 次后的 5 次均值。

| 提取器 | Session::Run | 后处理 | extract | 匹配器 | match | H 估计 | 每帧合计 | FPS |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| SuperPoint | 42.35 ms | 6.76 ms | 56.04 ms | LightGlue (depth9) | 54.50 ms | 2.85 ms | 113.40 ms | 8.82 |
| TraqPoint | 10853.9 ms | 45.43 ms | 10908.9 ms | dual_softmax | 123.50 ms | 5.69 ms | 11038.1 ms | 0.091 |
| ALIKED-n16rot | 2062 ms | 6.45 ms | 2069 ms | LightGlue (depth9) | 54.5 ms | 3.96 ms | 2127 ms | 0.470 |
| ALIKED-n16rot | 2037 ms | 6.25 ms | 2044 ms | MNN | 51.3 ms | 3.14 ms | 2098 ms | 0.477 |

样例输入为 640×480。SuperPoint 和 ALIKED 模型输入为 512×512，TraqPoint 为 320×448。

## SLiM 图像对匹配与性能

默认配置将 `pipeline.extractor` 设为 `none`、`pipeline.matcher` 设为 `slim`。SLiM 直接匹配两张图，并将坐标映射回各自的原图。在线安装见“编译与运行”。离线安装时，从 `keypoint_detect/` 运行 `bash models/slim/download.sh /path/to/local/slim`，传入包含四个 FP16 ONNX 模型的目录。[SpaceMIT 模型归档](https://archive.spacemit.com/spacemit-ai/model_zoo/vision/slim/)

`slim.refine` 控制亚像素细化。设为 `false` 时可省略 `refine_model` 和 `refine_batch_size`。下表对比同一对图像启用和关闭细化的结果。

以下基准来自旧版按窗口分配细匹配预算的实现。当前版本在所有窗口中按置信度选择最多 `slim.max_fine_matches` 个候选，匹配数和耗时会随之变化。

实测环境：SpaceMIT X100、SpaceMIT EP、4 线程、Release `-O3`。样例为 `assets/1.jpg` 和 `assets/3.jpg`，使用 640×640 的 FP16 ONNX 模型，每张图最多 512 个粗匹配候选点。完整流程预热 3 次后测量 5 次取平均。每次处理整对图像，不缓存参考帧特征；总耗时包含双图预处理、匹配和 MAGSAC++ 单应性估计，不含读图、图像映射和保存，不能与上面的流式单帧 FPS 直接比较。

| `slim.refine` | 匹配耗时 | H 估计 | 每图像对合计 | 图像对/秒 | 匹配数 | MAGSAC++ 内点数 |
|---|---:|---:|---:|---:|---:|---:|
| `true` | 14,731.60 ms | 31.06 ms | 14,762.70 ms | 0.0677 | 3,197 | 845 |
| `false` | 5,776.91 ms | 34.31 ms | 5,811.23 ms | 0.1721 | 3,197 | 795 |

匹配耗时明细（ms/图像对；ONNX 行仅统计 `Run()`）：

| 阶段 | 启用细化 | 关闭细化 |
|---|---:|---:|
| 双图预处理 | 3.60 | 3.50 |
| `frame_encoder` ONNX（两次） | 147.39 | 148.27 |
| `pair_backbone` ONNX | 4,831.20 | 4,809.17 |
| 特征张量拷贝 | 133.38 | 133.11 |
| 候选筛选 | 15.69 | 15.60 |
| `coarse` ONNX | 20.98 | 20.72 |
| 粗匹配 Top-K 与筛选 | 1.81 | 1.78 |
| 细匹配打分与双向 softmax | 600.51 | 585.43 |
| 细匹配 Top-K 与筛选 | 4.26 | 4.16 |
| `refine` ONNX（所有批次） | 8,910.24 | 跳过 |
| 坐标还原 | 0.05 | 0.04 |
| 其他（张量准备等） | 62.54 | 55.12 |

匹配数和内点数取最后一次运行。两种配置均选出左右各 512 个候选点和 109 对粗匹配，启用细化时共执行 25 批。`refine` 和 `pair_backbone` 合计约占启用细化时匹配耗时的 93%。关闭细化使样例的总耗时缩短约 61%，匹配数不变，内点数由 845 降至 795。

## 配置

修改 `config/config.yaml` 来切换方法：

```yaml
pipeline:
  extractor: "superpoint"   # superpoint | aliked | traqpoint | none
  matcher: "lightglue"      # lightglue | mnn | dual_softmax | slim
```

其他配置段：

| 配置段 | 内容 |
|---|---|
| `io` | 左右图像路径、输出目录 |
| `runtime` | ONNX Runtime 执行器（provider）和线程数 |
| `superpoint` / `aliked` / `traqpoint` | 提取器模型路径；SuperPoint 有 Top-K / NMS 参数，TraqPoint 有运行时 Top-K |
| `lightglue` | LightGlue 模型映射及置信度阈值 |
| `mnn` | 互近邻阈值（可设 `null`） |
| `dual_softmax` | 双向 softmax 的置信阈值与逆温度 |
| `slim` | 阶段模型路径、粗细匹配阈值和细化开关 |
| `homography` | MAGSAC++ 的重投影阈值、置信度、最大迭代次数 |

配置项缺失时，程序会报错并指出缺少的键名，不会使用默认值。

## 在代码中调用

默认配置使用 SLiM。包含 `matchers/slim.h` 后，调用 `create_slim_matcher(cfg)->match(image0, image1)` 可直接得到 `PointPairs`。[完整示例](cpp/test/main.cpp)

下面的描述子示例使用 SuperPoint 和 LightGlue。先在 `keypoint_detect/` 下运行 `bash models/superpoint/download.sh`，再将 `config/config.yaml` 的 `pipeline.extractor` 设为 `superpoint`、`pipeline.matcher` 设为 `lightglue`。从 `cpp/` 目录运行示例，以便解析相对路径。

```cpp
#include "config.h"
#include "pipeline.h"

const Config cfg = load_config("../config/config.yaml");
auto extractor = create_extractor(cfg);   // 按 cfg.pipeline.extractor 创建并加载模型
auto matcher = create_matcher(cfg);       // 按 cfg.pipeline.matcher 创建

// 输入 BGR 图像，尺寸任意；输出的关键点在原图坐标系下
Features feats0 = extractor->extract(image0);
Features feats1 = extractor->extract(image1);

// matches.indices 是 (M, 2) 的 CV_32S 矩阵，每行为 [feats0 中的下标, feats1 中的下标]
Matches matches = matcher->match(feats0, feats1);

// 单应性 H 把 image1 的点映射到 image0
PointPairs pairs = matched_points(feats0, feats1, matches);
Homography h = estimate_homography(pairs, cfg.homography);
PointPairs inliers = select_pairs(pairs, h.inliers);
```

`Features` 的字段：

| 字段 | 类型 | 含义 |
|---|---|---|
| `keypoints` | `std::vector<cv::Point2d>` | 原图坐标 |
| `keypoints_norm` | `cv::Mat` (N×2, CV_32F) | 归一化坐标，作为 LightGlue 的输入 |
| `descriptors` | `cv::Mat` (N×D, CV_32F) | 已做 L2 归一化 |
| `scores` | `std::vector<float>` | 关键点得分 |

计时字段（最近一次 `extract()` 的各阶段墙钟时间，单位 ms，各段相加等于 `total_ms`）：

| 字段 | 含义 |
|---|---|
| `preprocess_ms` | resize + 灰度 + 构建输入张量 |
| `input_copy_ms` | 拷入预分配输入缓冲区 |
| `inference_ms` | 仅 `Session::Run`（与 `perf_test` 口径一致） |
| `postprocess_ms` | NMS + 选点 + 描述子采样 |
| `transform_ms` | 坐标变换 + 归一化 |
| `total_ms` | 整个 `extract()` 调用 |

所有错误都通过 `std::exception` 抛出，例如模型文件不存在、配置缺项、匹配数少于 4 个。

同一提取器实例的 `extract()`、`load_model()` 和计时访问接口通过互斥锁同步。每次调用的计时可从返回的 `Features` 读取，SuperPoint 的后处理明细通过 `postprocess_profile()` 获取快照。直接访问旧版公开诊断字段的调用方须与 `extract()` 做外部同步。

仓库的 LightGlue 模型要求两侧各有 512 个真实关键点。任一侧点数不足时，使用真实描述子做双向最近邻匹配（MNN），分数为余弦相似度。该回退路径使用默认 MNN 参数，跳过 LightGlue 置信度阈值。任一侧为空时返回空匹配。两侧均非空且点数超过固定容量时会报错。

## 添加新方法

**新增特征提取器**

1. 在 `include/features/`、`src/features/` 下新建一个类，继承 `FeatureExtractor`，实现以下方法：
   - `validate_input_shape` 验证该提取器要求的输入通道和尺寸
   - `preprocess`：BGR 图像 → 模型输入张量，同时记录坐标变换参数 `ImageMeta`
   - `postprocess`：模型输出 → 模型输入分辨率下的关键点、得分、描述子
   - `keypoints_to_original`：模型坐标 → 原图坐标
   - `normalize_keypoints`：生成 LightGlue 需要的归一化坐标
2. 在 `config.h` / `config.cpp` 中添加这个方法的配置段，并在 `config.yaml` 中填写。
3. 在 `src/pipeline.cpp` 的 `create_extractor` 里注册新方法的名字。
4. 把 `.cpp` 文件加到 `CMakeLists.txt` 的 `keypoint` 库源文件列表中。

模型加载和推理由基类统一处理。基类从模型的 `[B, C, H, W]` 输入形状读取输入尺寸，所以模型输入必须是静态尺寸。

**新增匹配器**

做法相同：继承 `Matcher`，实现 `match()`，然后在 `create_matcher` 里注册。如果要用 LightGlue 匹配新的提取器，只需在 `lightglue.models` 中添加一项 `<提取器名>: <模型路径>`。LightGlue 的输入按名字绑定：名字以 `desc` 开头的输入接收描述子，以 `keypoints` 或 `kpts` 开头的输入接收关键点。

## 已知问题

- **ALIKED 在 SpaceMIT EP 上很慢**：`without_dfc` 版本用 GridSample 替代 Deformable Convolution，但 GridSample 在 SpaceMIT EP 上无高效 kernel，纯推理约 2.0 s，每帧合计约 2.1 s（FPS 0.47）。在 SpaceMIT 平台上建议使用 SuperPoint。
- **OpenCV 版本差异**：用 OpenCV 5.2 时，MAGSAC++ 的内点数可能和 OpenCV 4.x 相差 1 个左右，原因是两个版本的实现不同。特征提取和匹配的结果不受影响。
