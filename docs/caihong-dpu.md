# OPD2404 内屏与 NativeMetal

本记录限于绑定的 OPD2404、SM8650 和 macOS 26C5035r。内核页大小为 16 KiB，DPU 的 SMMU 使用 4 KiB 叶页。各次实验沿用系统的调频和温控策略。完整验收须另行明确要求，本轮回退定位只运行《赛博朋克 2077》和对应的专项场景。

## 2077 的全局等待回退

在 v373 上，干净启动后运行游戏与再次运行游戏出现了不同的同步路径。游戏使用三个 1024×724 BGRA 表面，行距 4096 字节，目标矩形为 (64,90,2872,2030)。再次运行时，GPU 导入表报告有两个 4 KiB 页同时属于不同范围的映射。旧的显示查询把全设备的任意部分重叠当成了当前显示帧的风险。

在 `out/v373-verify/cp-warm.log` 的第 20 至 87 秒，35,260 次 GPU 提交都有完整的写目标记录。3,095 次全局回退中，3,028 次由全设备重叠触发，49 次为调度锁忙，12 次无新图层，3 次为新槽，3 次为布局变化。只有 2,618 次全局查询发现有未完成任务。查询次数、是否需要等待和游戏帧数是三个不同的量。

为控制变量，`PadDpuAlias` 在独立进程里建立两段各 64 KiB 的导入，重叠一个 16 KiB CPU 页。它只写两段不重叠的首个测试区间，完成后不再向 GPU 提交。在此进程持有映射的 55 秒内启动游戏，退出后继续采样。v373 与 v374 的 Metal 组件 CDHash 相同。下表取两轮映射稳定存在时各 35 秒的计数差。

| 版本及时间段 | 由重叠触发的回退 | 全局查询 | 按表面查询 | 跳过无关队尾 | 两侧确认锁存 |
| --- | ---: | ---: | ---: | ---: | ---: |
| v373，16 至 51 秒 | 1371 | 1398 | 0 | 0 | 1386 |
| v374，15 至 50 秒 | 0 | 28 | 1399 | 1064 | 1406 |
| v386，15 至 50 秒 | 0 | 7 | 1548 | 1262 | 1558 |

v373 在独立进程退出后恢复按表面查询。v374 使用实际扫描槽的只读 SMMU 页表和 GPU 导入页索引检查每一页。只有确认冲突与当前所有图层无关后，才使用两个 GPU 环中最后一个可能的写入者作为等待目标。索引退化、范围冲突、页表不完整、缺少写目标或 GPU 恢复状态都会保守回退。相关页的对照实验用 `PadDisplayMedia alias` 在被扫描的亮度平面内部建立重叠，实机记录 106 次保护性回退。主机用例 `tests/pad_dpu_surface.cpp` 还覆盖了首尾、内部页和长度错误。

实机数据保存在 `out/v373-verify/cp-overlap.log`、`out/v374-verify/cp-overlap.log` 与 `out/v374-verify/alias-video.log`。这组对照的游戏平均帧率分别为 37.55 和 36.04，最低分别为 26.00 和 25.34。它证明了同步范围的变化，不能单独证明游戏平均帧率提高。最初两页由哪个进程创建，没有在 v373 留下直接证据。

v386 使用更新后的插件和调度重试逻辑。在 `out/v386-verify/cp-overlap.log` 的相同 35 秒内，17111 次 GPU 提交都有完整记录，4 个重叠页始终存在。1548 次检查确认重叠与扫描表面无关。此版本将锁忙重试单列，因此表中全局查询数和旧版的口径有差别。反例见 `out/v385-verify/alias-active.log`。NV12 直出期间，单独导入亮度平面的内部子区间触发了 145 次范围不一致保护，导入两段相交的子区间触发了 148 次重叠保护。

## 缩放时的缓冲区布局

2077 在 v373 的三个 drawable 都使用 1024×724 BGRA，分配 2,965,504 字节。UBWC 4.0 的计算结果为相同行距和 3,026,944 字节。缺口是 61,440 字节。旧版在进入布局计算前就只允许两种 3000 像素宽的几何尺寸。既不能直接放宽尺寸检查之后原地改写，也不能把压缩元数据当作线性像素交给显示控制器。

v375 的验证表明，仅在已提交的 drawable 下一次清除或完整覆写时尝试切换布局，仍不能覆盖该游戏实际提交的三张表面。`cp-scale-run.log` 记录了三次 DPU_PRESENT，`cp-scale.log` 中的 VIG 缩放状态为线性格式 0x237ff。验证压缩路径需要同时满足配对记录、缩放计数、物理管线格式和零解压错误。内核中为布局未知、映射不匹配或无法保留的压缩表面保留失败路径。

v376 在首次具备扫描证明的提交边界，用 GPU 将原画面转到独立的 UBWC 缓冲区。Metal 获取的屏幕截图正常，硬件解压却报错。对比两次独立的 48 组标志面采样，v376 的每个 12,288 字节标志面都有 704 个未触及的尾部字节。v377 用 GPU 预清理对齐至 768 行的整个物理存储后，这些字节全部有了合法的编码，解压错误和硬件回写错块依旧。因此移除了额外清理和空间开销。

