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

## 推理性能

**描述子流程的计时口径**：这是帧到帧的流式场景，参考帧的关键点与描述子在上一帧就已算好，所以每帧只对新到的图像做一次 `extract`。程序在计时循环外先对参考帧提取一次（`ref_feats`），循环内每帧执行 `extract 新图 → 与参考帧 match → MAGSAC++ 估 H`，计时到算出 H 矩阵为止。图像映射与保存只用于查看效果，放在循环外、不计入耗时。

预热 3 次，再连续测量 5 次取平均。首次推理包含 SpaceMIT EP 的 kernel 初始化，必须排除。

```
=== Performance (avg of 5 runs) ===
Per frame (one extract, superpoint):
  preprocess        : 4.64 ms
  input_copy_ms   = 0.21 ms
  Session::Run    = 42.35 ms
  postprocess     = 6.76 ms
  transform       = 0.04 ms
  extract() wall  = 56.04 ms
  match           = 54.50 ms
  H estimation    = 2.85 ms
  total           = 113.40 ms
  FPS             = 8.82
```

**性能参考**（SpaceMIT X100，SpaceMIT EP，4 线程，Release `-O3`，预热后 5 次平均）：

| 提取器 | Session::Run | 后处理 | extract | 匹配器 | match | H 估计 | 每帧合计 | FPS |
|---|---:|---:|---:|---|---:|---:|---:|---:|
| SuperPoint | 42.35 ms | 6.76 ms | 56.04 ms | LightGlue (depth9) | 54.50 ms | 2.85 ms | 113.40 ms | 8.82 |
| TraqPoint | 10853.9 ms | 45.43 ms | 10908.9 ms | dual_softmax | 123.50 ms | 5.69 ms | 11038.1 ms | 0.091 |
| ALIKED-n16rot | 2062 ms | 6.45 ms | 2069 ms | LightGlue (depth9) | 54.5 ms | 3.96 ms | 2127 ms | 0.470 |
| ALIKED-n16rot | 2037 ms | 6.25 ms | 2044 ms | MNN | 51.3 ms | 3.14 ms | 2098 ms | 0.477 |

*输入图像为 640×480；SuperPoint / ALIKED 输入 512×512，TraqPoint 输入 320×448。性能随板卡负载变化。TraqPoint 只有单次运行，主要用于识别其 EP 推理瓶颈，不与 5 次均值视为等精度基准。*

### SLiM 图像对性能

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

### TraqPoint 移植与优化

- 使用参考 ONNX 的 RGB `[1,3,H,W]` 输入、320×448 尺寸、5×5 双阶段局部极大值抑制、固定 Top-K、热图 soft-argmax、bilinear 分数采样及归一化 dense descriptors 的 bicubic 采样。
- 保留参考 NMS 和其边界规则。SuperPoint 的 greedy NMS 是按分数贪心压制，和 TraqPoint 两轮局部极大值抑制语义不同，不能替换后声称输出等价。
- NMS 使用可分离 max-pool、常驻 scratch 缓冲区；descriptor map 按连续 channel-plane 归一化，Top-K 用 partial sort。推理复用公共 ONNX Runtime / SpaceMIT EP 会话路径。
- TraqPoint ONNX 文件约 190 MB，不纳入 Git。可运行 `models/traqpoint/download.sh` 从 SpaceMIT 模型归档下载，并校验 SHA-256；也可传本地模型路径或 HTTPS URL。
- CPU EP 下，与参考构建在两张测试图的输入、heatmap、descriptor map、512 个点/分数/描述子、坐标和 276 个匹配上逐元素一致。SpaceMIT EP 端到端已实跑，但 CPU 对比用于数值 parity；EP 输出还需按目标板实际精度验收。
- 本次 EP 实测：模型推理约 10.85 s/次，后处理约 45 ms，主要瓶颈在模型推理；尚未做 NMS 优化前后的板端 A/B 基准。

### SuperPoint 单帧 extract 明细

| 阶段 | 耗时 | 说明 |
|---|---|---|
| preprocess | 4.6 ms | resize 到 512×512 + BT.601 灰度 + 归一化 |
| input copy | 0.18 ms | 拷入预分配的输入张量 |
| Session::Run | 42.3 ms | 纯 ONNX 推理，占单帧提取约 75% |
| postprocess | 6.8 ms | 见下 |
| coord transform | 0.04 ms | 模型坐标 → 原图坐标 + 归一化 |

postprocess 内部（256×64×64 描述子图，512 个关键点）：

| 子步骤 | 耗时 |
|---|---|
| greedy NMS | 1.64 ms |
| descriptor gather（按通道） | 3.01 ms |
| transpose（分块） | 0.55 ms |
| L2 归一化 | 1.22 ms |
| copy score map | 0.20 ms |

### 已做的优化

