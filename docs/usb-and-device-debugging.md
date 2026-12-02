# OPD2404 (`caihong`) USB 有线调试与实机排查手册

本文档汇总在 OnePlus Pad Pro（`OPD2404` / `caihong`，SM8650 / Adreno 750v2）上进行 **USB 有线调试（ADB / Fastboot / UEFI Bulk 日志 / Sahara 复位）**、**UFS 引导轨迹排查** 以及 **macOS 实机 GPU/桌面调试** 的完整工具、命令与踩坑记录，配合 [无线调试手册](wireless-debugging.md) 使用，避免新会话重复踩坑。

---

## 1. 设备身份强绑定与防误连规则

所有 USB 与网络脚本都必须严格绑定到 [device.json](../device.json) 中声明的平板身份，**严禁在平板失联或重启窗口期内回退连接主机上其他设备（如 `ea5d37f8` / `XIGUADBG001`）**。

| 字段 | 绑定值 | 用途与校验方式 |
| --- | --- | --- |
| `label` | `OPD2404` | `getprop ro.product.model` |
| `adb_serial` | `e04f9d16` | `adb -s e04f9d16` / `getprop ro.serialno` |
| `fastboot_serial` | `e04f9d16` | `fastboot -s e04f9d16` / `getvar serialno` |
| `reserved_cdc_serial` | `UNIXNUPADDBG001` | UEFI USB Bulk 日志设备序列号（VID:PID `1209:0001`） |
| `excluded_serials` | `ea5d37f8`, `XIGUADBG001` | 显式排除的其他测试机，禁止任何访问 |
| Android 无线调试 IP | `192.168.2.5` | TLS mDNS 端口或 TCP `5555` |
| macOS SSH 入口 | `ssh -F /root/unixnuPad/private/opd2404-ssh.conf caihong` | 主机 IP `192.168.2.10` |

---

## 2. USB 有线调试工具与标准流程

### 2.1 USB ADB 刷入 Boot 分区并临时 Fastboot 启动 macOS（首选有线方式）

核心入口为 [scripts/pad_remote_boot.py](../scripts/pad_remote_boot.py)（配合 [scripts/pad_remote_boot.sh](../scripts/pad_remote_boot.sh)）。不传 `--host` 时自动走 **USB 绑定路径**：校验 USB sysfs 路由、`ro.product.model=OPD2404`、`ro.boot.serialno=e04f9d16`、`sys.boot_completed=1` 与 UFS GPT 几何，然后写入 `sda15`（`unixnu-boot`）并通过临时 `fastboot boot` 引导 UEFI 载体（**不改动 `recovery_a`**）：

```bash
# 1. 刷入新构建的 Boot FAT 并通过 USB 临时 Fastboot 启动 macOS
python3 /root/unixnuPad/scripts/pad_remote_boot.py \
  --boot-build /root/unixnuPad/out/power-caihong/<build-dir>

# 2. 不重传 1 GiB boot.fat，直接用 USB 临时 Fastboot 启动当前驻留的 macOS 镜像
python3 /root/unixnuPad/scripts/pad_remote_boot.py --usb-resident

# 3. 仅刷入并校验 sda15 SHA-256，停留在 Android 不重启
python3 /root/unixnuPad/scripts/pad_remote_boot.py \
  --boot-build /root/unixnuPad/out/power-caihong/<build-dir> \
  --update-only

# 4. 通过已绑定 USB 为当前 Android 启动周期开启无线调试
python3 /root/unixnuPad/scripts/pad_remote_boot.py --setup-wireless

# 5. 若此前无线启动中途失败导致残留 /data/adb/caihong-remote-boot/armed，先恢复原厂 recovery_a 与 misc
python3 /root/unixnuPad/scripts/pad_remote_boot.py --restore
```

> **原理说明（`temporary_usb_boot()`）**：脚本在 `adb -s e04f9d16 reboot bootloader` 后，会依次校验 `fastboot -s e04f9d16 getvar serialno/product/unlocked`（`e04f9d16` / `pineapple` / `yes`）以及 USB sysfs 物理端口路由未漂移，再执行 `fastboot -s e04f9d16 boot <carrier>`；若 `fastboot boot` 失败会自动尝试 `fastboot reboot` 回 Android。

### 2.2 抓取 USB UEFI 早期固件日志（`OPD2404 UEFI Log`）

