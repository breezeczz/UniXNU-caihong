# OPD2404 (`caihong`) 无线调试与双系统远程重启排查手册

本文档记录在 OnePlus OPD2404（SM8650，序列号 `e04f9d16`）上进行 Android 无线调试（TLS ADB）、macOS SSH 远程调试及双系统无线刷机/重启过程中实际遇到的问题、根因与标准处理方案，避免后续重复踩坑。

---

## 1. 绑定身份与固定网络端点

所有操作必须严格绑定到本工作区平板，**严禁在平板失联时回退连接其他 USB 或局域网设备（例如 xigua 手机）**。

| 项目 | 绑定值 | 说明 |
| --- | --- | --- |
| 机型 / 序列号 | `OPD2404` / `e04f9d16` | 连接后必须校验 `ro.serialno` 与 `ro.product.model` |
| Android 无线调试 IP | `192.168.2.5` | 勿误用其他设备或历史测试 IP（如 `192.168.2.7` / `.9` / `.12`） |
| Android mDNS 服务名 | `adb-e04f9d16-hvxyF5._adb-tls-connect._tcp.local.` | 端口每次重启随机变化，必须通过单播 mDNS SRV 查询 |
| macOS SSH 入口 | `ssh -F /root/unixnuPad/private/opd2404-ssh.conf caihong` | 主机 IP `192.168.2.10` |
| 远程刷机/引导脚本 | `scripts/pad_remote_boot.py` + `scripts/pad_remote_boot.sh` | 配合 `out/remote-boot/launcher-v2.img` 使用 |

---

## 2. 标准操作流程

### 2.1 从 macOS 重启回 Android

在 macOS 下**必须使用板级守护进程 `unixnu-coverd`** 执行优雅重启（无需 `sudo` 密码，避免硬断电）：

```bash
ssh -F /root/unixnuPad/private/opd2404-ssh.conf caihong "/private/var/ngpu/bin/unixnu-coverd --reboot"
```

预期输出 `OK rebooting`，约 30–50 秒后 Android 在 `192.168.2.5` 上线并恢复已配对无线调试。

### 2.2 发现 Android 无线调试端口并等待完全启动

```bash
for i in $(seq 1 90); do
  OUT=$(dig @192.168.2.5 -p 5353 adb-e04f9d16-hvxyF5._adb-tls-connect._tcp.local. SRV +short +noedns +norecurse +tries=1 +time=2 2>/dev/null || true)
  if echo "$OUT" | grep -qE '^[0-9]+ [0-9]+ [0-9]+ '; then
    PORT=$(echo "$OUT" | awk '{print $3; exit}')
    echo "Android wireless ADB ready: 192.168.2.5:$PORT"
    break
  fi
  sleep 2
done
sleep 5
```

如需手动执行 `adb`，先连接并校验序列号与启动完成状态：

```bash
adb connect "192.168.2.5:$PORT"
adb -s "192.168.2.5:$PORT" shell 'getprop ro.serialno; getprop ro.product.model; getprop sys.boot_completed'
# 预期输出三行：e04f9d16 / OPD2404 / 1
```

### 2.3 从 Android 无线刷机并一次性启动 macOS

```bash
python3 /root/unixnuPad/scripts/pad_remote_boot.py \
  --host 192.168.2.5 \
  --boot-build /root/unixnuPad/out/power-caihong/<build-dir>
```

（若只需刷入 `boot.fat` 留在 Android，可加 `--update-only`；若已明确端口号，也可加 `--port <PORT>`。）

启动后轮询等待 macOS SSH 上线（通常 40–60 秒，约 20–30 次 2 秒轮询）：

```bash
for i in $(seq 1 120); do
  if ssh -F /root/unixnuPad/private/opd2404-ssh.conf -o ConnectTimeout=3 caihong "echo MACOS_UP" 2>/dev/null | grep -q MACOS_UP; then
    echo "macOS booted"
    break
  fi
  sleep 2
done
```

---