v378 的同机读取提供了另一条证据。固件的全局 UBWC 配置是 `0x102e/3/1`，将最高 bank 位设置为 15。原机 FDT 的 `/memory/ddr_device_type` 为 8，对应 `qcom,sde-highest-bank-bit` 的编码 3，即位 16。GPU 和显示源管线使用 16。按照该 FDT 的 swizzle、static、bank 和 macrotile 字段重建全局配置，写入 `0x103e/3/1` 后读回确认。按板内 Mesa 的 `fdl6_get_bank_mask` 计算，BGRA8 的 4096 字节行距对应每行 16 个宏块，12032 字节则为 47 个，后者未触发该地址异或。只检查桌面会漏掉这处错误。

比较 `out/v374-verify/cp-linear-trace/scanout.ppm`、`out/v377-verify/trace/scanout.ppm` 和 `out/v378-verify/cp-trace/scanout.ppm` 可以看到线性正常、压缩错块和恢复正常的硬件回写画面。均由 CTL0 并发回写后缩小为 256×181，取自各自启动第 205 个采样点，画面内容随游戏镜头进度有差异。v378 正式场景恢复，加载阶段仍有错误，因而该次不能作为最终通过结论。

## 加载阶段的重复写入

v379 把 GPU 在两条环上实际提交的写目标和 DPU 已显示、待锁存及原始表面的物理页进行比对。v380 试过对原始 IOSurface 持有系统使用计数，直到两路显示接口都锁存了替代帧才释放。另两轮分别只在加载阶段关闭 type 7 通知和把 Metal 交付推迟到 GPU 完成时。每行取本次游戏启动前到退出后的计数差。硬件的粘滞错误位在清除前逐管线计数，同一帧可在多个管线上报错。

| 版本与日志 | 在屏写入 | 待锁存写入 | 原始表面写入 | 解压数据错误 | 元数据错误 |
| --- | ---: | ---: | ---: | ---: | ---: |
| v379 cp-load | 644 | 0 | 0 | 1300 | 0 |
| v380 cp-load | 679 | 1 | 0 | 1297 | 0 |
| v380 cp-rel | 711 | 0 | 0 | 1240 | 0 |
| v380 cp-post | 732 | 0 | 0 | 1300 | 0 |

加载场景中连续多个采样区间的每次锁存都紧跟一次对正在显示的压缩缓冲区的写入。把 GPU 写完作为扫描开始的条件只保护了读的一端。反向还需要在下一次写入前确认两路显示接口已经离开该缓冲区。v380 的系统使用计数实验已撤除。

v381 在解析 GPU 写入清单时检查物理页。已显示和即将锁存的目标都受到保护。发生冲突时，先释放 GPU 调度锁，等两路接口确认替代帧后再重新解析整份请求。等待期间不保留客户端映射指针。250 毫秒仍未释放就返回错误，超时不赋予覆盖权限。首轮 2077 的 879 次等待全部结束，最大 9511 微秒，3636 次压缩缩放提交期间没有在屏写、解压错误或 GPU 恢复。硬件回写见 `out/v381-verify/cp-trace/scanout.ppm`。

v382 在读取生产者完成状态之前预留即将扫描的物理页，覆盖线性和压缩两条 RGB 缩放路径。此时已获得 GPU 调度锁的写入由随后采集的完成状态覆盖。后续写入等待双路锁存。取消、停屏和映射替换分别释放相应的预留。只有解码器版本及三个全局寄存器验证通过后，新表面才能选择 UBWC。

### 画面对照和取数计数

独立客户端 `PadDisplayBench scaled` 和 `PadDisplayBench scaled noise` 生成渐变与固定伪随机像素。两种布局使用相同的着色器、1024×724 源图、(64,90,2872,2030) 目标区域和 120 Hz 时序。对照进程单独设置 `NM_DISABLE_UBWC_SCANOUT=1`。逐路检查四条 VIG 的格式、行距和缩放状态。若显示的是 3000×2120 桌面合成层，不能将其作为缩放直出对照。

对每种布局和图案各发起三次 `hw.opd2404_dpu_writeback=6`，两路完成且 8480 个边界都写入后，对 DSPP 输出的 636 万个活动像素做两侧独立的 64 位哈希。排除行间和缓冲区尾部的对齐填充。以下是 `out/v382-verify/pattern-full.log` 的 12 次结果，每组的线性与压缩输出一致。

| 图案 | 左半屏 | 右半屏 | 压缩路径四管线 total_bw 之和 |
| --- | --- | --- | ---: |
| 渐变 | 0x897988337d08f5cf | 0xd97a03b3e77fb979 | 25340 |
| 噪声 | 0x435d245dd90cbfeb | 0xfcb497e4e7943e0d | 202720 |