当引导在 UEFI / DarwinBoot 阶段停滞、尚未进入 XNU 时，可通过 [scripts/pad_usb_firmware_log.py](../scripts/pad_usb_firmware_log.py) 从已绑定的 USB 端口抓取 Bulk-IN（端点 `0x81`）固件日志：

- 校验目标设备固定为 `idVendor=1209`、`idProduct=0001`、`product="OPD2404 UEFI Log"`、`serial="UNIXNUPADDBG001"` 及对应 sysfs 端口路由；
- 单次采集上限 256 KiB，防止无限阻塞；
- 也可通过 [scripts/run_pad_firmware_probe.py](../scripts/run_pad_firmware_probe.py) 驱动完整固件探针流程。

### 2.3 读取 UFS 1 MiB 内核早期 Boot Trace（定位黑屏 / 早崩 / Watchdog）

macOS 内核在启动后会将早期日志、TCR_EL1、图形控制台采样与 panic 记录写入 `sda15`（`unixnu-boot`）末尾 1 MiB 保留区（偏移 `1023 MiB`，即 `bs=4096 skip=261888 count=256`，魔数 `PADBTINI` + 每次 stage 随机 64-bit token）：

```bash
# 使用标准解析脚本（USB 模式不传 --host，无线模式加 --host 192.168.2.5）
python3 /root/unixnuPad/scripts/read_pad_boot_trace.py \
  --output /root/unixnuPad/out/boot-trace-diag \
  --manifest /root/unixnuPad/out/power-caihong/<build-dir>/payload-build.json
```

**快速判断技巧**：
- 若读取 `sda15` 偏移 `1023 MiB` 仅有第 0 扇区包含 `PADBTINI`（其余全零），说明 **XNU 根本未启动**（问题在 `recovery_a` / `abl_a` / UEFI 阶段，或重启落回 Android）；
- 若存在多扇区日志，可直接在解析输出 `boot-trace.json` 中查看最后时间戳、panic 记录与 `WindowServer` / 扫描输出阶段。

### 2.4 USB Crashdump / Sahara 900E 复位恢复

若内核触发高通 crashdump（USB 枚举进入 Sahara 模式导致黑屏无 ADB/Fastboot），可使用 [scripts/pad_sahara_recover.py](../scripts/pad_sahara_recover.py) 读取 Sahara v2 内存调试表并下发标准复位指令，使平板自动退出 crashdump 回到 Android（注意：`pad_remote_boot.sh` 已在重启前清零 `qcom_dload_mode` / `emmc_dload` / `dload_mode`，正常 watchdog 复位会直接回 Android 而非进 DLOAD）。

### 2.5 Android 侧 Root、电量与静音操作避坑

- **Root 权限**：Magisk 31.1 已对 `com.android.shell`（UID 2000）授权。普通 `adb shell cat /sys/class/power_supply/battery/capacity` 会报 `Permission denied`，**必须通过 `su -c`（或 `pad_remote_boot.bound(...)`）读取**：
  ```bash
  adb -s e04f9d16 shell 'su -c "cat /sys/class/power_supply/battery/capacity"'
  ```
- **Android 14+ 静音命令**：旧命令 `media volume` 不存在（返回 exit 127），必须使用 `cmd media_session`：
  ```bash
  adb -s e04f9d16 shell 'su -c "cmd media_session volume --stream 3 --set 0; cmd media_session volume --stream 5 --set 0"'
  ```
- **无线 TCP `5555` 端口与免重传 `boot.fat` 技巧**：
  - `pad_remote_boot.connect(host, port)` 会校验 `persist.adb.wifi.guid` 与 `service.adb.tls.port`（面向随机端口 TLS 无线调试）；若 Android 当前监听固定 TCP `192.168.2.5:5555`，应直接构造 `PadRecoveryADB` 绑定 `192.168.2.5:5555`，手动校验 `ro.serialno == e04f9d16`、`ro.product.model == OPD2404`、`id -u == 0` 后再调用 `run_update()`；
  - 若 `sda15` 已校验为目标镜像但上一次 `reboot,recovery` 未进入 macOS，可向 `launcher.sh` 传入 `launch <stage> resident <launcher_sha>`，跳过 1 GiB `boot.fat` 上传，仅约 5 秒即可重新 arm 并重启进入 macOS。

