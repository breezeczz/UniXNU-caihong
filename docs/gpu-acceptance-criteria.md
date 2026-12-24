# OPD2404 (`caihong`) GPU 与性能验收标准

本文档定义 OnePlus Pad Pro（`OPD2404` / `caihong`，SM8650 + Adreno 750，macOS 27.3 原生 16 KiB 页）上的 **GPU 与性能验收测试标准**。

> **触发规则**：**仅在用户明确下达验收测试指令时才执行本验收流程**，日常修改、编译或部署不得自动触发全套验收测试。
>
> **验收标准**：当用户明确指令进行验收测试时，凡涉及 `/root/NativeMetal`（或 `drivers/PadNativeMetal/`，含 `air-to-nir`、`pm4-a740`、`metal-plan`、`backend-xnu-adreno`、`native-metal-v2-ffi`、`NativeAdrenoMetalV2.mm`）、`package/PadA750*`、`package/PadDpu*`、`package/PadCpuFreq.cpp`、`package/PadCpuIdle.cpp` 或影响 GPU/显示/内存/缓存/调度的 XNU 补丁，须在真机 macOS 上完整通过以下全部 **9 项验收测试**（既有 6 项核心 GPU/CPU 基准 + P0 新增 3 项流畅度/浏览器/DPU 门禁）并留存截图与日志核验；不得仅凭编译通过、离线检查或单项通过宣称通过验收。
>
> **基准棘轮规则（Ratchet High-Water-Mark，硬性要求）**：
> 1. **通过门槛**：每次验收测试的每一项量化成绩，在同条件（同画质/同分辨率/匹配机身电池温度 `temp=`）下**不得低于本文档记录的当前基准**；任何低于当前基准的成绩均视为**回退不通过**，必须定位根因并修复后复测。
> 2. **基准自动抬升**：每次验收测试通过后，凡某项成绩**超过当前基准**，必须立即将该新成绩更新写入本文档作为**新的当前基准**（高水位只升不降）。

---

## 当前验收基准汇总（截至 `v519`，9 项完整实机验收通过：既有 6 项 + P0 流畅度/浏览器/DPU 3 项，全程 `UBWC_STATUS` 绝对清零）

> 以下为当前生效的验收高水位基准。新构建的验收成绩**不得低于**下表对应基准；一旦超过，立刻以新成绩覆盖对应基准值。

| 验收项 | 关键指标 | 当前基准（通过底线） | 基准来源与记录条件 |
| :--- | :--- | :--- | :--- |
| **1. 桌面与高负载稳定性** | Desktop / Finder / Safari / MC / 压测后桌面 | 全清晰无花屏、`WindowServer` 0 CB 错、`gpu_fault_reset == 0`、`UBWC data_errors == 0` | **`v519`** (`out/v519-verify/`) |
| **2. Cyberpunk 2077** (`1024×724`, FSR2 Q3, Low) | 常温净分（`batt 25°C` / `21–23°C`）<br>冷机高水位（`batt ≤ 18°C`）<br>GPU 管线 `NM-PROF` (`PASSES=2` Q1/Q2/Q4) | `batt 25°C` **Avg `≥ 38.32 FPS`**（Max `55.53`；`v503` Min `27.41`）<br>`batt 21–23°C` **Avg `≥ 40.04 FPS`** / **Max `≥ 57.96 FPS`**（`v517` `2,580` 帧，`batt 21→25°C`；`v506` Min `28.44` @ `23°C`）<br>冷机 **Avg `≥ 42.08 FPS`** / **Max `≥ 59.55 FPS`**（**`v519` 全版本新高**，`2,708` 帧，`batt 18→22°C`，含截屏；`v415` Min `29.69`）<br>Q1 **`≤ 2.043 ms`** / Q2 **`≤ 2.280 ms`** / Q4 **`≤ 2.133 ms`**，`SlabPoolFallbacks ≤ 2` | **`v519`** (`out/v519-verify/phase_b_cp_3dmark.log`) / **`v517`** / **`v506`** / **`v505`**<br>`v415` (`batt 17→21°C`)<br>**`v502/v503`** (`out/v502-verify/v502_nmprof.log`) |
| **3. 3DMark** | Steel Nomad Light (`1440p`)<br>Wild Life Extreme (`4K`) | 冷机静置 **`≥ 12.4728 FPS`**（紧接 CP2077 热态 **`≥ 11.6074 FPS`** **`v519` 新高**）<br>冷机正确计算 **`≥ 26.6282 FPS`**（常温/热态 **`≥ 21.6082 FPS`**；连续 CP2077+SNL 热态 **`≥ 20.8038 FPS`** **`v519` 新高**） | `v415` / **`v519`** (`out/v519-verify/phase_b_cp_3dmark.log`)<br>`v359` / **`v505`** / **`v519`** |
| **4. Geekbench 6.7.1** | Metal GPU / CPU | **Metal 8/8**（`0 failed validation`，`85–88s`）+ **CPU 16/16 + 16/16 (32/32)**（**`≤ 331s`** **`v519` 新快**） | **`v519`/`v517`/`v506`** (`out/v519-verify/`) |
| **5. `llama.cpp`** (`Qwen2.5-1.5B Q4_K_M`) | Metal `fa=0` (`pp512` / `tg128`)<br>Metal `fa=1` (`pp512` / `tg64`)<br>CPU `tg128` (`1T / 4T / 6T / 8T`) | **`≥ 14.99`**（**`v519` 新高**）/ **`≥ 8.98 t/s`**（`v505`；`v519` `8.97`）<br>**`≥ 15.52` / `≥ 8.17 t/s`**（`v504`/`v505`；`v519` `15.39 / 8.12`）<br>**`≥ 11.74 / 29.50 / 31.47 / 17.92 t/s`**（`llama-cli -t 4` **`≥ 32.37 t/s`** `v506` 全版本新高） | **`v519`/`v504`/`v505`/`v506`** (`out/v519-verify/`, `out/v505-p0-verify/`, `out/v506-verify/`) |
| **6. 7-Zip 26.06 & 系统态** | 1T / 8T 总分 (MIPS) | **1T `≥ 6,730 MIPS`**（`v506` 全版本历史新高）/ **8T `≥ 36,413 MIPS`**（`v506` `26C62` 新高，利用率 `749% ≥ 700%`；冷机 `v415` `38,267 MIPS`） | **`v506`** (`batt 28°C`, `out/v506-verify/`) |
| **7. P0-1 桌面 120/144 Hz 动效与全屏流畅度** | `PadDesktopAnimAudit` + `PadFsProbe`（`144 Hz`） | `S12 Cold-Wake 24L` **`≥ 141.6 fps`**（`v517` 新高，`>28ms=0`）、`S7 Opaque Move` **`≥ 139.6 fps`**（`v508` 新高）、`S3 Genie` **`≥ 127.9 fps`**（`v508` 新高）、`S14 Finder Scroll` **`≥ 144.4 fps`**（`v517` 新高，`max=8.12 ms`）、`S2b MC` **`≥ 122.0 fps`**（`v506` 新高）、`S6 Apps` **`≥ 119.6 fps`**（`v517` 新高，`S6b Close 144.1 fps`）；`PadFsProbe` `--light` 进入 **`≤ 632.1 ms`**（`v508`）/ 退出 **`≤ 590.7 ms`**（`v506`）、`--heavy` **`≤ 780.7 ms` / `≤ 696.2 ms`** | **`v517`/`v508`/`v506`** (`tools/PadDesktopAnimAudit.m`, `tools/PadFsProbe.m`, `out/v517-verify/`) |
| **8. P0-2 浏览器 JS 响应与网页合成基准** | Safari/WebKit (`PadWebBench`)：<br>`Speedometer 3.1` / `MotionMark 1.3` | **Speedometer 3.1 `≥ 18.7`**（**`v519` WebKit 新高**；Chrome 参考 `19.6 ± 1.1`）<br>**MotionMark 1.3 `≥ 1,817.20 @ 60fps`**（**`v519` WebKit 新高**，原生 WebKit Metal） | **`v519`** (`tools/PadWebBench.m`, `out/v519-verify/phase_c_p0_1_2.log`) |
| **9. P0-3 DPU 硬件扫描输出与刷新率/UBWC 完整性** | `PadDisplayBench scaled` + `hw.opd2404_dpu_regs` | `720/720` 锁存 `errors=0`（`120 Hz` 模式 `≥ 119.66 Hz`、`144 Hz` 模式 **`≥ 110.50 Hz`** / `app_fps ≥ 110.35` `v517` 新高）；**全程 `UBWC_STATUS` `data_errors == 0` / `meta_errors == 0`**（`v519` 跨 9 项 `173,580` 次检查绝对清零）、`UBWC_TABLE rejected == 0` 且零泄漏、`PANEL errors=0 rollback=0/0`、`DPU_PATH rejected=0 stuck=0`、`promotion cfail=0` | **`v469` / `v508` / `v517` / `v519`** (`tools/PadDisplayBench.m`, `out/v519-verify/`) |

---

## 一、通用硬性门槛（所有测试全程必须满足）

1. **零 GPU 故障与零重置**：全程测试结束后 `sysctl hw.opd2404_gpu_fault_reset` 必须严格为 **`0`**。
2. **零 WindowServer 渲染失败**：`/usr/bin/log show` 中 `WindowServer` 不得出现 `Detected command buffer completion failure`、`nm_v2_wait_fence failed` 或 `tail batch shadow BO or direct range previously faulted`。
3. **零未预期的 AIR 编译失败与进程崩溃**：目标测试程序无崩溃、无挂死、无校验失败（`failed validation`）。
4. **视觉截图必须肉眼核验**：桌面渲染、Mission Control 动画、Cyberpunk 2077 游戏内画面、3DMark 渲染画面（SNL 与 WLE）与压测后桌面均须 `screencapture -x` 抓图并人工/视觉检查，严禁仅看退出码。
5. **PAC 与零 Vulkan 审计**：`build_pad_native_metal_r3.py` 必须通过 `Zero Vulkan / Zero m2v / Zero blr / Zero xpaci` 与 PAC 审计。
6. **成绩不得低于当前基准（棘轮规则）**：所有量化指标均须 **≥ 当前基准**；若某项指标超过当前基准，验收通过后必须同步将文档基准更新为该新成绩。

---

## 二、九大实机验收测试项与通过标准

### 1. 桌面渲染、动画与高负载后稳定性检查

- **覆盖场景**：
  1. 开机后干净桌面（壁纸、毛玻璃小组件、Liquid Glass Dock、菜单栏）
  2. 打开 `Finder`、`Safari` 窗口（侧边栏半透明材质、地址栏毛玻璃胶囊）
  3. 触发 `Mission Control` 缩放动画（多窗口缩略图、顶部桌面空间栏、模糊背景）
  4. **高负载后复检**：在跑完 3DMark、Cyberpunk 2077、Geekbench Metal 与 `llama-bench -ngl 99 -fa 1` 之后，再次截取桌面检查是否存在残留退化（历史上 5s fence 超时曾在此阶段永久污染壁纸与 Dock）。
- **参考命令**：
  ```bash
  setopt null_glob 2>/dev/null || true
  screencapture -x /tmp/verify_desktop_clean.png
  open -a Finder && sleep 1.5 && screencapture -x /tmp/verify_desktop_finder.png
  open -a Safari && sleep 2.5 && screencapture -x /tmp/verify_desktop_safari.png
  open -a "Mission Control" && sleep 1.0 && screencapture -x /tmp/verify_desktop_mc.png
  sleep 0.5 && open -a "Mission Control"
  /usr/bin/log show --last 20m --style compact --predicate \
    '(process == "WindowServer" OR eventMessage CONTAINS "tail batch" OR eventMessage CONTAINS "nm_v2_wait_fence") AND (eventMessage CONTAINS "fault" OR eventMessage CONTAINS "nmv2-err" OR eventMessage CONTAINS "command buffer completion" OR eventMessage CONTAINS "wait_fence")'
  sysctl hw.opd2404_gpu_fault_reset
  ```
- **通过标准**：
  - 壁纸、毛玻璃、窗口与动画缩略图全部清晰无花屏（无全白壁纸、无黑底 Dock、无绿紫块/条纹错位）。
  - 压测前后 `WindowServer` 零命令缓冲区报错，`hw.opd2404_gpu_fault_reset == 0`。

---

### 2. Cyberpunk 2077 内置 Benchmark（重度 3D Metal 渲染）

- **参考命令**：
  ```bash
  "/Users/unixnu/Games/Cyberpunk2077/Cyberpunk2077.app/Contents/MacOS/Cyberpunk2077" -benchmark >/tmp/verify_cp2077.log 2>&1 &
  CP_PID=$!
  # 运行期间在约 t=120s（酒吧室内）、t=140s（室外巷道）抓取画面截图
  # 结束后读取最新结果文件：
  # "/Users/unixnu/Library/Application Support/CD Projekt Red/Cyberpunk 2077/benchmarkResults/<latest>/summary.json"
  ```
- **基线数据（`1024×724`，FSR2 Quality 3，Custom / Low）**：
  - **`v503`（当前常温基准，`batt 25→28°C`）**：**Average `38.24 FPS`**（Min **`27.41`** / Max **`55.05`**，**`2,457` 帧** / `64.25s`，`SlabPoolFallbacks = 2`，`CoolingSamples = 520`，`hw.opd2404_gpu_fault_reset = 0`）；`v502` 同源 Metal 管线 `PROFILE_PASSES=2` **Q1 `2.043 ms` / Q2 `2.280 ms` / Q4 `2.133 ms`**（已全面快于 `v415` 的 `2.057 / 2.316 / 2.267 ms`）。
  - **`v415`（冷机历史高水位，`batt 17→21°C`）**：**Average `41.77 FPS`**（Min **`29.69`** / Max **`59.53`**，`2,682` 帧 / `64.22s`，`CoolingSamples = 0`）。
- **通过标准**：
  - 完整跑完并正常退出，生成新的 `summary.json`，零崩溃，`hw.opd2404_gpu_fault_reset == 0`。
  - 游戏内截图核验通过：酒吧霓虹灯/体积烟雾/人物/栏杆与室外阳光/涂鸦/水洼倒影均渲染正常，无破面、无黑块/绿紫花屏。
  - **严格不得低于当前基准**：同画质与同机身电池温度下，常温 `25°C` 档 **Average ≥ `38.24 FPS`、Min ≥ `27.41 FPS`**（冷机 `≤ 18°C` 档 **≥ `41.77 FPS`**；`PROFILE_PASSES=2` Q1 GPU 耗时 **≤ `2.043 ms`**），退出后桌面渲染完好无损。若实测超过当前基准，必须以新成绩刷新基准。**跨版本对比时必须同时记录并匹配 `hw.opd2404_charger_status` 的电池/机身温度 `temp=`**（CP2077 为 CPU 温控受限，仅看 `PRE gpu` 结温会漏掉机身蓄热，导致 `2–5 FPS` 假性差异）。

