# Perception

计算机视觉与感知算法库，包含图像拼接、关键点检测与匹配、点线匹配、视频增稳和双目匹配等模块。

## 模块列表

### [图像拼接 (Image Stitching)](./image_stitching/)

多相机图像拼接解决方案，支持鱼眼和平面相机：

- **[鱼眼图像拼接](./image_stitching/fisheye_image_stitching/)** — 基于四路鱼眼相机的车辆环视（AVM/Surround View）全景拼接，支持 3D 碗面投影和 2D 鸟瞰展开视图
- **[平面图像拼接](./image_stitching/planar_image_stitching/)** — 基于双目平面相机的宽幅全景拼接，适用于前向监控、全景摄像等场景

两个模块均针对 SpacemiT RISC-V 平台优化，使用 MPP 硬件解码与 GPU 实时渲染。

### [关键点检测与匹配 (Keypoint Detection and Matching)](./keypoint_detect/)

基于 C++ 和 ONNX Runtime，支持用 SuperPoint、ALIKED 或 TraqPoint 提取关键点和描述子后进行匹配，也支持用 SLiM 直接匹配两张图像。示例使用 MAGSAC++ 估计单应矩阵，并保存匹配点和图像对齐结果。

### [PLNet 点线检测与匹配](./plnet/README.md)

PLNet 联合检测图像中的关键点和线段，并在图像对之间建立点匹配和线匹配，支持 CPU 和 SpaceMIT 推理后端。[查看三种输出效果](./plnet/README.md#输出效果)

### [EIS 在线视频增稳](./eis/)

使用 IMU 数据对鱼眼视频进行在线增稳，支持 H.264 导出，默认使用 OpenGL ES 预览，Vulkan 可选。

### [双目匹配 (Stereo Matching)](./stereo_matching/)

面向 K3 的 LAS2 双目匹配库。支持左右图片的视差推理，以及外部 NV12 帧的校正、米制深度和对齐 RGB 输出。模型按接口单独准备。

## 平台支持

- **硬件平台**：SpacemiT X100 (RISC-V 8 核) + PowerVR B-Series BXM-4-64 GPU
- **操作系统**：Bianbu Linux (基于 Debian)
- **图形 API**：OpenGL ES 3.2 (Mesa 24.2)
- **视频解码**：MPP (Media Process Platform) 硬件加速

## SDK 构建

每个独立 CMake 工程都在 `CMakeLists.txt` 同级提供 `package.xml`。从 `spacemit_robot/` 根目录执行对应命令，SDK 会读取该包的系统依赖。加上 `--with-deps` 可先构建清单中的 SDK 依赖。

| 模块 | SDK 构建命令 |
|---|---|
| 关键点检测与匹配 | `./build/build.sh package components/perception/keypoint_detect/cpp` |
| PLNet 点线检测与匹配 | `./build/build.sh package components/perception/plnet` |
| EIS 在线视频增稳 | `./build/build.sh package components/perception/eis` |
| 双目匹配 | `./build/build.sh package components/perception/stereo_matching --with-deps` |
| 鱼眼图像拼接 | `./build/build.sh package components/perception/image_stitching/fisheye_image_stitching --with-deps` |
| 平面图像拼接 | `./build/build.sh package components/perception/image_stitching/planar_image_stitching --with-deps` |

EIS 支持 OpenCV 4 和 5，板端优先使用 OpenCV 5。关键点检测和 PLNet 使用 OpenCV 5。两个拼接模块的预编译库依赖 OpenCV 4.14。两套版本共存时，可为拼接模块单独指定 OpenCV 4.14 的配置目录，例如将以下路径替换为实际安装位置后执行。

```bash
SROBOTIS_CMAKE_EXTRA_ARGS="-DOpenCV_DIR=/path/to/opencv414/lib/cmake/opencv4" \
    ./build/build.sh package components/perception/image_stitching/planar_image_stitching --with-deps
```

SDK 默认将各包构建到 `output/build/cmake/pkgs/`。下方快速开始使用模块内的 `build/` 目录，从 `perception/` 开始执行所选模块的命令。

## 快速开始

### 鱼眼拼接（四路相机环视）

```bash
cd image_stitching/fisheye_image_stitching
cmake -B build && cmake --build build -j8
./run_live_vi.sh
```

### 平面拼接（双目宽幅全景）

```bash
cd image_stitching/planar_image_stitching
cmake -B build && cmake --build build -j8
./run_planar.sh
```

### 关键点检测与匹配（默认 SLiM 配置，需先按模块 README 配置依赖）

```bash
cd keypoint_detect
bash models/slim/download.sh
cd cpp
cmake -S . -B build && cmake --build build -j
./build/demo ../config/config.yaml
```

### PLNet 点线检测与匹配

```bash
cd plnet
bash assets/download_images.sh
bash models/download_models.sh
cmake -B build && cmake --build build -j4
./build/plnet_demo
```

### EIS 在线视频增稳

在有图形会话的目标板上，默认配置使用 OpenGL ES 打开预览窗口。Vulkan 需通过 CMake 显式启用。无显示器时，按 [EIS 运行说明](./eis/README.md#构建和运行) 将 `output.mode` 设为 `video` 后导出 MP4。

```bash
cd eis
./data/download.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
./build/imu_stabilizer config/gopro6_online.json
```

### 双目匹配（Middlebury 图片）
```bash
cd stereo_matching
STEREO_MODEL=/path/to/tensor/LAS2_M_288x384.fp16.onnx \
  STEREO_LEFT=/path/to/im0.png STEREO_RIGHT=/path/to/im1.png ./run.sh
```

详细的编译、配置和使用说明见各模块的 README.md。


## 目录结构

```
perception/
├── README.md                          # 本文档
├── image_stitching/                   # 图像拼接模块
│   ├── README.md                      # 拼接模块总览
│   ├── fisheye_image_stitching/       # 鱼眼环视拼接
│   │   └── README.md
│   └── planar_image_stitching/        # 平面全景拼接
│       └── README.md
├── keypoint_detect/                   # 关键点检测与匹配
│   ├── config/config.yaml             # 模型选择与运行参数
│   ├── models/                        # 模型下载脚本
│   └── cpp/                           # C++ 实现与示例
├── plnet/                             # 关键点与线段的联合检测和匹配
├── eis/                               # IMU 视频增稳
└── stereo_matching/                   # LAS2 双目视差推理 SDK
    ├── include/stereo_matching.h      # 图片与张量推理接口
    ├── include/stereo_pipeline.h      # 外部 NV12 等管线接口
    ├── lib/                           # 推理库及配套运行库
    ├── demo/demo.cpp
    └── run.sh
```
