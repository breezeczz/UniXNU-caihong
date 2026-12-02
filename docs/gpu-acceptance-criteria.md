# OPD2404 (`caihong`) GPU 与性能验收标准

本文档定义 OnePlus Pad Pro（`OPD2404` / `caihong`，SM8650 + Adreno 750，macOS 27.3 原生 16 KiB 页）上**所有后续 GPU 相关改动的强制验收标准**。

> **强制规则**：凡涉及 `drivers/PadNativeMetal/`（`air-to-nir`、`pm4-a740`、`metal-plan`、`backend-xnu-adreno`、`native-metal-v2-ffi`、`NativeAdrenoMetalV2.mm`）、`package/PadA750*`、`package/PadDpu*` 或影响 GPU/内存/缓存/调度的 XNU 补丁，**必须**在真机 macOS 上完整通过以下全部 5 项验收测试并留存截图与日志核验；不得仅凭编译通过、离线检查或单项通过放行。

---

## 一、通用硬性门槛（所有测试全程必须满足）

1. **零 GPU 故障与零重置**：全程测试结束后 `sysctl hw.opd2404_gpu_fault_reset` 必须严格为 **`0`**。
2. **零 WindowServer 渲染失败**：`/usr/bin/log show` 中 `WindowServer` 不得出现 `Detected command buffer completion failure`、`nm_v2_wait_fence failed` 或 `tail batch shadow BO or direct range previously faulted`。
3. **零未预期的 AIR 编译失败与进程崩溃**：目标测试程序无崩溃、无挂死、无校验失败（`failed validation`）。
4. **视觉截图必须肉眼核验**：桌面渲染、Mission Control 动画、Cyberpunk 2077 游戏内画面与压测后桌面均须 `screencapture -x` 抓图并人工/视觉检查，严禁仅看退出码。
5. **PAC 与零 Vulkan 审计**：`build_pad_native_metal_r3.py` 必须通过 `Zero Vulkan / Zero m2v / Zero blr / Zero xpaci` 与 PAC 审计。

---

## 二、五大实机验收测试项与通过标准

### 1. 桌面渲染、动画与高负载后稳定性检查

- **覆盖场景**：
  1. 开机后干净桌面（壁纸、毛玻璃小组件、Liquid Glass Dock、菜单栏）
  2. 打开 `Finder`、`Safari` 窗口（侧边栏半透明材质、地址栏毛玻璃胶囊）
  3. 触发 `Mission Control` 缩放动画（多窗口缩略图、顶部桌面空间栏、模糊背景）
  4. **高负载后复检**：在跑完 `llama-bench -ngl 99 -fa 1`、Geekbench Metal 与 Cyberpunk 2077 之后，再次截取桌面检查是否存在残留退化（历史上 5s fence 超时曾在此阶段永久污染壁纸与 Dock）。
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
  - `v97`（修复前）：Average `14.10 FPS`（Min `9.54` / Max `24.55`，`1,089` 帧 / `77.21s`）
  - **`v99`（当前验收基线）**：**Average `14.51 FPS`**（Min **`9.44`** / Max **`26.86`**，**`1,135` 帧** / `78.22s`）
- **通过标准**：
  - 完整跑完并正常退出，生成新的 `summary.json`，零崩溃，`hw.opd2404_gpu_fault_reset == 0`。
  - 游戏内截图核验通过：酒吧霓虹灯/体积烟雾/人物/栏杆与室外阳光/涂鸦/水洼倒影均渲染正常，无破面、无黑块/绿紫花屏。
  - 性能无明显回退（同画质设定下 Average FPS 不低于基线允许波动范围，目标 **≥ 14.0 FPS**），退出后桌面渲染完好无损。

---

### 3. Geekbench 6.7.1（Metal GPU + CPU）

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

### 4. `llama.cpp` Compute 验收（`Qwen2.5-1.5B-Instruct-Q4_K_M.gguf`）

- **参考命令**（二进制与模型缓存于主机 `/root/unixnuPad/.cache/bench/`）：
  ```bash
  # Metal GPU Compute（同时验证 fa=0 与长批次 fa=1）
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 99 -p 512 -n 128 -r 2
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 99 -fa 1 -p 512 -n 64 -r 1
  # CPU 吞吐与语义一致性
  llama-bench -m qwen2.5-1.5b-q4_k_m.gguf -ngl 0 -t 1,4,6,8 -p 0 -n 128 -r 2
  llama-cli -m qwen2.5-1.5b-q4_k_m.gguf -ngl 0 -t 4 -p "The capital of France is" -n 20 --temp 0 --no-display-prompt
  ```