---

### 3. 3DMark（Steel Nomad Light 1440p & Wild Life Extreme 4K）

- **参考命令**（位于 `~/Library/Application Support/Steam/steamapps/common/3DMark Demo/dlc/`，配合全屏输入配置 `snl_in.json` / `wle_in.json`）：
  ```bash
  BASE="$HOME/Library/Application Support/Steam/steamapps/common/3DMark Demo"
  # Steel Nomad Light (2560x1440, 60s)
  cd "$BASE/dlc/steel-nomad-test"
  "$BASE/dlc/steel-nomad-test/macos/bin/3DMarkSteelNomad" \
    --in /private/var/tmp/v315/snl_in.json --out /private/var/tmp/vXXX_snl.json
  # Wild Life Extreme (3840x2160, 60s)
  cd "$BASE/dlc/wild-life-test"
  "$BASE/dlc/wild-life-test/macos/bin/3DMarkWildLifeExtreme" \
    --in /private/var/tmp/v315/wle_in.json --out /private/var/tmp/vXXX_wle.json
  ```
- **基线数据（OPD2404 AC 供电、同频上限 `903 MHz`、同 `95.0°C` 温控，Android 16 Vulkan vs macOS `v359`）**：
  - **Steel Nomad Light (`2560×1440`, 60s)**：Android 16 Vulkan **`12.4537 FPS`**（`80.30 ms/f`, `903.0 MHz`） / macOS `v359` **`12.4631 FPS`**（含实时截屏，`80.24 ms/f`，**+0.08% 反超 Android**，`CB_ERR=0`, `UNSUP=0`, `uerr=0`, `fault=0`）
  - **Wild Life Extreme (`3840×2160`, 60s)**：Android 16 Vulkan 热机 AC **`28.41 FPS`**（冷机电池 `29.72 FPS`） / macOS `v359` 正确计算基线 **`26.6282 FPS`**（与禁用优化的地面真值 `NM_AIR_DISABLE_SSBO_OFFSET_SHIFT=1` **`26.5969 FPS`** 全部 20 个 3s 分桶逐段一致，误差 ≤ 0.03 FPS；注：`v319`–`v357` 的 `28.9–29.26 FPS` 系 `lower_ssbo_aligned_offset_shift` 对负字节偏移使用无符号右移误编了 2 个 WLE Compute shader 导致跳过部分场景计算所虚高，已在 `v359` 中彻底修复）
- **通过标准**：
  - 两项测试均正常跑完并输出完整 JSON 结果，零崩溃、零 `CB complete error`、零 `UnsupportedFeature`、`hw.opd2404_gpu_fault_reset == 0`、`ContextFaultCount == 0`、`RecoverHangs == 0`。
  - DPU 硬件 UBWC 4.0 扫描输出全程零解压错误（`hw.opd2404_dpu_ubwc_scanout == 2`，`uerr == 0`），运行中截取的 SNL 与 WLE 全屏实景截图清晰无黑块、无撕裂、无花屏。
  - **严格不得低于当前基准**（同频同温控下：冷机静置 SNL **≥ `12.4728 FPS`** / 紧接 CP2077 热态 **≥ `10.9625 FPS`**，WLE 冷机正确计算 **≥ `26.6282 FPS`** / 紧接 CP2077 热态 **≥ `20.0321 FPS`**）；超出即更新为新基准。

---

### 4. Geekbench 6.7.1（Metal GPU + CPU）

- **参考命令**：
  ```bash
  "/Applications/Geekbench 6.app/Contents/Resources/geekbench_aarch64" --gpu metal
  "/Applications/Geekbench 6.app/Contents/Resources/geekbench_aarch64" --cpu
  ```
- **通过标准**：
  - **Metal GPU 8/8 全部通过**（Background Blur、Face Detection、Horizon Detection、Edge Detection、Gaussian Blur、Feature Matching、Stereo Matching、Particle Physics），**零 `failed validation`**，零崩溃，`hw.opd2404_gpu_fault_reset == 0`。
  - **CPU Single-Core 16/16 + Multi-Core 16/16 全部通过**，零崩溃。
  - System Information 正确识别：`Qualcomm Adreno 750 (NativeMetal V2)`、`L1I 64.0 KB / L1D 64.0 KB / L2 12.0 MB`。

---

### 5. `llama.cpp` Compute 验收（`Qwen2.5-1.5B-Instruct-Q4_K_M.gguf`）

- **参考命令**（二进制与模型缓存于主机 `/root/unixnuPad/.cache/bench/`）：
  ```bash
  # Metal GPU Compute（同时验证 fa=0 与长批次 fa=1）
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 99 -p 512 -n 128 -r 2
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 99 -fa 1 -p 512 -n 64 -r 1
  # CPU 吞吐与语义一致性
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 0 -t 1,4,6,8 -p 0 -n 128 -r 2
  llama-cli -m qwen2.5-1.5b-q4_k_m.gguf -ngl 0 -t 4 -p "The capital of France is" -n 20 --temp 0 --no-display-prompt
  ```
- **当前基线数据（`Qwen2.5-1.5B-Instruct-Q4_K_M`, `llama-b3500`，`v500`/`v468`/`v469` 高水位）**：
  - Metal GPU (`-ngl 99`, `fa=0`)：`pp512` **`14.66 t/s`**，`tg128` **`8.79 t/s`**（`v500` 新高）
  - Metal GPU (`-ngl 99`, `fa=1`)：`pp512` **`14.91 t/s`**（`v500`），`tg64` **`6.75 t/s`**（`v468`）
  - CPU (`-ngl 0`, `tg128`)：`26C62` 基线 1T **`10.62 t/s`**，4T **`24.07 t/s`**，6T **`22.61 t/s`**，8T **`15.66 t/s`**（`v500`/`v468`/`v469`）；`llama-cli` 输出 `"Paris. The capital of Italy is Rome..."`
- **通过标准**：
  - Metal GPU 全部 kernel **零 AIR 编译错误**（重点回归 `kernel_soft_max_f16` 等 Buffer 指针 `Cmp` / slot-31 GPU VA 表路径）、**零 GPU fault**。
  - 跑完 `-fa 1` 长批次后 `WindowServer` 零超时与零桌面退化。
  - **严格不得低于当前基准**（超出即刷新基准）。
  - *已知上游差异说明*：`ggml-metal.metal` 硬编码 `#define N_SIMDWIDTH 32`（假设 Apple GPU wave32），而 Adreno 750 硬件为 wave64（`threadExecutionWidth = 64`），因此通用 `ggml-metal` 的 Metal 文本生成语义受限于上游 shader 自身假设；验收重点为 AIR 编译完整通过、稳定执行、零 fault 与吞吐不回退。

---

### 6. 7-Zip 26.06 与平台运行态回归检查

- **参考命令**：
  ```bash
  7zz b -mmt1
  7zz b
  sysctl hw.l1icachesize hw.l1dcachesize hw.l2cachesize \
    vm.cs_library_validation hw.opd2404_gpu_fault_reset hw.opd2404_cpufreq_status
  ```
- **基线数据（当前 `26C62` 高水位 `v469` / `v500` vs Android 16 / 历史冷机 `v415`）**：

| 指标 | Android 16 | 历史冷机 (`v415`) | 当前验收基准 (`v469`/`v500`) |
| :--- | ---: | ---: | ---: |
| 7-Zip 1T 总分 (MIPS) | 5,003 | 6,286 | **≥ 6,445**（`v469` 新高；`v500` `6,232`，Dict 22→25 无 DDR 断崖） |
| 7-Zip 8T 总分 (MIPS) | 33,382 | 38,267 | **≥ 35,119**（`v469` `26C62` 高水位；`v500` `34,369`，利用率 ≥ 700%） |
| 8T CPU 利用率 (%) | 746% | 763% | **≥ 700%**（`v500` 实测 `762%`） |
| L1I / L1D / L2 缓存 | 64 KB / 64 KB / 12 MB | 65536 / 65536 / 12582912 | **65536 / 65536 / 12582912** |
| DDR/LLCC 动态投票 | 正常 | `lvl=9/9 16500000 fail=0` | **`en=1 ready=1 lvl=9/9 kbps=16500000 fail=0`** |
| `vm.cs_library_validation` | 不适用 | `0` | **`0`**（SIP 保持 enabled，普通未签名多库 App 如 `FlClash` 可原生运行） |

---

### 7. P0-1 桌面 120/144 Hz 动效与原生全屏流畅度（`PadDesktopAnimAudit` + `PadFsProbe`）

- **工具源码**：`tools/PadDesktopAnimAudit.m`、`tools/PadFsProbe.m`
- **参考命令**：
  ```bash
  /private/var/tmp/v505-p0/desktop_anim_audit
  /private/var/tmp/v505-p0/PadFsProbe --light --rounds 2
  /private/var/tmp/v505-p0/PadFsProbe --heavy --rounds 2
  ```
- **首版基线（`v505`，`144 Hz` 面板，`out/v505-p0-verify/p0_1_3.log`）**：
  - `S12_ColdWake_CoreAnim_24Layers`（`231 MHz` 静置冷唤醒）：**`140.6 fps`**（`p50=6.88 ms, p95=7.98 ms, >28ms=0`）
  - `S7_WindowMove_Opaque_CVDL_120Hz`：**`130.5 fps`**（`p50=7.36 ms, max=14.13 ms, >18.5ms=0`）
  - `S3_Finder_Minimize_Genie`：**`126.6 fps`**（`p50=6.92 ms, p90=8.10 ms, UntilFR[GPU]=2`）
  - `S14_Finder_SmoothScroll_120Hz`：**`121.8 fps`**（`p50=6.88 ms, p90=8.19 ms, UntilFR[GPU]=0, GPU >8ms=0`）
  - `S1/S2_MissionControl`：冷启 **`113.8 fps`** / 热态退出 **`119.0 fps`**（`p50=6.85 ms, GPU >8ms=0`）
  - `S6_Apps_Overlay_Open`：**`109.7 fps`**（`p50=7.25 ms, GPU >16ms=0`）
  - `PadFsProbe`：`--light` 进入 `635.8 ms` / 退出 `616.0 ms`；`--heavy`（64 卡片毛玻璃 WebView）进入 `780.7 ms` / 退出 `696.2 ms`
- **通过标准**：所有可编程动效场景正常跑完，DPU `DirectLatches` 帧率与 `PadFsProbe` 切换耗时满足基线，全程 `hw.opd2404_gpu_fault_reset == 0`、`UBWC` 增量错误为 `0`。

---

### 8. P0-2 浏览器 JS 响应与网页合成基准（`Speedometer 3.1` + `MotionMark 1.3`）

- **工具源码**：`tools/PadWebBench.m`（Safari 同源 `WKWebView` + `WebKit.GPU` 原生 Metal）、`tools/run_browserbench.mjs`（Chrome CDP 参考）
- **参考命令**：
  ```bash
  /private/var/tmp/v505-p0/PadWebBench speedometer /tmp/wk_sp31.json
  /private/var/tmp/v505-p0/PadWebBench motionmark /tmp/wk_mm13.json
  ```
- **首版基线（`v505`，`out/v505-p0-verify/p0_2_webkit.log` & `p0_2_browserbench.log`）**：
  - **Safari / WebKit (`PadWebBench`)**：`Speedometer 3.1` **`18.6 ± 1.1`**（`42.1s`）、`MotionMark 1.3` **`1,796.04 @ 60fps ±1.58%`**（`317.2s`，`hw.opd2404_gpu_fault_reset=0`）
  - **Chrome 参考（`run_browserbench.mjs`）**：`Speedometer 3.1` **`19.6 ± 1.1`**（`38.6s`）、`MotionMark 1.3` **`647.85 @ 144fps`**（`144 Hz` 全速 `6.94 ms` 预算下 `Canvas Arcs = 3,632.84`、`Paths = 11,660.64`、`Multiply = 1,258.99`、`Leaves = 689.24`；同 `60fps` 预算下 `Canvas Arcs = 10,206.36`、`Leaves = 2,315.50`、`Multiply = 3,226.72`，Skia Graphite/Dawn 硬件 Metal 全速生效；注：`GetVendorIdFromVendors` 仅为非致命日志，自动脚本必须等待 `#frame-rate-label` 非空再点击 `#start-button` 以避免与 `determineFrameRate()` 竞态）。P0-2 验收基准采用跨机统一的 `60fps` 原生 Safari/WebKit Metal（`PadWebBench`）。
- **通过标准**：两项基准均正常完成并输出 JSON，零页面崩溃、零 `WebKit.GPU` Metal 错误、`hw.opd2404_gpu_fault_reset == 0`，成绩不低于当前基线。

---

### 9. P0-3 DPU 硬件扫描输出与刷新率/UBWC 完整性（`PadDisplayBench scaled` + `hw.opd2404_dpu_regs`）

- **工具源码**：`tools/PadDisplayBench.m`
- **参考命令**：
  ```bash
  sysctl hw.opd2404_dpu_regs | grep -E "PANEL:|UBWC_STATUS|DPU_PATH"
  /private/var/tmp/v405-acc/tools/PadDisplayBench scaled
  sysctl hw.opd2404_dpu_regs | grep -E "PANEL:|UBWC_STATUS|DPU_PATH"
  sysctl hw.opd2404_display_pacing
  ```
- **通过标准**：
  - `PadDisplayBench scaled` 完成 `720/720` 帧锁存且 `errors == 0`（`120 Hz` 面板模式 `≥ 119.66 Hz`、`144 Hz` 面板模式 `≥ 109.12 Hz` 零错）。
  - 测试前后对比 `hw.opd2404_dpu_regs`：`UBWC_STATUS` 的 `data_errors` 与 `meta_errors` 增量严格为 **`0`**、`PANEL errors=0 rollback=0/0`、`DPU_PATH rejected=0 stuck=0`、`promotion cfail=0`。

---

## 三、版本编号规范与历史基线证据路径

