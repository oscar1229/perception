# EIS 在线视频增稳（C++）

本工程只保留有限 IMU 前瞻的逐帧增稳路径。程序按帧时间戳读取陀螺仪与加速度计，用在线 VQF 估计姿态，再按帧 PTS 渲染增稳画面。支持 GoPro MP4 + IMU JSON，以及 Go2 EDU 的 MP4 + `frames.csv` / `imu.csv` 输入。完整时序见[在线处理流程](docs/online-stabilization.md)。

## 下载示例数据

在包含 `CMakeLists.txt` 的 EIS 根目录执行。脚本需要 `curl`、`sha256sum` 和 `flock`：

```bash
./data/download.sh          # GoPro Hero 6.MP4
./data/download.sh go2-edu  # go2-edu/{raw.mp4,frames.csv,imu.csv}
```

`./data/download.sh` 下载 [GoPro Hero 6.MP4](https://archive.spacemit.com/spacemit-ai/model_zoo/eis/GoPro%20Hero%206.MP4)（约 269 MiB）到 `data/GoPro Hero 6.MP4`；GoPro 的 IMU 参考文件 `data/gopro6_imu_reference.json` 已随仓库提供。`./data/download.sh go2-edu` 从 [go2-edu](https://archive.spacemit.com/spacemit-ai/model_zoo/eis/go2-edu/) 下载 `raw.mp4`、`frames.csv`、`imu.csv` 到 `data/go2-edu/`。中断后重新执行同一命令可从 `.part` 续传，SHA-256 校验通过后才改名为正式文件。

## 构建和测试

在 `eis/` 目录执行：

```bash
cmake -B build
cmake --build build -j8
ctest --test-dir build --output-on-failure
```

SDK 根目录构建与模块测试：

```bash
./build/build.sh package components/perception/eis
python3 scripts/test/run_tests.py run --module components/perception/eis --scope pr
```

默认安装目录为 `output/staging/`。从安装目录运行时，在工作区根目录执行：

```bash
./output/staging/share/eis/data/download.sh go2-edu
./output/staging/bin/imu_stabilizer output/staging/share/eis/config/edu_online.json
```

## 运行示例

### GoPro HERO6（视频 + IMU JSON）

```bash
./build/imu_stabilizer config/gopro6_online.json
```

默认使用 OpenGL ES 预览；无显示器时可将 `output.mode` 改为 `video`，用带 `libx264` 的 FFmpeg 导出 1920×1080 H.264 到 `output.video`。`processing.frame_limit` 设为 0 处理整段视频。窗口按视频时间戳播放，按 Esc 或关闭窗口可提前结束。

默认配置使用 `h264_stcodec` 硬件解码，并通过 EGLImage 直接采样 NV12 DMA-BUF。启动日志出现 `OpenGL ES renderer: PowerVR`、`Decoder: h264_stcodec` 和 `OpenGL input: NV12 DMA-BUF zero-copy` 表示 GPU 渲染、硬件解码和零拷贝均已生效。GoPro 示例实际帧率为 30000/1001，K3 预热后约 29.97 fps。

从 SSH 启动板端预览时，先用同一用户登录板端 Wayland 桌面并保持会话，再设置 `output.mode=display` 并运行上述命令。多桌面时先查看 `echo "$WAYLAND_DISPLAY"`，再在命令前指定，例如 `WAYLAND_DISPLAY=wayland-0 ./build/imu_stabilizer config/gopro6_online.json`。

### Go2 EDU（CSV 帧时间戳 + 600 Hz IMU）

```bash
./data/download.sh go2-edu
./build/imu_stabilizer config/edu_online.json
```

- 输入为 1920×1200 三倍下采样后的 640×400 `raw.mp4`（标称 60 fps），`frames.csv` 提供每帧 `exposure_ns` 和 `pts_us`，`imu.csv` 提供 600 Hz IMU 数据，其中 `camera_ns` 已对齐到相机时钟。
- 左目 AR0234 使用 OpenCV 鱼眼模型、全局快门（`readout_ms=0`），IMU 安装旋转由 `imu.imu_to_camera_rotation` 给出；`offsets_ms` 留空即按 `pts_us` 与 `camera_ns` 直接对齐。
- 输出 `output/edu_stabilized.mp4`，640×400 H.264，按每帧 `pts_us` 编码可变帧率，保留丢帧间隔。
- 动态裁切上限由 `stabilization.zoom=1.3` 和 `adaptive_zoom_window_ms=4000` 控制；`processing.pace_playback=false` 关闭播放节拍，用于真机实时帧率测试。

## 配置

配置使用按功能分组的 JSON 对象，旧的扁平格式不再接受。

| 分组 | 参数 |
|---|---|
| `input` | `video` 为输入 MP4；`imu_json` 或 `imu_csv` 二选一；`frames_csv` 可选，设置后按 CSV 中的每帧时间戳运行 |
| `output` | `mode` 为 `video` 编码或 `display` 预览；`backend` 默认 `opengl`，可选 `vulkan`；`video` 为输出路径；`width`、`height` 为偶数输出尺寸 |
| `processing` | `frame_limit` 限制帧数，0 为整段；`profile_stabilization` 输出分阶段耗时；`hardware_decode`、`zero_copy` 控制硬件解码和零拷贝；`pace_playback=false` 关闭播放节拍（默认 true） |
| `timing` | `video_fps` 为标称输入帧率（GoPro 为 30 fps，Go2 EDU 为 60 fps） |
| `synchronization` | `lookahead_ms` 为 IMU 前瞻时间；`offsets_ms` 为视频与 IMU 时钟同步锚点，CSV 输入留空 |
| `imu` | `sample_rate_hz`、坐标轴、单位、`gyro_bias_rad_s`，以及可选的 `imu_to_camera_rotation` 3×3 旋转矩阵 |
| `camera` | 镜头模型、输入尺寸、内参、畸变系数、视场限制和滚动快门读出参数 |
| `stabilization` | `zoom` 为放大倍率上限；`adaptive_zoom_window_ms` 控制动态裁切回放宽的速度（0 表示固定倍率）；另含 `optical_correction` 和 Gyroflow Default `smoothing` |
| `encoding` | `bitrate_mbps` 为 H.264 目标码率，仅 `output.mode=video` 使用 |

IMU JSON 每行依次为时间 ms、三轴角速度 rad/s、三轴加速度 m/s²，坐标为 x 右、y 下、z 前：

```json
[
  [0.0, 0.01, 0.02, -0.03, 0.0, 0.0, -9.81],
  [5.0, 0.01, 0.01, -0.02, 0.0, 0.0, -9.81]
]
```

所有输入和输出路径相对于运行配置文件所在目录。默认 GoPro 配置按 2704×2028 约 66 Mbps 输入估算，1080p 输出使用 24 Mbps，接近同像素编码预算。

## 依赖

需要 C++17、CMake、Eigen3、nlohmann-json、OpenCV 4 或 5（core、imgproc、video）、pkg-config、FFmpeg 开发库及 libx264。默认构建启用 OpenGL ES，依赖 SDL2、EGL 和 GLES 3；仅导出视频时可关闭两个预览后端。

```bash
sudo apt install build-essential cmake libeigen3-dev nlohmann-json3-dev opencv-spacemit \
  pkg-config libavcodec-dev libavformat-dev libavutil-dev libx264-dev
sudo apt install libsdl2-dev libegl-dev libgles-dev  # 预览
```

普通 Debian/Ubuntu 可用 `libopencv-dev` 替换 `opencv-spacemit`。板端新构建依次搜索 `/opt/opencv-spacemit/lib/cmake/opencv5` 和 `opencv4`；切换版本时用 `-DOpenCV_DIR=...` 指定 `OpenCVConfig.cmake` 所在目录。

在 K3 上，`mpp` 为 FFmpeg 提供 `h264_stcodec`，硬件解码不可用时回退到软件解码；MP4 导出需要 `libx264`。VQF 使用 `third_party/vqf` 中的在线 C++ 实现。姿态平滑移植 Gyroflow Default，在线版本保留约 `5 × max_smoothness_ms` 历史并最多读取到 `lookahead_ms`，与离线 Gyroflow 在窗口边缘和高动态运动下会有差异。

- 复用关闭了 OpenGL 的构建目录时：`cmake -B build -DEIS_OPENGL_DISPLAY=ON -DEIS_VULKAN_DISPLAY=OFF`
- 启用 Vulkan：安装 `libvulkan-dev glslang-tools`，执行 `cmake -B build -DEIS_VULKAN_DISPLAY=ON`，并设置 `output.backend=vulkan`
- 仅导出视频：`cmake -B build -DEIS_OPENGL_DISPLAY=OFF -DEIS_VULKAN_DISPLAY=OFF`，并设置 `output.mode=video`