- **基线数据（`v99`, `llama-b3500`）**：
  - Metal GPU (`-ngl 99`, `fa=0`)：`pp512` **`42.31 t/s`**，`tg128` **`6.80 t/s`**
  - Metal GPU (`-ngl 99`, `fa=1`)：`pp512` **`15.14 t/s`**，`tg64` **`0.77 t/s`**
  - CPU (`-ngl 0`, `tg128`)：1T **`9.63 t/s`**，4T **`24.85 t/s`**，6T **`26.54 t/s`**，8T **`10.96 t/s`**；`llama-cli` 输出 `"Paris. The capital of Italy is Rome..."`（`25.62 t/s`）
- **通过标准**：
  - Metal GPU 全部 kernel **零 AIR 编译错误**（重点回归 `kernel_soft_max_f16` 等 Buffer 指针 `Cmp` / slot-31 GPU VA 表路径）、**零 GPU fault**。
  - 跑完 `-fa 1` 长批次后 `WindowServer` 零超时与零桌面退化。
  - 性能不低于基线明显回退阈值。
  - *已知上游差异说明*：`ggml-metal.metal` 硬编码 `#define N_SIMDWIDTH 32`（假设 Apple GPU wave32），而 Adreno 750 硬件为 wave64（`threadExecutionWidth = 64`），因此通用 `ggml-metal` 的 Metal 文本生成语义受限于上游 shader 自身假设；验收重点为 AIR 编译完整通过、稳定执行、零 fault 与吞吐不回退。

---

### 5. 7-Zip 26.06 与平台运行态回归检查

- **参考命令**：
  ```bash
  7zz b -mmt1
  7zz b
  sysctl hw.l1icachesize hw.l1dcachesize hw.l2cachesize \
    vm.cs_library_validation hw.opd2404_gpu_fault_reset hw.opd2404_cpufreq_status
  ```
- **基线数据（`v99` / `v101` vs Android 16 / 修复前 `v97`）**：

| 指标 | Android 16 | 修复前 macOS (`v97`) | 当前验收基线 (`v99`/`v101`) |
| :--- | ---: | ---: | ---: |
| 7-Zip 1T 总分 (MIPS) | 5,003 | 5,714 | **6,128**（要求 ≥ 5,800，Dict 22→25 无 DDR 断崖） |
| 7-Zip 8T 总分 (MIPS) | 33,382 | 28,551 | **33,448**（要求 ≥ 32,000，利用率 ≥ 700%） |
| 8T CPU 利用率 (%) | 746% | 567% | **738%** |
| L1I / L1D / L2 缓存 | 64 KB / 64 KB / 12 MB | 256 B / 256 B / 768 B | **65536 / 65536 / 12582912** |
| DDR/LLCC 动态投票 | 正常 | 未实现 | **`en=1 ready=1 lvl=9/9 kbps=16500000 fail=0`** |
| `vm.cs_library_validation` | 不适用 | 编译锁死 `1` | **`0`**（SIP 保持 enabled，普通未签名多库 App 如 `FlClash` 可原生运行） |

---

## 三、历史基线证据路径

- 修复前基线（Android 16 & `v97`）：`out/bench-compare/`
- 当前完整验收日志与截图（`v99`）：`out/v99-verify/`
  - 7-Zip / `llama-bench` / Geekbench Metal：`out/v99-verify/benchmarks_7zip_llama_gb6.log`
  - Geekbench CPU：`out/v99-verify/geekbench_cpu.log`
  - Cyberpunk 2077：`out/v99-verify/cp2077_summary.json`、`out/v99-verify/cp2077_benchmark.log`、`out/v99-verify/v99_cp2077_t120s.png`、`out/v99-verify/v99_cp2077_t140s.png`
  - 桌面渲染与压测后核验：`out/v99-verify/v99_desktop_clean.png`、`out/v99-verify/v99_desktop_safari.png`、`out/v99-verify/v99_desktop_mission_control.png`、`out/v99-verify/v99_post_compute_desktop.png`、`out/v99-verify/v99_cp2077_post_desktop.png`