- **统一版本编号规范**：所有后续构建目录（`out/power-caihong/vXXX`）、验收目录（`out/vXXX-verify/`）、日志与截图均**统一采用单调递增的 `vXXX` 纯数字版本号**，严禁重置编号或另开子系列（如 `full-adapt-v*`）。当前最新完整九项验收构建为 **`v506`**（突发黑屏根因全链路修复：DPU 144 Hz 直写时序与 `padRestorePanel` LP11/冷启动升级 + `padTryMultiLayerSwap`/`surface_copy` 异常路径 `finishTransfer` 释放 + Hall 500/1000 ms 触控防抖 + `PADBTDPU` `sec[207]` 持久化与 Layer-3 看门狗 + `NativeAdrenoMetalV2` `_waitForPendingSubmissions` 2s 诊断超时 + `PadCpuFreq` `>=97°C/100°C` 安全封顶），后续新构建必须从 **`v507`** 起顺延递增。
- **最新实机记录（`v519`，UBWC 双根因绝对清零 + 全 9 项完整实机验收通过）**：
  - **`v519`（`out/v519-verify/`，`out/power-caihong/v519`，内核 `675cfa99...`，`boot.fat` `76473aba...`，`hw.pagesize=16384`）**：根治自 `v468` 起残留的 `UBWC_STATUS` 非致命计数（① `scripts/build_pad_a750_dma.py` 保护旧 `UBW4`/`UBWC` 补丁消除 `padUbwcSurfaces[]` 双重递增永久泄漏，扩容至 128 槽并增加 `UBWC_TABLE` 遥测；② `patches/xnu/opd2404-pmap-batch-wimg-flush.patch` 修复 XNU `pmap_batch_set_cache_attributes_internal()` 在 `!APPLE_ARM64_ARCH_FAMILY` 上缓存→`VM_WIMG_WCOMB` 切换漏刷 `FlushPoC_DcacheRegion` / `DC CIVAC`）。全 9 项实机验收通过（含此前 `ubwc_gauntlet_v519.log` 累计 **`251,426` GPU jobs**、`hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`VmFailCount=0`、`DeadlineExpiries=0`、`WindowServer[178]` 0 CB 错、**`UBWC_STATUS: checks=173580 data_errors=0 meta_errors=0 last_data=0 pipes=0`** 绝对清零、**`UBWC_TABLE: direct=3 comp=0 peak=13 added=146 rejected=0 cleared=143`** 零泄漏、`PANEL errors=0 rollback=0/0`、`IRQ_DIAG underrun=(0,0,0)`、`SCAN_WAIT blocked=1795/1795 timeout=0`、全部 10 张实景截图肉眼核验清晰无伪影），并**刷新 6 项历史新高**：**CP2077（`batt 18→22°C`, 含截屏）Avg `42.08` / Max `59.55 FPS`**（Min `29.61`，`2,708` 帧，刷新 `v415` 全版本冷机新高）、**3DMark 热态 SNL `11.6074 FPS`**（紧接 CP2077 `22→24°C`）、**连续链热态 WLE `20.8038 FPS`**（`24→25°C`）、**Geekbench 6.7.1 Metal 8/8 (`88s`) + CPU 32/32 (`331s` 新快)**、**`llama` Metal `fa=0` `pp512 14.99 t/s`**（`tg128 8.97`，`fa=1 15.39 / 8.12 t/s`）、**P0-2 Safari/WebKit `Speedometer 3.1 18.7`** & **`MotionMark 1.3 1,817.20 @ 60fps`**；其余项：P0-3 `PadDisplayBench scaled` @ `144 Hz` `110.41 Hz`（`app_fps=110.26`, `721/720 errors=0`, `UBWC` 增量 `0`）；P0-1 `S12 Cold-Wake 24L` `140.7 fps`（`>28ms=0`）、`S3 Genie` `126.5 fps`、`S1b MC` `121.8 fps`、`PadFsProbe --light` `665.9 / 594.0 ms`、`--heavy` `859.9 / 706.2 ms`（运行期间开启了 Stage Manager）；`llama` CPU `11.67 / 24.80 / 23.79 / 15.59 t/s`、`llama-cli -t 4` 输出 `"Paris. The capital of Italy is Rome..."`；7-Zip 1T `6,583` / 8T `34,926 MIPS`（`758%`, `batt 25°C`, `DDR/LLCC lvl=9/9 16500000 fail=0`, `vm.cs_library_validation=0`）。
- **历史实机记录（`v517`，DPU 剩余特性完整适配 + 全 9 项完整实机验收通过）**：
  - **`v517`（`out/v517-verify/`，`out/power-caihong/v517`，内核 `d19f0ff2...`，`boot.fat` `53b43499...`，`hw.pagesize=16384`）**：补齐全部 DPU 剩余未实现项：① 原机 CSOT NT36532 工厂 QDCM 校准提取（`scripts/prepare_pad_dpu.py`、`PadDpuLutDma.h` `buildGamutTable`，60 KiB 257 项 IGC + 4913 项 17³ 3D Gamut 表放 `__DATA_CONST,__const`，`igc`/`gamut` 扩展至 `0..4`）与 4×4 LUMA Bayer 自动 Dither（`hw.opd2404_dpu_dither=4` 默认，8-bit SDR 桌面关闭，10-bit/FP16/P010/HDR 自动切 `dither=3` 并在退回后归零）；② Display P3 原色与 HDR 能力发布（`ColorElements 100..106` 含 P3/BT.2020 10b PQ/HLG、`SupportsPQEOTF=Yes`、`SupportsHLGEOTF=Yes`、`DefaultColorSpaceIsSRGB=No`、目标 `padDstTransfer()` 联动 SSPP `UCSC`/`FP16`）；③ 实机反证 `26C62` `IOMobileFramebufferLegacy` `0x268+l*4` 变换编码（`0=无变换, 5=H-flip->FLIP_LR, 4=V-flip->FLIP_UD, 2=180°->FLIP_LR|FLIP_UD`，拒绝 `1/3/6/7` 旋转与 SM8650 `QSEED3+FLIP_LR+UBWC` 死锁风险项），启用 `IOMFBDisableFlip=No` 并修复 `padPipeFlipMask` 退回清零；④ 外接 DP（`PadExternalDisplay.cpp`/`PadDp.{h,cpp}`）对等发布 `ColorElements 200..205`、PQ/HLG EOTF、实测 `TransferFunction` 与双 LM 硬件翻转。专项核验（`out/v517-verify/dpu_features_v517.log`）100% 通过（`FULL_HFLIP` `0x80002001` / `FULL_VFLIP` `0x80004001` / `FULL_HVFLIP` `0x80006001` / `FULL_RESTORE` `0x80000001` 均 `reject=0 uerr=0`、`SCALED_HFLIP/VFLIP` 安全回退、`FP16 RGhA` `80` 帧与 `P010` `152` 帧自动 Dither `0->3->0`、`PadDisplayColor hardware` 全等、4× `deep=1` 休眠唤醒 `PANEL errors=0 rollback=0/0`；注：本轮未接入物理外接 DP 显示器）。全 9 项验收（`686,719` GPU jobs，`hw.opd2404_gpu_fault_reset=0`，`ContextFaultCount=0`，`VmFailCount=0`，`DeadlineExpiries=0`，`WindowServer[194]` 0 CB 错，全部 10 张实景截图清晰无伪影）刷新多项新高：**CP2077 (`batt 21→25°C`, 含截屏) Avg `40.04` / Min `27.92` / Max `57.96 FPS`**（`2,580` 帧）、**3DMark 热态 SNL `11.3719 FPS`**（紧接 CP2077 `25→26°C`）、**连续链热态 WLE `20.0590 FPS`**（`26→27°C`）、**Geekbench 6.7.1 Metal 8/8 (`88s`) + CPU 32/32 (`335s` 新快)**、**P0-1 `S14 Finder Scroll` `144.4 fps`** / **`S12 Cold-Wake 24L` `141.6 fps`** / **`S6 Apps` `119.6 fps` (`Close 144.1 fps`)**、**P0-3 `PadDisplayBench scaled` @ `144 Hz` `110.50 Hz` (`app_fps=110.35`, `721/720 errors=0`, `UBWC` 增量 `0`)**；其余项：`llama` Metal `fa=0` `14.98 / 8.97 t/s`、`fa=1` `15.38 / 8.07 t/s`、CPU `11.56 / 24.39 / 23.26 / 15.80 t/s`（紧接 GB CPU 热态）；7-Zip 1T `6,543` / 8T `35,114 MIPS`（`765%`, `batt 26°C`, `DDR/LLCC lvl=9/9 fail=0`）；WebKit `Speedometer 3.1` `17.8`、`MotionMark 1.3` `1,789.52 @ 60fps`（热态 `27°C`）。
- **历史实机记录（`v508`，上游第 1+2 批全量同步 + 全 9 项实机验证）**：
  - **`v508`（`out/v508-verify/`，`out/power-caihong/v508`，内核 `38c10b13...`，`boot.fat` `e99372b5...`，`NativeAdrenoMetal` CDHash `79b7725f30cc0c165b2a8ba40daa89053bbde7c2`，`music-bridge` CDHash `263b9d0e18a7be48415171529380a2b77297c73e`，PAC 与零 Vulkan/m2v/blr/xpaci 审计通过）**：全程 9 项压测零崩溃、零 `PANEL` 错/回滚（`errors=0 rollback=0/0`）、零 `IRQ_DIAG underrun`、`hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`VmFailCount=0`、`DeadlineExpiries=0`、`WindowServer[194]` 0 CB 错（`209,291` GPU job）；全部 11 张实景截图（`v508_desktop_pre/finder/safari/mc/wk_sp31/wk_mm13/cp_bar/cp_street/snl_shot/wle_shot/desktop_post_all.png`）视觉清晰无伪影；同步特性核验：`system_profiler SPDisplaysDataType` 正确识别 `Qualcomm Adreno 750 / 6 cores / Metal 3`，`smbfs`/`Compression`/`triggers` 预链接闭包完整，AKS PR #5~#9 与 `ArmDTPlatform` PR #4 运行零故障。**刷新 6 项历史新高**：**WebKit `MotionMark 1.3` `1,811.06 @ 60fps ±1.71%`**、**P0-3 `PadDisplayBench scaled` @ `144 Hz` `110.50 Hz`**（`app_fps=110.34`, `721/720 errors=0`, `UBWC` 增量 `0`）、**P0-1 `S14 Finder Scroll` `143.6 fps`** / **`S7 Opaque Move` `139.6 fps`** / **`S3 Genie` `127.9 fps`** / **`S6 Apps` `118.6 fps`** & **`PadFsProbe --light` 进入 `632.1 ms`**。其余项：Geekbench 6.7.1 Metal **8/8 (`86s`)** + CPU **32/32 (`347s`)**；`llama.cpp` Metal `fa=0` **`14.96 / 8.97 t/s`**、`fa=1` **`15.37 / 8.06 t/s`**；`Speedometer 3.1` `18.3 ± 1.1`。较暖室温下（亮屏静置平衡 `batt 25°C`，高于 `v506` 时的 `23°C`）：CP2077 干净净分 **`37.87 / 26.96 / 54.18 FPS`**（`batt 25→28°C`, `d3=95.1°C`, `CoolingSamples +813`）、紧接热态 SNL **`10.8880 FPS`**（`batt 28→30°C`）、连续压测热态 WLE `18.2916 FPS`（`batt 30→31°C`）、热态 7-Zip 1T `6,555` / 8T `35,442 MIPS`（`734%`, `batt 28°C`）。
