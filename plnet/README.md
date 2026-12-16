# PLNet C++

PLNet（关键点 + 线段检测）的 C++ 推理库和测试程序，基于 onnxruntime，推理后端可选 CPU EP 或 SpaceMIT EP。
卷积、MLP 和逐点激活在 ONNX 模型中；NMS、TopK、线段解码、交叉点配对、特征采样在 C++ 侧完成。

## 输出效果

以下三张预览图来自 `match` 模式的板端输出。点击图片可查看压缩后的大图。

| 两图的关键点与线段 | 关键点匹配（MAGSAC++ 内点） | 线段匹配 |
|---|---|---|
| [![两图的关键点与线段](assets/effects/plnet_features.jpg)](assets/effects/plnet_features.jpg) | [![关键点匹配](assets/effects/point_matches.jpg)](assets/effects/point_matches.jpg) | [![线段匹配](assets/effects/line_matches.jpg)](assets/effects/line_matches.jpg) |

## 目录

```
.
├── config.yaml            # 测试程序配置（默认加载）
├── models/                # download_models.sh 下载的 ONNX 模型（*.onnx 不入库）
├── include/plnet/         # plnet.h（推理接口）、line_matcher.h（点线匹配）
├── src/                   # plnet.cpp 含模型之外的 C++ 侧步骤
├── test/                  # plnet_demo：main、options（配置解析）、draw（可视化）
└── assets/                # 测试图像
```

## 准备测试图片和模型

在 `plnet/` 下执行以下命令。图片脚本从 SpaceMIT 归档下载两张 JPEG，校验 SHA-256 后保存为 `config.yaml` 使用的 `assets/DSC_0410.JPG` 和 `assets/DSC_0411.JPG`。

```bash
bash assets/download_images.sh
bash models/download_models.sh   # 已存在且大小一致的文件跳过，-f 强制重下
```

来源 `https://archive.spacemit.com/spacemit-ai/model_zoo/vision/plnet/`：
`plnet_s0_320x448.fp16.onnx`、`plnet_s0_320x448.q.onnx`、`plnet_s1_320x448.fp16.onnx`，`config.yaml` 默认用 fp16 的两个。

## 编译与运行

```bash
cmake -S . -B build -DONNXRUNTIME_ROOT=/usr -DOpenCV_DIR=/opt/opencv-spacemit/lib/cmake/opencv5
cmake --build build -j8
./build/plnet_demo                             # 参数取自 config.yaml
./build/plnet_demo --mode detect --threads 8   # 命令行覆盖任意配置项
./build/plnet_demo --config other.yaml
```

- 默认 Release 编译；依赖 OpenCV 5（OpenCV 4 把 CMakeLists.txt 里的 `geometry` 改成 `calib3d`）。
- K3 目标板可用 apt 安装 `opencv-spacemit`、`spacemit-onnxruntime`、`build-essential`、`cmake` 和 `curl`。独立安装时，将 `OpenCV_DIR` 指向包含 `OpenCVConfig.cmake` 的目录，将 `ONNXRUNTIME_ROOT` 指向包含 `include/` 和 `lib/` 的运行时根目录。`ONNXRUNTIME_ROOT/lib` 下有 `libspacemit_ep` 才会编入 SpaceMIT EP，否则只有 CPU EP。
- 优先级：内置默认值 < 配置文件 < 命令行；配置文件里的相对路径相对于配置文件所在目录。
- 输出在 `output_dir`：detect 模式 `plnet_result.jpg`；match 模式 `plnet_features.jpg`、`point_matches.jpg`、`line_matches.jpg`；`dump: true` 时另有 `features{0,1}.txt`。

## 耗时统计

每张图先跑 `warmup` 次不计时（SpaceMIT EP 首次 `Session::Run` 含一次性 kernel 初始化，单独打印为 `warmup ... ms/run`），再跑 `runs` 次，按 mean / min / max 打印各阶段：

| 阶段 | 含义 |
|---|---|
| `preprocess` | 灰度化、resize、归一化、填输入 tensor |
| `stage0` | `plnet_s0` 推理 |
| `host` | C++ 侧：关键点 NMS 与描述子采样、交叉点、HAFM 解码、端点配对、LOI 特征采样 |
| `stage1` | `plnet_s1` 推理 |
| `postprocess` | 线段排序、取前 `max_lines` 条、坐标缩放回原图 |
| `total` | 整个 `detect()` 调用 |

### 优化前后（SpaceMIT EP，`num_threads: 4`，ms）

| 阶段 | 优化前 | 优化后 |
|---|---|---|
| preprocess | 1.2 | 1.2 |
| stage0 | 77 | 77 |
| **host** | **105** | **33** |
| stage1 | 2.2 | 2.2 |
| postprocess | 0.3 | 0.3 |
| **total** | **185** | **112** |

只有 `host` 有变化，各项优化的收益（均为 host 阶段，输出与优化前一致，greedy 除外）：

| 优化 | 收益 |
|---|---|
| 交叉点配对用网格空间索引，替代对全部交叉点的线性扫描 | 约 -30 ms |
| LOI 特征图转成 HWC，按 channel-major 采样 | 约 -17 ms |
| 关键点 NMS 改 `greedy`（默认，`maxpool` 可切回） | NMS 17.5 → 2.3 ms |
| `max_pool` 拆成先行后列两趟（`maxpool` 模式） | NMS 17.5 → 6.8 ms |
| LOI 特征图只预转置一次，`to_hwc` 分块 | 约 -5 ms |
| 描述子采样改 channel-major | 约 -3 ms |
| 配对邻域搜索展开 3×3 循环 | 约 -1 ms |