---

## 3. macOS 实机调试工具、方法与高频踩坑

### 3.1 1 秒级 Metal 实时管线探针（定位黑屏 / `WindowServer` 卡死）

当新构建的 `NativeAdrenoMetal.bundle` 导致 macOS 桌面黑屏（例如 `WindowServer` CPU 飙高但无画面、`CPStampedJobs` 停滞）时，**无需 Xcode 或 `python3`**，直接用系统自带 `osascript -l JavaScript`（JXA）触发一次 Metal 设备/命令缓冲提交，1 秒即可暴露底层 `nm_v2_batch_commit` / `pm4-a740` 错误码（例如此前据此一举捕获 `status=-11 NM_EMIT_ERR_OUT_OF_CAPACITY`）：

```bash
ssh -F /root/unixnuPad/private/opd2404-ssh.conf caihong '
NATIVE_METAL_DIAG=1 NATIVE_METAL_DUMP_COMMIT=1 osascript -l JavaScript -e "
ObjC.import(\"Metal\");
var d = \$.MTLCreateSystemDefaultDevice();
console.log(\"device=\" + d.name.js);
var q = d.newCommandQueue;
var cb = q.commandBuffer;
cb.commit;
cb.waitUntilCompleted;
console.log(\"status=\" + cb.status);
"
'
```

### 3.2 硬件看门狗倒计时陷阱（`hw.opd2404_watchdog_arm_sec`）

- **极易踩坑**：`hw.opd2404_watchdog_arm_sec` 是**一次性倒计时**（写入 `90` 后 `sysctl` 读回显示 `0 -> 0`，90 秒内未刷新就会硬复位回 Android！）。
- **正确用法**：
  1. 跑重载 3D 测试（如耗时 120–180 秒的《赛博朋克 2077》Benchmark）时，必须在监控循环中 **每 20 秒续期一次** `sudo sysctl -w hw.opd2404_watchdog_arm_sec=90`；
  2. 测试截图必须保存到持久化目录（如 `/Users/unixnu/cp_shots/`），**不要存放在 `/tmp/`**（一旦看门狗复位，`/tmp/` 会全部丢失）；
  3. 务必使用 `trap "echo <password> | sudo -S sysctl -w hw.opd2404_watchdog_arm_sec=0" EXIT`，确保退出后立即解除看门狗。

### 3.3 GPU / 温控 / 静音 / 代码签名核验命令

```bash
# 1. 立即静音（每次启动 macOS 后第一时间执行）
osascript -e "set volume output volume 0 with output muted"

# 2. 核验当前运行的是目标 Metal 驱动构建（比对 CDHash）
codesign -dvvv /System/Library/Extensions/NativeAdrenoMetal.bundle 2>&1 | grep -E "CDHash|Identifier"

# 3. 实时查看 GPU 频率、温度、上下文故障、卡顿与 Fence 状态
#    （注意服务类名为 IOAccelerator，包含 CaihongGpuTiming / CaihongFenceTiming）
ioreg -r -c IOAccelerator -d 1 | grep -iE "CaihongGpuTiming|CaihongFenceTiming"
```

关键字段关注点：
- `TempDeciC`：十分之一摄氏度（如 `508` = `50.8°C`），重载 3D Benchmark 前应低于 `700`（`70°C`）；
- `ContextFaultCount` / `VmFailCount` / `IrqCpHwFault` / `IrqCpProtect` / `DeadlineExpiries`：正常桌面与基准测试应无挂起与硬件故障。

### 3.4 桌面截图与 GUI 自动化避坑

- **原生分辨率截图**：`screencapture -x /tmp/shot.png` 输出原生 `3000×2120`（`1500×1060 @2x`）物理帧。
- **App Store 卡死避坑**：**不要**执行 `tell application "App Store" to set bounds of front window`，App Store 未实现 AppleScript 窗口 bounds 属性，会导致 `osascript` 永久挂起；直接 `open -a "App Store"` 等待渲染后截屏，退出使用 `killall "App Store"`。
- **Safari 命令行参数避坑**：不要直接把 URL 当位置参数传给 `/Applications/Safari.app/Contents/MacOS/Safari "https://..."`（会被当成容器内本地文件路径报“找不到文件”）；请用 `open -a Safari "https://..."`。
- **Finder 多窗口自动化避坑**：不要用 `make new Finder window to (POSIX file "/Applications" as alias)`（易报 AppleEvent `-10000`）；改用 shell `open /Users/unixnu/Desktop && open /Applications`，再通过 AppleScript 移动 `window 1` 和 `window 2` 的 `bounds`。
- **禁止触发 macOS 弹窗的命令**：
  - 不要在 macOS 端运行 `python3` / `strings`（会弹出 Xcode Command Line Tools 安装框干扰画面）；
  - 不要在 macOS 端运行 `find /Users/unixnu/Library`（会触发 TCC 隐私授权弹窗）。