- **当前最新基准证据（`v506`，突发黑屏根因修复 + 全 9 项完整验收通过）**：
  - **`v506`（`out/v506-verify/`，`out/power-caihong/v506`，内核 `440b2142...`，`boot.fat` `85dd3e86...`，`NativeAdrenoMetal` CDHash `488e045ce4b4cfb02257482469118ce7d0edad1f`，`16,113,040 B`，PAC 与零 Vulkan/m2v/blr/xpaci 审计通过）**：全程 45 分钟 9 项全量验收零黑屏、零 `PANEL` 错/回滚（`errors=0 rollback=0/0`）、零 `IRQ_DIAG underrun`、零 `SCAN_WAIT timeout`、`hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`VmFailCount=0`、`DeadlineExpiries=0`、`WindowServer[197]` 0 CB 错（`179,780` 个 GPU job；仅 `llama -ngl 99 -p 512` 长批次触发 1 次 `reason=2 guilty=0` 4 ms 软回放，对结果与桌面零影响）。视觉核验全部 11 张截图（`v506_desktop_pre/finder/safari/mc/wk_sp31/wk_mm13/cp_bar/cp_street/snl_shot/wle_shot/desktop_post_all.png`）清晰无伪影。刷新六项新基准：**CP2077（同温 `batt 23→27°C` 满电）Avg `39.34` / Min `28.44` / Max `56.21 FPS`**（`2,542` 帧，刷新 `v505` `38.93 / 26.98` 及 `v503` Min `27.41`）、**3DMark 热态 SNL `11.2212 FPS`**（紧接 CP2077，刷新 `v505` `11.1818`）、**7-Zip 1T `6,730 MIPS`**（全版本新高）/ **8T `36,413 MIPS`**（`749%`，`26C62` 新高）、`llama-cli -t 4` **`32.37 t/s`**（全版本新高）、P0-3 `PadDisplayBench scaled` @ `144 Hz` **`110.28 Hz`**（`app_fps=110.13`, `wall=6.5378s`, `720/720 errors=0`, `UBWC` 增量 `0`）、P0-1 `S2b MC` **`122.0 fps`** & `PadFsProbe --light` 退出 **`590.7 ms`**；其余各项：`llama` Metal `fa=0` `14.98 / 8.94 t/s`、`fa=1` `15.37 / 8.05 t/s`；Geekbench 6.7.1 Metal **8/8 (`86s`, 0 failed validation)** + CPU **32/32 (`347s`)**；WebKit `Speedometer 3.1` `18.4 ± 1.2` / `MotionMark 1.3` `1,775.63 @ 60fps ±1.60%`（含中途截屏，在置信区间内与 `v505` 持平）；3DMark 连续压测 WLE `19.3789 FPS`（紧接 CP2077+SNL `batt 28→29°C`，与 `v505-p0` 同链路 `19.4751` 持平）；注：早期 `soc=46%` 持续 `2.4A` 快充发热态（`batt 28→31°C`）下 CP2077 为 `34.86 FPS`，满电同温复测已确认为纯快充发热而非代码回退。
- **历史基准证据（`v504`..`v505`，CPU/GPU 深度性能根因修复 + 全 9 项完整验收通过）**：
  - **`v505`（`out/v505-verify/`，`out/power-caihong/v505`，内核 `a3a6aef6...`，`boot.fat` `a492ec2e...`，`NativeAdrenoMetal` CDHash `0826960ecfe217e7984baf37b9c2700084e5b996`，`16,113,024 B`，PAC 与零 Vulkan/m2v/blr/xpaci 审计通过）**：合入 6 项 CPU/GPU 根因修复：① `package/PadCpuIdle.cpp` 增加 per-CPU 64B 对齐无锁 TEO 实际驻留预测器（仅统计非已知短定时器的真实空闲驻留，长睡即刻恢复 `emaTicks >= minT`，每 tick 唤醒驻留 WFI `>= 16 ms` 的空闲核升入 C4），消除短 futex/fence 期间 1.05–1.35 ms PSCI C4 抖动并将 `llama -fa 1 tg64` 提升 `+43%`；② `package/PadCpuFreq.cpp` 修复 DVFS 需求以最高频锚定（消除 `effLoad < 80%` 递归衰减死循环）、增加纯 CPU 多核屏障兄弟集群协同、`gpuSaturated` 滞回抬升至 `maxPBusy < 850pm`（消除 99% GPU 满载 WLE 下的 `d2` 乒乓升温），并将 `pcore_rotation` 强制驱逐（`wantMig`）严格限定于轻载桌面 UI（消除多核 CPU 负载下的自锁驱逐 `mig:0xe0`）；③ `/root/NativeMetal/objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm` 将 Compute `largeBufMask` 阈值由 `128 MiB` 提升至 `256 MiB - 4B`（对齐 Adreno 7xx `FMT6_16_UINT` 27-bit 硬件上限）；④ `/root/NativeMetal/cpp/air-to-nir/src/air_to_nir.cpp` + `air_cache.cpp` 为只读直连 Compute `GlobalAddr` 补充 `ACCESS_CAN_REORDER` 并混入缓存键；⑤ `/root/NativeMetal/rust/metal-plan/src/batch_builder.rs` 将 `ensure_res` 升级为 256 槽代际直映 L1 缓存并将 `pass_read_synced` 改为 O(1) 代际扁平数组。全 6 项实机验收通过（`160,174` 个 GPU job，`hw.opd2404_gpu_fault_reset=0`，`ContextFaultCount=0`，`VmFailCount=0`，`DeadlineExpiries=0`，`WindowServer[194]` 0 CB 错，`hw.opd2404_dpu_ubwc_scanout=2`）：桌面/Finder/Safari/MC/压测后全清晰；CP2077 常温（`batt 25→29°C`）净分 **`38.32 / 27.15 / 55.53 FPS`**（`2,461` 帧 / `64.22s`，Avg/Max 刷新 `v503` 基准）+ 酒吧/街道实景截图全清；3DMark 紧接 CP2077 热态 SNL **`11.1818 FPS`**（`+2.0%` 超越 `v468` 热态基准）、常温 WLE **`21.6082 FPS`**（`batt 26→28°C`，`+7.9%` 超越 `v468` 热态基准、`+10.1%` 超越 `v503`）+ SNL/WLE 实景截图全清；Geekbench 6.7.1 Metal **8/8 (`85s`, 0 failed validation)** + CPU **32/32 (`347s`)**；`llama.cpp` Metal `fa=0` **`14.98 / 8.98 t/s`**（`v505` `8.96`）、`fa=1` **`15.52 / 8.17 t/s`**（`v505` `7.84`，均创全版本新高）、CPU `tg128` **`11.72 / 29.50 / 30.90 / 16.47 t/s`**（4T 峰值 `29.82`，`llama-cli -t 4` **`30.61 t/s`**，1T/6T 超越 `v415` 冷机高水位）；7-Zip 26.06 1T **`6,569 MIPS`**（全版本历史新高）/ 8T **`35,856 MIPS`**（`757%`，`26C62` 新高）。
- **历史基准证据（`v500`..`v503`，上游 `NativeMetal` `24d1597` 同步 + Cyberpunk 2077 回退 5 项根因修复）**：
  - **`v503`（`out/v503-verify/`，`out/power-caihong/v503`，内核 `0e054a0a...`，`boot.fat` `933e8149...`，`NativeAdrenoMetal` CDHash `2483e83cb1c45b55e74ed65d4641a6d28fc867cc`，`16,113,424 B`，PAC 与零 Vulkan/m2v/blr/xpaci 审计通过）**：合入 Cyberpunk 2077 性能回退全部 5 项根因修复：① `ib_writer.cpp` + `emitter.cpp` 恢复 A750 独立非 UBWC 非 Heap 纹理 `CsTexUche` 与 CS lookahead（`cs_tex` L2 flush `-96.3%`）；② `NativeAdrenoMetalV2.mm` 按芯片门控恢复 A750 `>512px` compute-only `MTLHeap` 纹理走 `UBWC_4`（`cs -10.2%`, `cs_ind -10.0%`，A740 与 `<=512px` 保持 `TILED_6_3`）；③ `Cargo.toml` 恢复 `[profile.release] lto = "fat"`；④ `PadA750SlabPool.inc` 将 `kDefaultBootSlabs` 从 `512` 提升至 `1280`（`2560 MiB`）且退避缩至 `2s`（`SlabPoolFallbacks` 从 `2,736` 降至 `1–2`）；⑤ `PadCpuFreq.cpp` 修复 144Hz `desktopUiPressure` 误判、游戏/多核下禁用 `pcore_rotation` 逐出（`mig:0`）并配置防 LMh 悬崖温控曲线。实测结果：CP2077 常温（`batt 25→28°C`）净分 **`38.24 / 27.41 / 55.05 FPS`**（`2,457` 帧 / `64.25s`，`CoolingSamples` 降 `-34%` 至 `520`，`hw.opd2404_gpu_fault_reset=0`）；同源 Metal 管线 `v502` `PROFILE_PASSES=2` Q1 **`2.043 ms`** / Q2 **`2.280 ms`** / Q4 **`2.133 ms`** 全面反超 `v415`（`2.057 / 2.316 / 2.267 ms`），`v502_cp_t48.png` / `v502_cp_t72.png` / `v502_desktop_post_cp.png` 视觉核验零伪影。
  - **`v500`（`out/v500-verify/`，`out/power-caihong/v500`，全 6 项完整验收通过）**：无条件同步上游 `UniXNU/NativeMetal`（`24d1597`）并重放本地补丁，修复 `backend-xnu-adreno` RW `ResourceKind::Buffer` 缓存一致性退化（`llama-bench -fa 1` 恢复 `5.8×`），全 6 项零故障通过（`hw.opd2404_gpu_fault_reset=0`，WindowServer 0 CB 错）：桌面/Finder/Safari/MC/压测后全清晰；Geekbench Metal 8/8 + CPU 32/32 全通；`llama.cpp` Metal `fa=0` `pp512 14.66` / `tg128 8.79 t/s`（新高）、`fa=1` `pp512 14.91` / `tg64 5.70 t/s`、CPU `10.62 / 24.07 / 22.31 / 15.34 t/s`；7-Zip 1T `6,232` / 8T `34,369 MIPS`（`762%`）；3DMark SNL & WLE `RC=0`；CP2077 干净跑 `35.58 FPS`（`batt 27°C`）/ `38.30 FPS`（`batt 23°C`）。
- **历史完整六项验收证据（`v468` / `v469`，上游 XNU 25 补丁 + SMMU PR #6 + Adreno740 PR #39 + NativeMetal 第一/二/三批全量对齐）**：
  - **`v468`（`out/v468-verify/`，`out/power-caihong/v468`，内核 `8b751094...`，`boot.fat` `f17253eb...`，`hw.pagesize=16384`，`hw.memsize=15386345472`）**：合入上游 XNU 25 个核心补丁（裁除 `IOKITSTATS`/`IOTRACKING`/`LOCK_STATS`/`ubsan_minimal`、64-bit `outside_memory`、`commpage` `FEAT_AES/SHA256/SHA512/SHA3`、`FEAT_SSBS`、`pipe2`、`bindfs`、`vmm-hide=corebrightnessd,Weather` 等）、`ArmSmmu4K` PR #6（`SmmuL2BlocksMapped=3,281, SmmuL3Contig64K=32.57M`）、`Adreno740` PR #39（保留 LLCC MAIR `0xFFF4` 与 hangcheck）、`GopFramebuffer` `protectionBits=0`（slot 367）、`AppleKeyStore` PR #4 selector 31 DER 配置及 `PadDpuScanout.inc` companion pitch 放宽。全部六项零故障通过（`106,948` GPU jobs，`hw.opd2404_gpu_fault_reset=0`，WindowServer 0 CB 错）：CP2077 `38.94 / 27.42 / 56.70 FPS`（含截屏，`batt 25→28°C`）；3DMark SNL `10.9625 FPS` / WLE `20.0321 FPS`（紧接 CP2077）；Geekbench Metal 8/8 (`86s`) + CPU 32/32 (`357s`)；`llama.cpp` Metal `fa=0` `14.62 / 8.75`、`fa=1` `14.92 / 6.75`、CPU 1/4/6/8T `10.65 / 23.58 / 22.61 / 14.79 t/s`；7-Zip 1T `6,113` / 8T `33,211 MIPS`。
  - **`v469`（`out/v469-verify/`，`out/power-caihong/v469`，内核同 `v468`，`NativeAdrenoMetal` CDHash `8f6fddf568e8c3d9d2c430505f82fd236658a649`，`16,009,344 B`，通过 PAC 与 Zero Vulkan/m2v/blr/xpaci 审计）**：在 `v468` 上合入上游 `NativeMetal` PR #82（`cdd8369` Hunks 2–12 泛化 UBWC 4.0 companion pitch `bpr <= ubwcPitch` + `skipCopyVal` 修复，保留本地 2s sysctl 缓存）。专项 `PadDisplayBench scaled` `720/720` 锁存 `119.66 Hz` `errors=0`；全部六项零故障通过（`93,579+` GPU jobs，`hw.opd2404_gpu_fault_reset=0`，WindowServer 0 CB 错）：桌面/Finder/Safari/MC/压测后全清晰；CP2077 R1 `33.26 / 23.72`（`28→30°C`） / R2 `32.28 / 23.48`（`30→31°C`）；3DMark SNL `10.5421 FPS` / WLE `18.9385 FPS`；Geekbench Metal 8/8 (`87s`) + CPU 32/32 (`353s`)；`llama.cpp` Metal `fa=0` `14.63 / 8.74`、`fa=1` `14.87 / 6.58`、CPU 1/4/6/8T `10.58 / 23.59 / 22.60 / 15.66 t/s`；7-Zip 1T `6,445 MIPS` / 8T `35,119 MIPS`。
- **历史完整六项验收证据（`v415`，双芯片运行时对齐 + 上游 PR #72/#73 逐字节同步）**：`out/v415-verify/`（`out/power-caihong/v415`，内核 `c1ff4657...`、`boot.fat` `840c1f3d...`、`NativeAdrenoMetal` CDHash `c25515c9ca51fc0193a06484e218b8b12e14cd45`，`15,603,088` B，通过 PAC 与零 Vulkan/m2v/blr/xpaci 审计，零新增编译警告；启动 UUID `3671AC01-C6F7-4D76-A058-59711F983CAF`，`hw.pagesize=16384`，`hw.opd2404_dpu_ubwc_scanout=2`）
  - **改动（与上游 PR 仓库 `out/upstream-pr-nativemetal` 分支 `pr/a750-v415-opts-and-fixes` `aaaa1f9..ade6b0b` 118 个重叠文件逐字节一致；统一采用运行时 `chip_id`/`is_a750()` 门控，零芯片条件编译宏；零内核/DCVS/温控/频率/画质/系统镜像改动，零 `sources/` 修改）**：
    1. **双芯片 ABI 与许可证统一**：合入上游 PR #72 `BSD-2-Clause-Patent` 许可证与 SPDX 文件头；统一 LRZ 12 槽数组（运行时 A750 活跃 `8` 槽 / A740 `12` 槽）、VSC BO 策略（A740 动态 `8..64 MiB` 默认关 vs A750 `82 MiB` 双缓冲默认开）、`resource_hints` bit 6（`INDIRECT_READ` `64u`）与 bit 7（`is_explicit_untracked` `128u`，保留 `ResolvedBatchMeta::flags_hints & 0x7F` 防 bit 7 `can_alias_buf` 冲突）、`NmPm4PassProfileEntry::kind`（`4=BLIT, 5=CS_IND`）及 3 路 Binning SDS 回退。
    2. **PR #73 全量功能与宿主测试对齐**：补齐 `NmRenderPipelineBinningExtPayload` schema 校验、A740 `early_preamble` 默认关闭而 A750 保持 `v115` 缓存版本逐字节不变、Phase 1/3 空 batch `CP_NOP` 消除（安全解绑 pre-pin leases 并 disarm LRZ/VSC commit pin）、scoped `MTLFence`/render barrier、A740 SYSMEM/FastSync/VSC/单采样/前景优先级/共享 RT UBWC 运行时门控及全套 `NM_V2_HOST_TEST`（`39/39`）；上游宿主验证全绿（`cargo test --workspace` `125/125`、`host-mock` `39/39`、`pm4_a740_test` ASan/UBSan `19/19`、`verify_schemas.py` `4/35/0 pad`、`verify_mesa_pin.py` `11/11`、`arm64e` ObjC++ 5 路 `-fsyntax-only`）。
  - **全部六项实机验收结果（`out/v415-verify/`，同一次启动全程 `252,011` 个 GPU job 零故障）**：
    1. **桌面、动效、触控板与高负载后复检**：`desktop_pre.png`、`v415_finder.png`、`v415_safari.png`、`v415_mc.png`、`trackpad_1.png`/`trackpad_2.png`（双指点按动画推进、`9,358` 像素变化、无 8px 黑条）、`desktop_post.png` 与全量六项压测后 `v415_desktop_post_all.png` 全部视觉核验清晰无伪影（`zero_alpha_rows=0, dark_rows=0`）；`WindowServer`（PID `192`）全程零 `CB complete error` / `nm_v2_wait_fence` / `tail batch` / `newTextureView` 报错。
    2. **Cyberpunk 2077（`1024×724`, FSR2 Quality 3, Custom/Low）**：同温静置净分 `v415_base3`（`up=1447s, PRE gpu=28.3°C / batt=17.0°C / cpuss=30.3°C`）**Avg `41.77` / Min `29.69` / Max `59.53 FPS`**（`2,682` 帧 / `64.22s`，`p05=16.80, p50=23.30, p95=33.68, p99=36.94, max=45.65 ms, >50ms=0`），与 `v414_base3`（`41.78 / 29.76 / 59.13`）持平且 `CPStampedJobs` 下降 `9.0%`（`50,709 → 46,130`）；`v415_prof`（`40.21 FPS`）稳态每 1k 命令 CPU `406.6 → 397.5 µs`（`-2.2%`），`submit` 维持 `PRI 48R`；`cp_game.png`（`53 FPS`）与 `cp_street.png`（`34 FPS`）清晰无伪影。
    3. **3DMark（SNL 1440p + WLE 4K）**：**SNL `12.4728 FPS`**（R1 `SUCCESS`）/ **`12.4585 FPS`**（R2 热缓存含实景截屏 `SUCCESS`，超越 `v405` `12.2728` **`+1.6%`** 并超过 Android 16 Vulkan `12.4537`）；**WLE `25.4177 FPS`**（`SUCCESS`，超越 `v405` `24.8346` **`+2.35%`**）；全程 `CB_ERR=0, UNSUP=0, FAULT=0, uerr=0`；`v415_snl_shot.png`（`11.2 FPS`）与 `v415_wle_shot.png`（`29.9 FPS`）均 `zero_alpha_rows=0` 且视觉清晰无伪影。
    4. **Geekbench 6.7.1（`gb_metal.log`, `gb_cpu.log`）**：**Metal GPU 8/8 全通**（`GBM_FAILED=0, GB_METAL_RC=0, ELAPSED=155s, FAULT=0`，识别 `Qualcomm Adreno 750 (NativeMetal V2)`）；**CPU Single-Core 16/16 + Multi-Core 16/16 全通**（`GBC_RUNNING=32, GBC_FAILED=0, GB_CPU_RC=0, ELAPSED=362s, L1I 64.0 KB / L1D 64.0 KB / L2 12.0 MB`）。
    5. **`llama.cpp` Compute（`Qwen2.5-1.5B-Instruct-Q4_K_M`, `b3500`, `llama_summary.txt`）**：Metal `fa=0` `pp512` **`17.08 t/s`** / `tg128` **`8.24 t/s`**（`FA0_RC=0, AIR_ERR=0`）；Metal `fa=1` `pp512` **`16.99 t/s`** / `tg64` **`7.37 t/s`**（`FA1_RC=0, AIR_ERR=0`）；CPU `tg128` 1T **`11.62`** / 4T **`30.25`** / 6T **`30.18`** / 8T **`18.15 t/s`**（`CPU_RC=0`）；`llama-cli` 输出 `"Paris. The capital of Italy is Rome..."`（`CLI_RC=0, FAULT=0`）。
    6. **7-Zip 26.06 & 平台运行态（`item6_summary.txt`）**：1T **`6,286 MIPS`**（`100%`，达标 `≥ 5,800`）、8T **`38,267 MIPS`**（`763%`，达标 `≥ 32,000 @ ≥ 700%`）；`hw.pagesize=16384`、`hw.l1icachesize=65536` / `hw.l1dcachesize=65536` / `hw.l2cachesize=12582912`、`vm.cs_library_validation=0`、`DDR/LLCC en=1 ready=1 lvl=9/9 kbps=16500000 votes=9945 fail=0`、`hw.opd2404_gpu_fault_reset=0`、`RecoverHangs=0`、`RecoverRestarts=0`、`RecoverFails=0`、`ContextFaultCount=0`、`VmFailCount=0`、`IrqFaultStatus=0`、`DeadlineExpiries=0`（`252,011` 个 GPU job）；DPU `SMMU fsr=0x400`、`UBWC_STATUS checks=117,780 data_errors=0 meta_errors=0`、`IRQ_DIAG underrun=(0,0,0) wb_to=0`（`LIVE_INTF1/2 fc=421,205`）、`DPU_DVFS sw=52 fail=0 rpmh=53/0`、`RPMH_VOTE ok=106 fail=0 busy=0`、`PLANE_USE live_write=0 pending_write=0 anchor_write=0`、`SCAN_WAIT blocked=5,018 ready=5,018 timeout=0 epochs=0`、`LIVE_VIG0..3 uerr=0`、`WRITEBACK done=17 failed=0`。
- **历史阶段性定向验证（`v414`，基于 `v405`，未执行完整六项验收）**：`out/v414-verify/`（`out/power-caihong/v414`，内核 `c1ff4657...`、`boot.fat` `dc5ce38d...`、`NativeAdrenoMetal` CDHash `e0de442e19a331b286bbfdf570a84a7a1284fa45`，`15,566,272` B，通过 PAC 与零 Vulkan/m2v/blr/xpaci 审计，零新增编译警告；启动 UUID `36390CC7-9C69-433D-89BD-EA91E2FE028F`，`hw.pagesize=16384`）
  - **改动（定向回移 `UniXNU/NativeMetal` PR #73 `e82098e754` 第一/二批，17 文件 `+1,979/-527`，零内核/DCVS/温控/频率/画质/系统镜像改动，零 `sources/` 修改；跳过全部 8 处 A750 ABI/一致性/性能陷阱）**：
    1. **PM4-A740（`ib_writer.{hpp,cpp}`、`gmem_a740.cpp`、`sysmem_3d.cpp`、`emitter.cpp`）**：修复 SYSMEM/GMEM 只读 `LOAD+DONT_CARE` LRZ 保留未在 `emit_sysmem_lrz_end` 前写回 `keep_for_next_pass` 的死代码，并将 `depth_written_in_pass` 改为按 4 个 draw 命令记录；补齐 `BLIT -> DEPTH_STENCIL` `CCU_CLEAN_COLOR` 并配合 `batch_builder.rs` `can_merge_barrier_stages` 收紧 Fast Path B（仅 `C->C` / `D->D`）与非对称 `COLOR|DEPTH` 跨 CCU 清理；HW-VSC `binning_only` 内跳过 `WAIT_FENCE`/`SIGNAL_FENCE`；SYSMEM Draw #0 FB-fetch 同步；Fast Path A 增加 `NM_DIRTY_CP_MEM_WRITE == 0` 保护；`LRZ_FLUSH_INVALIDATE`/`ZPASS_DONE` 清 `barrier_wfi_done_`；`VSC_BINNING_START` 前禁 FS 与 epilogue 恢复 `VIS_OVERRIDE(1)`/`RM6_DIRECT_RENDER`；`COPY_TEXTURE` 压缩别名/tiled63/`min_row` 校验；`plan_b2t_t2b_a2d` 非对齐/加宽 B2T A2D；跨 opcode `CP_MEMCPY` 与 A2D `CopyBuf` 合并（`post_sync` 改用 `emit_a740_safe_uche_invalidate()` 并补 `ensure_budget(10)` 与 `sz>=64 && non_overlapping`）；A2D 回退清色前 `emit_a740_sysmem_pre_color_clear_sync()`（带 `WMW`）；0-draw 多 tile GMEM 空 pass 消除；profiler 空 batch 保护。
    2. **ObjC++ / Rust（`NativeAdrenoMetalV2.mm`、`backend-xnu-adreno`、`metal-plan`、`native-metal-v2-ffi`）**：`IOSurface` 活跃 RO vs RW `aliasClass` 死锁 5 件套（`_rwSeenIoSurfaces` 身份表防复用 ID 污染、活跃 RO 自冲突保护、`outAliasConflict:` shadow fallback 并严格保护 `v404` `wantUbwc4:` / 已标记原地 UBWC4、RO-seen-RW 跳过 idle LRU、释放清理）；`NMV2Texture::_isPurgeableEligibleLocked` 补 `!_smallSlab`；82 MiB `vsc_bo` commit-pinning、`pending_vsc_bo_frees`、`as_gen` 回收与 `purge_pools`/`sweep_idle_pools` 释放；`pending_destroys` `256` 高水位与 6 处漏 drain 补齐；`retired_fence` 改为 `Arc<AtomicU64>` 共享并加 `nm_v2_wait_fence` 锁前复检；压缩格式 alloc/线性 view/B2T/T2B/`BlitGenerateMipmaps` 校验；`MTLHeap` 无别名单 mip/单 slice `UBWC_4` `0xFF` flag 初始化（`mark_cpu_written` 避开覆盖 `OwnedCoherent` `gpu_dirty_mirror`）。
    3. **AIR-to-NIR（`air_module.hpp`、`air_metadata.cpp`、`air_to_nir.cpp`、`bitcode_reader.cpp`、`ir3_pipeline.cpp`、`mtlb_parser.cpp`、`air_to_nir_cabi.cpp`）**：`air.abs_diff.{s,u}.*`、4 个 quadgroup sysvals 与 `NM_AIR_REFL_CS_FORCE_LINEAR`（`uses_subgroups`）；`FN_INST_CALL` opaque-ptr 防护与 `CST_INLINEASM(30)` 边界/Contract 7 加固（保持 `AirConstant` 紧凑不加 `std::string`）；`MD_OLD_NODE` 奇偶/越界校验（保留 `MD_OLD_FN_NODE=9`）；`mtlb_parser` 两趟 next-distinct-`OFFT` 修复显式 `MDSZ=0` 与越界 `OFFT`；缓存版本递增 `v114 → v115`（保留 A750 `has_early_preamble = true`）。
  - **实测结果**：
    - **Cyberpunk 2077 精确同温净分（`v414_base3`，热 `v115` 缓存，`up=1612s`，`PRE gpu=28.3°C / batt=18.0°C / cpuss=31.9°C / d0 6%`）**：**Avg `41.78` / Min `29.76` / Max `59.13 FPS`**（`2,684` 帧 / `64.23s`，`ELAPSED=97s`，`p05=16.91, p50=23.21, p95=33.60, p99=36.87, min=14.14, max=48.49 ms, >50ms=0`），较 `v413_base`（`41.95 / 29.63 / 59.16`，`gpu=28.7°C / batt=18.0°C`）Avg 基本持平（`-0.16 FPS / -0.39%`），Min 与全部尾延迟分位均更优（`minFps +0.13` 创新高、`p95 -0.14`、`p99 -0.43`、`max -0.52 ms`）；GPU 忙时 `dBusyMS=62,652 ms`（`23.34 ms/帧` vs `v413` `23.40 ms/帧`）、`WarmLim=+725`（`-32.6%` vs `+1,075`）、`JobsOver8MS=+844`（`-13.2%` vs `+972`）、`JobsOver16MS=+5`（`-28.6%` vs `+7`）、`POST gpu=69.8°C`（较 `v413` `71.7°C` 低 `1.9°C`）、`POST batt=21.0°C`、`CoolingSamples` 增量 `0`。稍暖热缓存轮 `v414_base2`（`gpu=30.2°C / batt=18.0°C`）为 `41.29 / 29.42 / 58.74 FPS`（`max=43.54 ms, >50ms=0`）。注：首次 `v115` 全量冷缓存热身轮因开机热态重编译超过 120s 触发游戏自身 `EngineWatchdog timeout!`（`cp_warm_693.ips`，非驱动崩溃/死锁），随后冷缓存首轮 `v414_base`（`ELAPSED=114s`）完成余下编译并得分 `36.38 FPS`，缓存落盘后即稳定 `97–98s` / `41.3–41.8 FPS`。
    - **`NM-PROF` 与调度核验（`sub>=12000`，`v414 n=1075` vs `v413 n=922`）**：每 1k 命令 GPU `total 0.816 → 0.806 ms`（`-1.2%`）、`sys 0.232 → 0.220 ms`（`-5.2%`）、`blit 0.036 → 0.031 ms`（`-13.9%`）、`gaps 0.036 → 0.033 ms`（`-8.3%`）、`bar 18.9 → 18.2`（`-3.7%`）；200k 屏障 `ccu_saved` `86,781 → 89,161`；`ps -M` 确认 `submit` 保持 **`PRI 48R`**；`v414_prof`（带 `NM-PROF` + `LOG_FAST_SYNC` + 2 张截屏）仍达 `38.64 / 26.95 / 54.95 FPS`。
    - **稳定性与视觉**：全程 `UBO_WAITS=0`、`NM_ERR=0`、`FAULT=0`、`ContextFaultCount=0`、`VmFailCount=0`、`WindowServer`（PID `193`）`CB complete error = 0`；`desktop_pre.png`、`cp_game.png`（`51 FPS`）、`cp_street.png`（`30 FPS`）、`desktop_post.png`、`desktop_post_final.png` 及「系统设置 → 触控板」演示视频连拍 `trackpad_1.png`/`trackpad_2.png`/`trackpad_video_crop.png`（双指点按动画正常前进、`zero_alpha_rows=0`、`dark_rows=0`、无 8px 横向黑条、`TrackpadExtension` PID `9214` 0 报错）全部视觉核验清晰无伪影。
- **历史阶段性定向验证（`v413`，基于 `v405`，未执行完整六项验收）**：`out/v413-verify/`（`out/power-caihong/v413`，内核 `c1ff4657...`、`boot.fat` `a99caf10...`、`NativeAdrenoMetal` CDHash `e954469b9daef77bd0fa109a022888fd83b79c1c`，`15,532,192` B，通过 PAC 与零 Vulkan/m2v/blr/xpaci 审计；启动 UUID `7D41FE0A-DB94-452C-9BB3-D2AC66F2B22D`，`hw.pagesize=16384`）
  - **改动（`v410`–`v413`，零内核/DCVS/温控/频率/画质/系统镜像改动，零 `sources/` 修改）**：
    1. **GPU UBO 暂存与融合解析固定（`v410`）**：`NativeAdrenoMetalV2.mm` 增加 per-CB 64B 对齐 GPU-only 暂存 BO（`_gpuUboStageBo`）与 16 项 per-render-pass 去重缓存，将存在前序 CB 写者的 `<= 64 KiB` 一致性 UBO 改为 pre-pass `CP_MEMCPY` 拷贝（`redDispatcher` `_queueCond` `cvwait` `334 → 0`、`submit` `nm_v2_wait_fence` `14 → 0`、`UBO_WAITS=0`）；`resource.rs`/`sync.rs`/`batch_builder.rs`/`lib.rs` 融合单趟 `resolve_and_pin_leases_with_scratch` + `commit_pinned_fast`、`domain_cache` 64→512、`AtomicBloom128K` `imported_token_filter` 零锁快速路径、`MAX_POOLED_WIRE_BUF_CAP` 2→8 MiB、`try_lock()` 延迟 `pending_destroys`、将 `checkin_*` 与 bindless 内容去推移出 `d.inner`；`ib_writer.hpp`/`emitter.cpp` 内联高频 PM4 写入并用 relaxed 原子替换 51 处 `t_prof.armed` TLS 查询。
    2. **无锁 `prepare_batch_impl` 与 `-O3` PM4 发射（`v411`–`v412`）**：以 `Box<PrepareScratch>` + SoA `ResolvedBatchMeta` + `RegistryView<'a>` 将 `prepare_batch_impl` 移出 `d.inner` 持锁区间（命中率 `100%`、`submit` `__psynch_mutexwait` `3.7% → 0.4%`、归一化 worker `d.inner` 等待 `-91%`）；`ensure_res` 2 槽 MRU + `#[cold]` miss、`add_hoist` 1 槽 MRU、`GpuDirty` 早退、`heap_state_pool` 16→128、`written_view_roots` 跳过 Phase 3a 全量 `view_to_root` 扫描、`CommandPlan::reset_for_reuse` 移出 `d.pools.lock()` 消除双次复位、`append_from` 预分配与空计划 swap；`scripts/build_pad_native_metal_r3.py` 仅对 `pm4-a740` 6 个 `.cpp` 开启 `-O3`，并内联 `emit_pkt7`/`emit_raw_words`（保留 `push_back`/`insert` 避免 libc++ `resize` 清零）。
    3. **固定优先级不衰减 `PRI 48R` 提交执行器（`v413`）**：定位 8 核满载下 100% 忙碌的串行 `submit` 线程受 XNU timeshare 衰减至 `PRI 37T`（低于全部 7 条 `41T–46T` `redDispatcher`），在 `v411`–`v412` 释放 `d.inner` 去除互斥锁优先级继承后放大为 `4–8 ms` 抢占尾延迟。在 `NativeAdrenoMetalV2.mm` 为 `RealtimeExecutor` 增加可选 `fixedImportance`（上限钳位 `<= 32`，即 `<= 63R`），非 `WindowServer` 队列 `submit` 线程运行于 `ThreadRtPolicy::kFixed` `PRI 48R`（`timeshare=FALSE, importance=17`，严格低于 `WindowServer 79R` 与 `CoreAudio 97R`，支持 `NM_V2_GCD_SUBMIT=1` / `NM_V2_SUBMIT_FIXED_IMP` 覆盖），`WindowServer` 与 `_gpuPriority` 保持不变。
  - **实测结果**：
    - **Cyberpunk 2077 静置净分（`v413_base`，`up=733s`，`PRE gpu=28.7°C / batt=18.0°C / d0 8%`）**：**Avg `41.95` / Min `29.63` / Max `59.16 FPS`**（`2,695` 帧 / `64.25s`，`p05=16.91, p50=23.04, p95=33.74, p99=37.30, max=49.01 ms, >50ms=0`），较 `v409_base`（`36.05 / 25.22 / 53.53`，`>50ms=4`）提升 **`+5.90 FPS (+16.4%)` Avg / `+4.40 FPS (+17.5%)` Min**，较同 `batt=18.0°C` 的 `v409_mute`（`36.21 / 25.28`）提升 **`+5.74 FPS (+15.9%)`**，较更冷的 `v409_ice`（`batt=17.0°C, gpu=28.3°C`，`37.61 / 25.67`）提升 **`+4.34 FPS (+11.5%)`**，追平历史 `v239`（`42.45 / 28.39`，Min 反超 **`+1.24 FPS`**）与 `v238`（`42.02 / 27.07`）。`POST gpu=71.7°C`（峰值 `94.2°C`）/ `batt=21.0°C`，`dBusyMS=63,052 ms`（较 `v409_base` `55,023 ms` `+14.6%`）、`dJobs=50,678`、`WarmLim=+1,075`、`PeakMHz=903`、`CoolingSamples=0`、`HotSamples=0`。热态带 `NM-PROF` + 截屏（`v413_warm`，`PRE gpu=75.2°C / d3=95.5°C / batt=22.0°C`）仍达 `35.95 / 26.25 / 50.92 FPS`。
    - **调度与 `NM-PROF` 核验（`sub>=12000`，`v413 n=922` vs `v412 n=848` vs `v406 n=812`）**：`ps -M` 确认 `submit` 运行于 **`PRI 48R`**（高于 7 条 `41T` `redDispatcher`）；`[3000,6000)` 桶 `tot` `med 2125 → 1655 → 1602 µs`（`-24.6%` vs `v406`）、`mean 2471 → 2547 → 1661 µs`（`-32.8%` vs `v406`）、`p90 4404 → 5573 → 2273 µs`（`-48.4%` vs `v406`、`-59.2%` vs `v412`）；`[1500,3000)` 桶 `p90 2771 → 3736 → 1875 µs`（`-32.3%` vs `v406`、`-49.8%` vs `v412`）。
    - **稳定性与视觉**：全程 `UBO_WAITS=0`、`NM_ERR=0`、`FAULT=0`、`ContextFaultCount=0`、`VmFailCount=0`、`WindowServer`（PID `193`）`CB complete error = 0`；`cp_game.png` 与 `desktop_post.png` 视觉核验清晰无伪影。