1. **构建默认 Release**（最关键）。此前 `CMAKE_BUILD_TYPE` 为空，CMake 只给 `-std=gnu++17`，等价 `-O0`，host 侧代码完全没有优化，RVV 向量化也没生效。设为 `-O3` 后 postprocess 从 20.1 ms 降到 6.8 ms（约 3 倍）。
2. **移植 plnet 的 greedy NMS + 可分离 max_pool**，替代原来反复 `copyMakeBorder` + `cv::max` 的 simple_nms。
3. **描述子采样改为按通道 gather 再分块转置**。原写法按点外循环、内层跨 256 个通道寻址，相当于在 1 MB 范围内随机访问；现在每个 64×64 平面（16 KB）留在 L1 内被 512 个点连续采样。
4. **复用临时缓冲区**。score map、抑制掩码、采样暂存区都常驻成员，避免每帧分配约 1.4 MB。
5. **推理侧**：缓存输入/输出名称指针，预分配输入张量复用 `Ort::Value`，避免每次 `CreateTensor`。

### 剩余瓶颈

`Session::Run` 42.3 ms 占单帧提取约 75%，是绝对主项。同机 `onnxruntime_perf_test -e spacemit -x 4` 报 28.4 ms，差距来自 ORT C++ API 的调用开销与输出张量拷贝，属于框架层面，继续优化收益有限。LightGlue 匹配 54.5 ms 是另一个独立大项，两者合计已占每帧 113 ms 的 86%。

注意 `preprocess` 在流式口径下是 4.6 ms，比单独连跑 extract 时的 3.4 ms 略高：extract 紧跟着 match 和 H 估计，缓存被反复冲刷。这是真实场景的代价，不是测量误差。

**ALIKED 性能问题**：`without_dfc` 版本用 GridSample 替代 Deformable Convolution，但 GridSample 在 SpaceMIT EP 上没有高效 kernel，纯推理约 2.0 s，是 SuperPoint 的 49 倍。当前不建议在 SpaceMIT EP 上使用 ALIKED。


## 编译与运行

### 目标板系统依赖

在已配置 Bianbu / SpaceMIT 软件源的 K3 目标板上安装系统依赖。OpenCV、SpaceMIT ONNX Runtime 和 yaml-cpp 都使用 apt 包安装。

```bash
sudo apt update
sudo apt install build-essential cmake opencv-spacemit spacemit-onnxruntime libyaml-cpp-dev python3 curl openssl
/opt/opencv-spacemit/bin/opencv_version
```

确认输出的 OpenCV 版本为 5.x。本文验证使用 `opencv-spacemit` 5.0.0 和 `spacemit-onnxruntime` 2.0.8。系统 OpenCV 安装在 `/opt/opencv-spacemit`，SpaceMIT ONNX Runtime 的头文件和库分别安装在 `/usr/include`、`/usr/lib`，其中包含 SpaceMIT EP。

CMake 默认搜索系统 OpenCV 和 yaml-cpp，`ONNXRUNTIME_DIR` 默认为 `/usr`。从 `keypoint_detect/` 进入 `cpp/` 后构建和运行。

```bash
cd cpp
cmake -S . -B build/system -DCMAKE_BUILD_TYPE=Release \
    -DOpenCV_DIR=/opt/opencv-spacemit/lib/cmake/opencv5 \
    -DONNXRUNTIME_DIR=/usr
cmake --build build/system -j4
./build/system/demo
```

### 使用独立安装包

通过以下 CMake 变量指定依赖位置。

| CMake 变量 | 指向 |
|---|---|
| `OpenCV_DIR` | 包含 `OpenCVConfig.cmake` 的目录，通常是 `<OpenCV 安装目录>/lib/cmake/opencv5` |
| `yaml-cpp_DIR` | 包含 `yaml-cpp-config.cmake` 的目录，通常是 `<yaml-cpp 安装目录>/lib/cmake/yaml-cpp` |
| `ONNXRUNTIME_DIR` | ONNX Runtime 预编译包的解压目录，其中包含 `include/` 和 `lib/` |

以下示例使用原有独立安装目录。将两处路径替换为实际安装位置，从 `keypoint_detect/` 进入 `cpp/` 后执行。使用自编译 yaml-cpp 时，再传入 `-Dyaml-cpp_DIR=<yaml-cpp 配置目录>`。

```bash
cd cpp
cmake -S . -B build/standalone -DCMAKE_BUILD_TYPE=Release \
    -DOpenCV_DIR=/root/c_envs/opencv/opencv5_install/lib/cmake/opencv5 \
    -DONNXRUNTIME_DIR=/root/c_envs/spacemit_ort/spacemit-ort.riscv64.2.0.8
cmake --build build/standalone -j4
./build/standalone/demo
```

两种安装方式使用各自的构建目录，以避免复用另一套依赖的 CMake 缓存。未指定 `CMAKE_BUILD_TYPE` 时默认使用 `Release`，调试时可用 `-DCMAKE_BUILD_TYPE=Debug` 覆盖。

在项目根目录运行脚本，从 SpaceMIT 模型归档下载 TraqPoint 权重并校验 SHA-256：

```bash
./models/traqpoint/download.sh
```

也可显式提供本地模型路径或其他 HTTPS URL，运行 `./models/traqpoint/download.sh /path/to/model.onnx`。

切换到 TraqPoint + 双向 softmax 匹配：

