# UniXNU 设备适配 · 一加平板 Pro（OPD2404 / caihong）

本仓库是 UniXNU 的 `caihong` 设备适配仓库，面向一加平板 Pro（OPD2404 / OP5D77L1，Qualcomm SM8650 / Adreno 750v2）。这里维护板级配置、UEFI / Project Mu 引导适配、内核侧硬件驱动、XNU 补丁以及零 Vulkan 的 Adreno 750 `NativeMetal` 构建与调优。其他机型的适配由各自的设备仓库维护，可从 UniXNU 的设备列表查找。 [UniXNU 主项目](https://github.com/UniXNU/UniXNU) · [设备列表](https://unixnu.com/devices/) · [NativeMetal 上游](https://github.com/UniXNU/NativeMetal)

## 当前主线

当前选定主线为 **macOS 27.3（26C62）· 原生 16 KiB 页 · NativeMetal Route 3（`v519`）**，运行于 arm64e、原生 16 KiB CPU 页、8 核（2×A520 + 2×A720-low + 1×X4 + 3×A720-high）与 14.33 GiB 真实可用物理内存（`15,386,345,472` B，16 GiB LPDDR5X 扣除高通固件与 UEFI 保留区），通过 300 GiB 直连 UFS 4.0 分区启动，完全保留 Apple 原装 System / Preboot / Cryptex 镜像（零 Apple 用户态修改）。当前主线的核心能力如下：

- **零 Vulkan 原生 Adreno 750 Metal 3 栈（NativeMetal Route 3）**：基于上游 `UniXNU/NativeMetal`（同步至 PR #96 并行着色器编译 + Mesa `ir3` 优化）构建纯 `AIR → NIR → IR3` 与 `PM4` 渲染管线（零 Vulkan / Turnip / `metal2vulkan` 依赖，通过 arm64e PAC 审计），原生支持 Adreno 750（`0x43051401`，`system_profiler` 识别 `Qualcomm Adreno 750 (6 cores, Metal 3)`）硬件 VSC Tile Binning、GMEM/SYSMEM 与 UBWC 4.0、PM4 FastSync 精简屏障、双提交环 / BO 池 / Slab 分配、ArmSmmu4K 2 MiB L2 + 64 KiB 连续 L3 大页与本地 LLCC MAIR `0xFFF4`、`PassCache`、`SubmitManifestFlex`、`LargeStackWorker`、RW 主机一致导入校验及跨进程 `IOSurfaceSharedEvent`。
- **完整 SM8650 DPU 10.0 内屏与外接 DP 硬件合成**：双 DSI 面板分辨率 `3000×2120`（支持 `30/48/50/60/90/120/144 Hz` 七档原机时序与 ProMotion VRR）、4 分片 VIG/DMA 多图层合成（BGRA、10-bit `l10r`、FP16 `RGhA`、NV12、P010）、**硬件 UBWC 4.0 扫描输出全程零解压错误**（`v518`–`v519` 根治内核 `UBW4`/`UBWC` 槽位泄漏及 XNU `pmap_batch_set_cache_attributes` 批量 `WCOMB` 漏刷 D-Cache）、原厂 CSOT NT36532 QDCM 257 项 IGC + 17³ 3D Gamut LUTDMA 校准与 4×4 LUMA 自动 Dither、Display P3 / PQ / HLG `ColorElements` 与 `UCSC`/`FP16` 目标 EOTF 联动、非缩放 H/V/180° 硬件翻转、双路并发回写（CWB1）、MDSS 深睡塌陷与唤醒恢复，以及外接 DisplayPort 对等色彩/EOTF/双 LM 翻转与模式切换重训练。详见[内屏与 NativeMetal 的实机记录](docs/caihong-dpu.md)。
- **完整 Apple Metal 性能叠层（`MTL_HUD_ENABLED=1`）**：`NativeAdrenoMetalV2` 向 `FramePacing.framework` 上报命令缓冲区生命周期，内核 `IOMobileFramebuffer` 按 1:1 投递 `FrameInfo` 与 `RelbufInfo`，原生 Metal HUD 实时显示准确 `FPS`、`GPU ms` 与 `Frame Interval` 双曲线。
- **CPU / DDR / LLCC 调频、PSCI C4 深睡与 S2idle 休眠**：SM8650 4 域 CPU EPSS + L3 DVFS（`PadCpuFreq.cpp`，P/Prime 核 2.96–3.30 GHz、L3 2.04 GHz、防 LMh 曲线与 `>=97°C/100°C` 安全封顶）配合 **DDR/LLCC 动态带宽投票**（`lvl=9/9`, `16.5 GB/s`）、真实 CCIDX 缓存上报（L1I/L1D 64 KB、L2 12 MB）、无锁每核 TEO 预测器驱动的 **PSCI C4 深度空闲**（`PadCpuIdle.cpp`）、**`deep=1` 平台 S2idle 休眠/唤醒**（MDSS 塌陷、PMIC/RPMh 投票序列化与面板冷恢复）、Adreno 750 GPU DCVS（稳态 903 MHz + IFPC）与 `sched_clutch` / `conn_tg` 调度增强。
- **直连 UFS 4.0 MCQ + ICE 零拷贝 DMA**：支持多提交队列（MCQ）、内联加密引擎（ICE）与 UCD PRDT 直接流式传输，完整支持双系统共存与在线 APFS 数据持久化。
- **原生 6 扬声器音频、44 路温控、USB-C 主机与充电旁路**：ADSP `adsp_apps` GPR + AudioReach Secondary TDM 直驱 6 颗 AW88261 功放接入 CoreAudio；全量 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher`；`PadUsbDwc3` + `ArmDTPlatform` 电源树实现 USB-C Host 双口（`ports=2`）与 PD-Source UFP `UCSI SET_UOR(DFP)`；`PadPmicGlink` 支持满电及高负载高温充电旁路。
- **WCN7850 Wi-Fi / 原生蓝牙与官方键盘双模**：WCN7850 PCIe/MHI Wi-Fi（`en0` / CoreWLAN）加固启动、重训练与看门狗；原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 蓝牙，`unixnu-coverd` 实现官方一加键盘磁吸 Pogo <-> 无线 BLE 约 1 秒自动双模切换（含 5 指原生 Apple MT2 触控板、电量上报与唤醒 ACK 重试）。
- **媒体、视频硬编解码与系统安全集成**：SM8650 `Iris33` VideoToolbox 硬件编解码（H.264/HEVC 4K 10-bit 解码与 enc v2 编码）、`music-bridge`（fMP4 FairPlay 解析）与 `NativeAES`/`FairPlayIOKit`/`AppleKeyStoreState`（软件 keybag 与 macOS 27.3 全套 selector）/`AppleCredentialManager`，预链接 `__NATIVE_RODATA` RNX 分段，保持 SIP 开启同时支持 `vm.cs_library_validation=0`。

## 实机基准与 9 项全量验收表现（`v519`）

以下为 **`v519`** 在一加平板 Pro 真机 macOS 27.3（`26C62`，`144 Hz` 面板）上按 [GPU 与性能验收标准](docs/gpu-acceptance-criteria.md) 完成全 9 项实机验收通过的实测数据（全程 `251,426` GPU jobs、`hw.opd2404_gpu_fault_reset = 0`、`ContextFaultCount = 0`、`VmFailCount = 0`、`WindowServer` 0 CB 错、**`173,580` 次硬件 UBWC 检查 `data_errors = 0, meta_errors = 0`**、`UBWC_TABLE` 零泄漏、10/10 实景截图肉眼核验清晰）：

| 验收项 | `v519` 实测结果 | 备注 / 当前高水位基准 |
| --- | --- | --- |
| **1. 桌面与高负载稳定性** | 压测前后 Desktop / Finder / Safari / Mission Control 全部清晰流畅 | `WindowServer` 0 CB 错、`gpu_fault_reset=0`、`UBWC data_errors=0` |
| **2. 《赛博朋克 2077》`-benchmark`** | **平均 `42.08 FPS`**（Min `29.61` / **Max `59.55`**, `2,708` 帧，`batt 18→22°C`） | `1024×724`，FSR2 Q3，Custom/Low，含实景截屏，**刷新全版本 Avg/Max 新高** |
| **3. 3DMark（SNL 1440p & WLE 4K）** | SNL（紧接 CP2077 `22→24°C`）**`11.6074 FPS`**；WLE（连续热态 `24→25°C`）**`20.8038 FPS`** | **双项刷新热态连续新高**（冷机静置高水位 SNL `12.4728` / WLE `26.6282 FPS`），全程 UBWC 0 错 |
| **4. Geekbench 6.7.1** | Metal GPU **8/8**（`88s`）全过；CPU **32/32**（**`331s`**）全过 | 零 `failed validation`，**刷新 CPU 最快完成纪录** |
| **5. `llama.cpp`（Qwen2.5-1.5B Q4_K_M）** | Metal `fa=0`: **`14.99`** / `8.97 t/s`；`fa=1`: `15.39` / `8.12 t/s`；CPU `11.67 / 24.80 / 23.79 / 15.59 t/s` | **刷新 `fa=0 pp512` 新高**；`llama-cli -t 4` 语义一致，零 AIR 错/零 fault |
| **6. 7-Zip 26.06 & 系统态** | 热态 1T **`6,583 MIPS`** / 8T **`34,926 MIPS`**（利用率 **`758%`**，`batt 25°C`） | `26C62` 高水位 `6,730 / 36,413 MIPS`（`v506`）；DDR/LLCC `lvl=9/9 16.5 GB/s fail=0` |
| **7. P0-1 桌面 144 Hz 动效与全屏** | `S12 Cold-Wake 24L` `140.7 fps`（`>28ms=0`）、`S3 Genie` `126.5 fps`、`S1b MC` `121.8 fps`、`PadFsProbe` `--light` `665.9 / 594.0 ms` | `v517`/`v508` 基准：`S14 144.4` / `S12 141.6` / `S7 139.6` / `S3 127.9` / `S6 119.6 fps` |
| **8. P0-2 Safari / WebKit 基准** | **Speedometer 3.1 `18.7`**；**MotionMark 1.3 `1,817.20 @ 60fps`** | 原生 `WKWebView` + `WebKit.GPU` Metal，**双项刷新 WebKit 历史新高** |
| **9. P0-3 DPU 扫描与 UBWC 完整性** | `PadDisplayBench scaled` @ `144 Hz`：`721/720` 锁存、`110.41 Hz`、`errors=0`、`promotion cfail=0` | **全 9 项 173,580 次检查 `UBWC data_errors=0`**、`PANEL errors=0 rollback=0/0`、`underrun=(0,0,0)` |

## 板载硬件适配状态

以下状态限于一加平板 Pro（OPD2404 / `caihong`）的 macOS 27.3（`26C62`）原生 16 KiB 页适配。

| 硬件 | 当前状态 | 待验证 / 限制 |
| --- | --- | --- |
| 启动、CPU、空闲与休眠 | 主线实机直启 macOS 桌面并可正常重启回 Android。原生 16 KiB 页（`hw.pagesize=16384`），8 核 4 域 EPSS + L3 DVFS（2.96–3.30 GHz）+ DDR/LLCC 动态投票（`16.5 GB/s`），真实 CCIDX 缓存上报，可用物理内存 14.33 GiB；PSCI C4 TEO 深空闲与 `deep=1` S2idle 休眠/唤醒均已实机验证。 | 长时间极端低电待机与所有外设组合休眠边角场景。 |
| UFS 4.0 与 APFS | 300 GiB 直连 UFS LUN 0（1 GiB Boot FAT + 17 GiB Verified System + 282 GiB 可写 APFS Data，无 RAM disk），已启用 MCQ + ICE 零拷贝直连 DMA 与 UCD PRDT 直接流式传输，双系统共存与在线持久化已验证。 | 极端意外断电长期持久性。 |
| 屏幕、DPU 与 Adreno 750 | 双 DSI `3000×2120` 30–144 Hz 七档时序/ProMotion、多图层（BGRA/10-bit/FP16/NV12/P010）、原厂 QDCM IGC + 17³ Gamut + 自动 Dither、Display P3/PQ/HLG、非缩放硬件翻转、双路并发回写、双 KTZ8866 11-bit 背光与 **全场景 0 错误 UBWC 4.0** 均已实机验证；零 Vulkan `NativeMetal V2` 通过全 9 项验收。 | 物理外接 DP 显示器热插拔实测（驱动已完成对等适配与 `ioreg` 核验）；`scaled/yuv + flip` 依硬件边界安全回退 GPU 合成。 |
| 触摸、手写笔、键盘与按键 | Novatek 触控与手写笔、Hall 磁吸盖板防抖、SPMI 电源键/音量键、官方磁吸 Pogo 键盘（含亮度键、原生 Apple MT2 触控板手势与唤醒 ACK 重试）均已实机验证。 | 极端多指与更多第三方应用手势细节。 |
| WCN7850 Wi-Fi | PCIe0 + 128 MiB DMA + MHI mission mode 及异常重训练/看门狗加固就绪，`en0` 支持 WPA2-PSK/CCMP 联网、DHCP、SSH 与双向传输。 | 系统设置图形界面切网、热点与部分休眠后重连场景。 |
| 蓝牙与键盘双模 | 原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 UART 蓝牙，Classic BR/EDR 与 BLE SMP 绑定可跨重启保持；`unixnu-coverd` 实现官方键盘有线 Pogo <-> 无线 BLE 自动双模切换。 | 蓝牙音频（A2DP/HFP）与更多 BLE 外设。 |
| 音频（6 扬声器） | ADSP `adsp_apps` GPR + Secondary TDM + 6×AW88261 功放与 `OPD2404Audio.driver` 已实机验证 48 kHz CoreAudio 播放与 5 s 空闲下电。 | 板载麦克风（WCD939x SoundWire TX）与 USB-C 音频配件。 |
| 视频硬编解码（Iris33） | SM8650 `Iris33` VPU 已接入 macOS VideoToolbox，实机验证 H.264/HEVC 解码（最高 4K 10-bit）、enc v2 硬件编码及 MVS0C 自动挂起/恢复。 | VP9 / AV1 硬解与 4K 10-bit 硬编。 |
| 相机（前后双摄） | 前摄 SC820CS（`0xd154`）与后摄 SC1320CS（`0xc658`）已通过 Apps SMMU bypass + 双 10 MiB ping-pong DMA 实机验证连续前后切换采帧。 | 桌面端 TCC 授权后的完整 AVFoundation / UVCAssistant 端到端录像。 |
| 温控、电池与充电 | 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher`；电量计、充电遥测、配件电量以及满电/高负载高温充电旁路已接入。 | 控制中心电池 UI 细节完善。 |
| USB（DWC31） | DWC31 控制器、QMP PHY、`ArmDTPlatform` USB 电源树、PD-Source UFP `UCSI SET_UOR(DFP)` 与 USB-C Host 双口（`ports=2`）均已实机验证。 | 桌面端 USB Device 模式与更多高带宽扩展坞组合测试。 |

## 仓库目录结构

- [board.toml](board.toml)、[porting.toml](porting.toml)、[feeds.toml](feeds.toml)：板级配置（Format 2）、结构化移植记录与上游组件源定义；本地机器路径通过被忽略的 `local.toml` 覆盖（模板见 [local.toml.example](local.toml.example)）。
- [configs/](configs/)、[dts/](dts/)：macOS 27.3 原生 16 KiB 内核配置（`opd2404_macos_defconfig`）与板级设备树（`opd2404.dts`）。
- [firmware/](firmware/)：Project Mu / UEFI `caihongPkg` 引导平台源码与 DarwinBoot / 内存窗口补丁。
- [package/](package/)：纯内核侧板级驱动源码，涵盖 Adreno 750 KMD 与 DCVS（`PadA750*.inc`）、CPU 4 域 EPSS + L3 + DDR/LLCC 调频与 PSCI C4 TEO 空闲（`PadCpuFreq.cpp`、`PadCpuIdle.cpp`）、DPU 10.0 全特性扫描输出/QDCM/LUTDMA/色彩/翻转/回写（`PadDpu*`、`PadExternalDisplay.cpp`、`PadDp.*`）、`AppleKeyStoreState` 软件 keybag（`package/keystore/`）、`music-bridge`（`package/music-bridge/`）、USB DWC3 + `ArmDTPowerTree.h`、PMIC GLINK 充电与旁路、直连 UFS 4.0 存储、WCN7850 Wi-Fi/蓝牙、6 扬声器 AudioReach/AW88261、44 路 TSENS 温控、KTZ8866 背光、触控/手写笔与 Pogo 键盘触控板。
- [patches/](patches/)：面向 XNU 内核（`patches/xnu/series` 与 `patches/xnu/edge-series`，含 `opd2404-pmap-batch-wimg-flush.patch` 等）与 Mesa `ir3`（`patches/mesa/`）的增量补丁序列。
- [drivers/PadNativeMetal/](drivers/PadNativeMetal/)：零 Vulkan 原生 Adreno 750 Metal V2 前端插件（独立只读 GPU addon 挂载加载；开发期也可从独立 `NativeMetal` 源码树构建）。
- [scripts/](scripts/)、[toolchain/](toolchain/)、[tools/](tools/)：Linux 跨平台 arm64e 内核/驱动构建脚本、预链接工具（`tools/xnuprelink/`）、实机性能/流畅度/WebKit/DPU 验收工具（`tools/PadDesktopAnimAudit.m`、`tools/PadFsProbe.m`、`tools/PadWebBench.m`、`tools/PadDisplayBench.m`）以及双模启动打包与远端部署脚本（`build_pad_storage_kernel.py`、`build_pad_native_metal_r3.py`、`stage_pad_dualmode.py`、`pad_remote_boot.py`）。
- [docs/](docs/)：实机调试、DPU 演进与验收手册，包含 [GPU 与性能验收标准](docs/gpu-acceptance-criteria.md)、[内屏与 NativeMetal 实机记录](docs/caihong-dpu.md)、[USB 有线调试与实机排查手册](docs/usb-and-device-debugging.md) 与 [无线调试与双系统远程重启排查手册](docs/wireless-debugging.md)。
- 许可证见 [LICENSE](LICENSE)。

完整重建需要匹配的 Linux arm64e 工具链、上游 UniXNU 源码以及自行准备的 Apple 系统输入与本机厂商固件。Apple 系统镜像、XNU 原厂源码、编译产物、本地构建记录（`evidence/`）、固件二进制与设备私有密钥均保存在 Git 之外（见 [.gitignore](.gitignore)）。

## 主线构建产物与本地核对

当前选定主线（**`v519`**）的关键构建与校验摘要：

- **内核（`kernel.macho`）**：SHA-256 `675cfa99a1df1392f1fab6b45b6d6c90c4c30fd3e02b50cd8dbb617ee7057c76`
- **Metal 前端（`NativeAdrenoMetal.bundle`）**：`CDHash 79b7725f30cc0c165b2a8ba40daa89053bbde7c2`（`16,146,512` B，SHA-256 `9e839c271cf2da4c0cdafad5289bffba5d5cb862f28daf27beb8ca4063225975`，PAC 审计通过，零 Vulkan）
- **GPU Addon（`addon.bin`）**：SHA-256 `33fe79d29354e55b2918c52868a3b11029e77f79edafd320a307e753838c5bd9`
- **Boot FAT（`boot.fat`）**：SHA-256 `76473aba36e63d928b5452616833564b05dde22951a73aa0f56ed9ee379ff7c1`

本地典型构建与部署流程（Linux 主机）：

```sh
# 1. 编译原生 16 KiB arm64e 内核（使用隔离的 pad-toolchain）
UNIXNU_TOOLCHAIN=.cache/pad-toolchain python3 scripts/build_pad_storage_kernel.py \
  --direct-ufs --edge-scheduler --gop-display --dpu-commit-active \
  --backlight-pm --dpu-fence-gate --a750-graphics --a750-cp-timestamps \
  --a750-upstream .cache/pad-metal-linux/opd2404-adreno740-pr39 \
  --wifi-stack --bluetooth --iris33

# 2. 编译零 Vulkan 原生 Adreno 750 Metal V2 插件（含 PAC 审计与签名）
python3 scripts/build_pad_native_metal_r3.py

# 3. 打包双模启动镜像（Boot FAT + TrustCache + GPU addon）
python3 scripts/stage_pad_dualmode.py \
  --parent out/power-caihong/v518 \
  --kernel-build evidence/direct-ufs-edge-kernel-build.json \
  --music-bridge out/power-caihong/music-bridge \
  --gpu-bundle out/gpu-a750-inputs/linux-native-metal-r3 \
  --output out/power-caihong/v519

# 4. 刷入 Boot 分区并启动 macOS（USB 或 Android 无线调试）
python3 scripts/pad_remote_boot.py --boot-build out/power-caihong/v519
```