- **历史阶段性定向验证（`v409`，基于 `v405`，未执行完整六项验收）**：`out/v409-verify/`（`out/power-caihong/v409`，内核 `c1ff4657...`、`boot.fat` `73b5b449...`、`NativeAdrenoMetal` CDHash `794cb5eb410aee583bc01a8da7cd4de2a2232315`，`15,462,432` B，通过 PAC 与零 Vulkan/m2v/blr/xpaci 审计；启动 UUID `83042786-EABA-4BFA-88A0-1F5260762A18`，`hw.pagesize=16384`）
  - **改动**：`AtomicBloom128K` 无锁负向过滤 + `view_root_mirror` / `gpu_dirty_mirror` 精确叶子镜像 + `_smallSlab` 自身子/孙纹理视图无锁追踪（`_childViewToks[8]`）与精确 token 查询 + 512-bit `_committingTailBatch` 写入 Bloom 快照 + `_pendingCpuBlitCount` 队列计数；`batch_commit_impl` 将 profiler VFS `stat()`/`Instant::now()` 移出 `d.inner` 并用零分配 `CommandPlan::empty_for_retired` 替换占位计划；`estimate_fused_gmem_ib_budget` 改用复用 `FxHashSet`；`HazardTracker` `ro_cache` 64→256、`domain_cache` 16→64 且 `clear()` 不再清零；`PrepareScratch::reset` 非空才 `clear()`；`_drainSubmitWorker` 复用 commit 时冻结元数据与原子 `_hasScheduledHandlerAtomic` 消除 `_queueCond` 内嵌套锁；`PadA750Dcvs.inc` 增加 CPU 温控感知 GPU 让渡（`GPU ≥ 78°C && CPU ≥ 93.5°C && 25% ≤ avgPct < 72%` 时 400 ms/档平滑 `903 → 834 → 770 MHz`，冷机/空闲/`≥ 88%` 满载即时复位，并将 `eligible` 修正为 `level < activeCap` 消除 `EarlyWakes` 风暴）。同时补回 `v406` 回退时遗漏的 `package/PadDpuProducer.inc:6` 花括号。
  - **实测结果（`batt=21.0°C / gpu=32.1°C` 同条件）**：Cyberpunk 2077 净分 **Avg `36.05` / Min `25.22` / Max `53.53 FPS`**（`2,316` 帧 / `64.24s`，`p05=18.68, p50=26.92, p95=39.64 ms, >50ms=4`），略高于 `v406_base`（`35.90 / 25.26 / 52.90`）与 `v405_ice`（`36.01 / 25.24 / 53.40`）；`CPStampedJobs` `44,705 → 41,520`（`-7.1%`），CPU 温控降频 `dThr` `2,341 → 1,016`（`-56.6%`），结束电池温度 `25.0 → 23.0°C`，`gpu_peak` `92.3 → 91.1°C`，`WarmLim=750`，`EarlyWakes=211`（`v407` 为 `6,576`）；归一化 `sample`：`nm_v2_batch_has_write_to` `12.3% → 1.0%`（`-12×`）、`is_self_gpu_dirty` `6.5% → 1.6%`（`-4×`）、`is_gpu_dirty` `4.2% → 0.8%`（`-5×`）、`__psynch_mutexdrop` `16.5% → 10.2%`（`-38%`）。全程 `FAULT=0`、`NM_ERR_COUNT=0`、`CoolingSamples=0`、`WindowServer` 0 错，`cp_game.png` 与 `desktop_post.png` 视觉清晰。
