# VisionXR

基于 XRobot 1.0.1 / LibXR 的制导镖视觉侧工程骨架。旧 `Vision/` 已删除，本项目是本地唯一视觉预览主线。

`libxr/` 来自官方仓库 `https://github.com/xrobot-org/libxr.git`，固定提交为 `5161373dbe6d9d9fb1904d90e0ebd4344a44047a`（Release LibXR v2.0.1），与 XRobot 1.0.1 文档基线一致。

## 当前模块

- `local/PreviewContract`
  - H264 NAL topic 契约：`PreviewTopicConfig`、`PreviewH264Unit`、`PreviewH264TopicPayload`。
- `local/PreviewCore`
  - 封装现有 OV5647 VI/ISP/VENC C 代码。
  - 通过 `preview_bridge` 把每个 H264 NAL 发布到 `preview/h264_nal` topic。
  - 保留 `SIGHUP` 运行时 ISP 热加载入口。
- `local/RtspPreview`
  - 订阅 H264 NAL topic。
  - 调用现有轻量 RTSP 服务器代码，对外提供 `rtsp://<board>:8554/live`。

`User/xrobot.yaml` 是模块实例与编译期参数入口。`xrobot setup` 生成 `User/xrobot_main.hpp`、`Modules/CMakeLists.txt` 和 `xrobot.lock`。

XRobot / LibXR 主线使用 C++20 和 C++ 模块类，但不是“所有代码都必须重写成 C++”。当前 `PreviewCore` 和 `RtspPreview` 仍通过 C ABI 包装已经验证过的 C 代码，CMake 同时编译 `.cpp` 和 `.c`。后续可以逐步把模块内部改成 C++，但 XRobot 架构本身允许这种 C/C++ 混合模块。

## 构建

```bash
bash scripts/build.sh
```

产物：

```text
build/release/vision_xr_app
```

配置和部署入口：

```bash
bash scripts/deploy.sh
```

`scripts/deploy.sh` 会把：

```text
build/release/vision_xr_app
configs/rtsp_preview.ini
```

分别部署到板端：

```text
/mnt/system/usr/bin/rtsp_preview_xr
/mnt/data/rtsp_preview.ini
```

`VisionXR/scripts/deploy.sh` 和 `VisionXR/configs/rtsp_preview.ini` 是唯一部署与配置入口；旧 `Vision/` 已删除。

构建使用共享的 RISC-V GCC 15 工具链：

```text
/home/echo-rwn/toolchains/riscv64-linux-gnu-gcc-15/usr
```

该工具链不放在工程目录内，也不需要安装到系统目录。可用 `VISIONXR_TOOLCHAIN_ROOT` 环境变量覆盖路径。

最终产物采用动态 musl 链接：

- interpreter：`/lib/ld-musl-riscv64v0p7_xthead.so.1`
- 运行库：`libstdc++.so.6`、`libgcc_s.so.1`、`libc.so`，均使用板卡已有/SDK 对应版本
- `libatomic.a` 使用 SDK GCC10 musl 版本，避免 GCC15 `libatomic` 的 Zcb 指令
- `cmake/compat/gcc10_bit_cast.hpp` 提供 GCC10 libstdc++ 缺少的 `std::bit_cast`
- `cmake/compat/gcc15_musl_compat.c` 提供 GCC15 在 musl 环境下的少量 ABI 符号兼容
- `cmake/pkgconfig/libudev.pc` 是空垫片，因为官方 LibXR Linux 驱动 CMake 需要 libudev，而 VisionXR 不编译使用 libudev 的 UART 驱动
- 官方 `libxr/` 源码本身未修改

## 板端运行

部署命令由用户授权后执行：

```text
板端 XR 版本：/mnt/system/usr/bin/rtsp_preview_xr
配置：/mnt/data/rtsp_preview.ini
日志：/tmp/rtsp_preview_xr.log
```

## OV5647 高帧模式

已按朋友远程仓方案移植 OV5647 高帧支持：

- sensor mode：`640x480@87`、`640x240@185`、`640x220@202`
- 当前使用：`640x220@202` sensor 输入，`30 FPS` H264 编码输出
- `RPConfig` 新增 `src_fps`，`rp_venc.c` 使用 `src_fps` 作为 VENC 源帧率，`fps` 作为编码帧率
- SDK sensor driver 已加入高帧 mode 表和 `ov5647_linear_bin2x2_init()` 寄存器序列
- SDK sample 层已加入 OV5647 高帧 sensor 名、PIC 尺寸和帧率映射；新增 enum 均追加到末尾，避免改变旧枚举值
- `Image/SDK/.../osdrv/interdrv/v2/cif/chip/mars/cif.c` 已加入 `_cif_program_cam_mclk()`，在设置 MCLK 时直接编程 cam0pll/CAM0/CAM1 divider，目标 27 MHz
- SDK 原文件备份在 `VisionXR/backups/sdk_ov5647_highfps/`

高帧配置文件：

```text
configs/sensor_cfg.ini.OV5647
configs/cvi_sdr_bin_OV5647.bin
```

`scripts/deploy.sh` 会把它们部署到：

```text
/mnt/data/sensor_cfg.ini
/mnt/cfg/param/cvi_sdr_bin_OV5647.bin
/mnt/cfg/param/cvi_sdr_bin
```

板端验证结果（当前镜像、未重烧内核）：

- sensor 已识别为 `OV_OV5647_MIPI_640X220_202FPS_10BIT`
- ISP 日志：`640x220 202.000000 wdrMode 0`，`OV5647 640x220 bin2x2 10bit LINE Init OK`
- `rp_venc.c` 已改为双线程手动送帧：采集线程从 VPSS 取高帧帧并入队，编码线程送 VENC，主线程只取 H264 流推 RTSP
- `qfull=0`，不再出现新增的 `vb_qbuf ... waitq is full`
- 实测捕获约 130 FPS，编码输出约 19 FPS；RTSP 200 OK，`gst-play` 窗口 `640x220`
- 尚未达到朋友镜像的 202/30：`mclk=3` 在当前内核会停止出流，说明运行中内核仍使用旧的 MCLK/CIF 逻辑；`mclk` 已恢复为朋友配置里的 `1`

注意：CIF/MCLK 补丁属于内核 osdrv 层，**仅 scp 应用和配置文件不会让板端内核获得新 MCLK 逻辑**。要复现朋友镜像的 202/30，需要重新编译/烧写包含该补丁的 osdrv/kernel 镜像，或用等价方式加载更新后的 CIF 驱动。

## 当前边界

- 已完成：XRobot BSP、本地模块、Topic 数据流、OV5647 高帧 SDK 源码修改、应用帧率分离、双线程采集/编码、交叉编译、板端高帧 mode 验证。
- 旧 `Vision/` 已删除，不再作为回退或配置来源。
- 当前板端高帧版本已部署并运行；但受运行中内核 MCLK 逻辑限制，实测约 130 FPS 捕获 / 19 FPS 编码，未达到 202/30。
- 后续如修改分辨率/编码参数，需要重新编译 `User/xrobot.yaml` 对应配置并部署 XR 二进制。