取数统计使用单个覆盖全高的区域。[原机驱动](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650/blob/0a4a245d2786bf25a9683cfc3839d6ee5b8562e4/vendor/qcom/opensource/display-drivers/msm/sde/sde_hw_sspp.c#L555-L621)定义了选择和读取方法。[接口说明](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650/blob/0a4a245d2786bf25a9683cfc3839d6ee5b8562e4/vendor/qcom/opensource/display-drivers/include/uapi/display/drm/sde_drm.h#L534-L549)未指定换算成字节的系数。只比较同样几何下的原始硬件读数。线性格式没有这个计数，掩码为零的样本必须排除。计数不覆盖整机 DDR 和 GPU 其他通路。

## GPU 恢复后的同步

v380 前两轮分别发生一次 GPU 停顿和成功恢复，三轮 `hw.opd2404_gpu_fault_reset` 读值均为 0。通过 IORegistry 的 `CaihongGpuGovernor` 查看 `RecoverHangs`、`RecoverRestarts`、`RecoverFails`，并核查上下文故障和中断故障。保留区第 254 扇区的 `PADBTGPU` 在重启 GPU 前写入，最后一次的序号为 2，见 `out/v380-verify/cp-trace/gpu-pre-reset.log`。该轮末尾截到的回写画面全黑，未用作画面正确性的证据。

此前 `surfaceFenceProgress` 提供的恢复代号被当成实时状态，曾经恢复过的 GPU 会一直停用按表面同步。v380 三轮因恢复代号造成的回退分别为 2909、3902、3900 次。新的处理在调度锁内为每次恢复记录第一个有效快照的已提交边界。两条队列的连续完成前缀到达该边界后，再按当前任务的写目标做判断。未恢复的抢占错误、缺少写目标和无法验证的重叠仍须保守处理。

在 v382 第二轮线性输出中，加载期间记录到两次恢复，`SCAN_WAIT` 的 `epochs`、`drained` 都增加 2，未出现持续的全局等待。v383 的缩放压缩场景也发生了一次恢复。保留区记录对应游戏进程 3899 的第 234220 号提交，单个间接缓冲区 2016 字节，导入写入数为零。渲染和分箱线程的间接缓冲区剩余长度均为零。该轮和 v382 第二轮线性输出不能用作无故障的性能对照。

### 取锁与实际进度

v382 首轮线性输出中，全局查询尝试为 327 次，按表面查询遇到锁忙 316 次，全局查询没有快照 306 次，实际得到未完成队尾 19 次。旧代码刚刚拿不到 GPU 调度锁，就用相同的锁尝试查询整个队列。v383 复用现有的完成通知及定时器，锁忙时保留队首表面，收到唤醒时若仍有未完成工作则重新查询写入者。在 v383 的 `cp-l3.log` 中，360 次延后查询里 16 次队列已空，334 次由定时器完成，8 次从唤醒中重新限定了写入者并跳过无关队尾，2 次沿用队列快照。全局查询 13 次，实际得到未完成队尾 10 次。

单独检查全设备是否有重复导入，无法发现 GPU 仅导入扫描缓冲区内部一小段的情况。现在对当前映射的全部叶页进行检查。重复使用同一套页表时可复用成功结果。扫描槽重新映射会分配新序号，GPU 导入或解除导入也会使缓存失效。v384 把 WindowServer 的临时首页查询改为仅固定物理页，省去 GPU 虚拟地址分配和该页的映射。布局登记表满或无法固定伴生缓冲区时拒绝注册，保留原有表面布局。

v384 的 504 字传输专项曾触发 `gpu-lock-wedged-16s`。复位前记录的围栏仍为测试前的 227161，但测量时已累计退休 248952 个任务，GPU 停顿、复位和上下文故障计数都是零。旧逻辑把每隔 4 秒各尝试一次非阻塞取锁的四次失败算成了一次持续持锁。新逻辑从原有的 500 毫秒 GPU 检查线程发布完成代号及任务进度。若相邻采样之间已经完成过检查，当前的取锁失败从一次重新计数。调度器无进展时仍保留连续四次取锁失败、五次围栏无进展的保护。`tests/pad_a750_progress.cpp` 覆盖持续争用、真正停滞和代号回绕。

### 调度锁复测

v385 使用和 v384 相同的 Metal 插件以及相同的已签名传输程序。四个 16 KiB 填充命令产生一段 504 字的间接缓冲区。该长度与 v383 停顿时记录的长度一致，未确认指令内容完全相同。

| 场景 | 完成提交 | 耗时 | 最慢一次 | GPU 恢复 |
| --- | ---: | ---: | ---: | ---: |
| 原场景 | 50000 | 8.628 秒 | 5.25 ms | 0 |
| 连续传输 | 250000 | 55.882 秒 | 6.01 ms | 0 |
| 同时运行缩放直出 | 100000 | 19.466 秒 | 6.90 ms | 0 |

第二轮有两次看门狗尝试取锁失败且调度检查代号已前进。第三轮的缩放客户端分三段各提交 720 帧，观测到 720、720、721 次双侧锁存，对应 119.99、119.83、119.99 Hz。记录位于 `out/v385-verify/transfer-504.log`、`transfer-held.log`、`transfer-scanout.log`。仓库中的 `PadTransfer` 增加了末尾的 65536 字节回读校验，`transfer-verified.log` 记录了四段 504 字提交和最终回读的 391 字提交。

### 内部别名和 GPU 停顿

v386 在检测到停顿且 GX 可访问时，额外记录核心的读指针、RBBM 状态和当前、上一段指令的来源。v383 的 BR 值来自内存影子，CX 读数不能当作 GX 状态。旧记录不足以判定停顿的具体指令。v386 的三组各 35000 次、三组各 140000 次传输都完成了 65536 字节的回读，未发现不符。见 `out/v386-verify/switch-504.log` 和 `switch-long.log`。v388 使用 v383 的 Metal 插件与 v387 的内核，六轮游戏也没有复现停顿。不能据此把早期 GPU 恢复归因于某个插件。

v387 把整段可写导入与在屏、待锁存的物理页比较。即便映射只覆盖一个 IOSurface 内部的页，且没有命中开头、中间或末尾的采样页，也要等实际显示所有权释放。定向客户端 `PadDpuAlias writer` 提交替代帧后向上一张线性表面的内部子区间发出写入，`scanout` 只保留同样的映射。在 v390 上，前者发生 523 次别名等待，后者没有新增别名等待，超时为零。见 `out/v390-verify/interior-{write,read}.log`。

## 游戏内的配对测量

在 v384 和 v385 分别按线性、压缩、压缩、线性及相反的顺序运行。游戏版本 2.5，1024×724，Custom，低纹理，FSR2 Quality 参数 3，关闭垂直同步与帧生成。采用相同插件及面板时序，不截图，不开详细提交日志。开跑前仅等待设备自然降温。下表每格为该次 `summary.json` 的平均和最低 FPS。

| 版本 | 第一轮 | 第二轮 | 第三轮 | 第四轮 |
| --- | --- | --- | --- | --- |
| v384 | 线性 36.56 / 25.66 | 压缩 35.91 / 25.15 | 压缩 36.47 / 25.77 | 线性 36.32 / 25.46 |
| v385 | 压缩 37.65 / 26.23 | 线性 36.96 / 25.99 | 线性 36.22 / 25.04 | 压缩 36.38 / 25.64 |

压缩与线性的平均值分别为 36.60 和 36.52，逐对差值为 −0.65、+0.15、+0.69、+0.16 FPS。中位数分别为 36.43 和 36.44。单独看平均值约 +0.24%，未证明稳定的帧率提升。压缩路径的 62 个四管线直出采样，取数计数中位数 84676，约为同尺寸高熵噪声的 41.77%。该对照反映画面可压缩性，不能据此推算相对线性路径的整机功耗降幅。

八轮合计 29733 次缩放 RGB 提交，7653 次写入冲突全部在释放后继续，在屏写入、待锁存写入、解压错误、GPU 恢复与超时均为零。33669 次按表面查询、135 次全局查询，76 次全局查询确实有待完成工作。页表核对复用 33011 次，实际检查 874 次。原始日志和汇总见 `out/v384-verify/ab.json`、`out/v385-verify/ab.json` 及 `out/v385-verify/results.json`。v384 另开的 `cp-udiag` 记录了约 16 MiB 提交日志，平均 31.56、最低 22.10 FPS，仅用来分析命令长度。

扩展到 v384 至 v387，八对共 16 次无截图运行的线性与压缩平均帧率分别为 36.269 和 36.254，最低帧率的均值分别为 25.443 和 25.433。两种布局相差 −0.04%，不能证明平均帧率改善。15106 次写入冲突均在显示释放后继续，未检测到在屏写、待锁存写、解压错误或等待超时。122 个有效压缩样本的四路取数计数中位数为 84971，是相同几何下不可压缩噪声的 41.92%。此比值只适用于两种压缩内容的比较。详见 `out/v387-verify/results.json`。

## 独立显示命令和相同布局的翻页

v389 为 A750 的单条 `NM_CMD_PRESENT_SCANOUT` 提交保留资源引用、围栏和缓存同步，跳过三维绘制状态。带渲染或布局转换的提交保留完整序列。在 `PadDisplayBench standalone noise` 的两轮 756 帧中，各 753 次独立交付的 PM4 长度从 325 个 32 位字减至 21 个，另 3 次转换不变，左右半屏全帧哈希匹配。关闭逐次日志后交替运行八轮，每轮统计 720 帧。各轮 P50 的中位数，提交至调度从 240.05 降至 230.26 微秒，提交至完成从 417.69 降至 407.32 微秒。见 `out/v389-verify/present-commands.log`、`standalone-ab.log` 和 `standalone-stats.log`。独立交付的改善不能外推为每帧游戏耗时的同等减少。

v390 只有在两侧接口锁存完成且布局一致时才复用管线状态。几何、格式、行距、压缩状态、视频色彩转换、活动图层变化时重新配置。压缩像素与元数据地址、视频亮度和色度地址一起更新，保留四路解压错误检查、提交屏障和完成检查。对同一内核切换 `hw.opd2404_dpu_reuse_layout`，每次取稳定区间 `DPU_PROGRAM` 的增量计算平均值，再对同组取中位数。

| v390 场景 | 轮次 | 每次写寄存器次数 | 配置耗时，微秒 | 降幅 |
| --- | ---: | ---: | ---: | ---: |
| 1024×724 缩放及叠加层 | 8 | 220 → 15 | 155.83 → 28.61 | 81.64% |
| NV12 | 4 | 284 → 11 | 171.30 → 9.91 | 94.22% |
| P010 | 4 | 284 → 11 | 167.30 → 9.74 | 94.18% |

详见 `out/v390-verify/layout-ab.log`、`media-nv12.log` 和 `media-p010.log`。游戏中 3161 次缩放提交有 3123 次只更新地址。不同管线、时钟和画面下的绝对耗时不得互相替代。

## 专项复现方式

在 Linux 工作区执行 `bash scripts/build_pad_display_bench.sh vNNN` 只编译工具。所有工具均为独立客户端，不替换系统文件。仅在获授权的专项场景使用相应客户端。

- 运行 `PadDpuAlias 55` 并在确认两段映射已建立后立即启动 2077 的 `-benchmark`。采集 `hw.opd2404_dpu_regs` 中的 `FENCE_FALLBACK`、`FENCE_SCOPED`、`MANIFEST`、`DPU_PATH`。用两次采样的差值，避免把启动阶段的旧数据归给游戏。
- `PadDisplayMedia alias` 用两个重叠导入覆盖亮度平面内部的同一页。须同时观察 `PLANES` 中的实际视频直出与 `FENCE_FALLBACK` 计数。若只有合成后的桌面在扫描，该轮只验证了无关映射。
- 对游戏进程使用 `NATIVE_METAL_LOG_DPU_IOS=1` 可记录首次导入的格式、行距、分配大小、布局计算和提交状态。只有提交后的管线实测才计为直出。热状态、图形参数及是否在游戏期间抓图应分别记录。

## 颜色与显示时序

`scripts/prepare_pad_dpu.py` 校验本机 stock FDT 中的屏幕拓扑和 DSI 命令。每路 1500×2120，DSC 1.2 的切片尺寸为 750×20，链路为 8 bpc。首帧继承固件已建立的电源及 PHY 状态。四个编码器的有效寄存器必须能生成一致的 PPS 才允许在唤醒时重新编程。128 字节 PPS 加包头超过了命令 FIFO 容量，使用了独立只读映射。v371 的 `pre-dsc.log` 和 `dsc-modes.log` 记录四路配置和五次恢复。无外接显示器的测试不能证明 DP 热插拔或外屏颜色正确。

v368 在 30 Hz 并发回写时曾复位。诊断保留区记录了第 5 步，提交后尚未等到两路完成。当时处在第 430 行，FSR 为 0x400，没有 XNU panic。固件的固定取数起点在长前廊下会提前约 25 ms 启动下帧。v369 按每个模式的总行数减 24 行设置两路 INTF 的取数起点，并校验读回。原复现步骤及额外三轮 24 次切换、48 次回写均完成。详见 `out/v368-verify/trace/dpu-step.log` 和 `out/v369-verify/wb-modes.log`。

回写目标是独立的内核缓冲区。两侧均完成、退出回写且四个分片共 8480 个行边界均写到才记成功。静止桌面上，混合器校验值保持 0xd80ea28f，开启矩阵和曲线后 DSPP 输出变为 0x39aac644，恢复后回到原值。独立进程核对全部 771 个伽马采样点和 9 个矩阵系数，见 `out/v367-verify/wbcolor-live.log`。该证据覆盖数字链路，不代替物理面板色度测量。

## v393–v405：完整 DPU 对齐与四处根因修复

对照同机 Android 基线，v393–v402 补齐了 SM8650 DPU 10.0 的电源、时钟、QoS、色彩与冷复位链路：

- **RPMh 聚合与电源/DVFS/QoS**（`package/PadRpmhVote.{h,cpp}`、`package/PadDpuPower.{h,cpp}`）：在 APSS RSC DRV2（TCS 2）聚合 DPU、Camera、Iris 与 CpuFreq 对共享 ARC（`mmcx.lvl`、`mx.lvl`、`mxc.lvl`）与 BCM（`MM0`、`MM1`、`SH0`、`MC0`、`ACV`）的投票；支持 `MDSS_CORE_GDSC` + DSI PHY 深睡塌陷与唤醒、`hw.opd2404_dpu_cold_reset` 完整冷复位重建、`MDP` 自动 DVFS（活跃下限 `325 MHz` SVS，按需升至 `402/514 MHz`，通过 PLL1 停靠无毛刺切换）以及原机 FDT 的 VBIF/SSPP/WB QoS 与 CDP 配置。
- **DSPP 色彩扩展与 LUTDMA**（`package/PadDpuColor.{h,inc}`、`package/PadDpuLutDma.h`）：支持 IGC、17³ 3D Gamut（LUTDMA 加载）、Dither 0..3、PA HSIC 与 Dim 控制，并保留 `hw.opd2404_dpu_{igc,gamut,dither,hsic,dim}` 开关与写回比对。
- **`CTL_START` 与 CWB1 修复（v402）**（`package/PadDpuBringup.h`、`package/PadDpuWriteback.inc`）：移除 video-mode 下非法写入的 `CTL_START`（`0x1601c = 1`），`CTL_STATUS`（`0x64`）从 `0x30` 恢复为 `0x01`；修正 `SPLIT_DISPLAY_EN` 写入并为并发回写补齐 6 次 pre-arm 重试循环。在 `v402`（内核 `1d7febae...`，见 `out/v402-verify/matrix-abc.txt` 与 `phase-d-clients.txt`）上完整通过 Phase A–D：
  - Phase A：IGC / Gamut 17³ / Dither 0..3 / HSIC / Dim 全帧回写逐位匹配与恢复（`lut ok=6 fail=0`）。
  - Phase B：7 档刷新率（`30/48/50/60/90/120/144 Hz`，实测 `29.96/47.54/49.68/59.74/88.85/120.54/141.57 Hz`）+ CABC 0..3 + Auto-Hz + DVFS 全部无错。
  - Phase C：2× 深睡塌陷（`gdsc=0 mdss_ahb=0`）及唤醒恢复、`cold_reset` 与 3× `cold_reset -> active DMA0 -> first CWB`、15/15 并发 CWB 压测（`STRESS_FAIL=0`），累计 `45/45` CWB `failed=0`、`underrun=(0,0,0)`、`SMMU fsr=0x400`。
  - Phase D：`PadDisplayColor`、`PadDisplayMedia`（`nv12=311`、`p010=156`，`video address` 平均 10 写/次、`9.52 µs`）、`PadDisplayBench`（`scaled` `119.97 Hz`、`scaled noise` `119.99 Hz`）、`PadDpuAlias`（`live_write=0`、`SCAN_WAIT timeout=0`）全通。

随后在完整验收中定位并根治了三处隐藏问题（最终版本 **`v405`**，内核 `f8ebd27f...`、`boot.fat` `f6b264e2...`、`NativeAdrenoMetal` CDHash `2e5eeefb...`，见 `out/v404-verify/` 与 `out/v405-verify/`）：

1. **`v403` `NMV2Event`/`NMV2SharedEvent` CPU `memcpy` 竞态**：修复 `v402` 2077 R2 `PADBTGPU` `fence=61131` 挂起（`CP_STATUS_1=0x8005060e`），移除 `_signalFromGpuOrCpu:` 中 `_completionQueue` 的延迟 CPU `memcpy` 与 `mark_cpu_written`，并在 `encodeWaitForEvent:value:` 对 `signaledInSelf` 设置 `gpuPoll=0u`。
2. **`v404` 未缩放伴生 RGB UBWC 扫描保护**：扩展 `package/PadDpuScanout.inc` 中 `padReserveScanout` 与 `padWatchScanout`，除 `geom.scaled()` 外同时保护 `padSlotCompMem[slot] != nullptr` 的未缩放伴生 RGB 直出表面（保持只读槽查找与 `'BGRA'`-only 回退，不触碰 `WindowServer` 原地 `'&BGA'` 桌面），消除 3DMark SNL 的 `UBWC_STATUS data_errors=204`。
3. **`v405` 截屏同步与 60 Hz 加载屏限速**（`drivers/PadNativeMetal/objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm`）：为 `WindowServer`/`replayd` 对非 `'&BGA'`/`'&w4a'` 线性 `IOSurface` 的直写在 scheduled 信号前等待 `nm_v2_wait_fence`（并禁止 `replayd` 升 UBWC4，回退开关 `NATIVE_METAL_DISABLE_CAPTURE_SYNC=1`），彻底消除 SNL `screencapture` 顶部透明带（SNL/WLE + 3×PNG + 3×TIFF 8/8 零透明行）；同时恢复 `v359` 的 60 Hz 轻量加载屏自旋限速（保留 `kNMV2PresentNow`），`PadDisplayBench scaled` 维持 `119.98 Hz`，SNL 加载帧减少 64%。

`v405` 完整六项验收见 `docs/gpu-acceptance-criteria.md` 与 `out/v405-verify/`（两轮启动合计 `84,025` 次 UBWC 检查零错、`105,012` 个 GPU job `RecoverHangs=0`、`162,040` 帧 `underrun=(0,0,0)`、`WindowServer` 零报错、10/10 截图肉眼核验无伪影；同热环境 `v359` 原包 A/B 实测 `v405` SNL `12.27` vs `12.14 FPS` `+1.12%`、WLE `24.75–24.83` vs `23.98 FPS` `+3.2–3.6%`）。

## v515–v517：DPU 剩余特性完整适配与实机验收

在 `v515`–`v517` 上补齐了 SM8650 DPU 10.0 面向 `macOS 27.3 (26C62)` 的全部剩余未实现项（最终验证版本 **`v517`**，内核 `d19f0ff2...`，`boot.fat` `53b43499...`，见 `out/v517-verify/`）：

1. **原机 QDCM 工厂校准与自动 Dither**（`scripts/prepare_pad_dpu.py`、`package/PadDpuLutDma.h`、`package/PadDpuColor.inc`、`package/KernelSupport.c`）：
   - 解码本机 `out/android-qdcm-nt36532.json` 提取 `23926_StandardP3` 与 `23926-D65-HDR` 的 257 项 IGC、4913 项 17³ 3D Gamut（按 DSPP 轴序 `a0=G, a1=R, a2=B` 及 LUTBUS `(c0=G, c2=R, c1=B) << 4` 由 `buildGamutTable` 打包，放入 `__DATA_CONST,__const` 避免占满 `__PRELINK_TEXT` 空洞）以及 NT36532 原厂 4×4 LUMA Bayer 抖动矩阵；
   - `hw.opd2404_dpu_igc` / `hw.opd2404_dpu_gamut` 扩展至 `0..4`（`3=QDCM StandardP3`, `4=QDCM D65-HDR`）；
   - `hw.opd2404_dpu_dither` 默认设为 `4`（自动模式）：8-bit SDR 桌面保持关闭以确保 CWB 逐位一致，当扫描 10-bit `l10r` / `P010` / `FP16 RGhA` 或 HDR `ColorID >= 103` 时自动开启 LUMA 抖动（`dither=3, dd0=0x3`），退出后自动归零。
2. **Display P3 / HDR ColorElements 与目标 EOTF 联动**（`package/PadDpuColor.inc`、`package/PadDpuScanout.inc`、`package/PadDpuVideo.inc`、`scripts/build_pad_display.py`）：
   - 发布 `ColorElements 100..106`（含 `104` P3 10b PQ、`105` BT.2020 10b PQ、`106` BT.2020 10b HLG）、`SupportsPQEOTF=Yes`、`SupportsHLGEOTF=Yes` 与 `DefaultColorSpaceIsSRGB=No`（匹配真实 Display P3 色域原色），并将 SSPP `UCSC`/`FP16` 与 `PadDpuVideo` 目标传输函数由固定 `Sdr` 改为动态 `padDstTransfer()`，切换 `ColorID` 时联动使布局缓存失效并自动套用 HDR QDCM LUTDMA 校准。
3. **硬件翻转（`IOMFBDisableFlip=No`）与 `26C62` 变换编码实证**（`package/PadDpuColor.h`、`package/PadDpuScanout.inc`、`package/PadDpuVblank.inc`）：
   - 通过实机 WindowServer `CATransform3D` 探针测出 `26C62` `IOMobileFramebufferLegacy` `request + 0x268 + l*4` 的真实编码为：`0=Identity`、`5=H-flip (FLIP_LR)`、`4=V-flip (FLIP_UD)`、`2=180° (FLIP_LR|FLIP_UD)`，`1/3/6/7` 为 90°/270° 旋转/转置须拒绝；由 `pad_dpu::decodeIomfbTransform()` 统一解码，并增加 `padPipeFlipMask` 确保退回非翻转时清除 `SSPP_SRC_OP_MODE` 残留位；
   - `v516` 实机测试发现 SM8650 DPU 10.0 在 `UBWC_4 + FLIP_LR + QSEED3 + SW_PIX_EXT` 同时启用时会在数帧后锁死 `CTL0_FLUSH`（`PADBTDPU pending=0x80460807`），因此 `v517` 对 `scaled/yuv + flip` 保留安全回退给 WindowServer 合成，非缩放 `H/V/180°` 全走 DPU 硬件翻转（实测 `0x80002001` / `0x80004001` / `0x80006001` / `0x80000001` 全部 `reject=0 uerr=0 UBWC data_errors=0`）。
4. **外接 DP DPU 对等适配**（`package/PadExternalDisplay.cpp`、`package/PadDp.{h,cpp}`）：
   - 发布 `ColorElements 200..205`（含 P3 10b PQ 与 BT.2020 10b HLG）、`SupportsPQEOTF=Yes`、`SupportsHLGEOTF=Yes`、`IOMFBDisableFlip=No`；`kickOnce()` 读取表面 `TransferFunction` 与 `0x268` 变换并通过 `opd2404_dp_dpu_flip_ex` 对 `DMA4/5` 双 LM 镜像翻转。

### 已知边界与待验证项

- 本轮 `v515`–`v517` 未接入物理外接 DisplayPort 显示器，外接 DP 的新特性已完成代码对等适配、内核编译与 `ioreg` 属性核验，物理热插拔实测需在接入外接显示器时进行。
- `scaled/yuv + flip` 与 `90°/270°` 旋转按硬件边界由 `padExtractSwap` 拒绝并交由 WindowServer GPU 合成，避免 SM8650 `QSEED3 + FLIP_LR + UBWC` 管线锁死。
- `0x12f4`（`SPLIT_DISPLAY_EN`）在 SM8650 `ACTIVE_CTL` 下读回为 `0`（与 ABL 引导一致）。
- `PadDpuPower` 与 `PadCamera`/`PadIrisPlatform` 共享 DRV2 上的 `mmcx.lvl`/`mx.lvl`（Camera/Iris 已有 `C=5/I=5` 投票；DPU 仅请求 `3` = SVS）。

## v518–v519：`UBWC_STATUS` 绝对清零（双根因定位与根治）

自 `v468`（切换到 `opd2404-adreno740-pr39`）起，`v496`–`v517` 均出现非致命 `SSPP_UBWC_ERROR_STATUS` 计数（`v517` 3DMark 期间累计 `907` 次）。`v518`–`v519` 逐层定位并根治了隐藏在其中的两处独立根因：

1. **`v518` 内核 `UBW4`/`UBWC` 重复注入导致 `padUbwcSurfaces[]` 永久泄漏**（`scripts/build_pad_a750_dma.py`、`package/PadA750CacheRanges.inc`、`package/PadDpuUbwc.h`、`package/PadDpuVblank.inc`）：
   - `opd2404-adreno740-pr39/NativeAdrenoUserClient.cpp` 已上游化 `UBW4`/`UBWC`/`DPUQ` 钩子（调用强覆盖 `native_adreno_note_ubwc_*`），但 `build_pad_a750_dma.py` 仍保留旧 `m51-flex` 文本替换且锚点继续命中，导致每次 `SET_METADATA("UBW4")` 将引用计数叠到 `users=2`、随后 `SET_METADATA("UBWC")` 仅减为 `users=1` 并改写 `comp->metadata="UBWC"`，释放时永远无法清零，永久泄漏 1 个槽位；64 槽耗尽后触发 `crc=-2`/`prc=-2` 退回线性，且已泄漏的物理地址被复用到线性 `IOSurface` 时被 `directSlot()` 误判为原地 UBWC4。
   - 保护旧注入仅在无上游钩子时生效，将表扩容至 `128` 槽，并在 `hw.opd2404_dpu_regs` 新增 `UBWC_TABLE` 实时计数（`direct/comp/peak/added/rejected/cleared`）。`v518` 实测泄漏与稳态错误完全消失（`rejected=0`、`added == cleared + live`），仅暴露第二处首帧错误。
2. **`v519` XNU `pmap_batch_set_cache_attributes_internal()` 批量 `WCOMB` 漏刷 D-Cache**（`patches/xnu/opd2404-pmap-batch-wimg-flush.patch`、`patches/xnu/edge-series`）：
   - XNU 单页路径 `pmap_set_cache_attributes_priv()` → `pmap_sync_wimg()` 在 `VM_WIMG_COPYBACK/INNERWBACK/WTHRU → VM_WIMG_WCOMB` 时执行 `FlushPoC_DcacheRegion`（`DC CIVAC`），但多页批量路径 `pmap_batch_set_cache_attributes_internal()`（`IOSurfaceCreate(kIOMapWriteCombineCache)` 使用）仅针对 `VM_WIMG_RT` 执行且在非 Apple 平台只用 `DC CVAC`；`v468` 修复 `NativeAdrenoPagesUncached()` 的 16 KiB `ppnum` 后，`NativeAdrenoVm::map()` 对 `owner_uncached_` 表面不再做首次清缓存，致使新建 WCOMB `IOSurface` 残留的旧脏缓存行在首帧 GPU/DPU 渲染后回写覆盖 UBWC4 数据。
   - 在 `!APPLE_ARM64_ARCH_FAMILY` 下将 `pmap_batch_set_cache_attributes_internal()` 对齐 `pmap_sync_wimg()` 并在 Pass 3 调用 `FlushPoC_DcacheRegion()`（`DC CIVAC`）。

`v519`（内核 `675cfa99...`，`boot.fat` `76473aba...`，证据 `out/v519-verify/ubwc_gauntlet_v519.log`）实机连续跑完开机桌面 + Cyberpunk 2077 `-benchmark` + 3DMark SNL #1 + WLE #1 + SNL #2（累计 **`46,872`** 次硬件 UBWC 检查、81 次表注册、76 次释放）：
- **`UBWC_STATUS: checks=46872 data_errors=0 meta_errors=0 last_data=0 last_meta=0 pipes=0`**（开机、CP2077 及 3 轮 3DMark 全部逐秒采样均为 **0**）；
- **`UBWC_TABLE: direct=3 comp=2 peak=13 added=81 rejected=0 cleared=76`**（`3 + 2 + 76 = 81`，零泄漏、零拒绝）；
- `hw.opd2404_gpu_fault_reset=0`、`IRQ_DIAG underrun=(0,0,0)`、`SCAN_WAIT timeout=0`、`LIVE_VIG0 uerr=0`。