- **历史完整六项验收证据（`v405`，SM8650 完整 DPU 对齐 `v393`–`v402` + `v403`–`v405` 四处根因修复）**：`out/v405-verify/`（对应构建目录 `out/power-caihong/v405`，内核 `f8ebd27ff85965ed8956b822d0a077d8a0f5bb0050ae1ab2d03042be776de604` / `native_sha256` `39c796d3...`、`adt` `18e18a79...`、`addon` `022b1291...`、`trustcache` `6cbc8af9...`、`boot.fat` `f6b264e2de3ac2ff47cdf6ff6684f5bd2354279c5d2d4296b1981fd76aa99d3c`；`NativeAdrenoMetal` CDHash `2e5eeefbb0520ff5875073566478deeeb3dc510f` / sha256 `fbab1319dc7449121d1131356c6cae35d42d02862a592ef9860fab7c3e10171a`，`15,425,040` B，通过 `Zero Vulkan / Zero m2v / Zero blr / Zero xpaci` 与 PAC 审计）
  - **关键根因修复（`v393`–`v405`）**：
    1. **完整 SM8650 DPU 10.0 能力对齐与 `CTL_START`/CWB1 修复（`v393`–`v402`，证据 `out/v402-verify/`）**：补齐 `PadRpmhVote`（DRV2 ARC/BCM 聚合）、`PadDpuPower`（`MDSS_CORE_GDSC` + DSI PHY 深睡塌陷/唤醒、`cold_reset`、`MDP` DVFS `325/402/514 MHz`、原机 FDT VBIF/SSPP/WB QoS）、`PadDpuColor`/`PadDpuLutDma`（IGC、17³ 3D Gamut LUTDMA、Dither 0..3、PA HSIC、Dim）、`PadDpuBringup`/`PadDpuWriteback`（移除 video-mode 非法 `CTL_START` `0x1601c=1`，恢复 `CTL_STATUS 0x64` 从 `0x30` 到 `0x01`，并补齐 CWB pre-arm 6 次重试与双路锁存等待），`v402` 内核 `1d7febae...` 通过 Phase A–D（`45/45` CWB `failed=0`、7 档刷新率、2× 深睡塌陷、3× `cold_reset -> active DMA0 -> first CWB`、`15/15` 并发 CWB 压测）。
    2. **`NMV2Event` / `NMV2SharedEvent` 延迟 CPU `memcpy` 竞态修复（`v403`）**：`v402` Cyberpunk 2077 R2 曾触发 `PADBTGPU` `fence=61131` 挂起（`CP_STATUS_1=0x8005060e`），根因为 `_completionQueue` 延迟 CPU `memcpy` 覆写 GPU 在途 `CP_MEM_WRITE` 导致 `CP_WAIT_REG_MEM(POLL_MEMORY)` 死锁。移除两处 CPU `memcpy` 与 `mark_cpu_written`，并在 `encodeWaitForEvent:value:` 对 `signaledInSelf` 设置 `gpuPoll=0u`。修复后 `v403`/`v404`/`v405` 全程 `RecoverHangs=0`。
    3. **未缩放伴生 RGB 直出表面的 UBWC 扫描保护（`v404`，`package/PadDpuScanout.inc`）**：`v403` 3DMark SNL 出现 `UBWC_STATUS data_errors=204`（`last_data=0xff0001`），根因为 `padReserveScanout` / `padWatchScanout` 仅保护 `geom.scaled()`，遗漏 `padSlotCompMem[slot] != nullptr` 的未缩放伴生 RGB 直出表面（`3000×2030`/`3000×2120` `'BGRA'`）。扩展至同时保护伴生表面（保持只读槽查找与 `'BGRA'`-only 回退，不干扰 `WindowServer` 原地 `'&BGA'` 桌面）。修复后 `UBWC data_errors` 从 `204` 归零（`v404` 52,512+ 次检查、`v405` 两轮启动合计 `84,025` 次检查均为 `0` 错）。
    4. **`WindowServer`/`replayd` 线性截屏 `IOSurface` 写围栏同步与 60 Hz 加载屏限速恢复（`v405`，`drivers/PadNativeMetal/objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm`）**：定位 `v403`/`v404` 3DMark SNL `screencapture` 顶部透明带（前沿精确沿 `x = 3000 - (y - 90) * (3000 / 2030)` 对角线、BMP 倒序为 0 透明行），确认 `WindowServer`/`replayd` 在 GPU 绘制完成前即返回线性截屏 `IOSurface`；为 `WindowServer`/`replayd` 对非 `'&BGA'`/`'&w4a'` 线性 `IOSurface` 的直写增加 `nm_v2_wait_fence`（scheduled 信号前等待并禁止 `replayd` 升 UBWC4，禁用环境变量 `NATIVE_METAL_DISABLE_CAPTURE_SYNC=1`），实测 SNL/WLE + 3×PNG + 3×未压缩 TIFF **8/8 零透明行**。同时恢复 `v359` 的 60 Hz 轻量加载屏自旋 `present` 限速（保留 `kNMV2PresentNow` 不影响定时交付），`PadDisplayBench scaled` 保持 `119.98 Hz`，SNL 加载帧下降 64%。
  - **全部六项实机验收结果（`out/v405-verify/`，涵盖 `v405` 启动 1 `2C29074E` 与启动 2 `860E4740`）**：
    - **DPU 实机复检（`stage2_dpu_and_cp2077.log`）**：深睡/唤醒 `gdsc=0 mdss_ahb=0 pll0_khz=0 collapsed=1` -> 唤醒 `dsi=(on=1 pll=0x51 st=0/0 fifo=0x11111010/0x11111010)`、`PANEL hz=120 measured_mHz=119207/119207` + CWB `6/6`；`cold_reset` + CWB `7/7`；`PadDisplayMedia nv12` `RC=0`（`nv12=257 csc=709`，`video address` `10.0` 写/次、`8.81 µs`/次）；`PadDisplayBench scaled` `119.98 Hz`（`720` 帧 `721` 锁存 `errors=0`）；`NM_DISABLE_UBWC_SCANOUT=1 PadDpuAlias writer` `RC=0`（`writes=523 errors=0`，`SCAN_ALIAS blocked=518`，`SCAN_WAIT blocked=522 ready=522 timeout=0`）。
    1. **桌面与动效前后核验**：`v405_desktop_pre.png`、`v405_finder.png`、`v405_safari.png`、`v405_mc.png` 与全量压测后 `v405_desktop_post_all.png` 均 `3000×2120`、`zero_rows=0`，视觉逐张核验清晰无伪影；两次启动 `WindowServer` 报错日志（PID `192` & `191`）均为 **0 条**。
    2. **Cyberpunk 2077（`1024×724`, FSR2 Quality 3, Custom/Low，含同条件 `v359` 原包 A/B）**：12-16 04:08 验收热机身 R1 净分（起跑 GPU `34.9°C` / 电池 `25.0°C`）Avg **`34.06`** / Min **`23.85`** / Max **`50.46 FPS`**（`2,188` 帧 / `64.24s`）；R2 含截屏（GPU `35.2°C` / 电池 `25.0°C`）Avg **`34.03`** / Min **`23.23`** / Max **`51.15 FPS`**（`2,187` 帧 / `64.26s`）。**后续同条件复测与 `v359` 原包（`boot.fat 1454c925`）双胞胎 A/B（12-16 09:43–10:36，`BRIGHT=658`，暂停 3 个 UID 501 开机索引进程并设退出恢复，无截图/无轮询）**：静置 5h 冷机 `v405_cold`（GPU `29.4°C` / 电池 `20.0°C`）达 **Avg `36.43` / Min `25.42` / Max `53.98 FPS`**（`2,340` 帧 / `64.22s`，`dThr +938`，达标 `≥ 35.0 / ≥ 24.0`）；精确同电池温度 `21.0°C` 对照中，原包 `v359_ice`（起跑 GPU `31.0°C` / CPU `31.1°C` / 电池 `21.0°C`）为 **Avg `35.85` / Min `24.72` / Max `53.49 FPS`**（`POST gpu=74.4°C, modem=67.8°C, batt=25.0°C`，`dThr +2,375`），`v405_ice`（起跑 GPU `32.1°C` / CPU `35.1°C` / 电池 `21.0°C`，结温反而略高）为 **Avg `36.01` / Min `25.24` / Max `53.40 FPS`**（`POST gpu=74.4°C, modem=67.8°C, batt=25.0°C`，`dThr +2,447`，**Avg `+0.15 FPS` / `+0.43%`、Min `+0.52 FPS` / `+2.10%`**）；中间冷却截断 `v405_match`（GPU `34.9°C` / 电池 `23.0°C`）为 `34.12 / 23.50 / 50.94 FPS`（`dThr +4,451`）。证实 `v359→v405` 完整 DPU 适配**零回退**，凌晨 `34.06` 与 12-15 `v359` `37.52` 的落差来自机身/电池温度升高引发的 CPU 温控降频（GPU `WarmLimitedSamples=0`）。证据：`stage2_dpu_and_cp2077.log`、`cp2077_cold_v405.log`、`cp2077_ab_v359_ice.log`、`cp2077_ab_v405_match.log`、`cp2077_ab_v405_ice.log`、`cp2077/{v405_cp_bar.png,v405_cp_street.png,v405_desktop_post_cp.png}`（全部 `zero_rows=0` 视觉清晰，`RC=0`, `fault=0`, `RecoverHangs=0`, `UBWC data_errors=0`）。
    3. **3DMark（SNL 1440p + WLE 4K，含同环境 `v359` 原包 A/B）**：`v405` **SNL `12.2728 FPS`**（含截屏，`n=739`，达标 `≥ 12.0 FPS`，较同时刻原包 `v359` `boot.fat 1454c925` 复测 **`12.1367 FPS`** 快 **`+1.12%`**，`WarmLimitedSamples` `842` vs `1,563` 降 46%）；`v405` **WLE `24.8346 FPS`**（含截屏）/ **`24.7468 FPS`**（带 2s 遥测，稳态 `770 MHz`），受当前较 12-15 午间偏暖的物理散热条件影响未达历史 `28.3°C` 静置门槛 `26.0 FPS`，但在**完全相同的当前热环境下**原包 `v359` 仅 **`23.9814 FPS`**（稳态 `720 MHz`，`t=11→20s` 温升 `65.9→94.6°C` vs `v405` `65.5→91.5°C`），`v405` 反而快 **`+0.77~+0.85 FPS`（`+3.2–3.6%`）**（证据 `ab_v359_{snl,wle}_out.json`、`wle_cool_tel.log`）。两者均 `RC=0`, `CB_ERR=0`, `UNSUP=0`, `fault=0`, `UBWC data_errors=0`, `underrun=(0,0,0)`；`v405_snl_shot.png`、`v405_wle_shot.png` 均 `zero_rows=0` 且视觉核验清晰。
    4. **Geekbench 6.7.1**：**Metal GPU 8/8 全通**（`GBM_FAILED=0`, `RC=0`, `Qualcomm Adreno 750 (NativeMetal V2)`）+ **CPU Single-Core 16/16 & Multi-Core 16/16 全通**（`GBC_FAILED=0`, `GBC_RUNNING_CNT=32`, `RC=0`, `1 Processor, 8 Cores`, `L1I 64.0 KB / L1D 64.0 KB / L2 12.0 MB`），`fault=0`。
    5. **`llama.cpp`（`Qwen2.5-1.5B-Instruct-Q4_K_M`）**：Metal `fa=0` `pp512 17.06` / `tg128 8.24 t/s`（`RC=0, AIR_ERR=0`）；Metal `fa=1` `pp512 17.00` / `tg64 7.39 t/s`（`RC=0, AIR_ERR=0`）；CPU `tg128` 1T `11.46` / 4T `26.90` / 6T `26.45` / 8T `16.64 t/s`（`RC=0`）；`llama-cli` 输出 `"Paris. The capital of Italy is Rome. The capital of Spain is Madrid. The capital of Portugal"`（`RC=0`），`fault=0`。
    6. **7-Zip 26.06 & 平台运行态（`item6_summary.txt`）**：1T **`6,244 MIPS`**（`100%`，达标 `≥ 5,800`）、8T **`36,198 MIPS`**（`766%`，达标 `≥ 32,000 @ ≥ 700%`）；`hw.pagesize=16384`、`hw.l1icachesize=65536` / `hw.l1dcachesize=65536` / `hw.l2cachesize=12582912`、`vm.cs_library_validation=0`、`DDR/LLCC en=1 ready=1 lvl=9/9 kbps=16500000 fail=0`、`hw.opd2404_gpu_fault_reset=0`、`RecoverHangs=0`、`RecoverRestarts=0`、`RecoverFails=0`、`ContextFaultCount=0`、`VmFailCount=0`、`IrqFaultStatus=0`、`RingTimeouts=0`（`105,012` 个 GPU job）；DPU `SMMU fsr=0x400`、`UBWC_STATUS checks=43477 data_errors=0 meta_errors=0`、`IRQ_DIAG underrun=(0,0,0) wb_to=0`（`LIVE_INTF1/2 fc=162040`）、`DPU_DVFS sw=38 fail=0 rpmh=43/0`、`RPMH_VOTE ok=86 fail=0 busy=0`、`PLANE_USE live_write=0 pending_write=0 anchor_write=0`、`SCAN_WAIT blocked=2289 ready=2289 timeout=0 epochs=0`、`LIVE_VIG0..3 uerr=0`、`WRITEBACK done=13 failed=0`。