## 3. 历史踩坑与处理方案（务必遵守）

### 问题 1：组播 mDNS（`@224.0.0.251`）或 `adb mdns services` 发现为空 / `network unreachable`
- **现象**：执行 `dig @224.0.0.251 -p 5353 ...` 报错 `Connection to 224.0.0.251#5353 failed: network unreachable` 或 `timed out`；`adb mdns services` 输出空列表。
- **根因**：当前宿主机网络环境中组播 mDNS 流量不可达或未跨网段转发。
- **处理方案**：**不要依赖组播 mDNS 或 `adb mdns services`**，一律改为向平板 Android IP **`192.168.2.5`** 的 `5353` 端口发单播 `SRV` 查询（`pad_remote_boot.py` 内置的 `connect()` 也是单播查询 `@192.168.2.5`）。

### 问题 2：`dig +short` 超时报错文本被误判为有效端口（`exit status 9` / `--port error`）
- **现象**：
  - 使用 `dig ... +short | grep -q '[0-9]'` 轮询时，第 1 秒就错误跳出循环，随后 `pad_remote_boot.py` 报 `dig returned non-zero exit status 9`；
  - 或用 `awk '{print $3}'` 提取到字符串 `error`，传给 `--port` 时报 `invalid int value: 'error'`。
- **根因**：Android 尚未启动完成时，`dig +short` 仍会将错误信息打印到 stdout：
  ```text
  ;; communications error to 192.168.2.5#5353: timed out
  ```
  其中既包含 IP 中的数字（命中 `grep '[0-9]'`），第 3 个字段又正好是 `error`。
- **处理方案**：
  - 轮询判断必须使用严格 SRV 记录正则 `grep -qE '^[0-9]+ [0-9]+ [0-9]+ '`（例如合法输出为 `0 0 42485 Android.local.`）；
  - 提取端口后必须确保是纯数字且位于 `1..65535`，避免直接把原始 `dig` 错误输出喂给 `--port`。

### 问题 3：mDNS 端口刚上线即刷机，触发 `wait for Android to finish booting`
- **现象**：刚查到 SRV 端口后立刻执行 `pad_remote_boot.py`，脚本因 `sys.boot_completed != 1` 失败退出。
- **根因**：Android 无线调试 `adbd` 服务可能早于 `sys.boot_completed=1` 启动。
- **处理方案**：检测到合法 SRV 记录后额外 `sleep 5`，或轮询确认 `getprop sys.boot_completed` 返回 `1` 后再调用 `pad_remote_boot.py`。

### 问题 4：混淆 Android IP 与 macOS IP / 误查旧 IP
- **现象**：对 `192.168.2.7`、`192.168.2.10` 等地址查 `5353` 端口超时，误以为无线调试坏掉。
- **根因**：平板在 **macOS** 下的 SSH IP 是 `192.168.2.10`，在 **Android** 下的无线调试 IP 是 `192.168.2.5`；且两者互斥，启动任一系统时另一个 IP 必然不可达。
- **处理方案**：先同时确认 `192.168.2.10:22`（macOS）与 `192.168.2.5:5353`（Android），据此判断平板当前所处系统，绝不混用 IP。

### 问题 5：上一次无线启动中断导致残留 `armed` 状态
- **现象**：`pad_remote_boot.sh` 报错 `caihong: a launch is already armed; restore it first`。
- **根因**：`/data/adb/caihong-remote-boot/armed` 标记尚存，为防止覆盖原厂 `recovery_a` 备份，脚本拒绝再次 arm。
- **处理方案**：先执行还原并校验原厂 `recovery_a`（`329fe065...`）和 `misc` 分区：
  ```bash
  python3 /root/unixnuPad/scripts/pad_remote_boot.py --host 192.168.2.5 --restore
  ```
  还原成功后再重新执行 `--boot-build`。