`greedy` 与 `maxpool` 的关键点数只差几个，点线匹配结果基本一致。试过 RVV 向量化、OpenMP、bilinear 内联等，均无稳定收益，未保留。
CPU EP 只在 stage0/stage1 上慢得多（stage0 约 4.9 s），`host` 不受影响。

## 配置项（config.yaml）

| key | 当前值 | 说明 |
|---|---|---|
| `mode` | `match` | `detect`（单图检测）或 `match`（两图点线匹配） |
| `image0`, `image1` | `assets/DSC_0410.JPG`, `assets/DSC_0411.JPG` | 输入图像；`image1` 只在 match 模式使用 |
| `output_dir` | `output` | 输出目录，不存在会创建 |
| `stage0_path`, `stage1_path` | `models/plnet_s{0,1}_320x448.fp16.onnx` | 两个模型 |
| `provider` | `auto` | `auto`（有 libspacemit_ep 就用 SpaceMIT EP）、`cpu`、`spacemit` |
| `num_threads` | 4 | CPU EP 的 intra-op 线程数，或 SpaceMIT EP 的内部线程数 |
| `affinity` | 空 | SpaceMIT EP 绑定的 AI 核编号，分号分隔，留空不绑定；X100/A100 的 AI 核是 8-15，K1 是 0-3；CPU EP 忽略 |
| `keypoint_threshold` | 0.004 | 关键点阈值 |
| `max_keypoints` | 1000 | 每图最多关键点，-1 全保留 |
| `nms_mode` | `greedy` | `greedy`（按得分降序保留并抑制邻域，较快）或 `maxpool`（原始 simple_nms） |
| `line_threshold` | 0.75 | 线段最低得分 |
| `line_length` | 50 | 最短线段，模型输入（448×320）像素 |
| `mnn_threshold` | 0.7 | 点匹配最低余弦相似度 |
| `ransac_px` | 4.0 | MAGSAC++ 基础矩阵阈值（原图像素） |
| `warmup` / `runs` | 1 / 3 | 不计时预热次数 / 计时次数 |
| `dump` | false | 输出原始检测结果文本 |

配置文件里没写某项时用内置默认值，其中 `num_threads`（8）、`keypoint_threshold`（0.005）与上表不同。

## 模型

| 模型 | 输入 | 输出 |
|---|---|---|
| `plnet_s0` | `input [1,1,320,448]` | `scores [1,64,40,56]`、`descriptors [1,256,40,56]`、`lines [1,8,80,112]`、`loi_features [1,128,80,112]`、`loi_features_thin [1,4,80,112]`、`loi_features_aux [1,4,80,112]` |
| `plnet_s1` | `line_features [M,496]`，M 动态 | `score [M]` |

- `scores` 已做 softmax 并去掉“无点”通道；`descriptors` 已 L2 归一化。
- `lines` 的 8 个通道依次是 md（3）、dis、res、jloc、joff（2），均已 sigmoid。
- `plnet_s1` 是 MLP，输出每个交叉点配对的线段得分；M 是配对数，一次推理完成。

## 计算流程

```
灰度图 → resize 448×320, /255
   ▼ plnet_s0
   ├─ 点分支：scores、descriptors
   └─ 线分支：lines、LOI 特征图
   ▼ C++ 侧（host）
   ├─ 点：depth-to-space → NMS → 阈值 → 采样描述子
   └─ 线：交叉点 → HAFM 候选 → 端点吸附配对 → 采样 496 维特征
   ▼ plnet_s1：每对的线段得分
   ▼ 排序，取前 1000 条，坐标缩放回原图
```

**关键点**：64 通道还原成 320×448 热力图 → NMS（半径 4）→ 阈值并去掉边缘 4 px → 取前 `max_keypoints` 个 → 在 1/8 分辨率描述子图上双线性采样并 L2 归一化。

**线段**：
1. 交叉点：`jloc` 上 3×3 NMS，取得分 > 0.008 的前 300 个，加 `joff` 偏移。
2. HAFM 解码：每个像素按 dis−res、dis、dis+res 各反推一条候选线，共 3×80×112 条。
3. 端点吸附：两端各找最近交叉点（距离平方 < 10 且不同点），得到“交叉点 i—交叉点 j”并去重。
4. 特征 496 维 = 两端点 128 维特征（256）+ 吸附线上 30 点的 4 通道特征（120）+ 原始候选线上 30 点的另一组 4 通道特征（120）。
5. `plnet_s1` 打分，按得分排序取前 1000 条。

C++ 侧数值全部用 float32。

**点线匹配（match 模式，参照 AirSLAM）**：保留得分 ≥ `line_threshold`、长度 ≥ `line_length` 的线段 → 描述子互近邻匹配 → MAGSAC++ 去外点 → 距线段 ≤ 3 px 的关键点挂到线段上 → 两线共享至少 2 个点匹配、互为最佳、共享数² / 较小点数 ≥ 0.8 则判为匹配（后两步阈值见 `src/line_matcher.cpp` 开头常量）。