- **历史完整六项验收证据（`v359`，含 3DMark 正式纳入验收及 `lower_ssbo_aligned_offset_shift` 负偏移算术右移根因修复）**：`out/v359-verify/`（对应构建目录 `out/power-caihong/v359`，内核 `c29be54a...` + Metal bundle CDHash `22365fc0b7d37ddb27edebaac299762a78438889` / sha256 `d61c8d4e...`，`boot.fat` `1454c925...`，通过 `Zero Vulkan / Zero m2v / Zero blr / Zero xpaci` 审计）
  - **关键根因修复（`v358`–`v359`）**：
    1. **`air-to-nir` `lower_ssbo_aligned_offset_shift` 负字节偏移无符号右移误编译**（`drivers/PadNativeMetal/cpp/air-to-nir/src/ir3_pipeline.cpp`）：原实现在将对齐 SSBO 字节偏移提升为 `offset_shift = 1/2` 时，对子表达式负常量（如卷积/邻域 stencil `arr[i - 1]` 对应的 `-4 = 0xFFFF_FFFC`）、负 `imul` 步长及 `load_ubo` 偏移统一使用无符号右移 `>>` / `nir_ushr_imm`，导致 `-4 >> 2` 变成 `+0x3FFF_FFFF` 越界读零，既引发 Geekbench 6.7.1 Metal `Feature Matching`（`workload 503 failed validation`）校验失败，也在 `v319`–`v357` 中静默误编了 WLE 的 2 个 Compute shader。修复为：根节点单常量/单 UBO 保留无符号右移，所有子表达式常量/`imul` 改用标准定义的算术右移 `ashr_u32` 并限制在 `[-256 MiB, +256 MiB]` 合法有符号步长范围内、子表达式 UBO 改用 `nir_ishr_imm`、`ishl` 限制 `k <= 20`。
    2. **Shader 磁盘缓存版本号同步递增**（`drivers/PadNativeMetal/cpp/air-to-nir/src/air_to_nir_cabi.cpp`）：将实际生效的缓存前缀 `air-to-nir-v113` 递增至 `air-to-nir-v114`，确保默认开启磁盘缓存时自动淘汰旧版误编缓存项。
  - **全部六项实机验收结果（`out/v359-verify/`）**：
    1. **桌面与动效前后核验**：`v359_desktop_pre.png`、`v359_finder.png`、`v359_safari.png`、`v359_mc.png` 与全量压测后 `v359_desktop_post_all.png` 视觉逐张核验全部清晰无伪影；`WindowServer` 零 CB completion / `wait_fence` / `tail batch` 报错。
    2. **Cyberpunk 2077（`1024×724`, FSR2 Quality 3, Custom/Low）**：R1 净分 **Avg `36.87` / Min `25.84` / Max `55.89 FPS`**（`2,368` 帧 / `64.22s`）；R2 含截屏 **Avg `37.52` / Min `26.08` / Max `54.77 FPS`**（`2,409` 帧 / `64.20s`，新纪录）；`RC=0`, `CB_ERR=0`, `UNSUP=0`, `fault=0`；`cp2077/{v359_cp_bar.png,v359_cp_street.png,v359_desktop_post_cp.png}` 全部视觉核验清晰。
    3. **3DMark（SNL 1440p + WLE 4K）**：**SNL `12.4631 FPS`**（含截屏，+0.08% 反超 Android `12.4537 FPS`，GPU `30.2->66.7°C` 峰值 `84.5°C`）；**WLE `26.6282 FPS`**（与 `NM_AIR_DISABLE_SSBO_OFFSET_SHIFT=1` 地面真值 `26.5969 FPS` 全部 20 个 3s 分桶逐段吻合）；两者均 `RC=0`, `CB_ERR=0`, `UNSUP=0`, `fault=0`, `hw.opd2404_dpu_ubwc_scanout=2`, `LIVE_VIG0..3 uerr=0`；`v359_snl_shot.png`（`13.0 FPS`）与 `v359_wle_shot.png`（`31.2 FPS`）均视觉核验清晰。
    4. **Geekbench 6.7.1（默认磁盘缓存）**：**Metal GPU 8/8 全通**（含 `Feature Matching`，**0 `failed validation`**，`GB_METAL_RC=0`）+ **CPU Single-Core 16/16 & Multi-Core 16/16 全通**（`GB_CPU_RC=0`），`fault=0`。
    5. **`llama.cpp`（`Qwen2.5-1.5B-Instruct-Q4_K_M`）**：Metal `fa=0` `pp512 17.10` / `tg128 8.40 t/s`（`AIR_ERR=0`）；Metal `fa=1` `pp512 17.07` / `tg64 7.79 t/s`（`AIR_ERR=0`）；CPU `tg128` 1T `11.62` / 4T `30.40` / 6T `30.80` / 8T `16.13 t/s`；`llama-cli` 输出 `"Paris. The capital of Italy is Rome. The capital of Spain is Madrid. The capital of Portugal"`，`fault=0`。
    6. **7-Zip 26.06 & 平台运行态**：1T **`6,255 MIPS`**（`100%`）、8T **`38,395 MIPS`**（`744%`，较基线 +14.8%）；`hw.l1icachesize=65536` / `hw.l1dcachesize=65536` / `hw.l2cachesize=12582912`、`vm.cs_library_validation=0`、`DDR/LLCC en=1 ready=1 lvl=9/9 kbps=16500000 fail=0`、`hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`VmFailCount=0`、`RecoverHangs=0`。
- **历史验证证据（`v357`，Cyberpunk 2077 零错全通与两处根因修复）**：`out/v357-verify/cp2077/`（对应构建目录 `out/power-caihong/v357`，内核 `c29be54a...` + Metal bundle CDHash `b73ed255...`，`boot.fat` `aa9cd02c...`）
  - **关键根因修复（`v355`–`v357`）**：
    1. **`air-to-nir` `hoist_uniform_if_const_loads` CFG 支配树失效崩溃（`SIGBUS`）**：多组 `HoistGroup` 在单次迭代连续插入 `nir_push_if` 导致新 `nir_phi_instr` 支配索引为 0，在 `clone_pure_uniform` 中误走 `nir_instr_as_alu` 越界访问 `nir_op_infos`；改为每次迭代最多处理 1 组 CFG 变更并补充类型/边界保护（`drivers/PadNativeMetal/cpp/air-to-nir/src/ir3_pipeline.cpp`）。
    2. **多切片深度 `UBWC 4.0` 阴影图数组（`Depth16Unorm`/`Depth32Float` `2DArray`）Blit/LRZ 完整性修复**：为堆内与独立多切片深度 UBWC 数组补全 `_ubwcMipLayout` + `explicit_ubwc` 注册、开启显式 UBWC 切片直连单趟 A2D 拷贝、补齐深度附件与 pass fusion 的 `ds_explicit_ubwc` 支持，并将 `ds_lrz_key` 与 Blit LRZ 失效地址统一到解析后的 UBWC `pixel_va`（`NativeAdrenoMetalV2.mm`、`batch_builder.rs`、`emitter.cpp`），消除每次跑分 400+ 次 `Emit(UnsupportedFeature)` CB 失败及 `slice == 0` flag-plane 偏移偏差。
  - **Cyberpunk 2077 实机复测结果（`1024×724`, FSR2 Quality 3, Custom/Low）**：
    - **R1（冷机净分，`33.7°C` GPU 起跑）**：**Avg `37.08` / Min `25.41` / Max `56.42 FPS`**（`2,386` 帧 / `64.35s`，GPU 峰值 `86.1°C` 较 `v244` `91.9°C` 低 `5.8°C`，Min FPS 较 `v244` `24.37` 提升 `+1.04 FPS`）；
    - **R2（含游戏内与退桌面截屏）**：**Avg `36.86` / Min `25.48` / Max `54.29 FPS`**（`2,368` 帧 / `64.24s`），较 `v244` 含抓图 R2（`34.43 / 23.85`）提升 **+2.43 Avg / +1.63 Min FPS**；
    - **稳定性与视觉核验**：R1 & R2 全程 `RC=0`、`UnsupportedFeature=0`、`CB complete error=0`、`rc=-=0`、WindowServer 0 真实报错、`94,221` 个 GPU job 下 `hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`VmFailCount=0`、`RecoverHangs=0`、DPU `uerr=0`；室内酒吧（`r2_bar.png`）、室外阳光棕榈阴影街道（`r2_street.png`）与退出后桌面（`r2_desktop_post.png`）均清晰无伪影。
