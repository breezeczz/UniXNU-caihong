# UniXNU 设备适配 · 一加平板 Pro（OPD2404 / caihong）

本仓库是 UniXNU 的 `caihong` 设备适配仓库，面向一加平板 Pro（OPD2404 / OP5D77L1，Qualcomm SM8650 / Adreno 750v2）。这里维护板级配置、UEFI / Project Mu 引导适配、内核侧硬件驱动、XNU 补丁以及零 Vulkan 的 Adreno 750 `NativeMetal` 前端源码。其他机型的适配由各自的设备仓库维护，可从 UniXNU 的设备列表查找。 [UniXNU 主项目](https://github.com/UniXNU/UniXNU) · [设备列表](https://unixnu.com/devices/) · [NativeMetal 上游](https://github.com/UniXNU/NativeMetal)

## 当前主线

当前选定主线为 **macOS 27.3（26C5035r）· 原生 16 KiB 页 · NativeMetal Route 3（`native-metal-r3-v206`）**，运行于 arm64e、原生 16 KiB CPU 页、8 核（6P + 2E）与 14.33 GiB 真实可用物理内存（`15,386,345,472` B，16 GiB LPDDR5X 扣除高通固件与 UEFI 保留区），通过 300 GiB 直连 UFS 4.0 分区启动，完全保留 Apple 原装 System / Preboot / Cryptex 镜像（零 Apple 用户态修改）。当前主线的核心能力如下：

- **零 Vulkan 原生 Adreno 750 Metal V2 栈（NativeMetal Route 3）**：基于上游 `UniXNU/NativeMetal` 构建纯 `AIR → NIR → IR3` 与 `PM4` 渲染管线（零 Vulkan / Turnip / `metal2vulkan` 依赖，通过 arm64e PAC 审计），原生支持 Adreno 750（`0x43051401`）硬件 VSC Tile Binning、GMEM/SYSMEM 与 UBWC 4.0、PM4 FastSync 精简屏障、双提交环 / BO 池 / Slab 分配、`PassCache`、`SubmitManifestFlex`、`LargeStackWorker`、RW 主机一致导入校验及跨进程 `IOSurfaceSharedEvent`。
- **完整 Apple Metal 性能叠层（`MTL_HUD_ENABLED=1`）全链路打通**：用户态 `NativeAdrenoMetalV2` 向 `FramePacing.framework` 上报命令缓冲区完整生命周期（仅在非 `WindowServer` 且开启指标时生效，空闲零开销）；内核侧修复 `IOMobileFramebuffer` `FrameInfo` 通道协商（`supportedFrameInfo` `*mask = 0` + 覆写 `finfoSupportIOSharedQueue() -> false`），使 `FrameInfo` 与 `RelbufInfo` 按 1:1 投递，`SkyLight` / `QuartzCore` 正常回调 `didPresentAtTime:`，原生 Metal HUD 实时显示准确 `FPS`、`GPU ms` 与 `Frame Interval` 双曲线波形。
- **120 Hz 双层硬件合成、DPU 同步与低延迟触控**：双 DSI `3000×2120@120 Hz` DPU 硬件扫描输出支持动态 VFP 刷新率切换（`hw.opd2404_panel_hz`：60 / 120 Hz）、8 槽 DPU SMMU 窗口、双层硬件合成、`TimedPresent` / `relbuf` 释放通知与硬件 VBlank 节拍对齐，消除触控黑屏/卡顿与画面撕裂波纹。
- **CPU / DDR / LLCC 调频与内核调度优化**：SM8650 4 域 CPU EPSS + L3 DVFS（`PadCpuFreq.cpp`，P/Prime 核稳定 2.96–3.30 GHz、L3 2.04 GHz）配合 **DDR/LLCC 动态带宽投票**（`lvl=9/9`, `16.5 GB/s`）、真实 CCIDX 缓存上报（L1I/L1D 64 KB、L2 12 MB）、Adreno 750 GPU DCVS（稳态 903 MHz）、`sched_clutch` / `conn_tg` 调度增强，以及默认关闭后台 `tailspind` ktrace 采样（`opd2404-ktrace-bg=1` 可按需开启）。
- **零拷贝流水线 UFS 4.0 DMA**：直连 UFS 4.0 启用零拷贝流水线一致 DMA 并加固并发写入、超时与诊断保护，完整支持双系统共存与在线 APFS 数据持久化。
- **原生 6 扬声器音频、44 路温控与充电旁路**：ADSP `adsp_apps` GPR + AudioReach Secondary TDM 直驱 6 颗 AW88261 功放接入 CoreAudio；全量 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher`；`PadPmicGlink` 支持满电及高负载高温（SoC ≥ 72 °C 且电量 ≥ 90%）充电旁路（保持壁插直供 VSYS、将电池 FCC 降至 0 μA 降低机身发热）。
- **WCN7850 Wi-Fi / 原生蓝牙与官方键盘双模**：WCN7850 PCIe/MHI Wi-Fi（`en0` / CoreWLAN）加固启动、异常恢复重训练与看门狗；原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 蓝牙，`unixnu-coverd` 实现官方一加键盘磁吸 Pogo <-> 无线 BLE 约 1 秒自动双模切换（含 5 指原生 Apple MT2 触控板及电量上报）。
- **媒体与系统安全集成**：完整接入 `NativeAES`、`FairPlayIOKit`、`IOTextEncryptionFamily`、`AppleKeyStore`、`AppleCredentialManager` 与 SM8650 `Iris33` VideoToolbox 硬件编解码，保持 SIP 开启同时对齐 `vm.cs_library_validation=0`。

## 实机基准与验收表现（`v206`）

以下均为 `native-metal-r3-v206` 在一加平板 Pro 真机 macOS 27.3 上按 [GPU 与性能验收标准](docs/gpu-acceptance-criteria.md) 实测通过的数据（全程 `hw.opd2404_gpu_fault_reset = 0`，`WindowServer` 零命令缓冲区错误）：

| 验收 / 实测项 | 实测结果 | 备注 |
| --- | --- | --- |
| **《赛博朋克 2077》`-benchmark`** | **平均 `29.04 FPS`**（Min `20.03` / Max `41.60`） | `1024×724`，FSR2 Quality 3，Custom/Low，酒吧与室外场景清晰无破面/无撕裂，退出后桌面完好 |
| **《原神》（PlayCover）** | 60 帧档 **`60.25 FPS`**（GPU `7.59 ms`）；`iPad13,8` 120 帧档野外 **`78.27 FPS`**（GPU `9.20 ms`） | 原生 Apple Metal HUD 完整显示 `FPS`、`GPU ms` 与 `Frame Interval` 实时双曲线 |
| **Geekbench 6.7.1** | Metal GPU **8/8** 全过；CPU 单核 **16/16** + 多核 **16/16** 全过 | 零 `failed validation`，正确识别 Adreno 750 与 L1/L2 缓存容量 |
| **`llama.cpp`（Qwen2.5-1.5B Q4_K_M）** | Metal `fa=0`: `pp512 15.13 t/s` / `tg128 7.68 t/s`；`fa=1`: `pp512 15.04 t/s` / `tg64 6.28 t/s`；CPU 6T `31.34 t/s` | 全部 kernel 零 AIR 编译错误、零 GPU fault，长批次后桌面零退化 |
| **7-Zip 26.06** | 单核 **`6,337 MIPS`**；8 核 **`38,720 MIPS`**（CPU 利用率 **`761%`**） | DDR/LLCC 满档 `16.5 GB/s`，Dict 22→25 无带宽断崖 |
| **桌面渲染与动画** | 负载前后 Desktop / Finder / Safari / Mission Control 全部清晰流畅 | 毛玻璃、窗口动画与多窗口缩放无花屏，零 `IQDidPresent` 积压超时 |

## 板载硬件适配状态

以下状态限于一加平板 Pro（OPD2404 / `caihong`）的 macOS 27.3（26C5035r）原生 16 KiB 页适配。

| 硬件 | 当前状态 | 待验证 / 限制 |
| --- | --- | --- |
| 启动、CPU 与内存 | 主线实机直启 macOS 桌面并可正常重启回 Android。原生 16 KiB 页（`hw.pagesize=16384`），8 核（2×A520 + 2×A720-low + 1×X4 + 3×A720-high）4 域 EPSS + L3 DVFS（2.96–3.30 GHz）+ DDR/LLCC 动态投票（`16.5 GB/s`），真实 CCIDX 缓存上报，可用物理内存 14.33 GiB。 | 系统深度休眠与唤醒（`sleep-disabled = 1`）。 |
| UFS 4.0 与 APFS | 300 GiB 直连 UFS LUN 0（1 GiB Boot FAT + 17 GiB Verified System + 282 GiB 可写 APFS Data，无 RAM disk），零拷贝流水线一致 UFS DMA 已启用，原生系统卷挂载、APFS 数据持久化与双系统共存已实机验证。 | 极端意外断电长期持久性。 |
| 屏幕与 Adreno 750 | 双 DSI `3000×2120@120 Hz` DPU 双层硬件合成、动态 VFP 刷新率切换、硬件 VBlank、`FrameInfo`/`RelbufInfo` 1:1 投递与双 KTZ8866 11-bit 背光均已验证；零 Vulkan `NativeMetal V2`（`v206`）已通过赛博朋克 2077、原神（含完整 Metal HUD）、Geekbench Metal 8/8 与 `llama.cpp` 全套验收。 | 更多第三方专业 Metal 软件与复杂着色器边缘特性。 |
| 触摸、手写笔、键盘与按键 | Novatek 面板触控与手写笔（已消除触控黑屏与卡顿延迟）、SPMI 电源键及音量加/减键、官方磁吸 Pogo 键盘（含亮度键与原生 Apple MT2 触控板手势）均已实机验证。 | 极端多指与更多第三方应用手势细节。 |
| WCN7850 Wi-Fi | PCIe0 + 128 MiB DMA + MHI mission mode 及异常重训练/看门狗加固就绪，`en0` 支持 WPA2-PSK/CCMP 联网、DHCP、SSH 与双向传输。 | 系统设置图形界面切网、热点与休眠后重连。 |
| 蓝牙与键盘双模 | 原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 UART 蓝牙，Classic BR/EDR 与 BLE SMP 绑定可跨重启保持；`unixnu-coverd` 实现官方键盘有线 Pogo <-> 无线 BLE 自动双模切换。 | 蓝牙音频（A2DP/HFP）与更多 BLE 外设。 |
| 音频（6 扬声器） | ADSP `adsp_apps` GPR + Secondary TDM + 6×AW88261 功放与 `OPD2404Audio.driver` 已实机验证 48 kHz CoreAudio 播放与 5 s 空闲下电。 | 板载麦克风（WCD939x SoundWire TX）与 USB-C 音频配件。 |
| 视频硬编解码（Iris33） | SM8650 `Iris33` VPU 已接入 macOS VideoToolbox，实机验证 H.264/HEVC 解码（最高 4K 10-bit）、8-bit 编码（最高 1080p）及 MVS0C 自动挂起/恢复。 | VP9 / AV1 硬解与 4K 10-bit 硬编。 |
| 相机（前后双摄） | 前摄 SC820CS（`0xd154`）与后摄 SC1320CS（`0xc658`）已通过 Apps SMMU bypass + 双 10 MiB ping-pong DMA 实机验证连续四轮前后切换采帧（101 帧零溢出、零 SMMU 故障）。 | 桌面端 TCC 授权后的完整 AVFoundation / UVCAssistant 端到端录像。 |
| 温控、电池与充电 | 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher` 并由 `thermalmonitord` 实时轮询；电量计、充电遥测、配件电量以及满电/高负载高温充电旁路已接入。 | 屏幕低功耗细节与控制中心电池 UI 完善。 |
| USB（DWC31） | DWC31 控制器探针、QMP PHY、供电轨与 SMMU 路径已实机零故障验证。 | 单 Type-C 口脱机 Host 外设热插拔枚举与桌面端 Device 模式。 |

## 仓库目录结构

- [board.toml](board.toml)、[porting.toml](porting.toml)、[feeds.toml](feeds.toml)：板级配置（Format 2）、结构化移植记录与上游组件源定义；本地机器路径通过被忽略的 `local.toml` 覆盖（模板见 [local.toml.example](local.toml.example)）。
- [configs/](configs/)、[dts/](dts/)：macOS 27.3 原生 16 KiB 内核配置（`opd2404_macos_defconfig`）与板级设备树（`opd2404.dts`）。
- [firmware/](firmware/)：Project Mu / UEFI `caihongPkg` 引导平台源码与 DarwinBoot / 内存窗口补丁。
- [package/](package/)：纯内核侧板级驱动源码，涵盖 Adreno 750 KMD 与 DCVS（`PadA750*.inc`）、CPU 4 域 EPSS + L3 + DDR/LLCC 调频（`PadCpuFreq.cpp`）、DPU 120 Hz 双层扫描输出与 VBlank（`PadDpu*.inc`）、PMIC GLINK 充电与旁路（`PadPmicGlink.cpp`）、直连 UFS 4.0 存储、WCN7850 Wi-Fi/蓝牙、6 扬声器 AudioReach/AW88261、44 路 TSENS 温控、KTZ8866 背光、触控/手写笔与 Pogo 键盘触控板。
- [patches/](patches/)：面向 XNU 内核与共享组件的增量补丁序列（`patches/xnu/series` 与 `patches/xnu/edge-series`）。
- [drivers/PadNativeMetal/](drivers/PadNativeMetal/)：零 Vulkan 原生 Adreno 750 Metal V2 前端插件（`air-to-nir`、`pm4-a740`、`metal-plan`、`backend-xnu-adreno`、`native-metal-v2-ffi` 与 `NativeAdrenoMetalV2.mm`），以独立只读 GPU addon 挂载加载。
- [scripts/](scripts/)、[toolchain/](toolchain/)、[tools/](tools/)：Linux 跨平台 arm64e 内核/驱动构建脚本、双模启动打包与远端部署脚本（`build_pad_storage_kernel.py`、`build_pad_native_metal_r3.py`、`stage_pad_dualmode.py`、`pad_remote_boot.py` 等）。
- [docs/](docs/)：实机调试与验收手册，包含 [GPU 与性能验收标准](docs/gpu-acceptance-criteria.md)、[USB 有线调试与实机排查手册](docs/usb-and-device-debugging.md) 与 [无线调试与双系统远程重启排查手册](docs/wireless-debugging.md)。
- 许可证见 [LICENSE](LICENSE)。

完整重建需要匹配的 Linux arm64e 工具链、上游 UniXNU 源码以及自行准备的 Apple 系统输入与本机厂商固件。Apple 系统镜像、XNU 原厂源码、编译产物、本地构建记录（`evidence/`）、固件二进制与设备私有密钥均保存在 Git 之外（见 [.gitignore](.gitignore)）。

## 主线构建产物与本地核对

当前选定主线（`native-metal-r3-v206`）的关键构建与校验摘要：

- **内核（`kernel.macho`）**：SHA-256 `09891526338231a1a741385d05c5a0976138bea31f92fadf975620b77c490e56`
- **Metal 前端（`NativeAdrenoMetal.bundle`）**：`CDHash ab55bc11df4146a45a69b1898eff8dac8fcf05d0`（`14,657,184` B，SHA-256 `05ccf591a5b3fc7938ecfaa5eab55e88a0f5315e5c6fd860df8966e2be333b0f`，PAC 审计通过，零 Vulkan）
- **Boot FAT（`boot.fat`）**：SHA-256 `16dd6cf5bd709a5e697c65942bf098101798dcabc8f005ec0b5d562cb58c153b`

本地典型构建与部署流程（Linux 主机）：

```sh
# 1. 编译原生 16 KiB arm64e 内核（使用隔离的 pad-toolchain）
UNIXNU_TOOLCHAIN=.cache/pad-toolchain python3 scripts/build_pad_storage_kernel.py

# 2. 编译零 Vulkan 原生 Adreno 750 Metal V2 插件（含 PAC 审计与签名）
python3 scripts/build_pad_native_metal_r3.py

# 3. 打包双模启动镜像（Boot FAT + TrustCache + GPU addon）
python3 scripts/stage_pad_dualmode.py \
  --parent out/power-caihong/native-metal-r3-v205 \
  --kernel-build evidence/direct-ufs-edge-kernel-build.json \
  --gpu-bundle out/gpu-a750-inputs/linux-native-metal-r3 \
  --output out/power-caihong/native-metal-r3-v206

# 4. 刷入 Boot 分区并启动 macOS（USB 或 Android 无线调试）
python3 scripts/pad_remote_boot.py --boot-build out/power-caihong/native-metal-r3-v206
```