```yaml
pipeline:
  extractor: traqpoint
  matcher: dual_softmax
```

demo 可选接收配置文件路径：`./build/demo ../config/config.yaml`。配置里的相对路径以当前工作目录为基准，所以要在 `cpp/` 目录下运行。

输出示例：

```
Extractor: superpoint, matcher: lightglue
Warming up (extractor + matcher)...
Warm-up complete.
Descriptor dim: 256

=== Performance (avg of 5 runs) ===
Per frame (one extract, superpoint):
  preprocess        : 4.63862 ms
  input copy        : 0.179099 ms
  Session::Run      : 42.3486 ms
  postprocess       : 6.75681 ms
  coord transform   : 0.0385166 ms
  sum of stages     : 53.9617 ms
  extract() wall    : 56.0358 ms

Per frame pipeline (new image vs cached reference, up to the homography):
  extract x1        : 56.0358 ms
  match             : 54.501 ms
  matched_points    : 0.0143 ms
  homography        : 2.85301 ms
  total             : 113.404 ms
FPS (per frame)    : 8.81802
(reference features are cached; reprojection + saving are not timed)

postprocess breakdown (superpoint):
  copy score map    : 0.195916 ms
  greedy NMS        : 1.64078 ms
  collect + sort    : 0.021875 ms
  descriptor sample : 4.8441 ms
    shape           : 256x64x64 pts=512
    gather          : 3.01061 ms
    transpose       : 0.550539 ms
    L2 norm         : 1.22008 ms

lightglue matches: 264
After MAGSAC++: 89
Saved to output/superpoint_lightglue/
```

结果写到 `cpp/output/<extractor>_<matcher>/`：

- `matches.jpg`：MAGSAC++ 内点的匹配连线
- `keypoints.jpg`：两张图上的内点
- `warped_right.jpg`：右图按单应性变换到左图坐标系的结果

## SLiM 图像对匹配

在项目根目录运行以下命令，下载四个 FP16 ONNX 模型到 `models/slim/`。如需离线安装，可运行 `./models/slim/download.sh /path/to/local/slim`，传入存放这四个模型的本地目录。[SpaceMIT 模型归档](https://archive.spacemit.com/spacemit-ai/model_zoo/vision/slim/)

网络下载按 `models/checksums.sha256` 校验文件，包括目标目录中已有的模型。校验失败的文件会重新获取。下载使用同目录临时文件，校验通过后原子替换目标文件。网络传输失败最多重试 5 次。SLiM 会继续尝试其余模型，并在有文件失败时返回非零状态，重跑命令可补齐失败项。网络模型的校验表固定当前参考导出版本，更新模型导出时需同步校验表。SLiM 离线安装会比较源文件与目标文件的校验和，以支持本地导出版本。

```bash
./models/slim/download.sh
```

修改 `config/config.yaml`：

```yaml
pipeline:
  extractor: none
  matcher: slim
```

从 `cpp/` 运行 `./build/demo ../config/config.yaml`，结果写到 `cpp/output/slim/`（默认输出目录）。匹配点会映射回各自的原图坐标。`slim.refine: false` 跳过 ONNX 亚像素细化，此时可省略 `refine_model` 和 `refine_batch_size`。

计时口径、各阶段耗时和关闭细化后的对比见 [SLiM 图像对性能](#slim-图像对性能)。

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

### 回归测试

先按“编译与运行”安装系统依赖或准备独立安装包。从 `keypoint_detect/` 下载测试模型。

```bash
bash models/superpoint/download.sh
bash models/slim/download.sh
```

使用目标板系统依赖时，显式指定 OpenCV 和 ONNX Runtime 路径。

```bash
cmake -S cpp -B cpp/build/system -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    -DOpenCV_DIR=/opt/opencv-spacemit/lib/cmake/opencv5 \
    -DONNXRUNTIME_DIR=/usr
cmake --build cpp/build/system -j4
KEYPOINT_TEST_PROVIDER=SpaceMITExecutionProvider ctest --test-dir cpp/build/system --output-on-failure
```

使用独立安装包时，将下列 OpenCV 和 ONNX Runtime 路径替换为实际安装位置。使用自编译 yaml-cpp 时，同时传入 `-Dyaml-cpp_DIR=<yaml-cpp 配置目录>`。

```bash
cmake -S cpp -B cpp/build/standalone -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    -DOpenCV_DIR=/root/c_envs/opencv/opencv5_install/lib/cmake/opencv5 \
    -DONNXRUNTIME_DIR=/root/c_envs/spacemit_ort/spacemit-ort.riscv64.2.0.8
cmake --build cpp/build/standalone -j4
KEYPOINT_TEST_PROVIDER=SpaceMITExecutionProvider ctest --test-dir cpp/build/standalone --output-on-failure
```

下载故障测试使用 Python 标准库、`curl` 和 `openssl` 创建本机 HTTPS 服务。

`KEYPOINT_TEST_PROVIDER` 默认使用 `CPUExecutionProvider`。测试覆盖模型通道误配置、输入缓冲区长度、并发提取、空白图像、不同关键点数匹配、下载故障恢复以及三张可视化文件的写入失败。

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