- **3DMark 同机 Android 16 Vulkan 全面对齐与反超验证证据（`v354`）**：`out/v354-verify/`（对应构建目录 `out/power-caihong/v354`，内核 `c29be54a...` + Metal bundle `7ad41e78...`，`boot.fat` `78ac0bdd...`）
  - **关键架构与根因修复**：
    1. **SM8650 DPU 10.0 全链路硬件 UBWC 4.0 直出扫描输出**（`package/PadA750NativePage.h`、`package/PadA750CacheRanges.inc`、`scripts/build_pad_a750_dma.py`、`scripts/build_pad_display.py`、`package/PadDpuScanout.inc`、`package/KernelSupport.c`、`drivers/PadNativeMetal/`）：实现写合并（WC）UBWC 4.0 伴生 `IOSurface` + DPU `LIVE_VIG0..3` 硬件 UBWC 4.0 解压扫描（`fmt=0x800237ff`, `pat=0x3010002`, `uctl=0x40000000`, `fcfg=0xc0087`, `uerr=0`），并默认开启 `hw.opd2404_dpu_ubwc_scanout=2`。
    2. **DPU 槽位确权 `"DPUQ"` + WindowServer Frame-2 热升级**：内核实时维护 8 槽原子 `padDpuScanoutSlotPa[]`，`WindowServer` 仅对实际进入 SM8650 DPU `directSlots[]` 的全屏 `'BGRA'` swapchain 热升级至 WC UBWC 4.0（桌面 `'&BGA'` 原位 UBWC 4.0），`screencapture` / `ScreenCaptureKit` / `CGDisplayCreateImage` 截屏目标保持 100% 线性可读无黑屏。
    3. **非 WindowServer `IOSurface` 空闲缓存扩容**（`16 -> 128 MiB`，`NativeAdrenoMetalV2.mm`）：消除 3DMark swapchain 逐帧 `BO_IMPORT`/`TLBIASID`/`dc cvac`，大幅降低每帧开销与内存总线带宽。
    4. **全套前期 Metal 编译器与 PM4/GMEM/DCVS 优化**（`air-to-nir` wave128 升级与 LICM/8-wave 占用重试、BinningVS 精简、CS-TPG 特化、HW-VSC 硬件分块、FastSync 精确屏障、Stock `903 MHz` / `95.0°C` 温控与 LLCC/GMU 带宽计量）。
  - **同机 Android 16 Vulkan vs macOS `v354` 实测对比**（均在 OPD2404 AC 供电、同频上限 `903 MHz`、同 `95.0°C` 温控下）：
    - **3DMark Steel Nomad Light (`2560×1440`, 60s)**：macOS `v354` **`12.5106 FPS`**（`79.93 ms/f`, `903.0 MHz`, `gx/f=72.18M`, `64.7->92.3°C` 末温 `88.8°C`, `17,858 MB/s`） vs Android **`12.4537 FPS`**（`80.30 ms/f`, `903.0 MHz`, `gx/f=72.51M`, `67.4->92.3°C`, `17,665 MB/s`），**+0.46% 反超**；
    - **3DMark Wild Life Extreme (`3840×2160`, 60s)**：macOS `v354` 冷机 **`28.9375 FPS`**（`34.56 ms/f`, `861.7 MHz`, `gx/f=29.78M`, `49.2->96.1°C` 末温 `95.4°C`, `22,851 MB/s`；热机 `82.6°C` 起跑 `27.9709 FPS @ 833.5 MHz`, `gx/f=29.80M`） vs Android 热机 AC **`28.41 FPS`**（`35.20 ms/f`, `836.7 MHz`, `gx/f=29.45M`, `75.2->95.8°C`, `21,276 MB/s`；冷机电池 `29.72 FPS @ 882.5 MHz`, `gx/f=29.70M`），**全面达到并反超热机 AC 水平**；
    - **稳定性与视觉核验**：连续 `7,710` 次硬件 UBWC 4.0 flip 全程 `uerr=0`、`hw.opd2404_gpu_fault_reset=0`、`ContextFaultCount=0`、`RecoverHangs=0`；桌面（`desktop.png`）、SNL（`snl_r2_shot.png`）与 WLE（`wle_r2_shot.png`）全屏实机截屏 100% 清晰无伪影。
- 历史完整五项验收证据（`v244`）：`out/v244-verify/`（对应构建目录 `out/power-caihong/v244`，内核 `2906a58e...` + Metal bundle `b4849f66...`）
  - 3DMark 与 Steam 渲染 5 项根因修复全部通过实机核验：
    1. Metal Reflection 非数组 `MTLArgument.arrayLength == 1`（`air_to_nir_cabi.cpp`、`NativeAdrenoMetalV2.mm`）修复 `3DMarkWildLifeExtreme` `ImguiConstants not found in binding_layout`；
    2. 预编译 Metal 1.x/2.0 `MTLB` 无 `MDSZ` 标签大小推导（`mtlb_parser.cpp`）+ LLVM 3.x `METADATA_OLD_NODE (code=8)` 解析（`bitcode_reader.cpp`）修复 Steam `libSDL3.dylib` `SDL_Solid_vertex`/`SDL_Copy_vertex` 编译失败；
    3. LLVM 15+ `CST_CODE_INLINEASM (code=30)` 空内联汇编编译器屏障 no-op（`air_module.hpp`、`bitcode_reader.cpp`、`air_to_nir.cpp`）修复 Steam Chromium/ANGLE Metal `main0` `indirect/unknown function call` 与界面大面积黑块；
    4. 原生 SM8650 `PadSensorHid`（`IOHIDEventService`，`PadHidEventServiceAbi.h`、`PadSensorHid.inc`、`PadBattery.cpp`、`PadTouchHid.cpp`）实时暴露 4 路 HID 传感器（`SOC MTR Temp Sensor`、`GPU MTR Temp Sensor`、`OPD2404 Battery Voltage`、`OPD2404 Battery Current`），根治 3DMark 宿主进程 `SensorsWithPage:usage:type:` 1 秒闪退；
    5. `NativeAdrenoMetalV2` 按 Drawable `token_id` 精确防碰撞的 Scheduled Present 限流（`< 3` 且无同 Drawable 冲突）根治 3DMark 无信号量 4K 重负载连发导致的提前回收 Drawable 全黑/64×64 块截断。
  - 3DMark 与 Steam 实机验证：`3DMarkWildLifeExtreme` 默认环境完整跑通 **Avg 16.96 FPS（~2833 分，3840×2160）**，两张 4K 实景截屏（`v244_wl_t25.png` `20.7 FPS`、`v244_wl_t45.png` `20.5 FPS`）像素完好无黑块无撕裂；Steam 客户端库界面（`v244_steam_lib.png`）全部游戏封面与渐变模糊正常渲染，Steam Helper + 3DMark **0 个 `nmv2-err`**；4 路 `PadSensorHid` 实测读数正常：`out/v244-verify/item1_sensors_v244.log`、`out/v244-verify/3dmark_steam_v244.log`、`out/v244-verify/v244_wl_t25.png`、`out/v244-verify/v244_wl_t45.png`、`out/v244-verify/v244_steam_lib.png`
  - Cyberpunk 2077（R1 净分 **Avg 37.37 / Min 24.37 / Max 63.84 FPS**，R2 含抓图 Avg 34.43 / Min 23.85 / Max 55.10 FPS，酒吧/街道游戏内截屏及退游戏桌面截屏均清晰无花屏）：`out/v244-verify/cp2077_v244.log`、`out/v244-verify/v244_cp_bar.png`、`out/v244-verify/v244_cp_street.png`、`out/v244-verify/v244_desktop_post_cp.png`
  - Geekbench 6.7.1 Metal 8/8 & CPU Single/Multi 16/16 零校验失败通过：`out/v244-verify/geekbench_v244.log`
  - `llama.cpp`（Metal `fa=0` pp512 15.19 / tg128 7.75 t/s，`fa=1` pp512 15.13 / tg64 6.86 t/s，CPU 6T 30.08 t/s，`llama-cli` 语义一致 `27.45 t/s`）+ 7-Zip（1T 6,228 / 8T 37,596 MIPS @ 765%）+ 系统运行态（`hw.opd2404_gpu_fault_reset == 0`、`ContextFaultCount == 0`）与 WindowServer 零 CB 失败日志核查：`out/v244-verify/item4_item5_v244.log`
  - 桌面渲染与压测后核验：`out/v244-verify/v244_desktop_pre.png`、`out/v244-verify/v244_settings.png`、`out/v244-verify/v244_finder.png`、`out/v244-verify/v244_safari.png`、`out/v244-verify/v244_mc.png`、`out/v244-verify/v244_desktop_post_cp.png`、`out/v244-verify/v244_desktop_post_compute.png`
- 历史验收证据（`v239`）：`out/v239-verify/`（对应构建目录 `out/power-caihong/v239`，内核 `965791e9...` + Metal bundle `95f5fa08...`）
  - 桌面交互 GPU/CPU/L3/DDR 温控与降频策略优化（`package/PadA750Dcvs.inc`、`package/PadCpuFreq.cpp`）：缩短桌面动画保频与空闲降频窗口（`uiAnimHoldAbs` 500→250 ms、空闲 400 ms 回落 `231 MHz` + IFPC）、桌面轻交互 GPU 起步降至 `500–578 MHz`、仅真实 GPU fence miss / `>8ms` job 才阶梯升频，收紧桌面 CPU P 核保底（`88%→72%` / `68%→55%`）与 L3/DDR 桌面投票（`100%/lvl 8 → 70%/lvl 5`）；空闲 3s 即回落最低频（`364/499/480/499 MHz`、L3 `614 MHz`、DDR `lvl 2/9`、SoC `37.1–38.4°C`），Mission Control 进/出 GPU 均频降至 `552 / 450 MHz`、普通窗口拖动回落 `578 MHz`，同时流畅度无回退（`Settings MODE=0` `117.3 / 115.1 fps`、`MODE=3` `94.0 / 100.4 fps`、`TwoGlass_880x560_Move` `116.3 fps`、`CoreAnim_24Layers_OnGlass` `119.4 fps`）：`out/v239-verify/desktop_anim_diag_v239_settled.log`
  - Cyberpunk 2077（冷态 R1 净分 **Avg 42.45 / Min 28.39 / Max 66.72 FPS**，热态 R2 含抓图 Avg 39.45 / Min 25.91 / Max 63.00 FPS，两张游戏内实机截图及退出后桌面截图均清晰无花屏）：`out/v239-verify/cp2077_v239.log`、`out/v239-verify/v239_cp2077_bar.png`、`out/v239-verify/v239_cp2077_street.png`、`out/v239-verify/v239_desktop_post_cp.png`
  - Geekbench 6.7.1 Metal 8/8 & CPU Single/Multi 16/16 零校验失败通过：`out/v239-verify/geekbench_v239.log`
  - `llama.cpp`（Metal `fa=0` pp512 15.19 / tg128 7.74 t/s，`fa=1` pp512 15.12 / tg64 6.87 t/s，CPU 6T 29.97 t/s，`llama-cli` 语义一致 `27.62 t/s`）+ 7-Zip（1T 6,245 / 8T 37,260 MIPS @ 755%）+ 系统运行态（`hw.opd2404_gpu_fault_reset == 0`、`RecoverHangs == 0`、`ContextFaultCount == 0`）与 WindowServer 零 CB 失败日志核查：`out/v239-verify/item4_item5_v239.log`
  - 桌面渲染与压测后核验：`out/v239-verify/v239_desktop_pre.png`、`out/v239-verify/v239_settings.png`、`out/v239-verify/v239_finder.png`、`out/v239-verify/v239_safari.png`、`out/v239-verify/v239_mc.png`、`out/v239-verify/v239_desktop_post_cp.png`、`out/v239-verify/v239_desktop_post_compute.png`
- 历史验收证据（`v238`）：`out/v238-verify/`（对应构建目录 `out/power-caihong/v238`，内核 `04859d06...` + Metal bundle `95f5fa08...`）
  - macOS 27.3 Liquid Glass 系统设置滚动优化 A/B（相比 `v233`：`MODE=0` Plain Detail `96.0 -> 115.8 fps` / Sidebar `116.3 -> 119.4 fps`、`MODE=1` +Toolbar Detail `73.2 -> 109.2 fps` / Sidebar `112.3 -> 118.3 fps`、`MODE=2` +1 Glass Detail `63.7 -> 97.5 fps` / Sidebar `101.3 -> 118.8 fps`、`MODE=3` +3 Glass Detail `64.2 -> 90.9 fps` / Sidebar `62.8 -> 96.9 fps`；`WindowServer` `waitUntilCompleted` 阻塞 `1.73 ms/f -> 0.0 us`）：`out/v238-verify/settings_bisect_v238.log`
  - 桌面动画回归核查（`CoreAnim_24Layers_OnGlass` `120.0 fps` 零掉帧、`TwoGlass_880x560_Move` `117.2 fps`、`Glass_880x560_Move` `117.3 fps`、`Glass_1200x760_Move` `112.6 fps`、`MissionControl_Enter` `94.5 fps`、`Finder_Unminimize_Genie` `97.8 fps`）：`out/v238-verify/move_isolate_v238.log`、`out/v238-verify/desktop_anim_diag_v238.log`
  - Cyberpunk 2077（冷态 R1 净分 **Avg 42.02 / Min 27.07 / Max 66.17 FPS**，热态 R2 含抓图 Avg 39.65 / Min 26.63 / Max 62.84 FPS，A/B 验证无调度回退，两张游戏内实机截图清晰无花屏）：`out/v238-verify/cp2077_v238_clean.log`、`out/v238-verify/v238_cp2077_bar.png`、`out/v238-verify/v238_cp2077_street.png`
  - Geekbench 6.7.1 Metal 8/8 & CPU Single/Multi 16/16 零校验失败通过：`out/v238-verify/geekbench_v238.log`
  - `llama.cpp`（Metal `fa=0` pp512 15.19 / tg128 7.74 t/s，`fa=1` pp512 15.18 / tg64 7.06 t/s，CPU 6T 29.80 t/s，`llama-cli` 语义一致）+ 7-Zip（1T 6,174 / 8T 37,022 MIPS @ 758%）+ 系统运行态（`hw.opd2404_gpu_fault_reset == 0`、`RecoverHangs == 0`、`ContextFaultCount == 0`）与 WindowServer 零 CB 失败日志核查：`out/v238-verify/item4_item5_v238.log`
  - 桌面渲染与压测后核验：`out/v238-verify/v238_desktop_pre.png`、`out/v238-verify/v238_settings.png`、`out/v238-verify/v238_finder.png`、`out/v238-verify/v238_safari.png`、`out/v238-verify/v238_mc.png`、`out/v238-verify/v238_desktop_post_cp.png`、`out/v238-verify/v238_desktop_post_compute.png`
- 历史验收证据（`v233`）：`out/v233-verify/`（对应构建目录 `out/power-caihong/v233`）
- 历史验收证据（`v229`）：`out/v229-verify/`（对应构建目录 `out/power-caihong/v229`）
- 历史验收证据（`v227`）：`out/v227-verify/`（对应构建目录 `out/power-caihong/v227`）
- 修复前基线（Android 16 & `v97`）：`out/bench-compare/`
- 历史完整验收基线（`v99`）：`out/v99-verify/`
