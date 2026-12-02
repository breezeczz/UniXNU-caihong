# UniXNU 设备适配 · 一加平板 Pro（OPD2404 / caihong）

本仓库是 UniXNU 的 `caihong` 设备适配仓库，面向一加平板 Pro（OPD2404 / OP5D77L1，Qualcomm SM8650 / Adreno 750v2）。这里维护板级配置、UEFI / Project Mu 引导适配、内核侧硬件驱动、XNU 补丁以及零 Vulkan 的 Adreno 750 `NativeMetal` 前端源码。其他机型的适配由各自的设备仓库维护，可从 UniXNU 的设备列表查找。 [UniXNU 主项目](https://github.com/UniXNU/UniXNU) · [设备列表](https://unixnu.com/devices/) · [NativeMetal 上游](https://github.com/UniXNU/NativeMetal)

## 当前主线

当前选定主线为 **macOS 27.3（26C5035r）· 原生 16 KiB 页 · NativeMetal Route 3（`native-metal-r3-v34-300g`）**，运行于 arm64e、原生 16 KiB CPU 页、8 核（6P + 2E）与 14.33 GiB 真实可用物理内存（`15,386,345,472` B，16 GiB LPDDR5X 扣除高通固件与 UEFI 保留区），通过 300 GiB 直连 UFS 分区启动，完全保留 Apple 原装 System / Preboot / Cryptex 镜像（零 Apple 用户态修改）。当前主线的核心能力如下：

- **零 Vulkan 原生 Adreno 750 Metal 栈（NativeMetal Route 3）**：基于上游 `UniXNU/NativeMetal` 构建纯 `AIR → NIR → IR3` 与 `PM4` 渲染管线（零 Vulkan / Turnip / `metal2vulkan` 依赖，通过 arm64e PAC 审计），原生支持 Adreno 750（`0x43051401`）静态初始化、VPC attr-buf GMEM 预算（`0x2AC000`）、UBWC 4.0 一致性屏障、16 槽顶点输入、Sysmem MSAA Clear GMEM pre-pass 与跨进程 `IOSurfaceSharedEvent`。相关通用性能优化与 Adreno 750 适配已向上游提交 [NativeMetal PR #10](https://github.com/UniXNU/NativeMetal/pull/10) 与 [PR #11](https://github.com/UniXNU/NativeMetal/pull/11)。
- **120 Hz 流畅度、内核调频与前端热路径优化（v32 + v33c）**：
  - **内核调频**：SM8650 4 域 CPU EPSS + L3 DVFS（`PadCpuFreq.cpp`，活跃帧期间 P/Prime 核稳定拉升至 2.96–3.30 GHz、L3 2.04 GHz）配合 Adreno 750 GPU DCVS（`PadA750Dcvs.inc`，负载/显示绑定快速拉升至 903 MHz 并保留温控保护）；
  - **驱动热路径**：跳过 in-process 软件 CRC32、最小 bindless 切片由 16 KiB 降至 4 KiB、`pm4-a740` 栈数组免堆分配 + 零拷贝 view + 扁平 CSR reloc 表、`NMV2Texture` 64B 描述符缓存与 VS/FS 脏位拆分；
  - **锁与 ARC 减负**：全部 `@synchronized` 替换为线程可重入轻量锁 `NMV2Lock`（支持 `-fno-exceptions -fno-objc-exceptions`），`NMV2RenderCommandEncoder` 476 个槽位改为 `__unsafe_unretained`，配合 `object_getClass` 快速类型判断与 64 槽 `_retainedRecent` 去重缓存；
  - **实机性能验证**：Safari 60 卡片毛玻璃 + SVG 连续滚动实测 `CaihongScanout` 滑帧率（`NextRefresh`）由 `27.2%` 降至 **`0.0%`**（`+0 / 237`），`UntilFenceReady = +0`，`WindowServer` 主线程 `objc_sync_*` 与 `objc_storeStrong` 均降至 **`0.00%`**，`objc_release` 降至 `1.46%`。
- **原生 6 扬声器音频、44 路温控与背光按键**：ADSP `adsp_apps` GPR + AudioReach Secondary TDM（8 槽 32-bit 48 kHz）直驱 6 颗 AW88261 智能功放并接入 CoreAudio；全量 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher` 供 `thermalmonitord` 实时调温；支持双 KTZ8866 11-bit 背光调节与 SPMI 物理电源/音量键。
- **WCN7850 Wi-Fi / 原生蓝牙与官方键盘双模**：支持 WCN7850 PCIe/MHI Wi-Fi（`en0` / CoreWLAN）；原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 蓝牙并支持 Classic/BLE 跨重启配对，`unixnu-coverd` 实现官方一加键盘磁吸断开后约 1 秒自动切换至无线 BLE 双模（支持键盘、多媒体键、5 指原生 Apple MT2 触控板及电量上报）。
- **媒体与系统集成**：完整接入 `NativeAES`、`FairPlayIOKit`、`AppleKeyStore`、`AppleCredentialManager` 与 SM8650 `Iris33` VideoToolbox 硬件编解码，支持原生桌面登录、钥匙串解锁及平滑重启。

## 板载硬件适配状态

以下状态限于一加平板 Pro（OPD2404 / `caihong`）的 macOS 27.3（26C5035r）原生 16 KiB 页适配。

| 硬件 | 当前状态 | 待验证 / 限制 |
| --- | --- | --- |
| 启动、CPU 与内存 | 主线实机直启 macOS 桌面并可正常重启回 Android（连续 6 次重启零 panic）。原生 16 KiB 页（`hw.pagesize=16384`），8 核（2×A520 + 2×A720-low + 1×X4 + 3×A720-high）4 域 EPSS + L3 DVFS 实机可达 2.96–3.30 GHz，可用物理内存 14.33 GiB。 | 系统深度休眠与唤醒（`sleep-disabled = 1`）。 |
| UFS 与 APFS | 300 GiB 直连 UFS LUN 0（1 GiB Boot FAT + 17 GiB Verified System + 282 GiB 可写 APFS Data，无 RAM disk），原生系统卷挂载、APFS 在线扩容与数据持久化、返回 Android 双系统共存已实机验证。 | UFS 中断模式与意外断电长期持久性。 |
| 屏幕与 Adreno 750 | 双 DSI 3000×2120@120 Hz DPU 硬件扫描输出、硬件 VBlank 与双 KTZ8866 11-bit 背光控制已验证；零 Vulkan `NativeMetal` Route 3（`v33c`）在 Safari 毛玻璃 + SVG 滚动实测 0.0% 滑帧率、GPU 稳态 903 MHz、零崩溃/零花屏。 | 重载 3D 游戏与更多专业 Metal 应用兼容性。 |
| 触摸、手写笔、键盘与按键 | Novatek 面板触控与手写笔、SPMI 电源键及音量加/减键、官方磁吸 Pogo 键盘（含亮度键与原生 Apple MT2 触控板手势）均已实机验证。 | 极端多指与更多第三方应用手势细节。 |
| WCN7850 Wi-Fi | PCIe0 + 128 MiB DMA + MHI mission mode 正常就绪，`en0` 支持 WPA2-PSK/CCMP 联网、DHCP、SSH 与双向传输。 | 系统设置图形界面切网、热点与休眠后重连。 |
| 蓝牙与键盘双模 | 原装 `bluetoothd` + `BlueTool` 驱动 WCN7850 UART 蓝牙，Classic BR/EDR 与 BLE SMP 绑定可跨重启保持；`unixnu-coverd` 实现官方键盘有线 Pogo <-> 无线 BLE 自动双模切换。 | 蓝牙音频（A2DP/HFP）与更多 BLE 外设。 |
| 音频（6 扬声器） | ADSP `adsp_apps` GPR + Secondary TDM + 6×AW88261 功放与 `OPD2404Audio.driver` 已实机验证 48 kHz CoreAudio 播放与 5 s 空闲下电。 | 板载麦克风（WCD939x SoundWire TX）与 USB-C 音频配件。 |
| 视频硬编解码（Iris33） | SM8650 `Iris33` VPU 已接入 macOS VideoToolbox，实机验证 H.264/HEVC 解码（最高 4K 10-bit）、8-bit 编码（最高 1080p）及 MVS0C 自动挂起/恢复。 | VP9 / AV1 硬解与 4K 10-bit 硬编。 |
| 相机（前后双摄） | 前摄 SC820CS（`0xd154`）与后摄 SC1320CS（`0xc658`）已通过 Apps SMMU bypass + 双 10 MiB ping-pong DMA 实机验证连续四轮前后切换采帧（101 帧零溢出、零 SMMU 故障）。 | 桌面端 TCC 授权后的完整 AVFoundation / UVCAssistant 端到端录像。 |
| 温控、电池与充电 | 44 路 SM8650 TSENS v2 传感器接入 `AppleSMCSensorDispatcher` 并由 `thermalmonitord` 实时轮询；电量计、充电遥测与配件电量已接入。 | 全电量区间快充策略、屏幕低功耗与控制中心细节展示。 |
| USB（DWC31） | DWC31 控制器探针、QMP PHY、供电轨与 SMMU 路径已实机零故障验证。 | 单 Type-C 口脱机 Host 外设热插拔枚举与桌面端 Device 模式。 |

## 仓库目录结构

- [board.toml](board.toml)、[porting.toml](porting.toml)、[feeds.toml](feeds.toml)：板级配置（Format 2）、结构化移植记录与上游组件源定义；本地机器路径通过被忽略的 `local.toml` 覆盖（模板见 [local.toml.example](local.toml.example)）。
- [configs/](configs/)、[dts/](dts/)：macOS 27.3 原生 16 KiB 内核配置（`opd2404_macos_defconfig`）与板级设备树（`opd2404.dts`）。
- [firmware/](firmware/)：Project Mu / UEFI `caihongPkg` 引导平台源码与 DarwinBoot / 内存窗口补丁。
- [package/](package/)：纯内核侧板级驱动源码，涵盖 Adreno 750 KMD 与 DCVS（`PadA750*.inc`）、CPU 4 域 EPSS + L3 调频（`PadCpuFreq.cpp`）、DPU 120 Hz 扫描输出（`PadDpu*.inc`）、直接 UFS 存储、WCN7850 Wi-Fi/蓝牙、6 扬声器 AudioReach/AW88261、44 路 TSENS 温控、KTZ8866 背光、触控/手写笔与 Pogo 键盘触控板。
- [patches/](patches/)：面向 XNU 内核与共享组件的增量补丁序列（`patches/xnu/series`）。
- [drivers/PadNativeMetal/](drivers/PadNativeMetal/)：零 Vulkan 原生 Adreno 750 Metal 前端插件（`air-to-nir`、`pm4-a740`、`metal-plan`、`backend-xnu-adreno`、`native-metal-v2-ffi` 与 `NativeAdrenoMetalV2.mm`），以独立只读 GPU addon 挂载加载。
- [scripts/](scripts/)、[toolchain/](toolchain/)、[tools/](tools/)：Linux 跨平台 arm64e 内核/驱动构建脚本、双模启动打包与远端部署脚本（`build_pad_storage_kernel.py`、`build_pad_native_metal_r3.py`、`stage_pad_dualmode.py`、`pad_remote_boot.py` 等）。
- [docs/](docs/)：实机调试与验收手册，包含 [GPU 与性能验收标准](docs/gpu-acceptance-criteria.md)、[USB 有线调试与实机排查手册](docs/usb-and-device-debugging.md) 与 [无线调试与双系统远程重启排查手册](docs/wireless-debugging.md)。
- [evidence/](evidence/)：真机硬件采集清单、构建记录与实测验证数据。
- 许可证见 [LICENSE](LICENSE)。

完整重建需要匹配的 Linux arm64e 工具链、上游 UniXNU 源码以及自行准备的 Apple 系统输入与本机厂商固件。Apple 系统镜像、XNU 原厂源码、编译产物、固件二进制与设备私有密钥均保存在 Git 之外（见 [.gitignore](.gitignore)）。

## 主线构建产物与本地核对

当前选定主线（`native-metal-r3-v33c`）的关键构建与校验摘要：

- **内核（`kernel.macho`）**：SHA-256 `ac248a3367d3465963e951a24d66abfb3272672452e9175fa6479afc71faabba`
- **Metal 前端（`NativeAdrenoMetal.bundle`）**：`CDHash 61d662f833ffa0f5714d4c021970974131343d41`（`13,696,656` B，PAC 审计通过，零 Vulkan）
- **Boot FAT（`boot.fat`）**：SHA-256 `cb8a3ed4eaba79ecc86f0404f1376ccc479f6cdbf1f8862648319bf02bd19369`

本地典型构建与部署流程（Linux 主机）：

```sh
# 1. 编译原生 16 KiB arm64e 内核（使用隔离的 pad-toolchain）
UNIXNU_TOOLCHAIN=.cache/pad-toolchain python3 scripts/build_pad_storage_kernel.py

# 2. 编译零 Vulkan 原生 Adreno 750 Metal 插件（含 PAC 审计与签名）
python3 scripts/build_pad_native_metal_r3.py

# 3. 打包双模启动镜像（Boot FAT + TrustCache + GPU addon）
python3 scripts/stage_pad_dualmode.py \
  --parent out/power-caihong/native-metal-r3-v32 \
  --kernel-build evidence/direct-ufs-edge-kernel-build.json \
  --gpu-bundle out/gpu-a750-inputs/linux-native-metal-r3 \
  --output out/power-caihong/native-metal-r3-v33c

# 4. 刷入 Boot 分区并启动 macOS（USB 或 Android 无线调试）
python3 scripts/pad_remote_boot.py --boot-build out/power-caihong/native-metal-r3-v33c
```