### 问题 6：`recovery_a` 启动器缺少原厂 `dtbo_a` 导致掉入 Fastboot
- **现象**：无线重启后没有进入 macOS，直接掉入 Fastboot。
- **根因**：OPD2404 `abl_a` 的 `LinuxLoader.efi` 在 `GetDtboImg()` 阶段校验 recovery 镜像中的 v2 `recovery_dtbo`；旧版未嵌原厂 `dtbo_a` 的 launcher 无法通过引导。
- **处理方案**：始终使用已验证的 `out/remote-boot/launcher-v2.img`（大小固定 `104,857,600` 字节，SHA-256 `d289a2c4516a6356f8376cf4fbd088bf3576117ffd2b90900c653ab69d58830e`，内嵌原厂 `dtbo_a` + SoC DTBs + AVB footer），切勿替换未校验的 launcher 镜像。

### 问题 7：启动 macOS 后短时间内 `No route to host` / SSH 超时
- **现象**：`pad_remote_boot.py` 刚完成重启后 10–30 秒内连 `192.168.2.10` 返回 `No route to host` 或 `Connection timed out`。
- **根因**：macOS 冷启动、WCN7850 固件加载、Wi-Fi 关联与 DHCP 获取地址完整耗时通常为 40–60 秒。
- **处理方案**：至少轮询等待 90–120 秒；若仍无法连接 `192.168.2.10`，再检查 `192.168.2.5:5353` 判断是否已因 watchdog/panic 回退到 Android。

### 问题 8：平板无线调试关闭或双系统均失联
- **现象**：`192.168.2.10` 与 `192.168.2.5` 均不可达。
- **可能原因**：
  1. 平板处于休眠断网、Wi-Fi 断开，或 Android 重启后无线调试开关未保持开启；
  2. 电量低于 10%（`pad_remote_boot.sh` 会以 `charge the tablet before flashing` 拒绝刷机）；
  3. 平板停留在 Fastboot 或 EDL (`900e`)。
- **处理方案**：
  - 若可通过已绑定 USB 访问 Android（`adb -s e04f9d16`），可执行以下命令重新开启当前启动周期的无线调试：
    ```bash
    python3 /root/unixnuPad/scripts/pad_remote_boot.py --setup-wireless
    ```
  - 若设备仅在桌面端未唤醒或无线开关关闭，请唤醒平板并确认 Android 开发者选项中的“无线调试”已开启且连接到同一局域网。
  - **禁止**跳过序列号校验或连接局域网/USB 中其他未绑定设备。

---

## 4. 一键参考脚本（macOS → Android → 刷机 → macOS）

```bash
set -e
BUILD="/root/unixnuPad/out/power-caihong/native-metal-r3-v18"

# 1. 若当前在 macOS，先优雅重启回 Android
ssh -F /root/unixnuPad/private/opd2404-ssh.conf -o ConnectTimeout=5 caihong \
  "/private/var/ngpu/bin/unixnu-coverd --reboot" || true

# 2. 单播 mDNS 严格匹配 SRV 记录，等待 Android 无线调试就绪
for i in $(seq 1 90); do
  OUT=$(dig @192.168.2.5 -p 5353 adb-e04f9d16-hvxyF5._adb-tls-connect._tcp.local. SRV +short +noedns +norecurse +tries=1 +time=2 2>/dev/null || true)
  if echo "$OUT" | grep -qE '^[0-9]+ [0-9]+ [0-9]+ '; then
    echo "Android wireless ADB ready: $OUT"
    break
  fi
  sleep 2
done
sleep 5

# 3. 刷入并一次性启动 macOS（自动校验序列号、GPT、boot.fat 与 recovery_a SHA-256）
python3 /root/unixnuPad/scripts/pad_remote_boot.py --host 192.168.2.5 --boot-build "$BUILD"

# 4. 等待 macOS SSH 上线
for i in $(seq 1 120); do
  if ssh -F /root/unixnuPad/private/opd2404-ssh.conf -o ConnectTimeout=3 caihong "echo MACOS_UP" 2>/dev/null | grep -q MACOS_UP; then
    echo "macOS booted"
    break
  fi
  sleep 2
done
```