### 3.5 重启与等待定时器建议

- 从 macOS 重启回 Android：约 30–45 秒；
- 从 Android 启动进入 macOS SSH（`192.168.2.10`）：约 75–90 秒；建议首次等待 75–85 秒，未就绪则按 15 秒短步长探测，同时用 `ping 192.168.2.5` 判断是否已提前回退到 Android，切勿设置过长的单次定时器。

---

## 4. NativeMetal Route 3 完整构建与部署快速参考

```bash
# 1. 编译零 Vulkan arm64e NativeAdrenoMetal.bundle（含 Rust PAC 认证与签名）
python3 /root/unixnuPad/scripts/build_pad_native_metal_r3.py

# 2. 基于已验证基线打包双模 Boot FAT + TrustCache + GPU addon
python3 /root/unixnuPad/scripts/stage_pad_dualmode.py \
  --parent /root/unixnuPad/out/power-caihong/native-metal-r3-v66-final \
  --gpu-bundle /root/unixnuPad/out/gpu-a750-inputs/linux-native-metal-r3 \
  --output /root/unixnuPad/out/power-caihong/<new-build-name>

# 3A. USB 有线刷入并临时 Fastboot 启动 macOS
python3 /root/unixnuPad/scripts/pad_remote_boot.py \
  --boot-build /root/unixnuPad/out/power-caihong/<new-build-name>

# 3B. 或无线刷入并一次性启动 macOS（详见 docs/wireless-debugging.md）
python3 /root/unixnuPad/scripts/pad_remote_boot.py \
  --host 192.168.2.5 \
  --boot-build /root/unixnuPad/out/power-caihong/<new-build-name>
```

---

## 5. 常见故障速查表

| 现象 | 常见根因 | 排查与恢复方案 |
| --- | --- | --- |
| macOS 启动后黑屏、`WindowServer` 高 CPU、SSH 可连 | `NativeAdrenoMetal` 提交失败或 PM4 发射器返回错误码 | 运行 3.1 节 JXA `NATIVE_METAL_DIAG=1` 探针，1 秒定位精确 `status` 错误码 |
| 重启 macOS 后约 1 分钟自动回到 Android，且 `sda15` trace 只有 `PADBTINI` | `reboot,recovery` 未进入 XNU 或早期重启 | 检查 `bcb.current` 与 `sda15` SHA-256；USB 模式直接 `--usb-resident`，无线模式用 `launch ... resident` 重试 |
| 跑 2077 Benchmark 到 ~90 秒突然重启回 Android | `hw.opd2404_watchdog_arm_sec=90` 到期未续期 | 在循环中每 20 秒续期 `=90`，截图改存 `/Users/unixnu/...`，`trap EXIT` 写 `0` |
| `adb shell cat /sys/class/power_supply/...` 报 `Permission denied` | 非 root shell 权限不足 | 改用 `su -c` 或 `pad_remote_boot.bound(...)` |
| `media volume` 返回 exit 127 | Android 14+ 移除旧 `media` CLI | 改用 `cmd media_session volume --stream 3 --set 0` |
| 平板黑屏且无 ADB/Fastboot，USB 显示高通 crashdump | 进入 Sahara / 900E 内存转储模式 | 运行 `scripts/pad_sahara_recover.py` 下发标准复位 |
| `git fetch/push` 报 `Failed to receive SOCKS response` 而 `gh` 正常 | 全局 `~/.gitconfig` 配置了 `socks5h://127.0.0.1:10808`，而本地代理仅监听 HTTP | 命令级覆盖 `-c http.proxy=http://127.0.0.1:10808 -c https.proxy=http://127.0.0.1:10808` |
