# Mobile Terminal 验证记录

## beta：首次写页、系统调用与 Chromium 原生 Wayland，2026-12-19

对照 [`d21b013`](https://github.com/northws/Mobile-Terminal/commit/d21b013bed3aceda97f298e73f96eeb2af1d7cc3)，**两边都打开进程内并行**。荣耀 MagicPad3 Pro 13.3，HONOR YLP-W00、SM8850P、Android 17 / API 37、Adreno 840、4 KiB 宿主页。8 vCPU、8 线程的两种高频系统调用都快约 2.28 倍；紧密和离散首次写入分别节省 21.6% 和 18.6%。四核写页仍不及单 stub，不能把同进程并行设成所有任务的默认值。[内核原理及命令](uml-parallel.md)和[浏览器复现](uml-chromium.md#chromium-亲和性对照)。同日后续各节是旧版本记录。

### 固定工作量，关闭诊断

真机 ADB 独立 512 MiB UML，固定 4 KiB 客体页，`--pin` 只绑定客体 CPU。不改 Android 调度、频率或亲和性。每个配置交错启动 3 次，每次预热 1 轮，再取 9 轮墙钟中位数；表中再取三次启动的中位数，单位 ms。变化率基于未显示舍入前的启动摘要。`关闭` 用新版内核、相同 vCPU 和线程数、关闭并行开关另测，**不是单线程**。关闭时 8 个线程争用原有单 stub，不能把对它的比值称作八核扩展率。

| vCPU / 线程 | 每轮负载 | d21b013 开 | 新版开 | 耗时变化 | 新版关闭 |
| --- | --- | ---: | ---: | ---: | ---: |
| 4 / 4 | 30 MiB 紧密首次写 | 108.659 | 95.925 | −11.7% | 73.445 |
| 4 / 4 | 30 MiB 离散首次写 | 121.857 | 95.140 | −21.9% | 83.047 |
| 4 / 4 | 96,000 次 gettid | 80.739 | 70.558 | −12.6% | 204.045 |
| 4 / 4 | 96,000 次混合调用 | 92.197 | 74.811 | −18.9% | 216.869 |
| 4 / 4 | 整数计算 | 136.152 | 136.372 | +0.2% | 541.243 |
| 4 / 4 | 128 次权限切换 | 31.195 | 31.214 | +0.1% | — |
| 8 / 8 | 30 MiB 紧密首次写 | 91.135 | 71.418 | −21.6% | 153.909 |
| 8 / 8 | 30 MiB 离散首次写 | 89.016 | 72.430 | −18.6% | 194.092 |
| 8 / 8 | 96,000 次 gettid | 171.701 | 75.349 | −56.1% | 433.881 |
| 8 / 8 | 96,000 次混合调用 | 180.463 | 79.361 | −56.0% | 476.935 |
| 8 / 4 | 96,000 次 gettid | 87.973 | 69.619 | −20.9% | — |
| 8 / 4 | 96,000 次混合调用 | 92.487 | 75.976 | −17.9% | — |
| 8 / 8 | 整数计算 | 103.130 | 104.404 | +1.2% | 978.267 |
| 8 / 8 | 128 次权限切换 | 121.010 | 126.319 | +4.4% | — |

`mixed` 依次直接调用 `gettid/getpid/getuid/clock_gettime/sched_getaffinity`，验证每次结果，没有按 syscall 编号走捷径。八线程 `gettid` 三次启动为 75.349 / 76.271 / 74.905 ms，混合为 79.361 / 78.218 / 81.731 ms。即使如此，两种调用的四线程中位耗时仍略低。四核离散写入三次是 50.626 / 95.140 / 96.983 ms，波动明显，不取最快一轮作为结论。

**权限切换的代价。** 直接在自旋连续命中后把上限从 10 放宽到 32 µs，八线程权限切换从 118.329 增至 156.487 ms。试过四次命中才升至 20 µs，两次启动的 `gettid` 仍需 95.660 ms。最终按停组代号暂缓 32 次发放再允许加长自旋。上表为重新交错测的结果，仍有 4.4% 回退。八线程撤销加确认每次启动的 P95 取中位由 2.547 增至 3.400 ms，P99 由 16.945 增至 17.782 ms。恢复加确认 P99 由 15.208 降至 14.972 ms。不能据此承诺改善所有延迟。

### 写页与等待分解

每轮 96 个新匿名块，每页写 1 字节。紧密组连续排布，离散组每隔 8 MiB 放一个块。计时后先查 `mincore`，再逐页读回，最后解除映射。320 KiB 离散组写入 7,680 页，基线驻留中位 8,060 页，新版 7,680 页。早期直接扩大窗口的候选在 128 KiB 负载曾驻留 7,917 页，因此最终版只沿用上一流有后续缺页佐证的跨度。以下是额外的 4 / 4 离散组，每组两次启动，每次预热后五轮。页数为两个启动中位数的平均，耗时单位 ms。

| 每块 | 实写页 | 旧 → 新驻留页 | 旧 → 新耗时 |
| --- | ---: | ---: | ---: |
| 64 KiB | 1,536 | 1,726 → 1,536 | 38.547 → 45.778 |
| 128 KiB | 3,072 | 4,877 → 3,072 | 66.652 → 64.835 |
| 1 MiB | 24,576 | 27,046 → 24,719 | 369.419 → 291.471 |

短流少分配不等于更快。64 KiB 紧密组也从 29.839 增至 33.972 ms。1 MiB 新版仍有少量额外驻留。额外验证 `prefault=0` 时 64 KiB 离散组只驻留 1,536 页。客体驻留页不等于 Android RSS。

诊断组每配置单独启动两次，每次预热加九轮，以下使用每次关机的事件总计，**不拿诊断耗时和正式计时混算**：

- 4 核紧密组映射末批提交从 4,662 / 4,832 批降至 3,880 / 4,073 批；离散组从 4,702 / 4,822 降至 4,079 / 3,887。新增 `map_kernel_*`、`map_stub_*` 后可见控制端仍频繁入睡。另测两侧分别自旋 0/0、10/0、10/10、25/0、40/0 µs，延长控制端等待没有稳定优势，未保留这组调参接口。
- 8 线程 `gettid` 每次启动约 96 万次交接，UML 端实际睡眠从 378,791 / 559,994 次降至 78,854 / 87,145 次，stub 端从 439,970 / 601,505 降至 106,353 / 115,898 次。混合组 UML 端从 592,628 / 561,992 降至 89,178 / 85,243 次。另以双倍调用数开启 `--observe --metrics`，仅执行线程采样窗口累计 CPU 时间约 20.10 → 9.63 秒，不含 UML 内核和控制线程，不能据此推算整机能耗。
- 新版八线程纯计算的同一宿主 TGID 八个执行线程在 120 ms 窗口内合计约 589 ms CPU 时间，9 个窗口均有重叠。不是 8 个独立进程的结果。

### Chromium 原生 Wayland 真机

隔离 APK 在前台创建真实 Android `GraphicsView`，每轮确认 Wayland 顶层窗口、焦点、有效 surface、TAWC 帧计数增长、`xwayland_running=false` 和 `x11_surfaces=0`。GPU 合成和光栅化均已启用。6 vCPU、3 GiB、UML 并行开启，私有管道查到浏览器实际掩码 `auto=1-3` / `off=0-5`，Node 保持 `0-5`。每轮 120 次 CDP 指针点击，另有同一 Node 进程内的 4 个计算线程。`off` 只取消 Chromium 绑核，**不关闭 UML 并行**。

Debian Chromium 156.0.8078.149，926 × 507 CSS 像素、DPR 3。新版先按 auto/off、off/auto、auto/off 跑三对，再新建测试盘反序跑三对，共 1,440 次输入。先算每轮分位数，再对每个策略六轮取中位数；后台 M/s 是每秒百万次整数迭代。第二次 rAF 代表渲染进程的回调，不是实际屏幕显示时间。

| 策略 | 处理函数 P50 / P95 / P99 ms | 第二次 rAF P50 / P95 / P99 ms | 回调间隔 >100 ms | 后台 M/s |
| --- | ---: | ---: | ---: | ---: |
| auto | 7.65 / 32.35 / 47.20 | 376.80 / 907.30 / 1,387.05 | 317 / 433 | 567.57 |
| off | 7.95 / 30.20 / 44.25 | 312.50 / 726.10 / 869.40 | 378 / 496 | 546.78 |

不改默认亲和性。`off` 的第二次回调中位更短，但 P95 在两次启动中方向相反，`auto` 后台吞吐约高 3.8%。旧内核另做三对，处理函数 P95 为 38.8 / 31.1 ms，第二次 rAF 中位为 409.8 / 342.2 ms；旧版没有把视口数值写进 JSON，仅作参考，不能据此推断内核带来稳定的浏览器提速。

重编 Chromium 的视频组另测 `uml-affinity`，926 × 507、DPR 2.625，H.264 720p30，20 秒、600 帧，SHA-256 `765b22bc122336ac0e6a25399c232ae00cafe0f9491a2e37a8ca532843f6bdb5`。Windows 直接把二进制作为 ADB 标准输入时，素材在偏移 558 的 `0x1a` 处被截断；改用 Base64 传输，启动前核对设备文件，播放后核对客体副本。只统计片源一致、`MediaCodecVideoDecoder`、`platform=true` 且完整播放到结束的轮次。四后台线程时，三对交错测试累计掉帧比例为 `auto` 1,082 / 1,788（60.5%），`off` 1,373 / 1,792（76.6%）。计数起点不含预加载的帧。`auto` 三轮分别掉 219、414、449 帧，波动大，不能称为流畅播放。

把同一视频测试的后台计算改为 `--workers 1` 再跑三对。`auto/off` 处理函数 P95 从 47.2 / 40.5 ms 降至 18.3 / 19.0 ms，但累计掉帧仍为 1,454 / 1,796（81.0%）和 1,456 / 1,792（81.3%）。说明降低这个后台负载不足以解决掉帧。测试同时包含全屏颜色切换、CDP 输入与播放，并非纯播放基准。下一步需要分开采样解码、Viz 合成与 Wayland 提交的等待时间，而不是仅调 vCPU 数。两种视频负载和两轮新版输入测试共 24 个前台窗口，2,880 次输入；每次测试盘均正常关机并通过 ext4 检查。另有旧版 6 个窗口，不纳入新版汇总。

### 回归与隔离包

- 锁定 UML `32e5e10b81d8882bdaf77b71e4106a941840c750`，第七份补丁 SHA-256 `8b0c1b30cf3ceb3c35d27d945b764c792d493380fb5ee60f26feb24a81eca487`。按顺序应用七份补丁，比对构建树 35 份文件后反向恢复。NDK r29、API 30，`build-uml --core-only` 生成 4 / 16 KiB 两套，`.syscall_stub` 为 1,416 / 1,428 字节。图形库与 Debian 模板沿用锁定缓存，模板 SHA-256 `4c499ea9213384c42c76d52f4ad66c307ae9f6ea9a60183646cca9dcf8423282`。
- WSL 主机 `test-host` 通过，含 Rust 4 项、PTY、Wayland、Vulkan、同步、umnetx；缺少 Node 和可写 X11 socket 目录的两类跳过项分别用 Windows Node 24.19 和隔离挂载命名空间内的 Xvfb 补测通过。GCC 与 Clang ASan/UBSan 提取并执行实际内核函数，两个页大小各 75,000 组区间和 75,096 组 PFN，并覆盖写流重置、跨 PMD、提前终止、短流提示、零自旋、超时退避和撤销后暂缓加速。
- 全系统 ARM64 QEMU 使用 Debian Linux 6.12.121 外层内核，4 / 16 KiB 分别 11 次内层启动通过，含混合调用、零预取、futex、建池回退和低 PID 上限四进程压力。早期候选并发跑两台 QEMU 时触发了测试的 60 秒闹钟；改成逐台运行，未放宽断言或超时，候选和最终版都通过。未在真机注入进程丢失。
- 真机 4、8 vCPU 和 4 vCPU 配 16 KiB 客体分别通过压力与 futex 测试，含迁移、信号、寄存器、COW、非主线程 exec；并发重映射分别尝试 2,670、2,814、628 次，每组 64 次撤映射及重建检查通过。16 KiB 客体另过混合与离散写页，8 核另过 `seccomp_spin=0`。无线 ADB 连接失败的个别启动重跑，不计入性能数据。
- Gradle 隔离调试构建与 JVM 47 项通过，签名及 `verify-uml-apk.py` 核对 9 个可执行文件，APK 中两个内核、两个 stub 和 console 与矩阵文件完全匹配。安装 `dev.warpterminal.mobile.beta.preview` 后复核包哈希，不覆盖正式应用和用户盘。真实 Debian、systemd、2 GiB 内存的 `UmlSessionTest` 在 4 / 8 核均通过文件交换、离线 Flatpak、VirGL、压缩和干净关机，4 核另过系统 Vulkan、Turnip 和 MediaCodec 12 帧。16 MiB zlib 各一次启动、交错五轮中位数：4 核 575.682 → 178.498 ms（3.23×），8 核 499.483 → 167.838 ms（2.98×）。仅比较同一次启动的单线程与多线程。

| 本次产物 | SHA-256 |
| --- | --- |
| `parallel-next.apk`，1,208,727,301 字节，非发布签名 | `018a3e6a966e3eea9023d7081ee686af88173d664ae9f48db7c9c4fc41b441c6` |
| `wayqa.test.apk`，含视频仪测 | `ea3d236488b816578dba8f4acf5a163b004702d91692f0bb8e3d506b0147372e` |
| `linux-bionic` | `77c67a0540a8f6ff4052bae499d0d2da34373af8fcbcd58a540472242524246b` |
| `linux16k-bionic` | `8bbfd0f7858742461a2b92632b46de2dafaf9ec0bc0540fe60174b2f4500806b` |

本地数据包中 9 个矩阵合计 158 次启动、1,484 轮（含预热），另附浏览器逐轮记录。`release4/8` 是正式并行组，`serial4/8` 是关闭组，`size*` 是写入长度对照，`stats*` 单独开启事件统计。不随 Git 提交 APK、设备标识、原始日志或片源。未测 16 KiB Android 真机、其他厂商、持续功耗和系统级内存压力。

## beta：多线程复核与映射提交优化，2026-12-19

对照 [`546c84f`](https://github.com/northws/Mobile-Terminal/commit/546c84fbcb529469b22679b3d5a2510ba3485a1e)，本轮在荣耀 MagicPad3 Pro 13.3（HONOR YLP-W00、SM8850P、Android 17 / API 37、4 KiB 宿主页）复现并修复了并行 futex 丢计数。**相对上一版已开启并行的内核**，四线程连续写页中位耗时降低 6.7%，离散写页降低 20.4%，纯计算基本持平。**相对新版自身关闭开关**，四线程整数计算快 3.95 倍，但首次写页依然更慢。保留实验开关，默认关闭。参考[执行协议与复现](uml-parallel.md)。下一个同日章节是实现首版并行的历史记录，数字和 APK 不应混用。

### 构建和正确性

- 仍锁定 ARM64 UML `32e5e10b81d8882bdaf77b71e4106a941840c750`。新第七份补丁涉及 24 个文件，SHA-256 `98367dbb314658e449d43f8dcc195de91772121cca0528c062d0262e5a929cbe`。从锁定版本提取涉及文件，七份补丁按序应用、逐份反向检查，通过与构建树的 35 文件逐字节比对，再依次逆向恢复上游。
- WSL2 x86_64、NDK r29 API 30，`bash scripts/build-uml --core-only` 完成 4/16 KiB 内核和配对 stub。`.syscall_stub` 分别为 1,360 / 1,372 字节，均开启共享页表锁和 RCU 延迟页表释放。Gradle 离线 `-PwarpIsolatedTest=true :app:testDebugUnitTest :app:assembleDebug :app:assembleDebugAndroidTest` 完成，JVM 47 项。`apksigner verify` 和 `scripts/verify-uml-apk.py` 通过，核验 9 个可执行文件。沿用锁定的图形依赖和 Debian 模板缓存（镜像 SHA-256 `4c499ea9213384c42c76d52f4ad66c307ae9f6ea9a60183646cca9dcf8423282`），非全量重建镜像。
- Linux 主机 `bash scripts/test-uml-parallel-host` 通过。按 CPU 掩码 1、2、16 各做四轮重映射测试。提取候选内核实际区间与 `set_ptes` 函数，固定种子 `0xb34f187c`，4/16 KiB 各 75,000 组区间模型及 75,096 组 PFN 用例，GCC 与 Clang ASan/UBSan 通过。模拟旧 PFN 步长、邻接不合并、丢失溢出标记和遗漏计数清零时均能检出。模型不模拟并发时序。Windows Node 24.19 的 Chromium/Electron 测试、矩阵参数错误及采样器负例通过。
- ARM64 全系统 QEMU 外层 Debian Linux 6.12.121，4/16 KiB 各九次 UML 启动通过，含 futex、离散写页、单个测试 stub 丢失后下一进程继续运行、建池 `EAGAIN` 原池回退、低 `pid_max` 四进程压力、超出范围及 ptrace 回退。这些故障注入不在平板执行。
- 真机旧版 4/8 vCPU 私有字各应为 344,000，实为 340,419 / 341,877。修复版通过私有、共享、别名三组计数和五种运算、旧值比较、PI、robust 持有者退出、COW。最终内核在 4/8 vCPU 及 4 vCPU 配 16 KiB 客体上分别执行 5,994 / 1,307 / 915 次并发重映射探测，每组都确认了 64 次解除映射时的 `EFAULT` 和重建后成功。三组迁移、TLS、FPCR、信号、互斥、降权、丢弃页、页表替换、非主线程 exec 压力均通过。16 KiB 客体仍跑在 4 KiB Android 上。

### 真机固定工作量

ADB shell、512 MiB 临时内存盘环境，不挂用户盘；最终矩阵的 initramfs SHA-256 为 `db962f22ede9fcae878672be25832745d5f33bd0713d7d941119a69c18fccb2c`。固定 4 vCPU、4 个工作线程，仅绑客体 CPU。以下三列分别是原 beta、只修 futex 与 PFN、最终补丁。每格按顺序列出交错独立启动三次各自的中位数（ms），每次预热一轮后计九轮。按三次启动中位数再取中位数做比较。正式计时关闭诊断和宿主采样。

| 96 单元探针 | `546c84f` | 仅正确性修复 | 最终内核 |
| --- | --- | --- | --- |
| 连续写 30 MiB | 114.213 / 108.723 / 124.848 | 125.237 / 102.217 / 120.453 | 106.535 / 128.237 / 101.060 |
| 离散写 30 MiB | 128.118 / 119.155 / 131.859 | 112.204 / 112.355 / 115.108 | 110.542 / 101.992 / 56.791 |
| 计算 255,999,936 步 | 137.082 / 136.670 / 136.200 | 136.822 / 135.872 / 136.852 | 136.966 / 136.591 / 135.915 |
| 96,000 次 `gettid` | 94.983 / 82.242 / 85.220 | 81.559 / 87.582 / 86.256 | 87.634 / 84.735 / 84.363 |
| 128 次权限切换及确认 | 31.556 / 31.129 / 30.777 | 31.179 / 30.838 / 30.585 | 30.698 / 31.336 / 31.328 |
| 建池短任务，0 MiB，端到端 | 4.496 / 9.003 / 6.233 | 4.199 / 6.759 / 6.143 | 6.713 / 5.287 / 5.872 |

- 以仅正确性修复为分母，连续与离散写页分别减少 11.6% / 9.2%。换成旧版为分母时仅离散写页达到 10% 目标。离散组第三次特别快，不能据此推算长期吞吐。应用层 `mprotect(PROT_NONE)` 每次启动 576 个有效事件，P99 从 294.912 / 313.600 / 326.400 µs 变为 276.992 / 275.968 / 285.696 µs。包含跨线程确认后 P99 分别为 779.776 / 568.064 / 731.904 与 699.136 / 668.672 / 718.592 µs，不能说所有尾延迟都降低。
- 另测预填 32 MiB 的端到端短任务，旧版 14.257 / 9.903 / 14.953 ms，新版 9.552 / 10.468 / 9.150 ms。计时不含预填，包含建池、映射重放、逐页核对和回收线程。该组对调度敏感。
- 关闭实验开关时，旧版 → 新版的计算、系统调用、连续写、离散写分别是 542.757 → 539.246、204.558 → 203.974、76.186 → 75.322、87.712 → 83.666 ms，均未退化 3%。但 0 MiB 短任务 2.612 → 3.099 ms，首轮对照超出 3% 目标。新内核开启并行时两种写页仍比关闭时慢，建议短命令复用常驻进程和线程池。
- 固定 **8 个 vCPU**，仅改变线程数，1 / 4 / 6 / 8 线程计算为 544.735 / 136.496 / 96.221 / 104.331 ms。6、8 线程分别为单线程的 5.66、5.22 倍，不再受原 32 单元不能整除 6 的影响。`gettid` 从 4 线程的 86.624 ms 增至 8 线程的 161.274 ms。不能据此将默认 vCPU 数提升到 8。
- 单独延长计算做 Android `schedstat` 采样，排除控制线程。4 vCPU 的同一 TGID 28055 下四个 worker 在 11 个有效窗口合计 4,044.727 ms CPU，窗口墙钟上界合计 1,290 ms；8 vCPU 的 TGID 28208 下八个 worker 在八个窗口合计 4,139.036 ms CPU，墙钟上界 970 ms。峰值窗口比值 3.68 / 5.30，不能当作全程效率。探针另外核对同客体 PID、不同 TID、TLS 和固定工作量结果。

- 额外对 0 MiB 短任务各交错启动六次，每次预热后测 21 轮。关闭时旧版 → 新版为 7.179 → 7.194 ms，开启时为 7.994 → 8.086 ms。复测没有重现关闭时的大幅差距，也没有证实建池本身稳定变快。两次测量的绝对值差异较大，不能合并。

### 为什么这样改

- 在调整预取、建池和追加合批之前，先固定锁外提交与分段停组，交错运行 90 次启动。仅正确性修复、调优位 0 / 1 / 2 / 3 的连续写页为 118.431 / 124.888 / 120.248 / 120.333 / 95.882 ms，离散写为 116.044 / 131.764 / 121.345 / 126.130 / 125.499 ms。稀疏索引确实减少扫描：首轮离散诊断组从 3,960,742 降至 196,333 个检查项，但墙钟收益不能按比例推算。
- 最终版另起诊断组。首个离散写启动检查 139,359 项，132,350 项需要排队，锁内扫描累计 6.040 ms；4,815 次末批提交累计 352.435 ms。提前跳过复制 6,136 次，复制 4,490 次，锁内重检仍拒绝 15 次，不能删掉复检。连续写的 4,680 个末批耗时 390.050 ms，锁内扫描 5.346 ms。主要成本在交接和宿主执行。`set_ptes_nr` 观测最大为 1，没有把步进缺陷当成已发生的真机内存损坏。
- 首个撤销诊断启动中 1,286 次停组等待，P95 / P99 桶上界 16.383 / 65.535 µs，第一段写锁 P99 不超过 0.833 µs，无异常停组。两次 32 MiB 冷启动诊断各建十个池，握手累计 36.911 / 34.083 ms，重放 48.202 / 28.222 ms，分别有 145 / 114 次命令满批，未观测到 FD 满批。上述计数包含启动、预热与退出。
- 打开统计和宿主采样，8 vCPU 各做七轮（含预热）192,000 次系统调用。4 → 8 线程，内核端实际尝试自旋时命中率 98.5% → 89.1%，stub 端 98.4% → 88.3%；内核端入睡 248,799 → 811,645 次，stub 端 284,732 → 870,050 次。两端唤醒到观察的 P99 桶上界均从 65.535 增至 131.071 µs。同组执行线程累计 CPU 8.422 / 14.397 秒，采样窗口墙钟上界总计 4.080 / 6.220 秒，不含 UML 内核线程和控制线程。统计本身有开销，不与正式计时混算；未提高全局自旋预算，未改变 Android 亲和性。

### 隔离 APK 与交付边界

`dev.warpterminal.mobile.beta.preview`（Mobile Terminal (Test)），非发布签名，临时 Debian 盘、systemd、2 GiB 内存。使用独立包更新安装，正式应用和用户盘未替换。设备上用 `pm path` 定位 APK 后复核 SHA-256，与本机构建一致。两个页大小的内核和 stub 从 APK 中逐个取出，与最终矩阵所用文件逐字节相同。

| 产物 | SHA-256 |
| --- | --- |
| `parallel-review.apk`，1,208,726,847 字节 | `fc4472d1187d1bf410f6f76b668c50d8513d38f20643d8e177ec5f56a649e9b9` |
| `parallel-review.test.apk` | `49df6c9bf88e938e4cffb25abad0c30727f812b4a9243b4c9ea86fd8cf28bac1` |
| `linux-bionic` | `b03307668fe11ef10574e99f18f1f66241c12fa0d8f91a2d9cbb40e8bc51eb5f` |
| `linux16k-bionic` | `fb6757aacf59b0c7a81ce773fe74bcc5ec2be51ac7e351b065d1c42b386f61fb` |

四次 `UmlSessionTest` 均为 `OK (1 test)`。均通过文件交换、目录枚举、离线 Flatpak、VirGL 着色和 ext4 关机检查；开启 4 核组另验系统 Vulkan、Turnip 和 MediaCodec 12 帧。6/8 核测试期间平板休眠，唤醒屏幕后正常退出，未改变系统电源设置。测试结束后应用内临时盘和 ADB 基准目录无残留。

| 同一 Python 进程，16 MiB zlib | 单线程中位 ms | 多线程中位 ms | 本次启动单 / 多 |
| --- | ---: | ---: | ---: |
| 4 核关闭 | 494.860 | 540.714 | 0.92× |
| 4 核开启 | 502.208 | 165.948 | 3.03× |
| 6 核开启 | 507.899 | 153.957 | 3.30× |
| 8 核开启 | 585.468 | 179.239 | 3.27× |

应用内各配置只独立启动一次，热身后交替各计五轮，逐块解压核对。8 核组单线程也较慢，不能把绝对差异归因于核数。主机 `bash scripts/test-host` 通过，含 Rust 4 项、Wayland 传输、Vulkan、同步、umnetx 和 Android 单测；自动跳过的 Node 测试在 Windows 单跑，XCB 像素测试在隔离挂载命名空间的 Xvfb 单跑，均通过。Chromium 增加了[前台亲和性基准](uml-chromium.md#chromium-亲和性对照)，尚未在 Android 原生 Wayland 前台测量输入、丢帧和后台吞吐。未覆盖 16 KiB Android 真机、其他厂商、系统级内存压力、长时间功耗和温控。未变更默认线程数或发布正式版本。

本地脱敏数据包 `evidence.zip` 含历次候选和最终版本的 424 次矩阵启动、4,528 轮矩阵测量（含预热），另有 40 轮独立探针、撤销分位数、聚合统计、宿主采样和应用压缩数据。最终版看 `release4`、`release8`、`releaseOff`、`releaseCold`、`releaseStats` 和 `repeatOff/On`，不要将早期试验混入正式计时。仅源码、复现工具和汇总进入 Git。

## beta：UML 同进程用户态多核并行，2026-12-19

**结论。** 在荣耀 MagicPad3 Pro 13.3（HONOR YLP-W00，SM8850P，Android 17 / API 37，Linux 6.12.58，4 KiB 页，Adreno 840）验证了同一进程的多个用户线程同时执行。固定工作量下，4 vCPU 绑核、4 个 pthread 的耗时从关闭时的 544.131 ms 降到开启时的 135.968 ms，约为原来四分之一。8 vCPU 上 8 线程相对同配置 1 线程提速 5.26 倍。高频系统调用、并发缺页和冷启动不会同比例变快。**保留实验开关，默认关闭**。详见[实现、gVisor 对照和命令](uml-parallel.md)。

### 交付和环境

- 基于 `beta` 的 `389b0c79479dca2ede556be259317c534858c5e1`，上游 `32e5e10b81d8882bdaf77b71e4106a941840c750`（Linux 7.2.0-rc4）。七份内核补丁从干净源码按顺序正向、反向检查通过，所涉 30 个文件与编译树逐字节相同。新增的 `uml-parallel-stub.patch` 修改 19 个文件，SHA-256 为 `091797f90b1d522b1ccee07d043e8b5357b4c4bf13ebf6c4b807b7477b18e519`。
- WSL2 Linux x86_64，NDK r29 `29.0.14206865`，API 30。`bash scripts/build-uml --core-only` 编译 4 / 16 KiB 内核、配套 stub、console 和 umnetx，均通过静态 ELF 与 16 KiB 对齐检查。两套配置均为 `SMP=y`、`NR_CPUS=64`、`PREEMPT_VOLUNTARY=y`、`MUTEX_SPIN_ON_OWNER=y`，未启用拆分 PTE 锁。`.syscall_stub` 分别 1,172 和 1,184 字节。
- 隔离调试包 `dev.warpterminal.mobile.beta.preview`（Mobile Terminal (Test)，versionCode 36），Gradle `-PwarpIsolatedTest=true`。非发布签名。沿用本机与 v0.4.0 锁定版本一致的图形库和离线模板缓存，更新独立模板及 `virgl-guest.tar` 中的 `uml-gpu`，`e2fsck -fn` 通过。不是全量从头重建的 Debian 镜像。`apksigner verify` 和 `scripts/verify-uml-apk.py` 通过，核对 9 个 UML 可执行文件、未二次压缩的镜像、包内内核和 stub 哈希。真机通过 `pm path` 定位已安装的隔离包再计算 SHA-256，与构建机相同。未覆盖正式包和用户盘。

| 文件 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta-uml-smp-preview.apk`（1,202,889,748 字节） | `f14c5260d2f9e2ca2b49be1be4969cbabd112d66c0a7d7b961cf1949d9eaf6a5` |
| `mobile-terminal-beta-uml-smp-preview.test.apk` | `49df6c9bf88e938e4cffb25abad0c30727f812b4a9243b4c9ea86fd8cf28bac1` |
| `libuml.so` | `fbd7cfb33abc1962c1a9afef84ffa143f43a6235a7c660412e096cb5f9eba8e4` |
| `libstub.so` | `b404e467ef32a7b63463e32c68af543cd29ed3dfdb0b4d74c324a1b7443381f4` |
| `libuml16k.so` | `bd7b8703259cabea8c4969e9aacfcf251941e38206aecc7cddf64e7362427962` |
| `libstub16k.so` | `2dfa4e6293744022fdc5ac703e06c78cfbf5763bb268b9426a4d3fb0866c9e78` |
| `debian-docker.imgz` | `4c499ea9213384c42c76d52f4ad66c307ae9f6ea9a60183646cca9dcf8423282` |
| 原内核（既有六份补丁） | `9217f749acf69acffbbee4a21339bc4c6872103b01c95aa2ca45a342f25318d6` |

### 真机固定工作量

测量包的 `trials.csv` 包含 387 组、2,400 轮固定工作量试验，计入预热、旧版对照、独立复测和单独的宿主采样。`summary.csv` 按组排除第 0 轮预热；以下各表只选取指定负载和配置，不混合不同轮次的基线。压缩、压力和 QEMU 验证另计。

Android ADB shell 下用配套的内核和 stub 启动临时内存盘，`mem=512M seccomp=auto`，无桌面、无用户盘。shell 允许集合为 `0-7`，每轮配置开始时电池温度读数 34–35 °C，未锁频，也没有把客体 CPU 绑定到固定的 Android 核心。每次计算 32 个单元 × 8,000,000 步整数运算，核对每个单元和单线程参考值，摘要 `35916bdb07eb26e5`。pthread 组要求 PID 一致、TID 不同、TLS 和绑核正确。每组预热 1 轮，测 5 轮，交替排列线程宽度和 pthread/fork 顺序。`wall_us` 从屏障后最早开始到最后完成；`e2e_us` 包含创建和等待回收。表内为墙钟中位数，单位 ms。

| 4 vCPU，绑客体 CPU | 1 个工作线程或进程 | 2 个 | 4 个 | 同配置 1 / 4 |
| --- | ---: | ---: | ---: | ---: |
| 原版 pthread | 543.538 | 548.380 | 543.383 | 1.00× |
| 新内核，关闭 pthread 并行 | 542.655 | 542.671 | 544.131 | 1.00× |
| 新内核，开启 pthread 并行 | 543.044 | 272.048 | 135.968 | 3.99× |
| 原版 OpenMP | 541.918 | 543.451 | 547.119 | 0.99× |
| 新内核，关闭 OpenMP 并行 | 545.542 | 543.256 | 540.302 | 1.01× |
| 新内核，开启 OpenMP 并行 | 544.049 | 274.049 | 137.187 | 3.97× |
| 原版 fork | 544.040 | 274.032 | 136.332 | 3.99× |
| 新内核，关闭，fork | 547.275 | 274.226 | 138.219 | 3.96× |
| 新内核，开启，fork | 545.700 | 275.010 | 137.296 | 3.97× |

固定 4 个 pthread，比较同一版内核关、开两组，提速为 544.131 / 135.968 = **4.00×**。固定开启状态，比较 1 和 4 个 pthread，提速为 543.044 / 135.968 = **3.99×**。前者衡量开关收益，后者衡量程序随线程数增加的扩展性。

开启后初测四线程 pthread 范围 135.833–137.455 ms，含创建回收的中位数为 137.916 ms。独立复测的 pthread、OpenMP 中位数分别 136.528、137.216 ms。使用最终测试内存盘再测四线程，原版 / 关闭 / 开启为 541.197 / 537.178 / 136.941 ms。原版和关闭组的多进程都能扩展；8 核绑 8 线程的原版和关闭组反而耗时 997.654 和 973.787 ms，不用这两个退化的基线来计算八核扩展性。

| 在线 vCPU = pthread 数 | 自由调度 ms | 绑客体 CPU ms | 绑核 5 次范围 ms | 同配置绑核 1 / N |
| ---: | ---: | ---: | ---: | ---: |
| 1（未启用池） | 544.137 | 545.764 | 536.528–549.698 | 1.00× |
| 2 | 288.436 | 274.183 | 272.690–276.380 | 1.99× |
| 3 | 191.521 | 187.502 | 184.918–197.308 | 2.91× |
| 4 | 146.958 | 135.968 | 135.833–137.455 | 3.99× |
| 5 | 129.550 | 118.809 | 118.176–119.622 | 4.58× |
| 6 | 117.059 | 104.872 | 102.955–108.881 | 5.18× |
| 7 | 101.229 | 102.797 | 101.309–107.275 | 5.29× |
| 8 | 110.438 | 103.391 | 97.912–106.109 | 5.26× |

3、5、6、7 不能整除 32，最忙线程比其他线程至多多一个单元。6–8 核绑核区间重叠。8 核自由调度和绑核的单线程分别为 543.441、543.980 ms；最终测试内存盘复测绑核 542.438 → 102.553 ms（5.29×）。OpenMP 8 核绑核 542.342 → 104.203 ms（5.20×）。16 KiB 客体在这台 4 KiB 设备用 4 核也通过，543.710 → 136.736 ms。后者不是 16 KiB Android 宿主结果。

### 同一地址空间的直接证据

另起不计入速度表的 `--observe` 测量，使用 32 × 16,000,000 步、预热后两轮。按本次测试目录的 stub 可执行路径和 TGID 选取线程组，排除控制线程以及所有独立的单线程 fork stub。用 `/proc/<tgid>/task/<tid>/schedstat` 的首列计算运行时间差。外层 `/proc/uptime` 从前一组读数开始算到后一组读数结束，额外加 10 ms 覆盖其显示精度。为排除略高于 1 的记账波动，脚本要求至少两个窗口达到 1.2 倍。以下为重叠最明显的窗口，不代表全程平均利用率。

- 4 核组 TGID 28235，TID 28236–28239，110 ms 窗口内分别累计 103.164、99.670、100.314、105.914 ms，合计 409.061 ms，约为墙钟 3.72 倍。98 个完整窗口中 23 个超过 1 倍。
- 8 核组 TGID 28720，TID 28737、28754、28795–28797、28799–28801，130 ms 窗口内合计 723.902 ms，约为墙钟 5.57 倍。109 个完整窗口中 30 个超过 1 倍。窗口覆盖单线程、不同宽度和 fork 对照，不能用所有窗口的占比估算并行效率。

`schedstat` 统计 worker 被调度的时间，包含信号处理等开销，不是纯用户态指令计数。将同 TGID 的运行时间重叠、客体同 PID 不同 TID、用户态固定计算总量与结果校验三项合起来，才能排除仅仅上线多个 vCPU 或启用多个独立进程的假象。

### 八线程压缩的瓶颈

有了多个 worker 后，计算基准已经能扩展，但第一版预览包的 8 核同进程 zlib 只有 1.27×、1.02×。为区分缺页预取和同步等待，在 ADB shell 启动的临时内存盘中单独放入同一 Debian 模板的 Python 3.11、所需库和 `uml-compress.py`，保持 512 MiB、8 vCPU、自由调度。比较四个开发构建，每次启动预热后测 5 轮，表中取合并后各次八线程的中位数。这里不是应用 UID 的测试，也不是把四次不同构建当成最终 APK 的四轮重复测量。

| 预取窗口记录 | 等待其他线程提交映射 | 样本数 | 八线程压缩中位数 ms |
| --- | --- | ---: | ---: |
| 每个地址空间共享 | `turnstile` 互斥锁 | 15 | 434.185 |
| 每个客体线程独立 | `turnstile` 互斥锁 | 15 | 170.376 |
| 每个地址空间共享 | `wait_var_event` | 15 | 177.154 |
| 每个客体线程独立 | `wait_var_event` | 25 | 147.522 |

最终保留两项优化，未全局关闭 mutex 自旋。两者同时开启的样本范围 128.907–387.404 ms，仍有慢轮。这组实验能比较设计选择，但未精确分解每把锁的 CPU 时间。最终 APK 另行构建和复测。

### 隔离 APK：同进程 zlib 压缩

在同一份 APK 上运行 `UmlSessionTest`，每次创建专用 16 GiB 稀疏盘，systemd、2 GiB 内存。Python 在一个进程内用 zlib 压缩 32 个 512 KiB 块，总计 16 MiB。校验 PID 一致、原生 TID 不同，计时包含创建线程和 join，不含逐块解压核对。每次预热后交错测 5 轮，表中为中位数；每行的比值仅使用这次启动的单线程时间。

| vCPU / 并行开关 | 1 线程 ms | N 线程 ms | 1 / N |
| --- | ---: | ---: | ---: |
| 4 / 关 | 497.430 | 559.012 | 0.89× |
| 4 / 开 | 498.682 | 167.397 | 2.98× |
| 4 / 开，复测 | 496.093 | 166.153 | 2.99× |
| 6 / 开 | 503.264 | 150.429 | 3.35× |
| 8 / 开 | 500.490 | 151.328 | 3.31× |
| 8 / 开，复测 | 501.738 | 151.244 | 3.32× |

6 核与 8 核的耗时很接近。这个程序没有理由固定用满 8 核；也不能由此推断 GIL 保护的纯 Python 循环会并行。建议实际应用先试 4 核，需要更高吞吐时再测 6–8 核。

六次均验证启动日志、实际在线核数、线程池状态与 `dmesg`，并通过 Flatpak、hostfs 512 个长文件名与 25,000 次重复枚举、VirGL 双帧读回、关机和 ext4 clean。四核开启组另通过 Adreno Vulkan 256 个计算结果、客体系统 ICD 与 Turnip 的 SPIR-V 校验、MediaCodec AVC 编解码 12 帧。开发阶段遇到系统冻结后台测试进程，正式对照时让预览包留在前台，未修改系统省电策略。

### 不同工作负载

- **交接自旋。** 同样是 32,000 次 `SYS_gettid`，顺序和逆序分别测试 `seccomp_spin=0/3/10` µs。四核四线程耗时分别为 269.516 / 245.255 / 30.387 ms，逆序复测按同样列序为 272.030 / 252.451 / 30.399 ms。八核八线程为 168.142 / 169.891 / 57.403 ms，复测 177.320 / 170.658 / 58.629 ms。缩短自旋可能错过对方交接，反而增加休眠和唤醒；本次不改默认预算。这不是同一把锁上的 mutex 自旋，也没有测出最优能耗设置。
- **新页首次写入。** `--workload fault` 在新映射的 32 MiB 匿名区逐页写一个字节，计时后检查每页。4 核 4 线程原版 / 关闭 / 开启为 82.453 / 86.580 / 123.205 ms，开启复测 117.329 ms。8 核 8 线程开启 79.667 ms，复测 77.608 ms。这一负载需要频繁提交映射，四核不如关闭时快。不要用计算扩展性估算并发分配的收益。
- **频繁系统调用。** 固定 32,000 次 `SYS_gettid`、4 vCPU 绑核，4 线程原版 / 关闭 / 开启为 68.333 / 67.452 / 29.842 ms，开启后单线程 59.268 ms。复测四线程 44.423 ms。8 vCPU 开启后 1、4、8 线程为 57.601、30.419、61.360 ms。8 线程虽然明显快于关闭时的 212.347 ms，但慢于同配置 1 线程，更慢于 4 线程。更多线程可能增加交接和宿主调度成本。
- **短任务与首次建池。** 固定 160,000 步、4 线程，复用进程、预热后 15 轮，关闭 / 开启的计算阶段为 0.621 / 0.135 ms，端到端 2.033 / 0.989 ms。每次换新进程、测 5 轮，用 `--workload cold` 计入首次建池与重放但不计之前的 fork 和预填内存。无额外驻留页时端到端 2.321 / 4.368 ms。先逐页写入 32 MiB 匿名区，再创建线程并逐页核对时为 **7.195 / 11.911 ms**。这包含线程调度与校验，不能把整个差值归给某一把锁。

### 正确性和回退

- **主机。** `scripts/test-host` 通过，含 Rust 4 项、JVM 47 项、真实 Bash / PTY、Wayland、Docker 脚本、Vulkan、VA-API、XCB、umnetx 和新增并发测试。Xvfb 在隔离挂载命名空间运行。WSL 未提供 Node，Windows Node 24.19.0 单独通过 Electron、Chromium 计数测试。Chromium 亲和性覆盖 44 个模拟分支、14 个真实掩码和环境组合。另用 Clang UBSan 检查主机计算、缺页、冷启动与压力程序。Linux `checkpatch.pl --no-tree --no-signoff` 报 0 个错误、22 个警告，包括内存屏障说明、行宽和用户态 stub 的宏风格；并发协议在[方案](uml-parallel.md)中说明。
- **ARM64 全系统模拟。** 外层 Debian Linux 6.12.121，QEMU `virt`，分别用 4 和 16 KiB 宿主页搭配对应 UML。每套 7 次启动均关机。包括双核计算、`seccomp_spin=0` 压力、停止一次测试 worker 组（受影响客体程序退出 139，下一进程正确完成）、限制 `pids.max` 触发建池 `-EAGAIN` 后串行完成 OpenMP、请求 9 核保持 9 核但禁用实验路径、`seccomp=off ncpus=4` 回退单核 ptrace。最后只在 QEMU 内把外层 `pid_max` 降至 512，再在 4 vCPU 上同时运行 4 个压力进程，增加地址空间回收与 PID 复用压力，4 份结果均通过。模拟结果仅用于正确性。
- **ARM64 真机。** 最终内核 26 次独立压力启动通过。覆盖 1–8 核、关闭开关、零自旋、16 KiB 客体和 4 / 8 核重复启动。每次 12 线程迁移，核对 TLS、FPCR、跨调度的 `q0/q31`、信号栈、锁、并发缺页与权限变更、跨线程 `mprotect`、COW、`MADV_DONTNEED`、`munmap`、整张页表移除与 `mremap`、非主线程 `exec`。
- **未验证。** 16 KiB Android 真机、其他 SoC 和系统版本、长时间温升与功耗、系统级内存紧张、多应用长期并存、浏览器帧率及 Docker 实际联网吞吐。此处的加速比不能外推到整个桌面或所有程序。没有做直接运行 gVisor 的性能对照。

## v0.4.0 程序坞与端口映射，2026-12-19

在 `d98c1a3` 上修改。使用荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17/API 37，Adreno 840，4 KiB 页）的 `dev.warpterminal.mobile.beta.preview` 隔离包和已有 UML Debian 12 磁盘，4 核、2 GiB、16 GiB、systemd、原生 Wayland。未覆盖平板正式包或其磁盘。未复测新盘首次安装、模拟器、16 KiB 设备和其他厂商机型。

| 检查 | 结果 |
| --- | --- |
| 旧盘图标 | 旧 `apps.json` 中 Konsole 和 KDE System Settings 的图标均为空。仅升级 Android 隔离包后，程序坞分别显示终端和齿轮图标。 |
| 主题图标 | 以 `desktop` 执行 `test-uml-desktop.py` 和 `test-uml-desktop-gpu.py`，覆盖主题目录、图标更新、应用增删及 GIO 启动。校验新旧文件摘要后，只更新隔离盘的 `uml-desktop`。重启后查看程序坞，终端和工具图标均来自 Adwaita，解码后 PNG 分别为 6813 和 18940 字节。 |
| 规则管理 | 通过「设置 → 端口映射」新增规则，重复端口出现提示。预先占用本机 18082，启动 UML 后看到该规则监听失败，18081 仍在监听。运行时修改被禁用。关机后 18081 拒绝连接。将第一条改为 18083，停用第二条，重启应用和 UML，18083 恢复监听，18082 拒绝连接。删除测试规则，正常关机，ext4 clean。 |
| 真实 TCP 数据 | Android `toybox nc` 访问 `127.0.0.1:18081`，经 umnetx 进入 `10.0.2.15:18080` 的临时 Python HTTP 服务，未使用 ADB 转发。两次并发 GET 各 1,114,112 字节。POST 2,097,169 字节随机数据，客体 SHA-256 与发送端一致，反序响应逐字节匹配。首次测试服务在 POST 线程结束前退出，改为等待工作线程后整组通过。已清理测试文件。 |
| 主机和真机回归 | `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host` 通过，含 BESS 零窗口恢复、握手、冲突、重复段、双向 160 KiB、半关闭、DNS/UDP 和显示连接。主机驱动不支持的部分外部信号量与 fence 用例跳过。另用 Node.js 和隔离 Xvfb 补跑 Electron 退出、Chromium 统计与 XCB 像素用例，均通过。Release JVM 45 项通过，隔离包 `GraphicsAccelerationTest` 和 `ReviewRegressionTest` 共 11 项通过。 |

正式包通过 `scripts/build-release`、`apksigner verify`、`zipalign -c -P 16 4`、`scripts/verify-uml-apk.py --release`。`dev.warpterminal.mobile`，versionCode 36、versionName 0.4.0，minSdk 29、targetSdk 36，ARM64，未开启调试。沿用 v0.3.0 的 Android Debug 证书，APK Signature Scheme v3。正式包的验收范围为构建、单元测试、签名与静态检查，平板功能测试使用隔离包。

| 产物 | SHA-256 |
| --- | --- |
| [正式 APK](https://github.com/northws/Mobile-Terminal/releases/tag/v0.4.0)，1,161,383,847 字节 | `501b7dd26673339cd0e57183fb1b328ce1f1e4359d17829469b236bb2df81928` |
| 正式版 `debian-docker.imgz` | `c0023d33e988c541ed3596f53bf3c99c9363e4eaaef2edf4f3cb5efa88d59342` |
| 平板隔离调试 APK | `bde323c0878c960a0afdd82718c798c2f9c7cbc48592ca01929176b91dd27c06` |

## Qt 软键盘和增量审查，2026-12-19

基线为 `cec37518b70eb060f891a800001c362024241636`。荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17/API 37，Adreno 840，4 KiB 页），`dev.warpterminal.mobile.beta.preview`，UML 4 核、2 GiB、16 GiB、systemd、原生 Wayland、客体 Vulkan ICD。复用已有隔离盘，核对旧文件和待安装文件摘要后原子更新 `/umarm-init`、`uml-desktop`、ICD、VA 驱动、Chromium 主程序与归档摘要。保留 Konsole、KDE 和用户目录。没有复测模拟器、新盘首次安装、X11 输入法、其他机型或 Qt 6。

**软键盘复现与修复**

- Debian Konsole `4:22.12.3-1+deb12u1`、QtWayland `5.15.8-2`。旧包可以用按键事件执行命令，百度浮动软键盘选中中文候选后终端无文字。Qt 5 请求 `zwp_text_input_manager_v2`，合成器此前只提供 v3。新实现按客户端、焦点和启用的 surface 派发，支持预编辑、提交和 surrounding text，沿用 Android 的 UTF-16 和 Wayland 的 UTF-8 换算。
- 在原生 Wayland 的主窗口打开 Konsole，点「窗口操作 → 显示软键盘」。实际点击软键盘中英文切换、字母、拼音候选、退格与回车。执行 `echo hello` 和 `echo 你好` 均返回预期文本。最终包又测了一次 `echo 你好`。未设置 `SHELL` 时启动器补充 `/bin/bash`，空 shell 警告消失。Qt 5 的 KDE 系统设置搜索框可选词输入「你好」，退格留下「你」。GTK Mousepad 提交与退格也正常。输入法在候选区显示拼音，未单独验证其他 IME 的行内预编辑样式、跨窗口切换中的组合串或独立 Android 窗口。测试后收起软键盘并正常关机，ext4 clean。

**审查项实测**

| 项目 | 方法与观察 |
| --- | --- |
| N1 视频交接 | JVM 延迟 0、50、500、4,900 ms，覆盖忙碌、超时重试、停止唤醒。真机同时占用模式 4 与 7，额外请求 4、6、7 都收到 BUSY，断开后可依次重开 6 和 4。Chromium ARM64 在 `graphics/video-switch.html` 跑异步和 ACK 各 100 次切换，含 seek、重置、EOS 后重播。各 101 次首帧检查完成，各 115 次模式 6 握手，每组各一个 GPU PID。异步发布并归还 2,319 张纹理，ACK 为 2,275 张，两组 `failed=expired=pixel_bytes=0`，无模式 4。第一组同时运行暂停恢复 VA 用例。4.9 秒租约延迟只在 JVM 注入，浏览器使用普通流，未覆盖实时低延迟网页直播。 |
| N2、O1 命令块 | HT 跳过原有文字，包含跨分片、颜色、宽字符、组合符、擦行和复制结果。单个 JVM 预写 ASCII 行，末列交替改写 128 次，12 组丢前 5 组。完整包构建时 80、256、8,192、32,768、65,536 列中位累计用时依次为 717、192、698、760、3,381 微秒。较早一次的 32,768 列为 498 微秒。此微基准没有测排版或屏幕延迟。真机 plain、colors、progress、multi 四组均无回显丢失，plain 的回显 P95 为 6.41 ms。长行首列编辑仍重建整行。 |
| N3 控制台 | 缩短测试构建 stdin 截止时间至 700 ms，保留 PTY 或先挂断再关父管道均返回 143，挂断后 0.5 秒内 CPU 计时为 0。正常构建保留 30 秒。 |
| N4 Turnip | `uml-wayland uml-gpu --turnip14` 运行新编的 `uml-vk-window 2 W H`。2560 宽测 1637–1641 行，3200 宽测 2047–2049 和 2051–2053 行。各交叉 FIFO、MAILBOX、`UML_WSI_ALPHA=1/0`，另用 `UML_VK_LEGACY_MAP=1` 测 2560×1640 的 RGBA 和 BGRA，共 46 次均完成两帧并返回 0。未对齐的透明窗口可见暂存下载，对齐或不透明的直显对照下载为零。21 次短命令结束附近出现 socat Broken pipe，未导致窗口用例失败。独立窗口反复创建，未覆盖连续手动缩放及屏幕透明边缘逐像素核对。 |
| N5、N6 VA-API | 主机核对等面积旋转拒绝后内容不变、派生图像、错误偏移、断开和半包，ASan/UBSan 通过。真机 12 帧 PRIME 与外部 Vulkan NV12 两个方向逐字节通过。每次在 P 帧、IDR 前各暂停 14、16 或 30 秒，另一次在 IDR 前暂停 65 秒超过空闲上限。四轮各 24 帧与软件参考一致。[复测方法](uml-cts.md) |
| N7、O3 程序坞 | `test-uml-desktop.py` 与 `test-uml-desktop-gpu.py` 在客体 desktop 下通过。实际长按 shell 包装条目可见限制提示。用两个 `env CHECK=1` 启动的 Mousepad 条目对照。目录发布后，软件条目没有产生 `libvirgl.so`，普通条目产生一个。原生 Wayland 下另查到 systemd GTK 门户缺少显示，用户日志出现 `cannot open display` 和 D-Bus 超时。修复前点击至 SurfaceFlinger 首次列出对应 SurfaceView 约 25.89 和 26.02 秒，临时用户服务配置生效并重启后为 1.53 和 0.85 秒，两服务均 active。每组仅一轮，按软件、普通顺序运行，约 100 ms 轮询，不能等同于首帧呈现延迟。冷开机时目录尚未发布，曾观察到软件条目按兼容路径启动 VirGL。 |
| O2 差量传输 | 主机 8 MiB 区域单点、首尾、稠密三种写入各验证两种编码，单点紧凑载荷 147,456 B，首尾和稠密各 8,404,992 B。真机 `UML_VK_MAP_PROFILE=1` 运行 `test-uml-gl4 upload`，每条 Zink 路径完成一次 1024² RGBA 整图和七次局部上传并核对全图。各累计 1,472 个脏页、6,018,304 个变化字节、6,029,312 字节跨度、6,041,088 字节上传，中央连续 128 字节未变的页数为 0。含诊断扫描的累计序列化时间 Turnip 37.00 ms、系统 Vulkan 39.90 ms。GL 4.6 计算、曲面细分、间接绘制及镜像采样通过。此负载不支持增加多段编码，保留单段协议。 |

**构建与覆盖**

- `build/fps/rev19-debug.apk` 共 1,202,814,032 字节，SHA-256 为 `57b76960adac315a0bd27aa4be977c3e9d6621afef868a91304724f50b6611a1`。核对平板上实际安装的 APK 一致。离线镜像 `08ba862b62d4697eb8fc38656a46d6b4f53df01c2580e3494ae5c948eae6abfa`。重编 Chromium ARM64 归档 `4ac75bc84942d98ed786abc1a9e0531ebae5c67b71c1442d9e5ad3aef414917d`。离线 `e2fsck -fn`、签名、`verify-uml-apk.py` 通过。复用已锁定的内核及未改动运行库。切流和 VA 使用同一批解码、ICD 与浏览器组件，后续只更新 GTK 门户启动脚本、测试和镜像空闲块。未重跑 600 秒连续视频或完整 Vulkan CTS。
- 主机运行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host`，`WARP_TEST_VA_SDK` 指向固定版本 libva-dev。首次与镜像并行时 Bash 中断等待超时，独立复跑通过。Node.js 两项及隔离挂载命名空间中的 Xvfb 像素测试另行通过。Gradle 43 项通过，设备 `GraphicsAccelerationTest` 与 `ReviewRegressionTest` 11 项通过。打包与测试串行执行，完整镜像压缩在 3 GiB Java 堆下曾内存不足，使用 `--max-workers=2 -Dorg.gradle.jvmargs=-Xmx6144m` 成功。
- Lavapipe 通过普通及超限 WSI，新旧映射各 3 帧。Khronos 1.4.363 在普通 WSI 通过，联合外部时间线信号量出现四次导出能力报错。对照验证层源码，旧版查询没有携带 `VkSemaphoreTypeCreateInfo`，把时间线能力按二进制信号量检查。1.4.370 正确传递类型，启用 WSI、外部句柄及同步验证后通过，保留原 ICD 能力报告。

## 程序坞长按选择图形显示方式，2026-12-18

- 基于 `aedf296` 构建 `build/fps/dock-debug.apk`，共 1,202,896,244 字节，SHA-256 为 `1f108f4d4bea55b959e1f1d95b33d21a87ea0584e21be001e35d9315915246e9`。复用上一轮原生库与镜像副本，更新 `uml-desktop`、`uml-gpu` 和 `/umarm-init`。压缩镜像 SHA-256 为 `f37722817673c462d3f36467ce7cd6900489d6fb90beb68e505a9f9599fdb711`。通过离线 `e2fsck -fn`、APK 签名、`verify-uml-apk.py` 和设备端传输校验。
- 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17/API 37，Adreno 840，4 KiB 页）安装 `dev.warpterminal.mobile.beta.preview`。核对旧脚本哈希后更新已有隔离测试盘的三个脚本，正常重启。使用 4 核、2 GiB、16 GiB 磁盘、原生 Wayland，开启客体 Vulkan ICD。没有覆盖正式应用数据。
- 主机运行 Android 单元测试 38 项全部通过，包括模式限制、旧请求格式和异常 ID。控制台 PTY 测试通过。真机 `GraphicsAccelerationTest` 与 `ReviewRegressionTest` 共 10 项通过，覆盖应用偏好恢复、渲染权限与独立窗口等。客体 `test-uml-desktop.py` 和 `test-uml-desktop-gpu.py` 通过，覆盖新增、修改、图标刷新、移除、GIO 参数和模拟 Electron 入口。
- 实际长按已有 Text Editor Settings 和新建 Dock QA 图标检查菜单。长按和保存选择没有启动应用，返回和点击空白处均关闭菜单。横屏桌面缩放下菜单与图标在同一窗口中，当前项有勾选。新条目以独立可执行文件运行 `uml-gpu-probe.c` 去掉特定驱动名断言后的像素用例。五次均由程序坞短按启动，两帧三角形和背景回读全部正确。

| 菜单选择 | `GL_RENDERER` 实测 |
| --- | --- |
| Zink · Turnip | `zink (Turnip Adreno (TM) 840)` |
| Zink · 系统 Vulkan | `zink (Adreno (TM) 840)` |
| VirGL | `virgl (Adreno (TM) 840)` |
| 软件渲染 | `llvmpipe (LLVM 15.0.6, 128 bits)` |
| 默认 | 原条目 `X-UML-GPU=software` 再次生效，返回 llvmpipe |

- Chromium GPU 选择 ANGLE · Turnip 后打开空白页，确认原 `uml-gpu-chromium-uml` 配置目录、Wayland、`--use-angle=vulkan`、软件合成和加载 `libvulkan_uml.so`。本次没有独立核实浏览器的物理设备枚举或重测网页 WebGL 帧率。Mousepad 选择系统 Zink 后出现编辑窗口，进程包含 `MESA_LOADER_DRIVER_OVERRIDE=zink`、`UML_VK_DRIVER=vulkan`。运行中恢复默认未关闭已有窗口，随后正常关窗。
- 已恢复本轮修改的图标偏好、删除临时应用和交换区测试文件，确认图标消失，UML 正常关机后 ext4 干净。软键盘保持关闭。本轮未实测模拟器、其他 GPU、tawcroot 菜单启动及第三方闭源应用的所有模式。

## UML 桌面 GPU 第二轮，2026-12-18

### 安装与回归

- 在 `72487e6` 的基础上重编 Android 渲染器、客体 Vulkan ICD、VA-API 模块和 Android 应用。沿用已构建的 4/16 KiB 内核、Chromium、Turnip 和 Debian 模板，离线更新镜像副本并通过 `e2fsck -fn`。没有重新编译 Mesa、浏览器或测试用的第三方应用。
- 完整隔离调试包 `build/fps/gpu4-debug.apk` 共 1,202,809,664 字节，SHA-256 为 `a276bf2f95a28f2bd8899fbc604d944ab042f87173787e817013ec4b38ce3606`。通过 `apksigner`、`verify-uml-apk.py` 和无线传输后的设备端 SHA-256 比对，安装到 `dev.warpterminal.mobile.beta.preview`。镜像 SHA-256 为 `3022bdfbc426051630b888d45c25ceaa8fd4f110553998bae6890b96bab76447`，`libvirgl.so` 为 `c9d7fcd847bc8eddf49329de1a27bed06370068f16465b31de72e3b4f889498e`，`libvulkan_uml.so` 为 `8a973c2935949ad19d6f6dcbd916c2583c3946915e84ee2b7683aea66b381472`，`uml_drv_video.so` 为 `50aff4ab7779fbee0b26909a2dc0d50d2c178e67f98041f4c8335b8eb6d23387`。
- 荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17/API 37，Adreno 840，4 KiB 页。4 核、2 GiB 内存、16 GiB 稀疏盘。临时新盘 `UmlSessionTest` 用时 141.464 秒，安装、文件交换、资源配置、VirGL 三角形、两条 Vulkan SPIR-V、硬件 AVC 编解码 12 帧和正常关机通过。`ReviewRegressionTest` 8 项及终端和文件交换 4 项通过。其余真机验收在升级工具后的已有隔离测试盘上执行，使用 `desktop` 账户。未覆盖模拟器、16 KiB 真机或其他 GPU。
- `scripts/test-host` 启用 Wayland WSI、外部句柄以及固定版本 libva 头文件，Android 单元测试通过。VA 单元测试另以 ASan 和 UBSan 运行通过。Node.js 的 Electron 和 Chromium 用例、独立挂载命名空间的 Xvfb 像素测试另行通过。Lavapipe 没有提供非一致的可见堆，显式范围对应硬件用例跳过。

### 桌面 GL 和 Vulkan

Debian 原版 Mesa 22.3.6，两条 Zink 路径均实测 OpenGL 4.6 Core、Compatibility 和 GLSL 4.60，不设置版本覆盖。显式请求 4.3 和 4.6，检查计算着色器的 256 个 SSBO 值、曲面细分三角形和背景，4.6 还验证间接绘制计数 0/1 与镜像边缘采样。原生 Wayland 窗口各交换 60 次，退出码 0，关窗时 socat 打印 `Broken pipe`。交换次数不能换算为显示帧率。

| 真机子集 | 系统 Vulkan | Turnip |
| --- | --- | --- |
| GL CTS 43 项 | 42 通过、1 不支持 | 41 通过、1 失败、1 不支持 |
| Vulkan CTS `desktop` | 73/73 | 73/73 |
| Vulkan CTS `imageless` | 6/6 | 6/6 |
| Vulkan CTS `stages` | 3/3 | 3/3 |

逐项核对 QPA。两条路径的 `draw_xfb_stream` 编译和布局限定符计算程序链接错误已消失，`CommonBug_PerVertexValidation` 仍报告不支持。Turnip 的 `framebuffer_blit_functionality_multisampled_to_singlesampled_blit` 仍读到错误颜色，初始清屏校验也有差异。未将单次结果归因为特定硬件缺陷。

使用 CTS 1.4.1.1 在 x86_64 主机上对照 Lavapipe 直连和代理。`desktop` 73、`quick` 161、`imageless` 6 项全部通过。`secondary` 两侧均为 1,058 通过、15 不支持，`sync` 均为 242 通过、13 不支持。`commands` 直连 482 通过、95 不支持，代理 481 通过、96 不支持，差异为 `api.null_handle.destroy_shader_object`。首次缺少 `vulkan/draw/VertexFetch.vert` 导致两侧均中止，补齐同版数据后从头运行。以上均为子集。

用 Khronos 验证层 1.4.363 单独运行 `WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan` 通过。验证层这一轮没有同时启用 CTS 和外部句柄。另把原 `72487e6` 隔离 APK 中的 ICD 放到独立目录，与新宿主配对运行。两条 Zink 路径仍得到 GL 3.3 Compatibility 和正确的紫色像素。

在 Turnip 上单独复测多采样 blit，分别使用 `GALLIUM_THREAD=0 ZINK_DEBUG=noreorder` 和 `UML_VK_PAGE_DELTA=1`，均在颜色校验处失败。两次都读到 `[-32960,-1.84774e-06,0,1]`。因此仅禁用命令重排或恢复整页传输都不足以解决问题。

`gl-1.0-blend-func` 完整用例在开发包上两条路径均在 420 秒时限中止，系统驱动还记录到像素差异。最终包单独测试 Piglit 的 `--quick` 子集，系统 Vulkan 78.701 秒完成 1,378 组，Turnip 默认 180 秒超时。Turnip 同时设置 `GALLIUM_THREAD=0 ZINK_DEBUG=noreorder`，时限改为 300 秒，127.341 秒完成同样的 1,378 组，未观察到像素差异。这些参数保留为诊断选项。完整用例仍待通过。

最后用 `scripts/test-uml-gl.py` 分别运行 `--suite gl4` 与 `--suite blend-quick --ordered-turnip --blend-timeout 300`，四项 GL 上下文测试与两项快速混合回归全部通过。清理专用客体测试目录后核对了已安装的 ICD 与 VA 模块哈希。正常关机后确认 ext4 干净，已移除交换区内本轮的 38 个临时文件。

### 映射传输与 VA-API

- `test-uml-gl4 readback` 每轮一次预热后 50 次交替清屏并读取一个像素。两驱动分别按裁剪、整页、整页、裁剪顺序运行，全部像素正确。含预热的下载量，系统 Vulkan 每轮从 209,304 降至 3,672 字节，Turnip 从 1,046,520 降至 201,144 字节。系统 Vulkan 两次裁剪用时 1.342、10.391 秒，整页 14.505、4.435 秒。Turnip 裁剪 6.338、13.752 秒，整页 1.575、7.408 秒。数据量明显下降，未证明稳定提速，Turnip 两次裁剪的平均用时更长。
- FFmpeg 5.1.7、libva 2.17，硬件 AVC 解码器 `c2.qti.avc.decoder.low_latency`。320×240 的 12 帧 NV12 共 1,382,400 字节，与软件参考逐字节相等，SHA-256 为 `b7d792a3a509c818d1b1530f0b8051fb8cbd22cc8294f410400469449f1834d7`。另测 1280×720、每帧四切片共 30 帧，输出 41,472,000 字节，SHA-256 与软件参考同为 `12fdeecb3dd2f2bb233bef5a9ed5e90173c7e47aa20f44ff62ab8b2bdc83a56c`。High 配置和三参考帧反例被拒绝。
- `test-uml-va` 对 12 帧逐一交替导出分层与组合的 `DRM_PRIME_2`，DMA-BUF 逐帧与软件参考相符。Turnip 的每帧外部 NV12 VkImage 经两个独立进程、两次同步文件和外部所有权转移，双向数据和行填充均正确。Android 解码到客体仍传输 I420，客体 DMA-BUF 写入 Vulkan 暂存区也有复制。未实现通用跨内核 DMA-BUF 直通。测试方法见[驱动测试](uml-cts.md)。

### Chromium 1080p60

Android 在 AHB 令牌被领取时取消其四秒超时任务。过期回调只能释放仍属于该租约的图像。解码流和纹理导入的专用线程尝试使用显示优先级，退出时结束线程，不修改整个应用或客体的 CPU 亲和性。网页回放使用 `graphics/video-queue.html`，视口 926×563，DPR 2.625，原生 Wayland，软键盘关闭。WebGL 1/2 都返回 ANGLE、VirGL、Adreno 并通过像素检查。

| 复测 | Chromium 丢帧 | 等待次数 | 模式 6 交付 | SharedImage 复用 | 每 600 帧导入总耗时 P95 的中位数 |
| --- | --- | --- | --- | --- | --- |
| 600 秒连续 MP4 | 232/36,000（0.64%） | 2 | 36,000 | 35,625 | 7.929 ms |
| 60 秒 MSE | 15/3,600（0.42%） | 1 | 3,600 | 3,555 | 6.310 ms |

- 两轮均 `hidden=false`、`resized=false`、`pixel_bytes=0`，实际耗时分别为 600,054 和 60,001 毫秒。连续回放 60 个窗口的排队、SharedImage 处理 P95 中位数分别为 7.729 和 0.381 ms，导入总耗时超过 16.667 ms 的有 56 帧。MSE 为 5 帧。这些计时不包括导入后的合成和显示。此次未获得宿主 `retired`、`release_fds` 计数，不能从客体交付数推断宿主全部回收或屏幕零丢帧。
- 前一版记录为 539/36,000。本轮早期开发包限制到客体 CPU 1–3 时丢 556/36,000，等待 8 次，因此未把此限制设为四核默认值。首次使用完整包时无线调试中断，客体记录 30,752 帧后停止。重新建立连接后从头测试，表中只计完整运行。不同网络、调度及运行条件下的单次对比不能证明因果。
- 600 秒回放结束并关闭窗口后，经 `grep` 管道采集日志的前台命令没有及时返回，使用既有关机请求正常结束 UML，确认 ext4 干净。重启后用文件重定向代替管道做 MSE 回归，关窗返回 0，进程列表未见 Chromium 和 Waypipe。两次媒体类型和时长也不同，退出问题仍需复测。

## UML 桌面 GPU 兼容性 P0–P3（2026-12-18）

### 构建与设备

- 本轮使用荣耀 MagicPad3 Pro 13.3，型号 YLP-W00，Android 17/API 37，4 KiB 页，Adreno 840。隔离包 `dev.warpterminal.mobile.beta.preview` 使用 4 核、2 GiB 内存、16 GiB 稀疏盘和 `desktop` 用户。开发中在隔离盘更新工具和 ICD 运行 CTS 与应用测试，收尾时用完整包再测临时新盘和已有隔离盘。未改用户常用包，未在模拟器、16 KiB 真机或其他 GPU 上实测。
- 两种页大小的内核、宿主渲染器、ICD 和更新的测试程序均重新编译。完整包复用已构建的 Debian 模板、Chromium 和其余锁定依赖。新镜像副本离线安装更新，经 `e2fsck -fn` 检查后打包。未重新编译 Chromium 或第三方应用。
- `build/fps/p3-debug.apk` 共 1,202,800,172 字节，SHA-256 为 `5c802701efa52042024ea6126be591fb17efad90b77a660a7dd470715c46a9d5`。`apksigner`、`verify-uml-apk.py`、传输后设备 SHA-256 和安装均通过。离线镜像 SHA-256 为 `224b196cc668efdb99db19ad83e55b82b2382f0b77b27d7b537567c96b473856`，`libvirgl.so` 为 `33d5cb1de21f39389d674845d9b189669db2184d803397eb308141c77d3981f0`，`libvulkan_uml.so` 为 `cddd28d7318ebf9529d3ee0982b36994b4b0c59a62a2ac26b9a9ff8a72b3da91`。

### 应用与显示

- 普通 `.desktop` 冷启动自动开启 VirGL。GLVND 直接链接和 EGL 查询均返回 `virgl (Adreno (TM) 840)`，桌面 GL 2.1，像素 `(255,0,255)`。开启客体 ICD 时标准 Vulkan 加载器报告 Adreno 1.4.0。原目录、图标和监视测试，以及新增 GIO 参数、禁用选项、软链接和驱动选择测试通过。
- Electron 45.7.0 用未修改的运行时与独立测试页面验收。默认独立 GPU 进程下出现 `enabled_readback` 和软件合成。进程内 GPU 未指定节点时曾出现退出超时。明确指定真实 VGEM 节点后，三次重复启动和退出成功，程序坞启动也得到 `gpu_compositing=enabled`、`rasterization=enabled_force`。开启网页沙箱，WebGL 1 和 2 均返回 ANGLE、VirGL、Adreno 840 与像素 `[255,0,255,255]`。未禁用沙箱。
- [微软 VS Code stable ARM64](https://update.code.visualstudio.com/api/update/linux-deb-arm64/stable/latest) 版本 `1.151.0-1797317939`，deb SHA-256 为 `60c4a8f639727b73e179e742841f3acb975606746a0f907fedb2c461753af607`。原包解压后通过测试桌面条目、独立数据目录、关闭扩展运行。欢迎页、工作台与正常关窗通过，退出码 0。Android 记录 `wayland 2778x1950 AHB=1 fallback=0 fence=1`、`UML-WL direct 2431x1706`。未登录，未验证 VS Code 所有 WebView 或扩展。关闭欢迎页时系统自动弹出键盘，随即收起。
- Zink 加系统 Vulkan、Turnip 两条路径均获得桌面 GL 3.3 Core 和 Compatibility 上下文，回读紫色像素正确。完整包复测 `uml-wayland uml-gpu --zink DRIVER uml-egl-window 120` 各完成 120 次交换，退出码 0。日志观察到 `vk dma 480x320`、`syncfd=1 sent=1 bgra=1` 和 Wayland 直显，关窗时 socat 有 `Broken pipe`。透明 Turnip 窗口高度未按 16 行对齐时使用共享内存回退。交换次数不能换算为显示帧率。
- 非 root 客体通过 VGEM syncobj 时间线、导出 sync_file、udmabuf 与 PRIME 双向读写、GBM 导入和导出。GBM 查找 `vgem_dri.so` 时告警，随后走通回退。Flatpak 1.14.10 本地临时仓库、精简 Debian Mesa 运行时和独立探针在 `--flatpak` 下得到 VirGL、Adreno 与正确像素。未验证 Flathub 通用运行时、跨内核 DMA-BUF 透传或第三方 VA-API 视频解码。

### 兼容性矩阵

工具与命令见[测试说明](uml-cts.md#桌面-opengl-和-gles)。用例均为子集，未做完整一致性认证。

| 真机路径 | 通过 | 其他结果 |
| --- | --- | --- |
| VirGL GLES 2 | 239/242 | `flush`、`finish`、`finish_wait` 共 3 项性能兼容警告，0 失败 |
| Zink 加系统 Vulkan，GL CTS | 39/43 | 1 失败、2 内部错误、1 不支持。修正 Zink 的非一致内存选择前为 26/43 |
| Zink 加 Turnip，GL CTS | 38/43 | 2 失败、2 内部错误、1 不支持 |
| Piglit，系统 Vulkan 与 Turnip | 各 15/16 | `gl-1.0-blend-func` 两端均在 180 秒超时。`gl-1.1-drawarrays-vertex-count` 补齐 `300 vbo GL_TRIANGLES` 参数后通过 |
| Vulkan CTS `imageless` | 各 6/6 | 两份 QPA 的用例名称相同 |

两条 GL 路径均有 `CommonBug_ParenthesisInLayoutQualifierIntegerValue` 计算程序链接失败，两个 `draw_xfb_stream` 测试编译 GLSL 4.00 时返回内部错误，`CommonBug_PerVertexValidation` 不支持。Turnip 还在 `framebuffer_blit_functionality_multisampled_to_singlesampled_blit` 读到 NaN。未用版本覆盖或跳过这些用例。

### 回归

- 主机 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host` 和 Android 单元测试通过。FIFO 与 MAILBOX 清屏和绘图各 12 帧。另在独立挂载命名空间用 Xvfb 补测 XCB，Windows Node.js 补测 Electron 退出和 Chromium 计数器。Lavapipe 缺少非一致可见堆和部分外部信号量、栅栏模式，对应项不计通过。
- Lavapipe 直接与 ICD 转发的 Vulkan CTS 对照中，`quick` 各通过 161/161，`imageless` 各 6/6，`sync` 各 242/255，`secondary` 各 1058/1073。`commands` 直接 482/577，转发 481/577，差异为 `dEQP-VK.api.null_handle.destroy_shader_object`。其余项均为不支持，0 失败。
- 完整 APK 的 `UmlSessionTest` 在临时新盘验证启动、文件交换、VirGL 像素、Android Vulkan 1.4.295 的 256 个计算结果、两条 Vulkan 1.1 客体 SPIR-V 路径、MediaCodec AVC 硬件编解码 12 帧和干净关机。`ReviewRegressionTest` 8 项、终端连续输入与文件交换 4 项全部通过。设备后台限制曾使安装停滞和合并测试超时，前台安装并分组复测通过。最后一次退出后 ext4 干净，临时桌面条目和测试依赖已清理。未重测 1080p60 长视频丢帧率。

## Review B1–B8/O1–O4 验证（2026-12-18）

### 设备和构建

- 真机为荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17/API 37、Adreno 840）。测试使用 `dev.warpterminal.mobile.beta.preview`，UML 配置为 4 核、2 GiB、16 GiB 稀疏盘，客体普通用户为 `desktop`，启动后 `mInputShown=false`。
- 调试 APK `build/fps/review-debug.apk` 大小 1,202,149,512 字节，SHA-256 为 `15ee5a8b92bdde34b34744e9d40a31b9b5941cd12d16a404a9aa2b62597464c3`。离线 UML 镜像 SHA-256 为 `1d19dffab4130260b3317d5bc900f4632d3498aa1e5e275075ddd6e48003fed4`。
- 客体 Chromium ARM64 156.0.8078.149 ELF SHA-256 为 `e488b723b4587e616228d5a44aa1d19ebe2e9f9f82de10bf4c51113dd45e32ce`，Vulkan ICD SHA-256 为 `e5c5fbec2db44cc6348480d568a8d83abd80b1f149c2214f02e6ca430a85a71c`，APK 内 `libvirgl` SHA-256 为 `be4f2d187269aefc27f335716bec6f1d25e61d94ecadb06e510c414c73f323e6`。

本次从 `5147db7` 增量构建并校验 APK 签名、9 个 UML 可执行文件和镜像，单独更新已有隔离盘内的 Chromium 与 ICD。未测试全新盘安装。真机 WebGL 1 和 2 在 ANGLE GLES、VirGL、Adreno 840 上通过。关机后 ext4 状态正常。补测结束时已恢复 UML 后端，软键盘关闭。

### 缺陷修复与覆盖范围

| 项目 | 改动与验证 |
| --- | --- |
| B1 视频切流 | 流退出时先等待在途图片归还，再停止接入、唤醒阻塞读取并等已接入的线程退出。渲染端只在确定未写入任何令牌字节时重连，保留异步失败保护。异步、旧 ACK 各 100 次切换，各组 GPU PID 不变，每组收到 101 次首帧，含 seek、EOS 后重播和两次 5.5 秒停顿。每组 115 个流，分别 2,218 和 2,249 张图像。逐流 `published = retired = release_fds`，`failed = expired = pixel_bytes = 0`。未单独锁定最后一帧的在途时刻。 |
| B2 文件交换 | 由打开文件的一方关闭原始 FD，并保留复制异常。真机 `FileExchangeTest` 3 项通过，导入、导出、读取失败、取消各 200 次，检查指向测试目录及已删除文件的 FD，无残留。另测取消后原文件完整和拒绝越界符号链接。 |
| B3 Vulkan 映射 | 双方协商显式范围覆盖，保留自动差量合并。Turnip 1.4 通过非一致 GPU 填充、fence、CPU 写 0 或 2、跨页部分刷新、invalidate 对照和独立 GPU 拷贝验证。系统 Vulkan 与主机 Lavapipe 无非一致且主机可见的内存类型，跳过此专测。两条真机路径均通过 24 MiB 非零偏移、部分刷新、同页合并和短映射测试。 |
| B4 控制台 | 挂断后读完 PTY 尾部并停止轮询主端和输入，等待子进程退出。主机 `test-uml-console.py` 验证积压输入、8,192 字节尾部、退出码 37。挂断后 0.5 秒采样 CPU 为 0.000 秒。孙进程仍持有从端时也能退出。该会话不重新打开从端。 |
| B5 后端往返 | 切回 tawcroot 前在准备锁内恢复 X11 策略。真机服务两次往返，模拟两个待启动图形标签验证策略已就绪，存量窗口阻止切换。未实际同时启动两个桌面程序。 |
| B6 快捷方式 | 等待首次安装检查，按请求序号丢弃过期结果。真机用临时快捷方式延迟检查 550 毫秒，检查前重建 Activity 并再次送达相同 Intent，检查后重建并认领同一 Bash 会话。另在不改动真实磁盘的测试进程中将安装标记重定向到缺失路径，快捷方式稳定显示“请先在 Mobile Terminal 主界面安装 Debian”，没有创建标签。 |
| B7 独立视频 | 模式 3 和 5 绑定唯一前台窗口，忽略旧 Surface 回调。JVM 和真机用两个窗口标识与两个 SurfaceView 验证关闭非持有者不停止播放，当前 Surface 销毁仅停止一次。荣耀平板多窗口下硬件编码 320×240、30 fps、30 帧的 H.264 短片，在第 16 个输入包前关闭不持有视频的主窗口。模式 3 与 5 各提交 30 帧，分别收到 30 次 MediaCodec 渲染回调和 30 次 SurfaceControl 提交回调。回调计数无法确认物理面板逐帧显示。 |
| B8 显示列 | 仅编辑当前行时建立显示列映射，覆盖宽字符、组合附加符、制表位、退格、擦除和分片输入。真机 Bash 输出 `中AB` 后执行 `CSI 3 G` 再写 `X`，命令块为 `中XB`。 |
| O4 图形探测 | `EglProbe` HandlerThread 获取、扫描并关闭 Image，主线程按探测 ID 接收颜色掩码。真机用 ImageReader 接收 60 张 1280×960 RGBA 帧，在主线程和独立测试 HandlerThread 上交替调用生产采样函数。预热 12 帧后每线程采样 24 帧，核对掩码 0、1、2 和线程退出。获取、扫描和关闭 Image 的耗时 P50/P95/P99 分别为主线程 3.187/3.632/3.724 ms、后台 3.196/3.693/3.695 ms。另测图形回退策略。隔离 tawcroot 未安装 Chromium，未测其首次探测成功率。 |

### O1 和 O2 终端数据与排版

Rust 分片回放保留 58,894 字节的 `seq 1 10000` CRLF 输入和 8 个原始帧。按审查的 8,192 字节分片，JSON 事件从 20,005 降到 11，协议总字节从 1,318,143 降到 118,503。真实 Bash 验证进度覆盖、APT 状态行、resize 和 Ctrl+C。真机 `LinuxSessionTest` 验证交互、背压和 10,000 行输出，48 个样式片段，文本一致。

命令块在完整行边界冻结历史，复用富文本，同批原始帧仍逐个交给模拟器，只在批末通知一次重绘。真机 `ReviewRegressionTest` 的 8 项全部通过，测试包保持在前台。`commandBlockSnapshotCost` 在测试线程对 3,000 行日志反复改写最后一行，等宽 14 sp，最大宽度 1,280 px，关闭 TextMeasurer 缓存，预热 5 次后采样 20 次。下表是单次调用 P50 / P95 / P99，单位为毫秒，P99 为样本最大值。

| 阶段 | 全量 | 仅更新末段 |
| --- | ---: | ---: |
| 读取片段 | 0.017 / 0.026 / 0.028 | 0.051 / 0.073 / 0.080 |
| 构造富文本 | 0.087 / 0.111 / 0.111 | 0.070 / 0.100 / 0.115 |
| 文本排版 | 124.881 / 128.781 / 131.625 | 5.855 / 6.600 / 7.232 |

上表取自最终 8 项回归。先前单独进行的 5 项回归中，全量和末段排版 P95 分别为 101.431 和 5.112 ms。两轮都只在历史段已缓存时测局部调用。读取末段片段本身有额外开销，收益主要来自减少排版。未测跨段拖选手势。

`terminalFramesAndReplyLatency` 在预览调试包内打开两个 tawcroot Bash 标签。前台标签先输出 3,000 行普通日志或 1,800 行交替颜色日志，然后发出 32 次交互回复。进度组用回车和擦行覆盖末行，多标签组在后台同时输出 10,000 行。`FrameMetrics.TOTAL_DURATION` 测窗口帧总耗时。回复从调用 `sendReply()` 到主线程首次读到 Bash 打印的对应文本，轮询间隔 1 ms。两项均以毫秒记录，按 P50 / P95 / P99 排列。

| 场景 | 窗口帧数 | 窗口帧耗时 | 回复至命令块更新 | 进程分配速率（MB/s） |
| --- | ---: | ---: | ---: | ---: |
| 普通输出 | 78 | 39.368 / 90.572 / 128.494 | 3.179 / 46.658 / 57.691 | 9.12 |
| 彩色输出 | 100 | 30.461 / 48.169 / 55.213 | 4.104 / 14.139 / 44.480 | 10.62 |
| 进度覆盖 | 80 | 33.634 / 63.895 / 82.214 | 1.876 / 5.688 / 43.709 | 9.92 |
| 多标签 | 78 | 24.411 / 44.933 / 140.379 | 1.826 / 4.526 / 5.260 | 10.68 |

四组均未丢失帧指标通知，ART 进程阻塞 GC 累计时间增量均为 0 ms。测试包括插桩开销，按固定顺序各跑一次，未对旧 APK 测量相同负载。窗口仍有长帧。测试没有注入软键盘事件，无法从中推算触摸到面板显示的完整延迟。

### O3 视频调度与呈现反馈

[切流与跟踪方法](uml-chromium.md#gpu-trace-分析)。同一台平板、同一份 H.264 1080p60 MSE 测试片，CSS 视口 926×563，DPR 2.625，页面保持可见，温度读数约 31–34 °C。六轮均为 3,600 帧，按实际顺序列出。斜线分隔前 10 秒和其后 50 秒。排队和反馈均为客体 P99，单位为毫秒。

| 调度 | 浏览器丢帧 | 最长连续未匹配提交 | GPU 排队 | Viz 提交至反馈 |
| --- | ---: | ---: | ---: | ---: |
| 默认 | 15 | 4 / 1 | 27.397 / 12.125 | 48.023 / 24.999 |
| 串行 | 62 | 3 / 10 | 26.575 / 13.761 | 36.817 / 37.029 |
| 每轮最多 4 项 | 21 | 3 / 4 | 11.012 / 8.966 | 36.435 / 23.815 |
| 每轮最多 4 项 | 15 | 3 / 2 | 26.482 / 9.034 | 33.005 / 22.115 |
| 串行 | 17 | 4 / 1 | 16.489 / 12.726 | 32.686 / 24.774 |
| 默认 | 24 | 3 / 1 | 19.414 / 9.617 | 40.894 / 35.582 |

首轮默认有 13 帧在起播期未匹配到 Viz 提交，稳态 2 帧。首轮串行等待 6 次，其余各轮 1 次。缺少提交记录与浏览器丢帧计数口径不同。有界策略的稳态排队 P99 较低，丢帧数与默认重叠，样本不足以确定因果，继续默认启用合并调度，保留实验开关。

关闭逐帧跟踪，默认调度下连续播放 600 秒 MP4。页面始终可见，未发生尺寸变化，等待 2 次，耗时 600,340 毫秒。**浏览器丢 539/36,000 帧（1.50%），上一轮为 417/36,000（1.16%），未达到零丢帧。** 两轮视口不同。36,000 张图像全部经模式 6 交给 SharedImage，`published = retired = release_fds = 36000`，`failed = expired = pixel_bytes = forwarded = 0`，Vulkan `gpu_wait=1 fence=1 status=0`。本次未观察到非空 acquire FD。每 600 帧分别算 P95，60 个窗口的中位数为排队 9.8275 ms、导入 0.611 ms、合计 10.096 ms，合计超过 16.667 ms 的有 171 帧。三个分位数独立计算。计时从收到 UMV1 令牌后投递任务开始，截止于导入提交，无法把所有丢帧归因于 GPU 排队。未测功耗、Android 解码器输出时刻、物理面板逐帧呈现、在线 Bing 滚动或 Electron 窗口缩放。

### Vulkan 同步与主机回归

真机 `deqp-vk` SHA-256 为 `bc37d4f5fedf9eba52547b4f4c36e4353ef71e187d21bafcb29f99f9a94ccd1e`。两条驱动各跑 253 项同步子集。Turnip 1.4 通过 243 项、10 项不支持。系统 Vulkan 1.4 通过 247 项、6 项不支持。均无失败、警告和豁免。未运行完整 CTS。筛选条件如下。

```text
dEQP-VK.synchronization2.basic.*,dEQP-VK.synchronization2.smoke.*,dEQP-VK.synchronization2.none_stage.*,dEQP-VK.synchronization.smoke.*,dEQP-VK.synchronization.timeline_semaphore.wait.*,dEQP-VK.synchronization2.timeline_semaphore.wait.*,dEQP-VK.synchronization2.layout_transition.*
```

WSL 执行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host` 通过，含 Rust 4 项、真实 Bash PTY、视频跟踪分析、Wayland WSI 和 Vulkan 回归。Android JVM 共 9 类 35 项通过。主机驱动不支持的二进制信号量与 fence FD 测试和 XCB 像素测试跳过。WSL 缺 Node.js，已在 Windows 单独运行 `node scripts/test-uml-chromium-shared-image.cjs` 和 `node scripts/test-uml-electron-drain.cjs`，均通过。本轮未运行 Android 模拟器。

## beta · Chromium 分片硬解、GPU 导入队列和同步复验，2026-12-18

**同一份 60 秒 MSE 样片，旧 Chromium 丢 640/3,600 帧，新版默认两轮丢 51 和 32 帧。连续 MP4 最后一轮丢 417/36,000 帧（1.16%），仍未实现 1080p60 零丢帧。**

真机为荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，API 37，Adreno 840，4 KiB 页）。使用隔离包 `dev.warpterminal.mobile.beta.preview` 的 4 核、2 GiB 内存、16 GiB 测试盘和普通用户 desktop。保留原预览盘备份和正式应用。软键盘关闭，窗口最大化，Wayland 直显尺寸 3200×2053，CSS 视口 1219×695，DPR 2.625，视频元素高度 51vh。WebGL 1 和 2 在 ANGLE、VirGL、Adreno 840 上通过像素验证。

| 本机增量构建 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `queue-debug.apk` | 1,202,095,520 | `31a07d9b10ca81e07856f020019b1f022f6c78a82ca71ab453f802c2ee7f19eb` |
| `debian-docker.imgz` | 1,078,084,680 | `574b1af65f9f1417d075231bc4dae6e49e3f21a6891b348ec1d51f6937bf4716` |

本机 WSL 增量链接 Chromium ARM64 156.0.8078.149，复用上轮 Android 原生组件和离线镜像模板。构建机在 chroot 内无法直接执行 ARM64 程序，改用 ELF 头、V8 快照、文件摘要和 `e2fsck` 校验。真机运行 `chrome --version` 并核对 `chrome` SHA-256 为 `4aece4df0f93c66c082031f1abd9579479ff17d0894b4fbf6be56bc1f6eb0eb1`。APK 验过签名、9 个 UML 可执行文件和传输前后摘要。APK 升级保留已有磁盘，先单独更新测试盘内的 Chromium，跑完 MSE 和第一轮连续 MP4，正常关机后覆盖安装新预览 APK，再跑后三轮 MP4 和 CTS。未做全新盘安装测试。

### 分片视频

[复现方法](uml-chromium.md#mse-分片视频)使用本地 HTTP 服务与 ADB reverse，播放无音轨的 H.264 High 1080p60 测试图案。先复现整段追加的 `QuotaExceededError`。测试页改为仅发送一次初始化段、滚动追加 30 个两秒片段并回收已播放数据。旧版也能跨过 20 秒和 40 秒，但没有模式 6 导入。Chromium 将未声明时长的 fMP4 识别为低延迟流。新版允许此类请求使用模式 6，探测失败时交还 Chromium 选择其他解码器，保持原有低延迟缓冲策略。

| 相同的滚动 MSE 页面 | 丢帧 / 3,600 | 丢帧率 | 开播后等待次数 | 排队 P95 中位数 ms |
| --- | ---: | ---: | ---: | ---: |
| `bbd27c1` | 640 | 17.78% | 4 | 无模式 6 记录 |
| 新版默认，第一次 | 51 | 1.42% | 1 | 12.570 |
| 新版关闭任务合并 | 61 | 1.69% | 1 | 12.605 |
| 新版默认，第二次 | 32 | 0.89% | 0 | 10.532 |

三轮新版均为 `live=1 mode=6`，每轮的 SharedImage、Vulkan、`published`、`retired` 和 `release_fds` 各为 3,600。`live` 表示 Chromium 的低延迟参数。未测在线直播、自适应码率、音视频同步或网络抖动。

### 10 分钟连续播放

[连续 MP4](uml-chromium.md#1080p60-连续播放)沿用上轮样片，服务支持字节范围请求。每轮均达到 `ended`，页面可见且视口稳定。浏览器丢帧计数含起播。每 600 帧分别计算令牌到 GPU 任务开始、SharedImage 导入提交及两段合计的 P95，表中是每轮 60 个窗口的中位数。超预算列统计合计超过 16,667 µs 的帧数。计时到导入提交为止，未包含后续 Viz 合成和面板呈现。

| 条件 | 丢帧 / 36,000 | 前 10 秒丢帧 | 等待次数 | 排队 ms | 导入 ms | 合计 ms | 超预算 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 默认，起播有恢复页面浮窗 | 491 | 114 | 2 | 11.133 | 0.648 | 11.491 | 130 |
| 默认，首次创建临时配置 | 454 | 101 | 5 | 10.354 | 0.622 | 10.750 | 171 |
| 复用临时配置，关闭合并 | 593 | 36 | 2 | 11.863 | 0.615 | 12.167 | 187 |
| 复用临时配置，开启合并 | 417 | 66 | 2 | 10.774 | 0.642 | 11.097 | 126 |

第一轮前两分钟累计丢 244 帧，关闭浮窗后开始出现直显日志。第二轮首个窗口排队 P95 为 20.968 ms。最后两轮共用已初始化的 `--user-data-dir=/tmp/queue-profile`，关闭合并时使用 `UML_VIDEO_SERIAL_IMPORT=1`。最后一轮每分钟累计丢帧为 85、115、141、156、242、271、362、373、394、417。34 个导入统计窗口未超预算，按序号粗略对应的 10 秒页面采样仍累计丢 103 帧。两种统计的起点与帧边界不同，无法逐帧归因。单次合并对照表现较好，但上轮 `bbd27c1` 为 403 帧，尚未证实连续 MP4 稳定改善。

每轮均完成 36,000 帧模式 6 SharedImage 导入与宿主 Vulkan 处理。最后一轮复用 SharedImage 35,269 次，Vulkan 输入、输出导入命中分别为 35,986 和 28,532，末次 `gpu_wait=1 fence=1 status=0`。四轮均为 `published=retired=release_fds=36000`，与三轮 MSE 一样，`failed=expired=forwarded=pixel_bytes=0`。MediaCodec 没有提供非空 acquire FD。宿主归还成功不代表 Chromium 按时显示。

最后一轮约每 10 秒采样，59 组播放样本中应用 FD 为 407–435，渲染进程 FD 为 193–215。应用 RSS 从 295,652 增至 317,472 KiB。正常关闭 Chromium 后配置中的 `exit_type=Normal`，进程数为 0，应用 FD 降至 222，RSS 仍约 316,748 KiB。关闭合并那轮渲染进程 FD 一次达到 467，下次采样回到 207。需继续检查内存增长和瞬时 FD 峰值。

### Android 原生同步文件

[独立 EGL 测试](uml-yuv.md#独立真机测试)在同一台平板上使用真实的 AImageReader、JNI 转发和 Vulkan 转换代码。Adreno EGL 生成 120 帧，发送端和接收端逐帧匹配 120 个非空 acquire FD，合并 119 次前帧依赖，收到 120 个 release FD，校验 1,228,800 个像素全部通过。普通套接字被拒绝。测试使用独立接收线程和 RGBA 图案，不能代替 MediaCodec 生产者或完整 VirGL 的非空 acquire FD 测试。探针 SHA-256 为 `cd16f81402745ad9ca1df6a19e169b09a7c91b21f494c44f26441f59e7f5e2c7`。

独立的 RGBA、YUV_420_888、P010 测试各链式转换 120 帧，共核对 41,292 个像素。三组都通过无效裁剪、注入导出失败和重启测试。客体以 `scripts/test-uml-media-pts.cjs` 校验带 B 帧的 352×288 样片，`c2.qti.avc.decoder` 的 24 帧时间戳顺序和 I420 摘要与 FFmpeg 一致。

### Vulkan CTS 1.4.1.1 复验

复用 `bbd27c1` 的 ARM64 `deqp-vk` 和客体 ICD，核对两者摘要。用 `scripts/uml-vulkan/cts.py --check-qpa … --against …` 检查 8 份 QPA 完整性和两边用例名称，均无重复、失败、警告或豁免。本轮只跑下列子集，没有修改 Vulkan 驱动，也没有跑完整 mustpass。

| 分组 | 系统通过 | 系统不支持 | Turnip 通过 | Turnip 不支持 |
| --- | ---: | ---: | ---: | ---: |
| `sync` | 249 | 6 | 245 | 10 |
| `order` | 170 | 0 | 102 | 68 |
| `stages` | 3 | 0 | 3 | 0 |
| `secondary` | 2 | 1,071 | 1,058 | 15 |
| 各 1,501 项 | 424 | 1,077 | 1,408 | 93 |

系统驱动 `secondary` 有 1,066 项缺少 `VK_EXT_dynamic_rendering_unused_attachments`，另 5 项受解析模式限制。Turnip 有 9 项超出附件数量限制，6 项受解析模式限制。Turnip `sync` 的计算和图形管线缓存压力测试分别耗时 320.8 和 410.4 秒，均在整组 1,800 秒时限内完成。

主机执行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host` 成功，含 PTY、Wayland WSI、外部内存、同步错误路径和 Android Debug JVM 单测。Lavapipe 不支持的外部二进制信号量和 Fence FD 模式跳过。WSL 缺少 Node.js，另在 Windows 运行 Chromium SharedImage、MSE 滚动追加和 Electron 退出回归，均通过。真机结束后正常关闭 UML，ext4 状态为 1，恢复位为 0。未跑模拟器、Android 插桩或 Release 构建。

## beta · Chromium GPU 帧队列、Fence 和 CTS，2026-12-18

**1080p60 连续播放 600 秒，Chromium 统计丢帧 403/36,000（1.12%）。零丢帧目标未达成。** 真机为荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，API 37，Adreno 840，4 KiB 页）。UML 使用 4 核、2 GiB 内存和 16 GiB 测试盘，普通用户 desktop。只安装隔离包 `dev.warpterminal.mobile.beta.preview`。升级保留测试盘，单独校验并更新了盘内的 Chromium、`uml-gpu` 和 ICD。原预览盘备份和正式包保留。

| 本机增量构建 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `app-debug.apk` | 1,202,144,776 | `03e11e9a41a820e00baf59ede9fc7c54fa95e2c79147b179fe4bba28ca83ea70` |
| `debian-docker.imgz` | 1,078,133,936 | `f5a2d657a1d078762f18a26f408be0d7495091a67f72d639e1ebcaac48676fa7` |

Chromium ARM64 156.0.8078.149 的 `chrome` SHA-256 为 `04063ff11478bd1189452a12a25a4b138bff63592c2837e368fc571ca6ab2c29`。`libvulkan_uml.so` 为 `1f12fb2c67b57cce4109b65e87d7a6693d4896da3ab88d5abe95bb5553553aa2`。复用 WSL 下的 Android 原生依赖和离线镜像模板，增量链接 Chromium，重编视频库、VirGL 和客体 ICD。已核对签名、9 个 UML 可执行文件、离线盘摘要和传到平板的 APK 摘要。测试结束正常关闭 UML，ext4 状态为 1，恢复位为 0。

### 视频与队列

[复现步骤](uml-chromium.md#1080p60-连续播放)使用本地 HTTP 服务器和 ADB reverse。实测服务器支持字节范围请求。最大化、关闭软键盘，Wayland 直显 3200×2053，CSS 视口 1219×695，DPR 2.625。WebGL 1 和 2 在 ANGLE、VirGL、Adreno 840 上通过像素校验。视频为无音轨的 H.264 High 1080p60，页面视频元素高度为 51vh。`ffprobe` 核对文件为 600 秒和 36,000 帧。起播至结束用时 600,026 ms，`waiting` 一次，页面始终可见且未缩放。每分钟累计丢帧依次为 58、162、197、234、257、282、335、356、376、403。计入起播丢帧。未测扬声器同步、在线站点自适应播放或屏幕逐帧呈现。

| 每 600 帧的 P95，共 60 个窗口 | 最小值 ms | 中位数 ms | 最大值 ms |
| --- | ---: | ---: | ---: |
| 令牌到 GPU 任务开始 | 9.251 | 11.399 | 15.049 |
| SharedImage 导入提交 | 0.475 | 0.592 | 1.052 |
| 两段合计 | 9.693 | 11.717 | 15.337 |

160 次合计耗时超过 16,667 µs。统计截至客体提交，未覆盖后续合成与显示。模式 6 输出 36,000 幅 SharedImage，复用 35,292 次。宿主 Vulkan 处理 36,000 帧，输入导入命中 35,986 次，输出 28,408 次，最后记录 `gpu_wait=1 fence=1 status=0`。`published=retired=36000`，`failed=expired=pixel_bytes=0`，`release_fds=36000`。此设备的 `forwarded=0`，未覆盖有效的解码侧 acquire FD 转发。宿主完成释放不保证浏览器按时显示。

约每 10 秒采样一次，播放中的 57 组样本里，应用 FD 为 406–435，渲染进程 FD 为 196–212。退出浏览器后应用 FD 降至 224。应用 RSS 从 270,116 增至 291,864 KiB，渲染进程从 61,244 增至 63,868 KiB。退出后应用 RSS 仍约 291,772 KiB。需要更长的多流测试确定增长来源。

同一 20 秒 Blob 短片的基线 `4532398` 丢 25/1,200 帧，输出导入命中为 0。新版本默认三轮分别丢 53、86、11 帧，输出命中 884、829、946 次。首轮两个 600 帧窗口的排队 P95 为 12.719、11.960 ms，基线为 11.594、9.984 ms。单轮对照中，取消启动器调度和预缓冲设置丢 29 帧，单独关闭预缓冲丢 35 帧，两条光栅线程丢 34 帧，限制在 CPU 1–3 丢 175 帧。结果存在波动，无法证明排队或丢帧稳定改善。另一次实验性 MSE 页面在 19.988 秒停住，累计丢 460/1,200 帧，无模式 6 导入记录。该页面重复追加 fMP4 并修改时间戳偏移，停顿原因未定位，未计入连续 MP4 成绩。

### Vulkan CTS 1.4.1.1

ARM64 `deqp-vk` SHA-256 为 `bc37d4f5fedf9eba52547b4f4c36e4353ef71e187d21bafcb29f99f9a94ccd1e`。首轮系统驱动失败的是 `binding_model.stages` 下的 `storage_buffer`、`uniform_buffer`、`combined_image_sampler`。单独关闭命令批处理、单独禁用映射增量各通过 0/3。仅替换客体 ICD 的映射回读实现后通过 3/3，未改动 CTS 源码。主机 Lavapipe 直连与代理各通过 3/3。

| 修复后分组 | 系统通过 | 系统不支持 | Turnip 通过 | Turnip 不支持 |
| --- | ---: | ---: | ---: | ---: |
| commands | 547 | 30 | 487 | 90 |
| descriptor | 318 | 62 | 313 | 67 |
| sync | 249 | 6 | 245 | 10 |
| order | 170 | 0 | 102 | 68 |
| 合计 | 1,284 | 98 | 1,147 | 235 |

Turnip `sync` 在图形管线缓存用例触发外层 600 秒超时。用 1,800 秒上限重新运行整组，751.63 秒完成。最终用 `scripts/uml-vulkan/cts.py --check-qpa … --against …` 验证两边各 1,382 个用例名称一致、无失败或截断。结果来自选定子集，未运行完整 mustpass。

主机并行构建期间 PTY 首次等待提示符超时，随后 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host` 完整复跑通过，包括映射过滤、同步文件错误路径和 Wayland WSI。Chromium SharedImage 和 Electron 退出脚本回归、Android Debug 单元测试、预览 APK 与 androidTest APK 构建通过。本轮未跑模拟器、Android 插桩全套或 Release 构建。


## beta · 第二轮性能 review，2026-12-18

真机为荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，API 37，Adreno 840，4 KiB 页）。仅安装 `dev.warpterminal.mobile.beta.preview`。保留原有预览盘，单独使用测试盘，正式应用未变更。构建复用本机 Linux 缓存及离线镜像模板，增量链接 Chromium ARM64 156.0.8078.149、ANGLE、Mesa、VirGL 和 TAWC。

| 最终产物 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `app-debug.apk` | 1,205,370,188 | `9ee0787419831b2337f76eee7bf6224b65e3e775b71e68b56efcfc91a6fee8fa` |
| `debian-docker.imgz` | 1,081,356,523 | `05659128c3c975c034cd349e079bf17974b576d922937b173a3ddb731dbc3401` |

### 终端、启动和图形回归

- 在 Linux 运行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host`，通过 Rust 帧分片、真实 Bash 与 PTY、UML 控制台、umnetx、Wayland WSI、XCB 窗口和 pixmap、Vulkan、AHB、宿主视频命令与栅栏测试。包括无流连接时的非一致内存与只读下载过滤、写别名以及句柄重新分配。主机驱动不支持二进制信号量和栅栏的 `SYNC_FD`、`OPAQUE_FD`，跳过四项。Windows 运行 `node scripts/test-uml-chromium-shared-image.cjs` 和 `node scripts/test-uml-electron-drain.cjs` 通过。
- Gradle Debug 和 Release 各通过 32 项 JVM 测试，覆盖稀疏解压跨 256 KiB 边界、非对齐尾块、中断重试、校验失败。Release 通过 R8，检查通配规则展开后包含 `SessionPanel`、`BlockCard` 和 `TerminalSurface`，未签名 APK 含 `baseline.prof` 和 `baseline.profm`。Debug 验签、9 个 UML 可执行文件及磁盘摘要通过。
- 隔离真机的 Linux 会话、图形触控、文件交换和快捷方式图标共 10 项通过。`UmlSessionTest` 从最终 APK 解压临时盘，4 核、2 GiB 内存、16 GiB 稀疏盘，客体报告 2,050,052 KiB。182.27 秒内通过 systemd PID 1、系统和用户 D-Bus、普通用户和 sudo、Flatpak 冒烟测试、文件交换、Docker 实际拉取与运行 `hello-world`、正常关机、ext4 清洁位和日志恢复位检查。
- 图形测试使用持久预览测试盘，同步更新并校验与最终模板一致的客体 ICD 和 Mesa。系统驱动和 Turnip 分别通过 `uml-gpu --vulkan14 uml-vk-dispatch` 和 `uml-gpu --turnip14 uml-vk-dispatch`，核对各 1024 个 SPIR-V 计算结果、YCbCr 采样器、map2、bind2、push2、barrier2、submit2 和时间线。可用队列分别为 2 和 1。

### 最大化 Chromium GPU 播放

应用在打开浏览器前已最大化，保持软键盘关闭。原生 Wayland，SurfaceControl 直显 3200×2053，CSS 视口 1219×695，DPR 2.625。每轮先做 WebGL 1/2 蓝绿像素校验，均报告 VirGL、Adreno 840、OpenGL ES 3.2。随后播放本地无控件 H.264，1280×720、30 fps、20 秒，先完整加载 Blob，延迟 2.5 秒播放。丢帧取播放结束时 `getVideoPlaybackQuality()` 的累计值，时间取 600 帧的 P95。每次改变模式前正常退出浏览器，重新加载行沿用上一个进程。

| 最终 APK 测试顺序 | 丢帧 / 600 | GPU 排队 ms | SharedImage 提交 ms | 投递至任务完成 ms | SharedImage 复用 | Vulkan 输入 / 输出复用 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 默认异步 | 4 | 19.556 | 0.959 | 19.720 | 579 | 588 / 482 |
| 异步重新加载 | 6 | 21.904 | 1.292 | 22.198 | 575 | 588 / 525 |
| `UML_VIDEO_ASYNC=0` | 7 | 22.971 | 2.799 | 24.791 | 576 | 588 / 476 |
| 同步重新加载 | 48 | 22.487 | 3.395 | 24.551 | 521 | 588 / 145 |
| 恢复默认异步 | 8 | 21.085 | 1.043 | 21.416 | 572 | 588 / 460 |

每轮客体 `mode=6 frames=600 shared=600`，宿主 `published=600 retired=600 failed=0 expired=0 pixel_bytes=0`，Vulkan 转换状态成功，直显日志 `fallback=0`。五轮 `forwarded=0 waited=0`，ImageReader 没有交出需要处理的有效 acquire fence，真机尚未覆盖有效解码栅栏跨进程转发。Vulkan 向 GLES 发布的释放栅栏有 `gpu_wait=1 fence=1` 记录。异步提交耗时截至客体发出有序命令，同步耗时包含宿主回复。两者均不代表面板端到端时延。异步三轮共丢 18/1800 帧。GPU 排队仍接近 20 ms，同步重载波动明显，样本不足以推断长期收益。

首个开发包 `b602a320103e296bdfb85c281733eebe89abd3f1a66d1cf58a39b6e88ed70547` 在 3200×1969 下丢 33/600 帧，SharedImage 复用 539 次，三槽 Vulkan 缓存零命中。扩大并限制缓存、增加空闲回收、优化直显释放后的中间包 `225983766a3ef0b48a789479e9fb86ee5f07885b7648d05bc5d5790b02631d10` 在 3200×2053 下丢 9 和 5 帧。两次开发包均通过 10 项原生测试和 1 项完整 UML 测试。

本轮未做从空缓存重建、正式签名安装、模拟器和 16 KiB 设备测试、完整 Vulkan CTS、第三方 Electron 真机回归、在线站点或长时播放。终端吞吐、冷启动耗时、功耗与磁盘实际占用尚未做同条件量化比较。

## beta · 终端性能、UML systemd 和视频分段计时，2026-12-18

在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，API 37，Adreno 840，4 KiB 页）安装独立预览包 `dev.warpterminal.mobile.beta.preview`。测试使用独立的 Debian 目录、UML 磁盘和配置。正式应用与其正在运行的客体保持原样。

| 产物 | SHA-256 |
| --- | --- |
| `app-debug.apk`，1,385,176,452 字节 | `17d79b61ea6394fe30223fde947b3fddea40d9d49749e407240bc492218d5fe7` |
| `debian-docker.imgz` | `4bd23a478bec6523ce362ae29637d6afbb1a5ef66c4d03de503e79cab2f19ba2` |

本次在构建模板副本上离线增量安装依赖和驱动，增量重编 Chromium ARM64，编译了 4 KiB 和 16 KiB 两套内核。APK 验签、9 个 UML 可执行文件及镜像校验通过。首轮预览发现打包缓存里的 tawcroot 缺少 Debian sudo 支持，已重编并增加打包检查。尚未从空缓存重建全部组件，16 KiB 设备未实测。

### 终端与启动请求

Linux 主机运行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host`。2 项 Rust、31 项 JVM 测试以及真实 Bash、PTY、UML 控制台、umnetx、Wayland、Vulkan 和 AHB 回归通过。主机驱动缺少二进制信号量和栅栏的 SYNC_FD、OPAQUE_FD，跳过这四项。Chromium 计数和 Electron 退出脚本在 Windows Node.js 上通过。

桌面 JVM 对比 `3fabcfa` 与本轮命令块。在相同进程内对每种分片预热 7 次，记录 9 次中位数。只计追加 65,536 个 ASCII 字符的耗时，排除协议、排版和绘制。保留堆使用请求 GC 前后读数差估算，不能换算成整机内存降幅。

| 样本 | `3fabcfa` | 本轮 |
| --- | ---: | ---: |
| 每次追加 64 字符 | 120.79 ms | 0.249 ms |
| 每次追加 1,024 字符 | 7.85 ms | 0.025 ms |
| 每次追加 8,192 字符 | 1.24 ms | 0.082 ms |
| JVM 保留 100 个已结束的长行，无换行 | 183.66 MiB | 6.73 MiB |
| JVM 保留 100 个已结束的长行，写满后再发换行 | 33.44 MiB | 6.89 MiB |
| 真机 ART 保留 24 个已结束的长行，无换行 | 37.63 MiB | 1.64、1.60 MiB |

- `seq 1 10000` 的 CRLF 输出按 64、512、4,096、8,192 字节分片，均保留 10,000 行、48,894 字符、48 段。真机 Bash 逐字核对相同输出。测试覆盖回车、退格、ANSI 清行、中文、emoji、样式上限和写满后换行再清行。
- 真机 10 项常规设备测试通过。Bash 暂停读取 400 ms 后，1,440,001 字节粘贴通过 SHA-256 校验，含中文、emoji 和末尾回车。超过 4 MiB 的输入保留草稿，原会话可继续执行。临时测量程序通过协议执行 `printf ok` 到下一提示符，预热 5 次后测 20 次，P50 为 22.73 ms，P95 为 47.22 ms，不含输入法或显示延迟。
- 主机 `backend/tests/idle.py` 分别采样 1、4、8 个 Bash 后端及 UML 控制台，每组 3 秒，CPU 计时与自愿上下文切换增量均为 0。采样对象仅为转发进程，未测整机唤醒或耗电。
- 真机首轮 Docker 与 Chromium 启动标记从创建到客体删除均约 15 ms。Chromium 冷启动到第一条 `UML-WL direct` 共 11.054 s。标记消费仅代表请求已接收。

### systemd 与 Flatpak

在 4 核、2,048 MiB、16 GiB 独立稀疏盘验证 PID 1、系统和用户总线、UID 1000、免密 sudo、目录读写及磁盘容量。Flatpak 1.14.10 从本地仓库安装生成的 ARM64 运行时与应用，沙箱内检查 `/.flatpak-info` 后卸载。按需 Docker 拉取并运行 `hello-world`，输出 `Hello from Docker!`。首轮 Docker Hub 直连超时，测试允许通过 DaoCloud 回退并校验固定摘要。关机后 ext4 有效标记为 1，日志恢复标志为 0。

另在保留的预览盘更新启动脚本，在设置中关闭再开启 systemd。两次分别得到 `umarm-init` 和 `systemd`，文件保留。恢复后 `systemctl is-system-running` 返回 `running`，失败单元为 0，`systemctl --user is-active dbus.socket` 返回 `active`。没有测试 Flathub 大型图形应用、全套桌面门户或自定义旧盘升级。

### Chromium 视频与原生 Wayland

Android 窗口预先最大化，软键盘关闭，使用 2 GiB 客体、相同的离线 720p30 H.264 视频和无控件页面。每轮重新启动 Chromium，网页通过 `getVideoPlaybackQuality()` 读取结束时的累计丢帧，时长从首次 `playing` 到 `ended`。四轮都通过 WebGL 1、2 双帧像素校验，ANGLE 报告 VirGL 和 Adreno 840。

| 客体配置与轮次 | 累计丢帧 | 时长 | Chromium GPU 任务排队 P95 | SharedImage 导入 P95 | 任务往返 P95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 单核 1 | 266 / 600 | 29.939 s | 未记录 | 未记录 | 未记录 |
| 单核 2 | 229 / 600 | 23.893 s | 29.570 ms | 19.009 ms | 48.343 ms |
| 四核 1 | 20 / 600 | 20.194 s | 12.727 ms | 5.768 ms | 17.642 ms |
| 四核 2 | 8 / 600 | 20.086 s | 13.381 ms | 4.966 ms | 17.758 ms |

单核使用首轮预览，四核使用最终预览，两组沿用同一测试盘和浏览器。更换了宿主 APK，未控制温度和并行负载，不能将差异全部归因于核心数。两轮四核均为模式 6，600 次 SharedImage 导入，发布和回收各 600，失败和过期均为 0，解码桥像素回传 0 B。零回传只描述解码桥。

设置 `UML_MEDIACODEC_STATS=1` 后，浏览器每 600 个成功任务输出一组统计。宿主每 120 次采样独立计算 P95。四核第二轮采集到的窗口中，Vulkan 等待槽位 0.141–0.170 ms、导入 AHB 0.244–0.291 ms、录制 0.142–0.174 ms、提交 0.087–0.096 ms、GPU 转色 0.252–0.438 ms，SurfaceControl 完成回调 19.391–20.545 ms。回调时间不等于面板扫描时间，各阶段的 P95 也不能相加。当前优先排查 Chromium 任务调度和合成节奏，暂未新增跨帧 Vulkan 图像缓存。仍有视频丢帧。

本机未配置 Android 模拟器。尚未完整回归上滑回看、恢复跟随、跨段触摸选择、中文输入法、备用屏切换和 Activity 重建。

## v0.3.0 正式版 · Material 3 与 UML 磁盘扩容，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-arm64-release.apk` | `dda12b176b7d90a225413afd4f4cf0ae5f5ac978a32800ede303811bb673ae14` |
| APK 签名证书 | `08612573c1273a83517e1764520bb20b367d517fe2a2268ec6b072886223b509` |
| `debian-docker.imgz` | `1784b2631545d7ec99653891ba53372851646dc3ec7e87ca8b7b9d0c53b6b66c` |
| `virgl-guest.tar` | `ca06f8730165199d972beeb97c8d5eba54c8c5c161a6266a06218708d1b540d4` |
| `wayland-guest.tar` | `d514af8890cacd0f13308c1de0d3e2bc246d1a891f61ec3384b34717ae9f3cad` |

**正式包**使用 `dev.warpterminal.mobile`，versionCode 35，最低 API 29，目标 API 36，1,160,321,232 字节。`assembleRelease`、Lint Vital、25 项 Release 单元测试、`zipalign`、APK v3 签名、9 个 UML 可执行文件和镜像校验通过。清单未启用调试。为兼容升级，沿用从 GitHub 下载的 v0.2.15 所用的 Android Debug 证书。Windows 和 WSL2 核对 APK 摘要一致。

**主机**在 Debian 13 上运行 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host`。PTY、Bash、Wayland、Docker 验证脚本、媒体协议、Vulkan、AHB、输入及 Kotlin 回归通过。主机驱动未提供二进制信号量和栅栏的 SYNC_FD、OPAQUE_FD，跳过这四项。另在 Windows 用 Node 运行 `test-uml-chromium-shared-image.cjs` 与 `test-uml-electron-drain.cjs`，均通过。

**镜像**在 Linux 上挂载正式模板的临时副本，确认浏览器、Docker、Electron 及 `resize2fs` 存在，确认测试页、示例脚本、基准程序和 Docker 验证命令已移除。QEMU 执行 ARM64 `chrome --version` 返回 156.0.8078.149。依次将 16 GiB 扩到 19、32、64 GiB，在线 `resize2fs` 后核对块数和原有文件内容，每次卸载后 `e2fsck -fn` 均通过。

**模拟器**为 Android SDK built for x86_64，Android 15 / API 35。单独构建同一套 Kotlin 界面的隔离调试包。手机 1080×2340、420 dpi 验证首次选择、设置抽屉、浅色和深色、字号、紧凑程序坞、重启及恢复默认。平板 2200×1440、280 dpi 预置 UML 偏好验证常驻抽屉、按环境筛选、资源和图形页，拒绝 15 与 257 GiB，保存 32 GiB 后重启可读回。用临时占位盘查看程序坞，未启动 ARM64 客体。首轮图标用例缺少本机 ABI 的合成器库，交叉编译 x86_64 版 TAWC 并重新安装后，`FileExchangeTest` 与 `ShortcutIconTest` 共 3 项全部通过。

### ARM64 正式包真机复测

在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 / API 37，Adreno 840，4 KiB 页）上，先安装并打开 GitHub v0.2.15，再覆盖安装 v0.3.0。应用的首次安装时间未变，versionCode 从 17 升到 35。设备上 `base.apk` 的 SHA-256 与上表一致。旧版未初始化 tawcroot，尚未验证已有 tawcroot 数据迁移。以下结果来自正式应用，与原 beta 应用的数据相互独立。

- **UML 和磁盘。** 首次选择 UML，离线安装 6 核、4096 MiB、16 GiB 的 Debian。登录用户 `desktop` 的 UID 为 1000，`sudo -n id -u` 返回 0。保存临时文件后正常关机，在「资源与磁盘」设为 17 GiB。下次开机 `resize2fs` 将 ext4 从 4,194,304 个 4 KiB 块扩到 4,456,448 个，文件内容未变。再启动仍可见 17 GiB 和 6 核。最后通过「Linux 环境 → 正常关闭 UML」关机，核对 UML、umnetx 和 VirGL 进程均已退出。
- **程序坞与窗口。** 在新建的用户应用目录放入一份改名的 Mousepad `.desktop`，程序坞自动显示名称及图标。通过该入口启动后，切换为独立窗口、还原、最大化和收回主界面，随后正常关闭。移除临时入口后，程序坞同步移除图标。本项只检查功能，未测切换帧耗时。
- **Docker。** 设备直连 Docker Hub 超时，借助电脑上的临时 ADB HTTPS 转发拉取并运行 `hello-world`，显示 `Hello from Docker!`。镜像为 arm64，ID 为 `sha256:eb84fdc6f2a3a064445bb2a2fbc89c515666c428d6c96b6ab68a4cd218819688`。移除转发并重启 UML 后，从程序坞启动 Docker，确认守护进程 HTTPS 代理为空，`docker run --rm --pull=never hello-world` 再次成功。
- **原生 Wayland。** 在电脑模式先把 Android 窗口最大化到 3200×2136，再打开 Chromium GPU。地址栏输入和加载本地页期间的输入法采样均为 `mInputShown=false`，网页视口 1219×695，DPR 2.625。Chromium 156 与 Electron 45.7.0 的 WebGL 1、2 均通过蓝绿两帧像素校验，报告 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`。通过窗口菜单关闭后未发现残留的 `chrome` 或 `electron` 进程。
- **稳定性。** Chromium 在首次地址栏操作和另一次播放结束后各异常退出一次，第二次的客体日志显示 `lost connection to rendering server`。之后从程序坞重开、输入网址、播放、空闲后重新加载及关窗均成功。退出原因尚未定位。未复测 Bing 首次滚动、第三方 Electron 应用、16 KiB 页真机或完整 Vulkan CTS。

#### Chromium 网页视频

使用同一段 1280×720、30 fps、20 秒 H.264 视频。网页把文件下载到内存后播放，通过 `getVideoPlaybackQuality()` 读取全片计数。Android 日志显示 `c2.qti.avc.decoder` 和合成器导入 3200×2053 的 Wayland AHB。常规带控件页面首轮丢 79/600 帧，重启浏览器后六次播放依次丢 15、16、24、7、16、42 帧，每次共 600 帧。

另用无控件页面，加载视频后延迟 2.5 秒播放，每轮重新启动 Chromium 并设置 `UML_MEDIACODEC_STATS=1`。只在第二轮设置 `UML_MEDIACODEC_AHB=0`。

| 解码输出 | 全片丢帧 | 播放耗时 | SharedImage 导入 | 解码桥回传像素字节 |
| --- | ---: | ---: | ---: | ---: |
| 默认 AHB，模式 6 | 82/600 | 20,100 ms | 600/600 | 0 |
| 强制 I420，模式 4 | 334/600 | 23,505 ms | 0/600 | 829,440,000 |
| 默认 AHB，模式 6 | 29/600 | 20,073 ms | 600/600 | 0 |

AHB 两轮均消除了这段解码桥上的像素回传。GPU 仍需转色和合成，浏览器仍有丢帧。统计不包含面板实际显示帧率，不能据此推断所有网站或长期播放表现。

## 0.3.0-beta17 · Chromium ARM64 重编与网页视频直显，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkvideo-arm64-debug.apk` | `fb538de1da6b54237f9047a17bace87f23d64c68f1232bea9ea5f95996821844` |
| `mobile-terminal-beta17-vkvideo-vkqa.apk`，平板回读一致 | `2f125128380796dde322ded03084044900b8e7c78a288f7aba765caba01bb721` |
| `chromium-uml.tar` | `d15acb6296f8c9b670080687f83be4bfd0f757de0dcb045114573b3ebcf8c209` |
| 归档中的 `chrome` | `52095438720579b64553b25715e86e3bee4bf30cdfec9e16f1d1fde22e6b062d` |
| `debian-docker.imgz` | `0feebec487dc032e47f0a7907e0c317d65912b928716cb1491472775874eac16` |
| `virgl-guest.tar` | `9184ca159bbfe9f8b3b19a006e90e7be6d4860f4a71f09fb5fd33760cd409e34` |

指定编译服务器拒绝 SSH 连接。Chromium 156.0.8078.149 ARM64 在本地 WSL2 Debian 13 完成编译、链接和打包。离线 Debian 镜像通过 `e2fsck`，两个 APK 均通过签名、九个 UML 可执行文件和镜像校验。Chromium 归档通过安装器、七个 ARM64 ELF 的动态依赖检查及 QEMU 版本检查。

真机为荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，4 KiB 页，电脑模式。Android 窗口先最大化到 3200×2136，再打开 Chromium。无线 ADB 只覆盖安装隔离包 `dev.warpterminal.mobile.beta.vkqa`，保留原 6 核、4096 MiB 测试盘，在临时目录加载与离线镜像相同的浏览器及启动器。测试脚本在隔离包前台且 Android 报告软键盘可见时收起键盘。只统计视口保持 1219×695（DPR 2.625）的轮次。标准包未覆盖安装，未运行 Android 模拟器或 16 KiB 真机。

- **网页视频。** 同一 1280×720、24 fps、4 秒 H.264 样本，按默认 AHB、强制 I420、默认 AHB 播放三轮。Chromium 计时区间分别丢 0/92、47/92、0/92 帧，各轮暂停取样的 576 个彩色像素全部通过。在额外一次默认测试中，让基准脚本清除外层继承的 `UML_MEDIACODEC_AHB=0`，仍自动启用模式 6，丢 1/92 帧。此前同一重编二进制的四轮交替对照，显式 AHB 合计 0/184、I420 合计 88/184。计数来自浏览器播放质量接口，未测面板显示帧率，也未覆盖其他编解码器或网站。
- **视频合成。** 默认组的最后一个解码流分别导入 96/96 个 SharedImage，Android 记录 96 次发布和释放，失败、过期、像素回传均为 0。强制 I420 组的最后一流回传 132,710,400 字节。MediaCodec 经 GPU 等待交接 AHB，宿主 Vulkan 采样 YCbCr 并写入 RGBA8 纹理。Chromium 合成整窗，原生 Wayland 把最终窗口 AHB 交给 SurfaceControl。当前路径仍有 GPU 转色和整窗合成。
- **20 秒播放。** 追加两段 30 fps、含 B 帧的 H.264 High Profile `testsrc2`。720p 计时 20,010 ms，丢 0/596 帧，回调最大间隔 50 ms。1080p 计时 20,007 ms，丢 3/596 帧，回调最大间隔 83 ms。两段默认模式 6 的最后一流都完成 600/600 个 SharedImage，Android 各记录 600 次发布和释放、零失败、零过期、`pixel_bytes=0`，3200×2053 AHB 窗口没有回退。计时开始前已解码的帧不计入浏览器播放帧数。这两段各运行一次，不能据此判断长期稳定性。
- **最大化冷启动与 Web 图形。** 最终包本地页冷启动首轮滚动 `requestAnimationFrame` P95 为 50 ms，最大间隔 883 ms。稳定段 P95 为 50 ms，最大间隔 317 ms。Android 日志记录 3200×2053 的窗口显示、AHB 直显和 0 次 SHM 回退。WebGL 1/2 通过蓝绿两帧检查并报告 ANGLE GLES 和 Adreno 840。WebGPU 报告非回退适配器，验证 1,024 个 WGSL 计算结果和 3,790 个画布像素。示例页的渲染器字符串来自 WebGL 2，无法单独用它判断 Dawn 所用驱动。
- **Bing。** Bing 首页曾在第一次收起键盘后再次弹出，脚本检测到 1219×321 并拒绝计时。重新启动并收起键盘后，首页加载和滚动均为 1219×695。三轮滚动 P95 为 783、100、67 ms，首轮有 23 个网页长任务，最长 749 ms。搜索结果页三轮 P95 均为 50 ms。额外复测本地页两段 P95 均为 50 ms，最大间隔 800、117 ms。首页和本地页复测均确认滚动期间页面可见，尺寸与 DPR 保持不变。首页首次滚动仍能复现卡顿。
- **新盘与关机。** 最终隔离包的 `UmlSessionTest` 使用两块全新临时盘，分别验证 6 核、4096 MiB、UID 1000、免密 sudo、双向文件交换、512 个中文长文件名及 25,000 次目录读取和根盘只读重挂载。首块盘在后台解压暂停，打开隔离包主界面后继续，493.973 秒通过。Adreno GLES 三角形两帧验色、Android Vulkan 1.4.295 计算、系统和 Turnip 的客体 1.1 SPIR-V 分发、12 帧高通 AVC 硬件编解码全部通过。另一块盘保持前台，99.141 秒通过 Docker 拉取、核对镜像及架构、运行 `hello-world`、确认容器输出和正常关机。允许镜像源回退，未单独确认下载站点。
- **主机回归。** WSL2 Debian 13 上启用 Vulkan 外部共享与 Wayland WSI 的 `scripts/test-host`、Android 单元测试和 6 项 Chromium 安装器测试通过。Windows Node 验证视口、模式 6 统计、默认环境变量和 Electron 退出。完整 Vulkan CTS 仍未运行，子集结果和不支持的格式见下方多平面图像测试。

## 0.3.0-beta17 · 视频纹理跨 EGL 上下文同步，2026-12-17

荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，原生 Wayland，6 核、4096 MiB UML。QA APK 回读 SHA-256 `bb5403d74af15cb3bfe5225b028ea716caafdbba8ac99376536a486ed36e87e6`，其中 `libvirgl.so` 为 `2e4b846f3ee37d2975e085a82f2663fb9fe3f6e6b4c859c05e56f39d0766367a`。覆盖安装隔离包，保留原测试盘。

- 同一 720p、24 fps H.264 片段跑四组共 384 帧。每组 MediaCodec `c2.qti.avc.decoder` 都发布和释放 96 帧，失败、过期和像素回传均为 0。包括同一纹理逐帧验色、禁用回读、逐帧新建纹理后用第二个 EGL 上下文的片元着色器采样、预先附加视图强制 GLES 再跨上下文采样。两组跨上下文各检查 96 个采样像素。三组使用宿主 Vulkan 转色，强制 GLES 组记录至少一次向另一 EGL 上下文提交了尚未完成的 fence 等待。Vulkan 组验证跨上下文采样正确，未在日志中观察到额外上下文遇到仍未完成的 fence。
- WSL2 主机外部 Vulkan、Wayland WSI 和 Android 单元测试通过，新增模拟 EGL 测试验证同批提交内的上下文切换、句柄复用、同步文件失败和只隔离当前渲染进程。未在真机注入 GPU 错误或验证超时后 MediaCodec 回收。上述四组是纹理测试，浏览器播放另行验收。

## 0.3.0-beta17 · 已最大化时启动 Chromium GPU，2026-12-17

荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，电脑模式，6 核、4096 MiB UML。将 Android 主窗口先最大化到 3200×2136，再启动原生 Wayland 的 Chromium GPU。若软键盘自动弹出，先收起。只统计恢复完整高度的轮次。使用固定 7,200 CSS 像素的本地测试页，浏览器每轮用临时配置目录。纯网页滚动通过 `requestAnimationFrame` 计时，SurfaceControl 提交次数独立从 Android 日志核对。这里没有测面板实际显示时间。

- 修复前 `devicePixelRatio=3`，完整窗口约 3657×2337，8,546,409 像素，超过原 VirGL 直显限制。稳定滚动一轮只得到 3 个回调，P95 1,733 ms。软键盘覆盖时视口高度约 321 CSS 像素、画面 3657×1224，可直显，不能拿这轮代表全尺寸。只传 `--force-device-scale-factor=2.625` 也未改变 EGL 的物理分配，完整高度仍卡顿。旧 Chromium 仅启用分数缩放时，屏幕 3200 像素宽，直显目标却为 8400 像素宽，画面被裁切。
- 宿主修复隔离包 SHA-256 `101f9fd71d3306463bc197552dfad6472084fb1a6d1bffd05398c9110c646c60`，使用同一旧浏览器。VirGL 原生 Wayland 上限从 8,388,608 提高到 10,485,760 像素，单边维持 4,096。三处缓存按当前尺寸最多为三张大图保留预算，空窗口和小图维持 64 MiB。三次冷启动的稳定滚动 P95 分别为 67、33、67 ms，最初一轮滚动仍各有 633–833 ms 长帧。另跑三次带最低视口高度断言，全部通过，视口 1219×695，稳定区间 P95 都为 67 ms。两组日志确认 3657×2346 的 AHB 被提交到约 3200×2053 的直接显示图层，`fallback=0`。
- 从已最大化的程序坞直接打开 Chromium GPU 并滚动，日志分别记录 AHB 与 SurfaceControl 子层帧数到 1,200，回退为 0。普通 Debian Chromium、Electron 和 Vulkan WSI 的尺寸策略未在此轮调整。修复覆盖持续卡顿。尚未消除或完整定位首次滚动中的孤立长帧。
- 重编版另对 `GLSurfaceWayland` 补上 EGL 提交前的分数缩放 viewport 目的尺寸。ARM64 单对象编译通过，归档标志只给含补丁的重编版开启分数缩放。完整 Chromium 的构建与真机视频测试另行记录。
- 重新组装的 `mobile-terminal-beta17-vkmax-vkqa.apk` 在同一台平板覆盖原隔离包并回读 SHA-256 `011b3abd2c9036be8db890697b2e16e0336a1ac782f34b65823085a0bbc06994`。启动时确认软键盘自动弹出，收起后从首滚到稳定段都保持 1219×695。稳定段 P95 为 50 ms，首滚有 1,000 ms 回调间隔，Android 日志确认全尺寸直显、回退为 0。标准 `mobile-terminal-beta17-vkmax-arm64-debug.apk` SHA-256 `e935c26cc4ca8f4d3b3ee8a56125b20127466ed5191ee10cd2e097df602300ac`，完成签名和资源检查，未安装。
- 同一完整视口验证旧浏览器的显式网页 `<video>` 对照，H.264 1280×720、24 fps、4 秒。MediaCodec 模式 4 在计时区间报告 92 帧中丢 41 帧，Android 记录回传 132,710,400 字节。暂停取样 576 个像素有颜色。此轮验证了键盘隐藏和视口检查流程。重编版模式 6 的对照另行测试。
- 使用同一套客体 Mesa 对照 `UML_VTEST_TCP=0` 和 `1`，浏览器保持 1219×695、DPR 3。原生 Wayland 加速通过既有网关直连时绕过 VirGL 的客体 `socat`。本地页首滚最长回调间隔从 717、817、650 ms 变为 333、267、400 ms，六次均完成。Bing 首页各跑两次，原路径首滚 P95 为 533、650 ms，直连为 817、983 ms。两组均有 687–835 ms 网页长任务，内容高度也有变化。保留原默认传输。Bing 数据只统计收起软键盘后开始、保持完整视口的滚动轮次。
- 用同一旧浏览器、720p 测试片段和视口交替播放六轮。模式 4 经 `socat` 分别丢 46、46、43 帧，经 VirGL 直连各丢 8 帧，每轮计时区间 92 帧。直连下 WebGL 1/2 通过 Adreno 840 像素校验，WebGPU 通过 1,024 项计算和 3,790 个渲染像素检查。视频仍是 I420，直连改善来自 VirGL 传输变化，模式 6 的零像素回传需另行验收。
- 使用 CDP 鼠标滚轮手势复测两次 Bing 首页，收起键盘后视口全程为 1219×695。移动 718、875 CSS 像素，首轮回调 P95 1,050、1,400 ms，最长网页任务 778、890 ms。也试过解除 CPU 亲和性，首轮回调未得到稳定改善，保留原设置。首次滚动仍待优化。

## 0.3.0-beta17 · 多平面图像、UML sync_file 与 Vulkan 视频转换，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkyuv-arm64-debug.apk` | `60683bf78642daa5a91852fbb832eb9af6537981fdddbb57b85de55998d0d1d1` |
| `mobile-terminal-beta17-vkyuv-vkqa.apk`，平板回读一致 | `bec281a55a0a34ab6ea9e1ccc3c2215f58d3da498121a06867515d965c46f54e` |
| `libuml.so`，4 KiB | `9081f1e196390f6f1de7b6be730fd79f47e6a9fc287a62e72c64dfcf30dc728a` |
| `libuml16k.so`，16 KiB | `09614dd0203818cd1c1cf4ac892615bb609182f91c2942c133672bc1ff20662f` |
| `libvulkan_uml.so` | `2f9a1243c82ff28616b97dd13002438b94868a798bc1d5b0673b3ad5e4e0ba4c` |
| `libvirgl.so` | `1a1c638c5585b547ad4a6bb55f3f1065d9289f8271178ee8aaa9df37ff6fce1f` |
| `libvulkan_freedreno.so` | `c6687d24f24397d5e6c7c7811e7c635376d15c8c0d0aed6f4fea4ce283b602d0` |
| `debian-docker.imgz` | `244b24c7ed1936a288e8ef49cfa8c9f0a036762936822326a4ac4df6f0399d31` |

无线 ADB 连接荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，4 KiB 页，Adreno 840。隔离包 `dev.warpterminal.mobile.beta.vkqa` 在原测试盘以 `desktop` 用户运行，6 核、4096 MiB。APK 控制盘中的新版客体工具解到临时目录。标准包只验证构建、签名与资源。保留标准包和已有 Debian 盘。未运行 Android 模拟器或 16 KiB 真机。

- [外部同步与图像](uml-external.md)在本次 QA 包运行 21 项，13 项通过、8 项不支持。内核通过 `SYNC_IOC_FILE_INFO`、`poll`、跨进程传递、重复 FD、逆序合并、错误和 1,024 次释放压力测试，未观察到客体 FD 增长。系统 Vulkan 和 Turnip 均通过二进制信号量与 `VkFence` 的原生 `SYNC_FD` 导入导出、重新提交和已完成哨兵。合并后的文件只支持在客体等待。两驱动的外部栅栏和二进制信号量均不支持 `OPAQUE_FD`。
- [多平面图像](uml-yuv.md)覆盖双向队列族所有权转移、各平面和行尾校验。Turnip 通过 NV12、I420 的 130×74 和 1920×1080，修复跨平面读回破坏首行色度的问题。系统 Vulkan 的三个指定平面格式以及 Turnip 的 P010 返回 77。两驱动的 RGBA8 1919×1079 通过。主机 Lavapipe 和 1.4.370 验证层通过 16 项读回对照。
- [CTS 1.4.1.1](uml-cts.md)选取 3,297 项，在同步交接异常处理调整前的 QA 包中运行。系统 Vulkan 1,605 通过、1,692 不支持。Turnip 修复 Adreno 840 RGBA8 清除后，2,498 通过、799 不支持。首轮均无失败。图像清除专项 165/165，`samplerless` 累计 378/378。追加第三轮描述符测试时 `dynamic_offset.shader_reuse_differing_layout_graphics` 的 BGRA8 未绘制区域出现一次透明黑，单独复跑 18 次均通过，原因待查。未运行完整 mustpass。
- [视频专项](uml-chromium.md#android-vulkan-视频转换)使用 `c2.qti.avc.decoder` 和 720p AVC。最终 QA 包逐帧取样、禁用回读、预先附加视图强制 GLES 回退各导入 96 帧，均拒绝重复令牌。每轮 `published=96 retired=96 failed=0 expired=0 pixel_bytes=0`。前两轮记录 Vulkan 外部 YCbCr 采样、GPU 等待和释放栅栏。另在候选包通过相同三组 B 帧测试，32 次时间戳乱序，EOS 正常排空。Android Vulkan 独立图案测试覆盖 RGBA8、YUV_420_888 和 P010 的外部采样与裁剪，共验证 41,292 个像素。
- 此组 `vkyuv` 离线镜像仍含早期 Chromium 156.0.8078.149。旧版原生网页视频基线使用 720p、24 fps、4 秒 H.264 MP4。暂停跳转后从头播放，三轮计时区间各 92 帧，分别丢 33、35、36 帧，共 104/276。追加对照确认 `UML-WL direct` 窗口直显时，模式 4 仍回传 132,710,400 字节像素。浏览器端另行核验模式 6。
- WSL2 Debian 13 执行 `WARP_TEST_VK_EXTERNAL=1 WARP_TEST_WAYLAND_WSI=1 bash scripts/test-host` 通过，包含 Android 单元测试和外部信号交接丢失回归。主机不支持原生 `SYNC_FD`，使用 `eventfd` 测试传输与故障。Windows Node 另跑 Chromium 计数与 Electron 退出测试通过。

## 0.3.0-beta17 · 外部 VkImage、原生同步和扩展 CTS，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkshare-arm64-debug.apk` | `ace4ab61c91d7a4efccc8569c3091f37c9d70bfff5ab98b194da9b569e805159` |
| `mobile-terminal-beta17-vkshare-vkqa.apk`，平板回读一致 | `7391f69d9b86be89b170819116133d3ff49e21cd517a98d6da6865ccdacd8816` |
| `libvulkan_uml.so` | `ce468af06bbc10a0f7de21e6300999d74a505cbce08e93d92a8a031324a1b9f8` |
| `libvirgl.so` | `cf89a537565d9d33ab507ea239624741cbda979859db10644eb9d063e9b0daca` |
| `libvulkan_freedreno.so` | `77f6334f1df87ff4f201f8079d0a7e45278cc37902ec69053d4cdf9a2debf518` |
| `uml-vk-image` | `f092c8532315dab7c9a9770d65bd6f1cb3db41cbb5300e606744ec6c664866c2` |
| `uml-vk-sync` | `1faf698854af2c50bf12b9a45556e997ff5a64cf3b58ac1f87547bf2da2716a6` |
| `debian-docker.imgz` | `4d935d49e067a29d65c649589ce949fa0b70600e212514881cc6a534c69569b9` |

无线 ADB，荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，4 KiB 页。仅覆盖安装隔离包 `dev.warpterminal.mobile.beta.vkqa`，已有测试盘 6 核、4096 MiB。以 `desktop` 用户运行，从 APK 的控制盘提取 `v17r7` 客体工具到临时目录，未替换用户磁盘。测试后正常关闭隔离包内的 UML。两包的 Turnip、VirGL 和客体 GPU 工具包哈希一致，标准包完成签名与资源校验。未运行 Android 模拟器。

- [外部图像与同步](uml-external.md)专项 14 项，11 通过、3 不支持、0 失败。高通和 Turnip 均在两个 Vulkan 进程之间完成专用 RGBA8 图像的导入、布局转换和双向外部所有权交接。127×73 测试覆盖 fence 与 IPC、错配用途拒绝后复用 FD。1919×1079 分别使用时间线和两次 `SYNC_FD`，每个方向核对 2,070,601 个像素和行尾。两驱动均通过独立二进制 `SYNC_FD` 临时导入、`poll`、GPU 等待和 `-1` 导入。Turnip 另通过 BGRA8 129×67。高通的 BGRA8 和两驱动的二进制 `OPAQUE_FD` 均返回 77。
- [Vulkan CTS 1.4.1.1](uml-cts.md) 在同一客体 ICD 上每个驱动运行 3,299 项。高通 1,607 通过、1,692 不支持、0 失败。应用 RGBA16F 修复后，Turnip 首轮 2,499 通过、799 不支持、1 失败。间歇性描述符错误在离开并行压力环境后仍能复现。最终包对 Adreno 840 的单采样 2D R32F 图像改用 CP 2D 清除。复跑 3,297 项，2,498 通过、799 不支持、0 失败。两项流水线缓存压力测试只在调整前跑过，均通过。描述符组 7 轮各 313 通过、67 不支持、0 失败。原先失败过的 7 个用例另跑 12 轮共 84 次均通过，其中一项 RGBA8 输入附件的间歇性失败原因仍未确认。本轮未运行完整 mustpass。
- 最终隔离包回归高通和 Turnip 的 1.1、1.4 入口，14 项映射、队列、分发、推送描述符与设备地址测试均通过。两驱动的外部缓冲区、时间线和导出端退出后导入共 6 项通过。VirGL 报告 Adreno 840，独立 MediaCodec 纹理测试分别导入 96 帧，逐帧取样和关闭取样均通过，重复令牌被拒绝。模式 4 的 24 帧 I420 和时间戳校验通过。
- WSL2 Debian 13 主机 `scripts/test-host`、Android 单元测试、Khronos 1.4.370.0 验证层和同步验证通过。主机 CTS 去重后 9,506 项，UML 通过 8,303 项、不支持 1,202 项、失败 1 项。唯一失败为 `conformance_version`，直接调用 Lavapipe 也失败。新旧客体与宿主交叉运行 `commands` 均为 472 / 105 / 0。主机不提供原生外部二进制信号量，`eventfd` 只验证代理传输。Turnip 补丁从固定的 Mesa 26.3.2 归档无模糊重放，再编译后与实测库逐字节一致。
- 本轮 Vulkan 图像共享与浏览器的 SharedImage 接口独立。随包 Chromium 网页视频仍使用 I420，未在本轮验收浏览器零拷贝。

## 0.3.0-beta17 · Vulkan 外部内存、CTS 和 MediaCodec 纹理，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-interop-arm64-debug.apk` | `ad90a4d8f61d9a254e956225e4c0f96de81a47a9e4a955e34e22d1680194125c` |
| `mobile-terminal-beta17-interop-vkqa.apk`，平板回读一致 | `790d8770dc4c19c90b367927f9049dd7ec3e1fb0f1c0e312496fa4cd005f661f` |
| `libvulkan_uml.so` | `922ba50fe8478a3d0c575b08d93b945f0d043b1529aca06939c760a6c985ffb5` |
| `libvirgl.so` | `a4bc57786f1f3c1b57944361f4299584538b8e1b2b61a9c964e38bf27dd5d4ad` |
| `swrast_dri.so` | `8a75ebcba4cafc7cea0a049eab50fa98395b13a639f61a7ba0bef2cd01661fce` |
| `uml-vk-external` | `0195d3807e44a83e26ee7bf071d7ece440d66f24748c308cfd318e691a3fcddb` |
| `uml-video-test`，含 B 帧用例 | `028646f91130aec03cab20ee2be33132cbb0e33ac305045b0769af65667371a6` |
| `debian-docker.imgz` | `21550fd6879d6543d3d5c8183314fcd41fe9e78d08f9d6ae3ce25a7e973d5da8` |

无线 ADB 覆盖安装隔离包 `dev.warpterminal.mobile.beta.vkqa`，荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，4 KiB 页。6 核、4096 MiB，`desktop` 用户，在已有测试盘从控制盘加载 `v17r6` 工具到临时目录，核对 ICD、DRI 和测试程序哈希。测试后正常关闭该 UML。标准包只验签和核对产物，未覆盖用户应用。未运行模拟器。

- [外部内存](uml-external.md)在高通和 Turnip 上各跑三组。两个独立 Vulkan 进程来回校验各 16,384 个 32 位字，覆盖所有权交接和 fence。共享时间线先提交等待再发信号，反向更新到 2。另一次销毁导出端设备并退出，接收端仍可导入句柄并校验数据。仅支持同一驱动的缓冲区与时间线，宿主线程参与同步。
- 14 项映射与调度测试均返回 0，含 1.1、1.4、24 MiB 非零偏移、延迟信号、推送模板、GPU 地址和 3200×2136 图像主机复制。独立 Dawn 两驱动分别校验 1,024 个 WGSL 计算结果和 3,790 个三角形像素。原生 Wayland FIFO 各呈现 90 帧，窗口退出时两边均见 `socat Broken pipe`，程序返回 0，关闭顺序仍需检查。
- [Vulkan CTS 1.4.1.1](uml-cts.md) 每驱动 1,426 项。高通 869 通过、557 不支持，Turnip 777 通过、648 不支持、1 失败。1.4.7.1 另测 9 项，Turnip 全过，高通 1 项失败。两版失败均为 `conformance_version`。本轮只运行子集。
- [独立 EGL 测试](uml-chromium.md#独立-mediacodec-纹理测试)使用 `c2.qti.avc.decoder` 和 `virgl (Adreno (TM) 840)`。1280×720、24 fps 的两种双色 H.264 各测逐帧取样和关闭取样，四轮每轮均有 `published=96 retired=96 failed=0 expired=0 pixel_bytes=0`，观察到原生释放栅栏，重复令牌被拒绝。带 B 帧样本包含 32 次时间戳回退，EOS 排出 4 帧，输出顺序正确。模式 4 的 24 帧 I420 和 PTS 与 FFmpeg 参考一致。
- Android GPU 仍采样 AHB 并写入 RGBA8 纹理。Chromium SharedImage、ANGLE 和 GPU Mojo 解码器改动只验证了 ARM64 目标文件编译、补丁重放及计数测试。APK 中的 Chromium 156.0.8078.149 仍走模式 4，未验证普通网页零像素回传、丢帧率或跳转。
- 主机 WSL2 Debian 13 上 `scripts/test-host`、Khronos 1.4.370.0 验证层和同步验证通过。主机 CTS 去重 7,628 项，UML 6,572 通过、1,055 不支持、1 失败，原生 Lavapipe 同样未通过 `conformance_version`。Windows Node 另测 Chromium 计数和 Electron 退出判断通过。Mesa、VirGL 补丁从锁定源码无模糊重放并与构建源逐文件对比。

## 0.3.0-beta17 · Vulkan 聚合属性与 Khronos 验证层，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkprops-arm64-debug.apk` | `70837ad43f23c1f78adde99c7305a4f37bcb27eb67d1b0ce485cde29ceba999f` |
| `mobile-terminal-beta17-vkprops-desktop-qa.apk`，平板回读一致 | `5b47103c92cca9501554372e195ab06a8400b38ba47435d768274df7b5faba1f` |
| `libvulkan_uml.so` | `75b85cb52347295f0a07f6063c496a4bcbf76e25577411f872fd694b77aa11de` |
| `uml-vk-mapping` | `35bafd7fc780443f037778d0ebb1eefd6089e1cbf896bbbc5d5d977da3f6a766` |
| `debian-docker.imgz` | `7a4bec8e6b5ff782bf85996363bf50705de9d1a6c078bd47d2be52c65a482b0c` |

荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840，隔离包 v17r5。无线 ADB 覆盖安装后沿用 6 核、4096 MiB 测试盘，以 `desktop` 临时加载离线工具包中的新 ICD。已核对应用、ICD、测试程序的 SHA-256。标准包未安装，未用模拟器。

- 重新组合 1.1 属性并在 1.4 路径公布 `VK_KHR_format_feature_flags2` 后，在 WSL 用 Lavapipe 和 Khronos 验证层 1.4.309 检查计算与映射，客体和宿主均未再出现上一轮的格式、多视图和分配上限报错。`WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan` 通过。再加 `VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT WARP_TEST_WAYLAND_WSI=1` 通过。此项仅覆盖测试所用参数，未跑完整 CTS。
- 新增 1.1 至 1.4 的聚合和独立属性对照，检查设备 UUID、子组、视图数、最大分配、驱动名与 ID、缓冲区上限、推送描述符上限以及 `pNext`。高通和 Turnip 的视图数上限均为 6，子组大小 64，推送描述符上限 32。Lavapipe 分别为 6、8、32。新 ICD 的 1.1、1.4 映射、计算、模板和地址用例 14/14 通过，包含 3200×2136 大图逐像素校验。原装 ICD 与 v17r2 兼容用例 4/4 通过。
- 双驱动池复用压力 2/2，各累计创建 66,560 个命令缓冲区和 66,560 个描述符集。高通双队列交替延迟提交 32/32。Turnip 单队列完成跨线程唤醒。独立 Dawn 和 Wayland 4/4，每个驱动校验 1,024 项 WGSL 结果及 3,790 个像素、呈现 90 帧。窗口上行和下行映射均为零。两次退出都有 `socat Broken pipe`，程序均返回 0。隔离盘正常关机。
- 两个 APK 的签名与离线镜像校验通过，Windows Node 的 Electron 退出测试通过。首次 WSL 全套回归在 `backend/tests/session.py` 第 128 行 Ctrl+C 后等待提示符超时。未改代码复跑 `scripts/test-host` 全套通过，间歇超时仍待定位。此轮没有重编 Chromium 或复测网页播放与首滚。

## 0.3.0-beta17 · 跨队列等待及大图分块，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vksync-arm64-debug.apk` | `a740e2f682dcc410191211c43348bd64cf876d0e3f758cc6404e90460370da06` |
| `mobile-terminal-beta17-vksync-desktop-qa.apk`，平板回读一致 | `40938c0e71e43a2aa2664d5ee618a6fd044577980cbbe04fcc0b17420f6dbff1` |
| `libvulkan_uml.so` | `4957329f33e973eba72c0f0cd1e65fdbc547e4ab7242fd075406c227953233c1` |
| `uml-vk-mapping` | `bd83d8be68d1441dd9d72946acb8f1c41574c864af13e99959097148fd748b5d` |
| `debian-docker.imgz` | `778e3d74695b4d6efd524920d1f2e86232fc6cc918aaea4d0a6cfd5658edab5b` |

荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840。无线 ADB 覆盖隔离包，从离线工具包临时加载新 ICD，保留 6 核、4096 MiB 测试盘。标准包只构建与校验。未使用模拟器。

- 旧 ICD 在 Lavapipe 下等待队列空闲时阻塞了同进程的延迟信号线程，超出 15 秒的测试时限。新 ICD 的队尾 fence 允许信号线程继续执行。Lavapipe、高通、Turnip 的队列和设备等待测试均通过。高通再做同一队列族的双队列压力，两队列交替提交等待和延迟信号，32/32 通过。Turnip 此队列族只提供一个队列。
- 三套驱动各验证 73×31 和 3200×2136 RGBA8。大图的有效像素共 27,340,800 字节，按两区域上传、图像间复制并下载，逐一检查 6,835,200 个像素及 21,360 个行尾填充字。没有测多平面和压缩纹理。此处统计的是显式复制，不能推算浏览器性能。
- 真机新工具 14/14、旧盘和 v17r2 兼容 4/4、池复用压力 2/2、独立 Dawn 与原生 Wayland 4/4 均通过。两驱动各呈现 90 帧，映射传输为零，退出时 `socat` 仍记录 `Broken pipe`。测试盘已正常关机。WSL 主机全套、Windows Node 退出测试、两个 APK 的签名和镜像校验通过。
- 另行加载 Debian 的 `VK_LAYER_KHRONOS_validation` 1.4.309。只验证渲染服务端时，计算和映射用例未报错。只验证客体时，发现 1.1 聚合属性中多视图上限、最大内存分配为零，图像创建时还有主机传输格式能力报错。常规回归和验证层分开记录。

## 0.3.0-beta17 · Vulkan 核心入口、图像传输与设备地址，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkcore-arm64-debug.apk` | `2585eccdeee78da89643a0389515f307fe4cd7c0facf6a27e1d2587b5d13162a` |
| `mobile-terminal-beta17-vkcore-desktop-qa.apk`，平板回读一致 | `5899771bda254b9c3c57ea425f09e295f75092f2d11a5e94305b2e55f376d64e` |
| `libvirgl.so` | `285c7433761a5657327c97321deb61c336c84b6320eddb7ba7517c234aadbe14` |
| `libvulkan_uml.so` | `39da934fee45906a9cace5950c1ce163cd2b12ba67d4110e0e3825ddb1c7c2eb` |
| `uml-vk-dispatch` | `e16bd532f4f816d276c66be8d803adc2c51a95f8c8b7f46fc7c3b5d9a6d41084` |
| `uml-vk-mapping` | `cf155b47c97c5b93a14e6a74ff1bb4e3beba7da151a815eb294e4b0871ebc0d2` |
| `debian-docker.imgz` | `bfb852f72bd6c2b3319dac4faf231673e8bb4d5e8a79a6621cf98af8bbeef437` |

荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840。无线 ADB 覆盖隔离包，沿用 6 核、4096 MiB 的 UML 测试盘。以 `desktop` 从控制盘的 `virgl-guest.tar` 提取 ICD 和测试程序到临时目录并核对摘要。标准包只做构建与校验，未使用模拟器。

- 新 ICD 通过 14/14 项。高通和 Turnip 的 1.1、1.4 各跑映射与计算，1.4 各加两种推送模板和 `UML_VK_ADDRESS=1`。两驱动都通过 GPU 地址着色器的 1,024 项逐项计算校验。重复查询不透明捕获地址所得结果稳定。高通的缓冲区和内存结果都非零，Turnip 的缓冲区返回零，内存非零。未验证跨进程重放。
- 可读和可写的主机图像布局数，高通 17/17，Turnip 20/20，WSL Lavapipe 23/23。73×31 RGBA8 分两区域按 79 像素行跨度上传，经图像间复制后按 83 像素行跨度下载，逐项检查 2,263 个像素和 310 个填充字。未覆盖多平面、纯内存布局复制和超过 16 MiB 的请求。
- 首次旧盘回归，两驱动使用原装 ICD 都在创建设备时返回 `VK_ERROR_FEATURE_NOT_PRESENT`。宿主按协商结果过滤新特性后，原装 ICD 和 v17r2 在两驱动均通过 SPIR-V 计算，4/4。新 ICD 的池复用压力测试两驱动均通过，每连接累计 66,560 个命令缓冲区和 66,560 个描述符集。
- 独立 Dawn 两驱动各验证 1,024 个 WGSL 结果和 3,790 个像素。原生 Wayland 1260×840、三图像 FIFO 各 90 帧，高通双队列、Turnip 单队列，上下行映射字节都是零。退出时两次 `socat` 记录 `Broken pipe`，程序均返回 0。随后正常关闭测试盘。
- WSL `scripts/test-host`、协议拒绝测试、两套 APK 的签名和镜像校验及 Windows Node 的 Electron 退出用例通过。实验 ICD 对锁定 `vk.xml` 的 1.0 至 1.4 各版核心入口分别可查询 137/137、28/28、13/13、37/37、19/19，共 234/234。此计数无法验证全部参数、同步语义或 CTS。未在本次回归重测 Chromium。

## 0.3.0-beta17 · Vulkan 资源查询与对象复用，2026-12-17

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkres-arm64-debug.apk` | `31fe97678a9768af1ca529b4160007b98b4f79e956e06988100df41b6693219d` |
| `mobile-terminal-beta17-vkres-desktop-qa.apk`，平板回读一致 | `68190c1dbe414c448cb52e3cc645115756312ee08fd7d227d0c42b92f6dd2a20` |
| `libvulkan_uml.so` | `40a87138e3c8283be120444868246fd719bc091fa5953d04359c8306e748d7a0` |
| `uml-vk-dispatch` | `763f3ca10acd698847893bd4e7166eb94da21f2b4829efee99e9c274a2592ab3` |
| `uml-vk-mapping` | `f3c1ac78165ad3b94ad7dcc1b0880e0808d1af1af4149ca2b116505736d9c39e` |
| `debian-docker.imgz` | `305f7491ce25f77fd022e6952a0f8a0f9f8001b8e7fb8d631886616c16ab5510` |

荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840。无线 ADB 覆盖安装隔离包，沿用 6 核、4096 MiB 旧测试盘。以 `desktop` 从隔离包提供的 `virgl-guest.tar` 临时加载新 ICD 和 `uml-vk-dispatch`，核对两个文件的摘要。标准包未覆盖安装。启动 VirGL 示例时观察到 AHB 直显、注册表命中和池复用。

- 系统高通和 Turnip 的 1.1 与 1.4 各跑一次映射与计算，8/8 通过。两驱动的 1.4 各跑两种推送描述符模板，4/4 通过，每轮校验 1,024 个 SPIR-V 计算结果。两驱动均返回 0 个工具，普通线性图像的稀疏需求数是 0，未测实际稀疏驻留。123×71 RGBA8 图像的创建前查询、创建后查询和旧接口均返回 512 字节行跨度。高通大小为 36,352 字节，Turnip 为 36,864 字节。私有数据槽隔离和重建缓冲区后读零均通过。
- `UML_VK_STRESS=1` 两驱动各在单连接中分配 66,560 个命令缓冲区和 66,560 个描述符集，显式释放一半，另一半通过销毁命令池、重置描述符池释放。重置命令池后继续录制，重复查询队列保持身份。再录制 515 条命令，提交后验证 GPU 写入、24 MiB 映射和短重映射。此项只验证累计对象数超过上限，并发存活对象仍有 65,535 个的上限。
- 原生 Dawn 两驱动各校验 1,024 项 WGSL 计算和 3,790 个三角形像素。Wayland 1260×840 各呈现 90 帧，三图像 FIFO，高通双队列、Turnip 单队列，映射传输为零。两次 `socat` 在退出时记录 `Broken pipe`，应用返回 0。
- WSL Lavapipe、协议拒绝用例、两种 APK 构建、签名与镜像验证通过。首次全套主机回归在 PTY 的 Ctrl+C 后等待提示符超时，原样复跑通过。WSL 跳过 Node 用例，Windows 单独运行 `node scripts/test-uml-electron-drain.cjs` 通过。本轮未使用 Android 模拟器。
- 1.4 实验 ICD 的 1.0 至 1.4 核心命令路由为 137/137、28/28、10/13、37/37、15/19，合计 227/234。仍缺三个设备地址相关入口与四个主机图像复制相关入口。入口计数仅表示可查询，未通过 CTS。

## 0.3.0-beta17 · Vulkan 命令合并，2026-12-17

| 本轮产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vkcmd-arm64-debug.apk` | `d3cb9ec0458ce1d237f32780dd77bc1460dc1b34007ecd1fe1535524e922f975` |
| `mobile-terminal-beta17-vkcmd-desktop-qa.apk`，真机回读一致 | `ee422dd4c93252fcab64bdf46453fb224bd7f76e46de8a7d84c24a295b4a3e2a` |
| `libvulkan_uml.so`，从隔离包提供的离线工具中提取 | `99dfe0edfdf95af59c1b16c882217b857ff0c999b5ebb0208ffe4f6e488c2eca` |
| `uml-vk-mapping`，通过 `bash scripts/build-uml-vk-triangle --mapping` 复现 | `197bcf66fa008a8aca08c3a896d06c0e8886a445acba54efb11e73ac1b972e66` |

荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840，4 KiB 页。沿用隔离盘的 6 核、4096 MiB 配置，先临时加载新 ICD，交替运行串行、合并两种模式。每次录制 512 条填充、一次 64 KiB 数据更新、一次复制和一次屏障，计时结束于 `vkEndCommandBuffer` 返回。514 条分成 9 组，64 KiB 更新加上命令头超限，单独发送。提交后校验所有填充值和更新内容，12 次均通过。

| 1.4 驱动 | 逐条发送，ms | 合并发送，ms |
| --- | --- | --- |
| 高通 | 234.859 / 165.669 / 955.933 | 6.234 / 7.696 / 7.917 |
| Turnip | 2722.100 / 461.529 / 884.730 | 7.559 / 7.871 / 7.973 |

- 两套 APK 均通过签名、单测和镜像校验。重新安装隔离包并从其工具包提取 ICD，再跑映射与 SPIR-V 共 8 项。录制时间分别为系统 1.1 的 8.070 ms、Turnip 1.1 的 10.210 ms、系统 1.4 的 8.443 ms、Turnip 1.4 的 18.402 ms。扩展后的测试增加了整块更新和填充校验，差量包体上行 12,312 字节、下行 73,899 字节。此前的稀疏测试数据见下一节。
- 两套 1.4 驱动再跑 Node/Dawn，各验证 1,024 个 WGSL 结果和 3,790 个三角形像素。原生 Wayland 测试各提交 90 帧，映射包体上下行均为零。两次退出时 `socat` 均提示 `Broken pipe`，窗口进程均返回 0。上述测试没有测浏览器首滚和视频丢帧。
- 主机 `scripts/test-host` 通过，Electron 退出测试另用 Windows Node 运行。`test-entrypoints.py` 对照锁定的 `vk.xml` 查询编译后的 ICD，按各版本新引入的核心命令统计，1.0 为 137/137，1.1 为 28/28，1.2 为 10/13，1.3 为 29/37，1.4 为 11/19。实验入口合计 215/234。该检查只证明能找到入口，未验证所有参数、特性或 CTS。设备地址、私有数据、部分内存需求查询、工具属性、主机图像复制、子资源布局和推送描述符模板仍有缺口。

## 0.3.0-beta17 · Vulkan 映射和同步，2026-12-17

WSL2 重编客体 ICD、VirGL 和两套 APK，保留此前的 Chromium 156。标准包和隔离包都通过签名、9 个可执行程序及镜像摘要校验。首轮标准构建与主机测试共用 Gradle 输出目录发生编译错误，串行重建通过。旧盘升级方法见 [UML 运行说明](uml-runtime.md)。

| 产物 | SHA-256 |
| --- | --- |
| `mobile-terminal-beta17-vk-arm64-debug.apk` | `ed7fbb82eff961f20451998f3248b43fd9692cd78e1cb1c6563eea5c6caa9ef9` |
| `mobile-terminal-beta17-vk-desktop-qa.apk`，真机回读一致 | `87896d670b68809a3677395c3f35418df1af2f79d90398b737e2260b9731729d` |
| 客体 `libvulkan_uml.so` | `921a87c007a69fd5c3250d62a80b905a0a7a3cd988774f1638d596aff580fcd2` |

- WSL `scripts/test-host` 通过。包含 Lavapipe 1.1、1.4、旧映射协议、全块和稀疏差量、非法页、跨线程等待和 Wayland WSI。WSL 没装 Node，另用 Windows Node 24.19.0 执行 `node scripts/test-uml-electron-drain.cjs` 通过。未跑 Android 模拟器或 Vulkan CTS。
- 荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840，4 KiB 页。仅升级隔离 APK。从旧盘收到的工具包解出 ICD 到 `/tmp`，与构建文件逐字节比较后用 `VK_DRIVER_FILES` 选择。系统和 Turnip 的 1.1、1.4 各通过 `mapping.c` 和 `uml-vk-dispatch`，共 8 项。24 MiB 稀疏写入用例从非零偏移映射、局部刷新、GPU 复制、同页 CPU 写入、解除映射后重新映射 19 字节，差量包体上行 12,312 字节、下行 4,131 字节。另验证 1,024 项 SPIR-V 结果。
- 开发版两套 1.4 后端各 16 轮中，系统驱动有 2 次在等待未发信号的时间线时返回 `VK_ERROR_INITIALIZATION_FAILED`。改为零超时驱动查询加客体限时后，两套各 32 轮全部通过。最终包另加按逻辑设备筛选映射，已复测上述 8 项。
- 1.4 系统驱动和 Turnip 各通过独立 Node/Dawn 的 1,024 项 WGSL 计算与 3,790 个三角形像素。原生 Wayland 各提交 90 帧 1260×840，前者双队列，后者单队列。`vk AHB`、`vk dma` 均记录 `syncfd=1 sent=1`，窗口测试映射包体上下行均为零。窗口退出时 `socat` 有 `Broken pipe` 提示，应用正常返回 0。未统计实际显示帧率。此轮没有改变 Chromium 视频解码路径。

## 0.3.0-beta17 · 注册、直显和 ADPF，2026-12-17

WSL2 增量编译 VirGL、TAWC、Android，复用 beta16 磁盘和 Chromium 156。远端 SSH 拒绝连接。标准和隔离 APK 通过签名与 9 项客体可执行文件检查。标准包保留在构建目录，设备仅安装隔离包，避免中断已运行的正式测试会话。

| 产物 | SHA-256 |
| --- | --- |
| 标准 APK，versionCode 34 | `264676d09efe9c5c136f2bcecbde3f3fc804b6f3d2365369f37b1c613810955e` |
| 隔离 APK，真机回读一致 | `9d6e129225b7b3fa8ed748dc7cf97ea87b81100e0baaae4141f0cab975db8151` |

- 主机通过 22 个 Android 单测、AHB 注册与淘汰、迟到释放、重连、帧时间分析、UMV1 分片、Wayland、XCB、Docker 和 Vulkan 协议及软件 WSI 测试。未测模拟器、其他 GPU 和 16 KiB 宿主。
- 荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840，4 KiB 页，电脑模式。首个隔离构建 `UmlSessionTest` 用 6 核 3072 MiB，从新盘验证文件交换、拉取运行 Docker hello-world 与关机，100.776 秒通过。后续图形测试使用 6 核 4096 MiB。
- 最终隔离包记录 1200 帧 AHB、0 次回退，3 个池分配、1197 次复用，注册表累计命中 1200 次。切到独立窗口后 `UML-WL direct` 子层持续呈现，`dumpsys performance_hint` 中 TAWC 线程会话活跃，目标 8,333,333 ns。检查过示例截图的红蓝方向、绿色方块和边距。
- 按下文 beta16 的采样方式改采子层。加入临时刷新率请求前 12 次峰值中位数约 66.8 ms，加入后两组各六次，按最大化、还原交替得到 66.7、58.4、66.8、58.2、75.1、50.0 ms 和 50.1、50.1、50.1、66.8、58.4、50.1 ms。中位数约 58.3 ms，仍接近 beta16，不能认定卡顿已修复。
- Chromium ANGLE WebGL 1/2 均通过 Adreno 840 蓝绿像素校验。两次独立冷启动的 Bing 首页视口 926×563 CSS 像素、DPR 3。各三轮 rAF P95 为 1283/1500/1350 ms 和 733/133/50 ms，首轮最长任务 1046 和 657 ms。资讯页高度变化很大，未观察到可靠改善。
- 普通网页 `<video>` 1280×720、24 fps、4 秒 H.264 含跳转。首次回退 FFmpeg，丢 29/92，硬解断言失败。后续 MediaCodec 三次分别丢 49/92、35/92、36/92，UMV1 模式 4 单次 96 帧回传 132,710,400 字节。独立模式 5 提交和提交确认均为 96，像素回传 0 字节，未计实际显示帧。网页零拷贝和播放流畅度未通过。

## 0.3.0-beta16 · 独立窗口、Bing 首滚和视频，2026-12-17

**构建与环境**

Windows 和 WSL2 重编 TAWC、umnetx、客体媒体工具及 Android 应用。复用 beta15 的 Chromium ARM64 156.0.8078.149、ANGLE 和 UML 内核。远端构建机拒绝 SSH 连接，本轮没有重编浏览器。更新 16 GiB 模板的启动脚本与客体工具，通过 `e2fsck -fn`、APK 签名和 9 项 UML 可执行文件校验。两包 68 项 UML 资产和原生库一致。

| 产物 | SHA-256 |
| --- | --- |
| 标准 APK，versionCode 33 | `db2788b26176d1610a8f3a488c61c3893a7fc998091d7a5e560da52811bc4931` |
| 隔离测试 APK | `3dd3b3665fe9c7fecc686e1acae57ffc4fec08a4f9362205dd2e248ae5f715e7` |
| 压缩模板 | `63b4d55c02eb2950fcfbac0eda0f5b411cb278281755d923d7b51a1dadda7270` |

- 主机通过 22 个 Android 单元测试，另通过 UML 控制台、双客户端 Wayland、Docker 脚本、UMV1 分片及异常报告、Chromium 安装器、AHB 池与同步、XCB 和 Vulkan 协议及软件 WSI 回归。umnetx 校验 18,432 字节传输、分段上限、FIN、空闲 CPU 和并发 DNS。
- 荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，Adreno 840，4 KiB 页，电脑模式，3200×2136。通过无线 ADB 核对隔离包的设备 APK 摘要。原生 Wayland 图形测试用 6 核、4096 MiB 和升级过媒体工具的独立测试盘。`UmlSessionTest` 以 6 核、3072 MiB 从随包模板新建临时盘，安装、启动、文件交换、Docker 拉取并运行 `hello-world`、容器输出、正常关机均通过，103.401 秒，`OK (1 test)`。未测 Android 模拟器、16 KiB 宿主或其他 GPU。
- 标准包通过 `adb install -r` 从 beta15 升级到 beta16。回读已安装 APK 的 SHA-256 与表中一致。原 16 GiB `debian.ext4` 的 inode、大小和修改时间均未变化。未替换原盘中的工具和启动脚本。

**最大化和还原**

让独立 VirGL 窗口持续动画，取 `dumpsys SurfaceFlinger --list` 里对应的 `SurfaceView` BLAST 层。在设备端先读一次 `dumpsys SurfaceFlinger --latency`，点击系统按钮后每隔 110 ms 再读同一层，共追加 10 次。每次切换各存一份文本，用 `python3 scripts/analyze-uml-resize.py restore.txt maximize.txt` 检查历史重叠，去重第二列有效呈现时间，取点击前末帧起 1.3 秒内的最大相邻间隔。数据衡量应用内容层更新，系统的窗口动画需另外测量。

| 版本 | 还原三次，ms | 最大化三次，ms |
| --- | --- | --- |
| beta15 同机回装 | 50、67、75 | 83、50、75 |
| beta16 第一组 | 58、67、67 | 50、67、75 |
| beta16 第二组 | 50、58、50 | 50、67、50 |

原来间隔约 0.68 秒的采样缺失中间历史。分析脚本已用该记录验证会拒绝断开的快照。部分长帧位于切换后约 700 ms，接近显示刷新周期变化。额外四次 `atrace` 的 `eglSwapBuffers` 最大间隔为 51、55、51、51 ms，`latchBuffer` 为 50、80、56、51 ms，仍有波动。单独提高刷新率和提前请求回调没有稳定收益，未保留。

**Chromium GPU**

- 独立用户目录，1219×321 CSS 像素、DPR 3、CPU 1–3。只用串行测试比较耗时，排除一组同时运行两个浏览器的数据。Bing 首页加载 2580 ms，首字节 298 ms。三轮滚动 P95 为 883、133、50 ms。第一轮移动 906 CSS 像素，24 个长任务，最长 778 ms。总任务耗时 6321 ms，脚本 1796 ms。首页首滚期间动态加载资讯卡片，页面高度从首轮结束的 2664 增至 3612。更换 CPU 亲和性没有稳定改善。搜索结果页加载 3081 ms，三轮 P95 为 50、33、17 ms。回调间隔不能直接换算为屏幕呈现帧率。
- WebGL 1/2 经 ANGLE GLES、VirGL、Adreno 840 验证蓝绿像素。WebGPU 报告 `fallback: false`，通过 1024 项计算和 3790 个像素校验。

**H.264 播放**

- 同一段 1280×720、24 fps、96 帧 B 帧样本。`uml-media --check` 通过 12 帧，另测 24 帧乱序 PTS 和 I420 摘要一致。独立 AHB 路径使用 `c2.qti.avc.decoder`，五轮耗时 4.101、4.151、4.129、4.085、4.112 秒，均为 `submitted=96 committed=96 pixel_bytes=0`。最后两轮从 `UML-AVC` 层分别采到 94 和 95 个有效时间戳。采样未覆盖完整首尾。中间构建曾采到 96 个时间戳，首末相隔 3967 ms，Chromium 控制页也显示 96/96。合成器确认数不能证明每帧实际上屏，未区分硬件叠加和 GPU 合成。
- 普通网页 `<video>` 由 `MediaCodecVideoDecoder` 解码，`platform true`。暂停、跳至中点、回到开头后，两轮播放耗时 4022 和 4027 ms，播放区间丢帧 42/92 和 41/92。含跳转累计 42/150 和 41/150。启动、跳转、播放与退出合计 14.633 和 15.438 秒。此路径仍将 I420 返回客体，未实现网页内嵌视频零拷贝。

## 0.3.0-beta15 · Chromium ARM64、原生 Wayland 和六核 UML，2026-12-17

**构建与主机测试**

- 在 32 vCPU、120 GB 内存的 x86_64 构建机上交叉编译 Chromium 156.0.8078.149、ANGLE、Dawn 和媒体支持。ARM64 归档 401,479,680 字节，SHA-256 为 `2fa5891e4ab4f3b332d9bb9a9e91b7bf10f64d765cd3821416726cc81b3fe6b7`。QEMU ARM64 检查依赖、沙箱和版本。16 GiB 新盘保留 Debian 版，加入重编版和新 ICD，离线检查文件系统通过。压缩镜像 SHA-256 为 `ed35cb7a0f8325da49cc3720b9b4e64c04abd7afa5677aff8a7b1de193c177e7`。
- Windows 和 WSL2 重编 4 KiB 和 16 KiB UML 内核。标准包 SHA-256 为 `b73dc2cf09629465d45b80e20c4755fb9314232e861c5f10a69d9f1839274792`，隔离包 `.beta.wgpu` 为 `03a7266c6fa6f0e974361789b032bdb0c2b298e8f66febf8d4acbdbdc287152f`。APK 签名、9 个 UML 可执行文件和镜像校验通过，两包 68 个原生库及 UML 资源逐项相同。
- 22 项 Android 本地单元测试全部通过，包括解码平面裁剪、行距、交错色度和末行短缓冲区。主机通过控制台、Wayland 分片与 scanout、Xvfb/XCB、Docker、UMV1、Chromium 安装器、同步 fd、AHB 池和 Lavapipe Vulkan 1.1/1.4 测试。WSLg 原生 Wayland FIFO 窗口和三角形各显示 12 帧。`node --check scripts/benchmark-uml-chromium.cjs` 通过。

**荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，4 KiB，Adreno 840**

- 最终隔离包的 `UmlSessionTest` 用全新临时盘，参数 `-e uml true -e umlCpus 6 -e umlMemoryMiB 3072 -e dockerHello true`。99.757 秒通过。客体报告 6 核、3,079,036 KiB。验证 UID 1000、免密 sudo、控制目录权限、文件双向交换、512 个中文长文件名与 25,000 次目录读取。实际拉取固定摘要的 ARM64 hello-world 并验证容器输出，根盘只读重挂载后正常关机。允许使用镜像站，未确认最终下载站点。
- 在六核客体单独循环 `os.listdir('/host')`，修复前约 2,500 至 5,000 次之间出现 UML 内核信号 4，PC 位于 Bionic `closedir` 返回处。先前也在 `opendir` 返回处观察到同类故障。改用目录 fd 和 `getdents64` 后，同一盘连续读取 250,000 次通过。此项在 beta15 中间构建完成，最终包保留相同内核。尚未证明所有 SMP 故障均已排除。
- 最终隔离包原生 Wayland 图形测试用 6 核、4096 MiB，客体 `libvulkan_uml.so` SHA-256 为 `2ba6ec1641f5bdd69afa4e6ac084d296d1f5bfc9bf5fae1c5629e6e8f736570c`。系统和 Turnip 的 1.4 入口各校验 1,024 项 SPIR-V 输出，覆盖时间线、同步 2、可变数量描述符和 YCbCr 采样器。系统驱动用队列 1 呈现，Turnip 用队列 0。两套驱动各测 RGBA8、BGRA8，交换链用法 `0x97`、1152×720、三缓冲 FIFO，四组各 36 帧通过。未跑 CTS，仅覆盖项目实现的子集。
- 浏览器 `uml-webgpu` 在系统 Vulkan 和 Turnip 下均返回 `fallback: false`，各校验 1,024 个 WGSL 结果、3,790 个三角形非边缘像素。WebGL 2 对照为 VirGL GLES 3.2。Dawn 和 GL 合成器之间仍有 Skia 拷贝。默认 ANGLE GLES 的 WebGL 1/2 蓝绿双帧和硬件合成、光栅化均通过。Electron 45.7.0 在本版中间构建另测程序坞入口、原生 Wayland、WebGL 1/2 和正常退出，未覆盖所有第三方 Electron 应用。
- 重编版 `uml-webgl` 单独开启 `UML_ANGLE_VK_WAYLAND=1`，两套驱动都启用硬件合成和光栅化，WebGL 1/2 均报告相应的 Vulkan 1.4 Adreno 840，蓝绿双帧像素正确。延长窗口观察时间至 25.5 秒，两次均正常退出。Android 记录 3657×1224、系统 `vk AHB` 和 Turnip `vk dma`，均带 `syncfd=1 sent=1 bgra=1`，同时 `surfaces_shm=0 xwayland_running=false x11_surfaces=0`。显式 `ReadPixels` 有 GPU stall，Turnip 较慢，早期测试还在退出时见过 SharedImage mailbox 警告。程序坞默认保留 GLES。
- 标准包用 `adb install -r` 从 beta14 升到 beta15（versionCode 32）。现有 16 GiB `debian.ext4` 的 inode、大小和修改时间在安装前后一致。未覆盖用户盘内的启动脚本、浏览器和驱动。本轮未在 Android 模拟器、16 KiB Android 宿主或其他 GPU 上复测。

**电脑模式独立窗口复测**

- 最终隔离包的 VirGL 480×320 示例每帧主动休眠 30 ms。记录 `TabWindowActivity` 的 SurfaceView BLAST 层，使用 `dumpsys SurfaceFlinger --latency` 第二列实际呈现时间。普通自由窗口 24.16 FPS，主窗口部分遮挡且独立窗口失焦时 27.62 FPS。最大化后分三段测得 27.15、26.72、24.66 FPS，以上 P95 均为 50 ms。Android 渲染端累计 AHB 12,720 帧，回退 0，同期池分配 3、复用 12,717。
- **测量更正，2026-12-17**。原先点击后约 0.68 秒和 1.23 秒读取历史，第一次读取已无法与点击前的记录衔接。此前报告的 158–208 ms 峰值作废。同机回装 beta15，以相邻快照有重叠帧为条件复测，结果见上方 beta16 对照。

**H.264 和 Bing 性能**

- `uml-media --check` 校验 12 帧。含 B 帧的 UMV1 模式 4 经 `c2.qti.avc.decoder` 校验 24 个 PTS 和全流 I420，SHA-256 为 `6860281a7cfc0da1a5211f6570d9bd3b1d219d4ee9abd3d74c9db0fb326f2707`。Chromium 原生 1280×720、24 fps、4 秒 MP4 暂停、跳到 2 秒、回开头、播放到 EOS，通过 CDP 验证 `MediaCodecVideoDecoder` 和 `platform true`。352×288 的样本仍选用 FFmpeg 软件解码。
- Android 侧改为批量读取连续平面和交错色度行，临时空间独立于待提交的压缩包。改动前两轮丢帧 59/148、60/149，最终版 54/150、60/148，完整用例耗时 21.020、19.638 秒。随后整组回归为 62/148。浏览器计数包含跳转，端到端时间包含启停。I420 仍须回传客体，未证实流畅度有稳定提升。
- 重编版 Chromium，电脑模式，1219×321 CSS 像素、DPR 3、CPU 1–3，新配置目录。Bing 搜索结果加载 3,336 ms，TTFB 207 ms，三轮滚动 P95 为 50、33、50 ms。首页加载 2,049 ms，TTFB 280 ms，P95 为 1,000、233、67 ms。首页首轮实际移动 869 CSS 像素，18 个长任务，最长 792 ms，CDP 任务累计 5,856 ms，其中脚本 2,292 ms、布局 321 ms。后两轮均移动 920 CSS 像素。前期对照中，部分光栅化、V8 编译选项和关闭平滑滚动均未稳定改善首轮，保留原默认值。回调间隔不代表屏幕呈现帧率。
- 另用相同窗口和新配置目录交替测试 `--enable-low-end-device-mode` 和默认设置。低内存模式首页首轮 P95 为 967、1,033 ms，相邻默认值为 650、917 ms。页面高度和移动距离随内容变化，未启用该参数。

## 0.3.0-beta14 · 普通用户、程序坞和独立窗口，2026-12-16

**构建和范围**

- Windows + WSL2。重编 4 KiB 和 16 KiB UML 内核、TAWC 合成器。从锁定的 Debian 12 ARM64 源盘和软件包缓存重建 16 GiB 稀疏模板，`visudo -c`、依赖、`dpkg --audit`、只读 e2fsck 和 APK 内 9 个 UML 可执行文件校验通过。压缩磁盘 SHA-256 为 `5305086b5270cfc37aae87e35fecf0b8e03c47855a60fa5577b473a9f12cd8e6`。
- `:app:testDebugUnitTest`、调试应用和设备测试包构建通过。标准包 `dev.warpterminal.mobile.beta` SHA-256 为 `16ab2ab0b37ed36b27476043db6e5b1932a1f1e8ab1be1d9e97d8c5d413f7aaa`，隔离包 `.beta.wgpu` 为 `139e052fc62337676cc9a2532aeb7a10a2b9ff704fb47b4284c2b965d0d1554e`。两包签名验证成功，68 个原生库和 UML 资源逐一相同。
- 主机通过控制台、Wayland 分片与 scanout、Xvfb/XCB、Docker 镜像校验、媒体帧、Chromium 安装器、同步 fd、AHB 池和 Lavapipe Vulkan 1.1/1.4 测试。QEMU ARM64 在模板中以 `desktop` 运行 `python3 -I test-uml-desktop.py /usr/local/bin/uml-desktop`，验证应用扫描、隐藏、带空格参数、连续编辑、绝对路径 SVG 替换、延迟写入主题图标和删除。原版 beta13 只读盘加临时 overlay 演练离线升级，15 个包、sudoers、用户组、启动脚本比对和应用清单通过。未在用户原盘执行升级。

**荣耀 MagicPad3 Pro 13.3，YLP-W00，Android 17 / API 37，4 KiB，Adreno 840**

- 隔离包 `UmlSessionTest` 使用全新临时盘和 `-e uml true -e umlCpus 4 -e umlMemoryMiB 3072 -e dockerHello true`，耗时 99.359 秒。客体报告 4 核、3,079,316 KiB，UID 1000、`sudo -n id -u`、控制目录不可读、双向文件交换通过。实际拉取固定摘要的 ARM64 hello-world，验证输出，根盘只读重挂载，正常关机。允许镜像站，未单独确认本轮拉取使用哪一站。初测曾因普通用户 PATH 找不到 Docker 管理脚本而失败，最终模板在 `/usr/local/bin` 加入链接后通过。
- 标准包首次选择 UML、6 核、4096 MiB。保持程序坞打开，延时执行 `sudo dpkg -i` 安装本地测试包，出现 `UML Desktop Probe` 和包内 hicolor SVG。点击打开原生 Wayland Mousepad，关窗弹出保存确认。`dpkg -P` 后程序坞自动移除入口。初测另覆盖用户级 `.desktop` 和绝对路径图标。
- 多窗口和浏览器测量使用同版初测隔离包 `297e5cfa9428ec45aec5cd52cbcbaf3f7742dfaa5a6cf4543db24e88ae076d31`。最终包另改了客体图标监听及 Docker 路径。电脑模式用 `dumpsys SurfaceFlinger --latency` 读取独立窗口 SurfaceView 实际呈现时间。VirGL 示例聚焦 27.62 FPS，主窗口遮挡部分区域、独立窗口失焦后依次为 27.54、28.52、25.31 FPS。最大化到 3200×2136 后为 27.52、26.38 FPS。各组 P50 为 33.33 ms，P95 为 50 ms。AHB 直显 12,480 次，回退 0，分配 3、复用 12,477。示例本身为 480×320、每帧休眠 30 ms，数据仅反映持续呈现，未测最大化动画的逐帧耗时。
- 最大化主窗口中，随包 Chromium 的 WebGL 1/2 均读回蓝绿两帧，ANGLE 报告 virgl、Adreno 840、GLES 3.2。Bing 搜索结果加载 3.366 秒，三轮滚动 P95 为 50、17、50 ms，最长 183、50、117 ms。缩放改为 2 时 AHB 尺寸未变，单独启用零拷贝光栅或改为两条光栅线程也没有稳定收益，均未更改默认值。仍有长帧。
- 本轮没有复测模拟器、16 KiB Android 宿主或完整 tawcroot。APK 仍含 Debian Chromium，本节结果不包含可选重编版的 WebGPU 和网页 MediaCodec。

## 0.3.0-beta13 · Chromium GPU、Vulkan 描述符索引和视频时间戳，2026-12-16

荣耀 MagicPad3 Pro 13.3（YLP-W00，Adreno 840），Android 17 / API 37，4 KiB 页，PC 模式，无线 ADB。真机仅安装 `dev.warpterminal.mobile.beta.vkqa`，versionCode 30。标准包与隔离包通过签名及资产校验，68 项 UML 资产和原生库逐项相同，设备上的 APK 摘要与隔离包一致。未使用 Android 模拟器。两种页大小的内核都重编了，未在 16 KiB Android 宿主上验证，未复测长期后台运行。

| 产物 | 字节 | SHA-256 |
| --- | ---: | --- |
| 标准 beta 调试 APK | 1131665308 | `8e5663e7f89e817ab186b1922c6ac349ee06ade2769c2bc917c90d381fcc62aa` |
| 真机隔离 APK | 1131665320 | `f03e018bdf0fe2ebc38ca4170fe5c3f9dbdc9d7e4e491c40cd5a7a7c6c32c8c4` |
| 16 GiB 离线磁盘压缩包 | 1007721662 | `39c56165bab127660d510f34055d94e59bea8800c58572651c55ecb925555f2b` |

### Chromium 重编前的补充对照

同一台平板、同一隔离 APK，8 核、6144 MiB，原生 Wayland，917×484 CSS 像素，DPR 3。运行更新后的 `benchmark-uml-chromium.cjs`，每次新建用户目录。测试结束后正常关闭 UML。以下结果均来自随包的 Debian Chromium 156。

- `webgl` 的 WebGL 1 和 2 均报告 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`。两次像素读回分别为 `[0,0,255,255]`、`[0,255,0,255]`，GPU 合成与光栅化均启用。
- `video` 的 H.264 MP4 为 352×288，暂停后跳到 0.5 秒，再回到开头播放至结束。累计 44 帧，丢 9 帧，报告 `FFmpegVideoDecoder`、`platform false`，硬解检查按预期失败。
- `www` 和 `cn` 分别用 1850、1573 ms 加载。两页高度均为 484，实际滚动距离为零，脚本拒绝将空闲回调计入滚动结果。另测 `results` 固定搜索结果页，加载 2978 ms，首字节 243 ms，高度 1936。三轮各滚动 920 个 CSS 像素，回调间隔 P95 分别为 33、33、17 ms。不同页面不能直接对比。

### Bing 加载和滚动

最终 APK，8 核、3073 MiB，Chromium 156，原生 Wayland，989×600 CSS 像素，均报告 `compositing enabled` 和 `raster enabled_force`。用 [测试脚本](../scripts/benchmark-uml-chromium.cjs) 建立独立临时配置，打开 `www.bing.com` 和 `cn.bing.com`，检查站点、加载完成与搜索框，随后自动滚动三轮。每站按默认、关闭亲和性、恢复默认的顺序运行，六次均返回 0。下表时间单位为毫秒，P95 来自页面 `requestAnimationFrame` 间隔。最后一列是第三轮超过 100 ms 的回调间隔数。

| 站点 | Chromium CPU | 加载 | 首字节 | 首轮 P95 | 第二轮 P95 | 第三轮 P95 | 第三轮长帧 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| www | 1–3 | 2963 | 363 | 983 | 217 | 67 | 0 |
| www | 0–7 | 4893 | 610 | 1767 | 1233 | 267 | 11 |
| www | 1–3 | 2085 | 392 | 750 | 267 | 100 | 5 |
| cn | 1–3 | 2727 | 177 | 1000 | 150 | 67 | 2 |
| cn | 0–7 | 4412 | 536 | 1717 | 3783 | 217 | 12 |
| cn | 1–3 | 2693 | 198 | 1100 | 150 | 67 | 1 |

默认两次加载均值分别为 2524 和 2710 ms。首次滚动仍可见 983–1117 ms 的最长帧。第三轮文档高度在 3891 至 9895 CSS 像素之间，首字节时间也有差异。样本较少，无法把所有差异归因于调度，也不能用页面回调数替代显示帧率。关闭亲和性时仍保留网络和内核修复。较早的直连 vtest、改分块、禁用 GPU 光栅化实验未显示稳定优势，未设为默认。

旧内核测试曾记录 `vec0: Budget exhausted after napi rescheduled`。按 Linux `net/core/dev.c` 规定修正 UML 网卡的满预算处理后，上表六次运行结束时 `dmesg` 未再发现该警告、BUG 或 panic。早期 beta12 的一次客体退出码为 134，末尾有网络收包栈，重启时出现 ext4 recovery，另有一次连续启动超时。未确认这些现象有同一根因。窗口退出时偶见 `socat` 报 `Broken pipe`，本轮浏览器仍正常返回。

### 浏览器、图形和媒体

- Chromium 156 与 Electron 45.7.0 在原生 Wayland 窗口均报告 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`，WebGL 1/2 均读到蓝、绿两帧。Electron 报告 GPU 合成和强制光栅化已启用。旧盘 Chromium 窗口仍有恢复页面提示，本轮未主动恢复历史页面。
- 系统 Adreno 840 和 Mesa Turnip 26.3.2 的 Vulkan 1.4 入口均返回 `descriptorIndexing=1 variableCount=1`，队列数分别为 2 和 1，可变数量布局上限分别为 4294967295 和 8388608。声明 4 项、实际分配 1 项，验证 `map2`、`bind2`、`push2`、`barrier2`、`submit2`、时间线值 3、`unmap2` 与 1024 个 SPIR-V 结果。两套驱动的独立 Dawn 都验证了 1024 个 WGSL 输出和 3790 个三角形像素。未跑 Vulkan CTS，仍缺设备地址、通用外部内存等能力。
- 随包 Chromium 的 `--chromium-webgpu` 使用 OpenGL ES 兼容模式。最终包六次新配置冷启动，2 次返回非回退适配器并验证 1024 个计算结果和 3790 个画布像素，4 次 `AllocateRingBuffer()` 失败。早期测试还出现过 `TransferBuffer::Initialize()` 失败，刷新不能可靠恢复。默认 Vulkan 路径曾选到 SwiftShader，未计为硬件通过。浏览器 Vulkan WebGPU 尚待重编版验证。
- `--chromium-video` 通过 `c2.qti.avc.decoder` 播放多切片 352×288 的 24 帧 H.264，页面显示最后一帧和 24 帧完成提示。`test-uml-media-pts.cjs` 向 UMV1 模式 4 发送带 B 帧的访问单元，24 帧 PTS 与 FFmpeg 一致，I420 SHA-256 为 `6860281a7cfc0da1a5211f6570d9bd3b1d219d4ee9abd3d74c9db0fb326f2707`。随包 Chromium 直接打开 H.264 MP4 时，DevTools 报告 `FFmpegVideoDecoder` 和 `platform false`，硬件验收脚本按预期返回失败。常规网页硬解尚未通过。
- Debian Chromium 156.0.8078.149 的 Ozone 补丁通过独立属性选择测试。已按 [重编说明](uml-chromium.md) 验证源码解包、补丁、GN 参数及 ARM64 对象。ANGLE Vulkan 后端 63 个对象、Wayland EGL、Dawn 解码器、Mojo 媒体服务和媒体开关编译通过。V8 配置探针在平板预留 260 GiB 虚拟地址成功，沙箱 128 GiB，两侧保护区各 64 GiB，4 GiB 对齐，TypedArray 访问掩码开启。完整 Chromium 编译尚未结束，未验证此配置对浏览器的实际影响。上述 APK 使用 Debian 原版浏览器。

### 启动、升级和主机回归

- 可选 Chromium 离线安装器在 Linux 主机通过 4 个测试，覆盖摘要、架构、缺文件、中断重试、权限和避免覆盖。另用 Debian 原版 ARM64 二进制演练打包，在只读镜像的临时 OverlayFS 上解包，检查动态库、`root:root` 与沙箱权限 4755。QEMU 下 `chrome --version` 返回 `Chromium 156.0.8078.149`。这项演练只验证打包安装流程，上表 APK 未使用可选归档。
- 新盘 8 核、3073 MiB 测试 78.813 秒通过，含文件交换、Adreno GLES、系统和 Turnip Vulkan 1.1、12 帧高通 AVC 编解码和关机。另一块新盘 4 核、2048 MiB 测试 102.848 秒通过，含 Docker 拉取、运行和 `hello-world` 容器输出，允许镜像源回退，未单独确认 Hub 直连。旧盘用两份离线工具包升级并保留 `/umarm-init.before-wayland-v13`，重启后检查 `wayland-gpu-v13` 和 8 核运行状态。
- Linux 主机通过 Rust、PTY、Wayland、UMV1、Lavapipe Vulkan 1.1/1.4、两组 12 帧 FIFO、协议拒绝、同步文件、AHB 池与 Android 单元测试。umnetx 通过并发 DNS 乱序和错误 ID、静默 UDP 期间的 TCP、UDP 源端口复用与双回包、SYN MSS 1460、四个私有端口的 FIN 和空闲 CPU 检查。Windows Node 通过 Electron 关窗逻辑测试。

## 0.3.0-beta12 · Vulkan 1.4、Dawn WebGPU、BGRA 直显和 MediaCodec Surface，2026-12-16

在荣耀 MagicPad3 Pro 13.3（YLP-W00，SM8850P，Adreno 840），Android 17 / API 37，4 KiB 页、PC 模式和无线 ADB 下，隔离包 `dev.warpterminal.mobile.beta.vkqa` 实测。beta12 versionCode 为 29。最终隔离测试 APK SHA-256 为 `7ecd28af791ac8f17618f23c1280918bf201384ea1d85537564d7b0dc27ddfc9`，标准 beta APK SHA-256 为 `c1167f2e48525f643643437ea00a479ee92cf08c47c28a9bef922a453724a32a`。设备安装包哈希与隔离测试产物一致。标准 beta 包仅构建、验签和比对，两个包的 68 项 UML 资产及原生库哈希一致。未使用模拟器，未复测 16 KiB 宿主和长期后台稳定性。APK 通过签名和资产校验，离线 16 GiB UML 镜像摘要为 `ad32ea1f45f8d499a6b13c6f02e86acbc572e07aa251aaab991f90caf82bf80a`。

### Vulkan 1.4 和 WebGPU

- 系统 Adreno 和 Mesa Turnip 均通过 `uml-gpu --vulkan14`、`--turnip14`。真实驱动报告 Vulkan 1.4、timeline=1、sync2=1、maintenance6=1。客体实际执行 `vkMapMemory2`、`vkUnmapMemory2`、`vkCmdBindDescriptorSets2`、`vkCmdPushConstants2`、`vkCmdPipelineBarrier2`、`vkQueueSubmit2` 和时间线信号量，1,024 项 SPIR-V 结果全部正确。
- 随盘 Node 22.22.0 和 Dawn 0.6.2 的独立测试在两套驱动上均通过。WGSL 计算 1,024 项，64×64 三角形验证 3,790 个非边缘像素。浏览器 `navigator.gpu` 仍失败，Chromium GPU 服务报告 `Failed to create WebGPU Context Provider`，因此没有把浏览器 WebGPU 作为通过项。
- 原生 Wayland 2964×2061 窗口在 Adreno 和 Turnip 上分别以 RGBA8、BGRA8 运行 90 帧。四种组合均显示蓝底红三角形，日志显示 AHB 或 dma-buf、syncfd=1、`surfaces_shm=0`。Turnip 对齐了实际 AHardwareBuffer 高度，避免了平板原始高度下的分配失败。最初 Turnip 需要 24,834,048 字节，gralloc 仅分配 24,801,280 字节，导入检查拒绝该格式（-11）。对齐到 2064 行后，客户端仍使用 2061 行。四组测试的中心与边缘颜色一致。
- Chromium 156 ANGLE 的 Wayland 属性补丁通过独立 C++ 选择测试。系统驱动和 Turnip 的 `--chromium-vulkan` 兼容入口都报告 Vulkan 1.1，两者 WebGL 1/2 像素校验通过。Turnip 的 `chrome://gpu` 仍显示软件合成、软件光栅化、软件视频编解码。程序坞 Chromium 和 Electron 的 VirGL GLES 路径均通过双版本 WebGL，Electron 45.7.0 报告 GPU 合成与强制光栅化启用。完整 Chromium 尚未重编，APK 中的 Chromium 仍使用原始 GBM 配置，因此 Chromium Vulkan 窗口合成、GPU 光栅化和浏览器 WebGPU 仍待重编后确认。

以下流量取自空闲客体 `vec0`，包含协议开销。测试程序每帧主动等待 80 ms，不能据此推算最高帧率。每组使用三个交换链图像，每个图像均记录 `slot=30 syncfd=1 sent=1`。`socat` 在窗口退出时报告末尾写入 `Broken pipe`，四个绘制程序均正常返回 0。未执行 Vulkan CTS。

| Vulkan 1.4 驱动 | 格式 | 接收字节 | 发送字节 | Android 呈现 |
| --- | --- | ---: | ---: | --- |
| Turnip | BGRA8 | 140036 | 184900 | GPU 转换后采样 dma-buf |
| Turnip | RGBA8 | 140156 | 185008 | 直接采样 dma-buf |
| 系统 | BGRA8 | 139652 | 184808 | GPU 转换后采样 AHB |
| 系统 | RGBA8 | 140276 | 184738 | 直接采样 AHB |

### MediaCodec

- `uml-media play 640 360 24` 使用 Android `c2.qti.avc.decoder` 直接向 SurfaceView 输出，FFmpeg 生成的 12 秒测试流用时 12.040 秒，提交和渲染回调均为 288，客体像素字节为 0。停止播放后命令退出，再次 `--check` 的硬件 AVC 编解码 12 帧误差测试通过。
- 旧的 `encode` 和 `decode` 路径保留 I420 传输。播放模式不支持音频、浏览器接管或 Wayland 窗口嵌入。

### 设备和主机回归

- 在隔离包的 Beta11 旧盘验证两份工具包的摘要并原位更新，正常重启后出现 `wayland-gpu-v12`，保留原有磁盘。另在新临时盘运行 8 核、3073 MiB 仪器测试，68.225 秒通过，客体在线 8 核，`MemTotal` 为 3,079,860 KiB，Android 测试结果 `OK (1 test)`。主机 Bash、Docker hello-world、媒体分片协议、Vulkan Lavapipe 1.1/1.4、协议拒绝、Electron 生命周期和 ANGLE 属性测试通过。
- 另一块临时盘请求 4 核、2048 MiB，客体在线 4 核，`MemTotal` 为 2,050,200 KiB。允许镜像站回退的 `uml-docker-hello` 完成拉取、摘要及架构检查并运行 `hello-world`，仪器测试用时 91.999 秒。日志未区分最终使用的仓库。
- 前台常亮保持 1,800,000 ms 系统超时，停止图形应用并正常关机后 UML、Waypipe 和媒体线程释放。Chromium 156 的 GPU 页面仍有 `ReadPixels` stall 诊断日志，这是浏览器页面验证的限制。

## 0.3.0-beta11 · Vulkan 1.1 客体设备、Chromium ANGLE Vulkan 和 MediaCodec，2026-12-16

在荣耀 MagicPad3 Pro 13.3（YLP-W00，SM8850P，Adreno 840），Android 17 / API 37，4 KiB 页、PC 模式下通过无线 ADB 安装隔离测试包 `dev.warpterminal.mobile.beta.vkqa` 和测试 APK。版本号 28，设备安装包 SHA-256 与构建产物一致。标准 beta 只构建、验签和比对。两包的 68 个 UML 资产及原生库逐项哈希一致。未使用模拟器，未复测 16 KiB 宿主及长时间后台运行。

### 新盘和旧盘

- 在全新临时盘启用 `gpu`、`vulkan`、`turnip`、`media` 仪器测试，66.813 秒通过。请求 8 核、3073 MiB，客体在线 8 核，`MemTotal` 为 3,079,860 KiB。完成离线安装、启动、交换文件、VirGL GLES 双帧、系统 Vulkan 1.4.295 的 256 项固定计算、两套客体 ICD 计算、AVC 往返、只读重挂载和正常关机。
- 已有 Beta10 测试盘先使用原有图形工具，再核对两份升级包摘要，按[旧盘升级步骤](uml-runtime.md#旧盘启用原生-wayland)更新工具和 PID 1。重启后确认 `wayland-gpu-v11`，复测 GPU 和媒体。关窗后 `ps -C chromium,electron` 只剩表头。关机后不再有 UML、umnetx、Waypipe 和 `uml-avc` 线程，`media.sock` 已删除，前台窗口清除常亮标志，系统息屏时间仍为 1,800,000 ms。
- 另一块全新临时盘请求 4 核和 2048 MiB，客体在线 4 核，`MemTotal` 为 2,050,200 KiB。运行 `uml-docker-hello --allow-mirror`，通过拉取、镜像摘要与 ARM64 平台检查、容器运行、`Hello from Docker!` 输出和正常关机，仪器测试用时 94.571 秒。允许镜像站回退，测试输出未区分最终使用的仓库。

### Vulkan 和 Chromium

- 系统 Adreno 和 Turnip 均报告 Vulkan 1.1、subgroup 64，分别取得 2 和 1 个队列。两者均返回 `imageFormats=1 provokingLast=1 multiview=1`，通过带格式列表的可变格式图像创建、multiview render pass、YCbCr 采样器、专用分配、设备掩码和描述符更新模板测试。客体用 `vkCmdDispatchBase` 分别校验 1,024 项 SPIR-V 结果。未运行 Vulkan CTS，外部内存、设备组和同步的限制见[运行说明](uml-runtime.md#vulkan-和-turnip-的范围)。
- 480×320、三图像 FIFO，系统驱动和 Turnip 各运行 90 帧 SHM 和 90 帧直显。每个驱动三个槽均达到 `slot=30 syncfd=1 sent=1`。部分 `socat` 在对端关闭时报告 `Broken pipe`。下表统计独立窗口的 `vec0` 双向字节数，不代表浏览器或视频加速比。

| 驱动 | SHM | 直显 | 流量减少 |
| --- | ---: | ---: | ---: |
| 系统 Vulkan，AHB | 107,071,230 | 321,860 | 99.70% |
| Turnip，线性 dma-buf | 107,061,548 | 322,748 | 99.70% |

- Chromium 156.0.8078.149 在缺少 `VK_KHR_image_format_list` 时无法选择 EGL 配置。补齐驱动查询后，又在 `vkCreateGraphicsPipelines` 遇到未使用的 `pTessellationState`。复现并修正序列化后，在原生 Wayland 下使用 `uml-wayland uml-gpu --chromium-vulkan vulkan` 和 `uml-wayland uml-gpu --chromium-vulkan turnip` 分别启动。页面显示 ANGLE Vulkan 1.1.0 和各自的 Adreno 840 名称，WebGL 1 与 WebGL 2 各读到蓝色 `[0,0,255,255]` 和绿色 `[0,255,0,255]`，两次关窗均返回 0。
- 直接启用 ANGLE Vulkan 硬件窗口合成时，Chromium 在创建 Vulkan Wayland surface 之前退出。实验入口保留软件窗口合成和光栅化，`chrome://gpu` 显示 WebGL 硬件加速但性能受限，浏览器自身 Vulkan 已禁用，视频编解码为软件。程序坞的 Chromium GPU 和 Electron GPU 仍用 ANGLE GLES，均显示 `virgl (Adreno (TM) 840)`，WebGL 1/2 双帧正确。Electron 45.7.0 显示合成与光栅化开启。

### H.264 编解码

- `uml-media --check` 在新盘和升级盘均取得 `c2.qti.avc.encoder` 和 `c2.qti.avc.decoder`。升级盘上 12 帧 320×240 I420 编码后回到客体，再送到 Android 解码。每帧平均绝对误差最大显示值为 0.002。
- 开发阶段用同一媒体实现另测 FFmpeg `testsrc2`，352×288、24 fps、24 帧。截断的 I420 帧被拒绝，后续连接可正常使用。用 libx264 编码每帧 3 个切片、无 B 帧的 Annex B，Android 解码和 FFmpeg 解码均得到 3,649,536 字节，逐字节相同。反向将高通编码器输出交给 FFmpeg，解出完整 24 帧。这条通道仍需拷贝原始 YUV，尚未集成到浏览器媒体栈。

### 主机与产物

- WSL 主机两次用后台任务运行测试时在 Bash Ctrl+C 用例等待提示符超时。前台重跑 `WARP_TEST_WAYLAND_WSI=1 bash scripts/test-host` 通过，包括 PTY、终端帧协议、Wayland 分片、Docker 脚本、UMV1 分帧和异常输入、Lavapipe 计算与三角形、两种 12 帧窗口测试、AHB 池、同步及 Android 单元测试。umnetx 的 6000、4050、4051 和 4052 均传输数据和 FIN，0.8 秒内空闲 CPU 为 0.00 秒。WSL 未安装 Node.js，Windows 另跑 `node scripts/test-uml-electron-drain.cjs` 通过。
- 标准调试 APK 为 903,529,640 字节，SHA-256 `157195a8587fe75241cec7d7045869aae1709b2f94d82fcbcc1e1fd70ac7db93`。
- 隔离测试 APK 为 903,529,656 字节，SHA-256 `e03cdc9a1a705719be5609ede01bbbd39cce749d8f80d7a5c2d71710ddd115c6`。
- 16 GiB Debian 模板通过 `e2fsck -fn`，压缩镜像 SHA-256 `34d9282944cc74c299fba424f4c93e48b2da67dafb80528255c980a2a96832b8`。

## 0.3.0-beta10 · 原生 Wayland 关窗、Vulkan 扩展和镜像拉取，2026-12-16

荣耀 MagicPad3 Pro 13.3（YLP-W00，SM8850P，Adreno 840），Android 17 / API 37，4 KiB 系统页，PC 模式。通过无线 ADB 更新 `dev.warpterminal.mobile.beta.vkqa` 及对应测试包，版本号 27。标准包仅构建和比对。

### 关窗回归

- 在 Beta9 重现 Chromium 关窗后仍有 6 个进程和 3 条 Waypipe 连接。主线程和 `wayland-fd` 均在 futex 等待。切换 Ozone 的轮询路径后，Chromium 主进程的线程列表中不再有 `wayland-fd`。详见[实现与兼容性](uml-runtime.md#chromium-和-electron-关窗)。
- 在旧盘上先用候选参数做对照。Chromium 后台持续绘制时，使用原始 [Pomodoro-App](https://github.com/dhruvnnd/Pomodoro-App/tree/442f1eac2ed1c0726caafd8f9b1fcbbef19c0714) 和包内 Electron 45.7.0，启动计时后从窗口菜单关闭，6 轮全部返回 0。切回并关闭 Chromium，再单独开关 4 次，5 次均返回 0。最终 Chromium 与 Electron 进程数均为 0，Android 侧只保留会话内的 Waypipe 监听器。
- Beta10 隔离包在原测试盘上点击「VirGL 加速」，核对两份工具包的 SHA-256，按[离线升级步骤](uml-runtime.md#旧盘启用原生-wayland)更新并正常关机。重启后控制目录出现 `wayland-gpu-v10`。8 核、3073 MiB，Chromium 和内置 Electron 的 WebGL 1/2 双帧测试都识别 `virgl (Adreno (TM) 840)`。移除内置示例的 `process.reallyExit` 后，关窗正常回收。保留 Chromium，再用 `uml-wayland uml-gpu --electron /tmp/pomqa` 运行相同计时器 5 轮，5 次返回 0。每轮退出后有 4 个 Waypipe 进程，包括监听器和 Chromium 的 3 条连接。两组均未启用退出延迟或向应用发送强制退出信号。部分 `socat` 在对端退出时记录 `Broken pipe`。该应用没有文档保存流程，其他第三方应用的确认框和多窗口退出仍需单独验证。

### 构建和新盘验证

- 在 WSL2 复用已验证的 ARM64 SMP 内核、Debian 基础盘、Mesa、Turnip 和 TAWC，重新生成 Vulkan 协议、Android VirGL 渲染服务和客体 ICD、Waypipe、离线工具和磁盘模板。`scripts/doctor`、`scripts/test-host`、两个变体的 Gradle clean 构建、20 项 JVM 测试、v2 签名及 APK 资产检查通过。主机覆盖模拟 Docker 拉取与校验失败、Waypipe、AHB 池、同步文件、Lavapipe 计算和离屏绘制，WSLg 下两个 Vulkan FIFO 窗口各 12 帧。WSL 缺少 Node.js，另在 Windows 执行 `node scripts/test-uml-electron-drain.cjs` 通过。
- 标准 APK 903,524,124 字节，SHA-256 为 `a8d7084cdf51295d0733f36f247f4b1b04470b93be8e422db67f4f525a06bf66`。隔离 APK 903,524,136 字节，SHA-256 为 `3846ef2fa17d93cb25a70fd641cc481fb47a6eb147602a7c6546e292ff9b4fe0`，与设备 `base.apk` 一致。两包 68 项原生库与 UML 资产摘要一致。压缩磁盘 835,713,076 字节，SHA-256 为 `358d7e33ebe6df447a75becbb2da4cbbef28309cb345f9641f695fd274441cbe`。
- `UmlSessionTest` 使用独立临时盘。8 核、3073 MiB 的图形测试耗时 68.591 秒，GLES、宿主 Vulkan 计算、系统 ICD 和 Turnip 客体各 1,024 项 SPIR-V 计算通过。两者均返回 `maintenance3=ok storage16=1 variablePointers=1`，子组大小 64，分别使用 2 和 1 个队列。实际查询描述符集布局、读取扩展特性并随 `vkCreateDevice` 启用。计算着色器使用 32 位数据，未单独验证 16 位运算。
- 4 核、2048 MiB 全新临时盘运行 `uml-docker-hello --allow-mirror` 耗时 91.77 秒（含安装和关机），验证指定摘要、镜像 ID、`linux/arm64` 和 `Hello from Docker!`。两轮均通过文件交换和关机检查，返回 `umlStage=verified` 与 `OK (1 test)`。Docker 专项测试未执行 APT 更新。

### 升级盘的最终检查

- 切回 Chromium 后，`chrome://gpu` 确认 Canvas、合成、光栅化、WebGL 硬件加速，视频编解码仍为软件。关闭窗口后在客体用 `ps -C chromium,electron` 检查，两种进程均为 0，Android 侧只剩 Waypipe 监听器。该轮为开关窗口回归，未重跑 Beta9 的三小时长测。
- 在控制台运行 `uml-gpu-bench --vulkan` 和 `uml-gpu-bench --turnip`，每个驱动分别用 SHM 和直显提交 480×320 三图像 FIFO 各 90 帧。系统驱动的 `vec0` 双向字节数从 107,079,440 降至 321,960，Turnip 从 107,083,366 降至 321,732。两者均减少约 99.70%，该结果仅描述此负载的跨内核流量。两条直显路径的三个槽都返回 `slot=30 syncfd=1 sent=1`，`surfaces_shm=0`、`xwayland_running=false`。
- 另用临时浏览器配置分别指定系统 ICD 和 Turnip，强制 Chromium 使用 `--use-angle=vulkan`。两次都在 [ANGLE 的设备版本检查](https://github.com/google/angle/blob/250a40ec4842c7e9cad8b3693bd34e1814aad112/src/libANGLE/renderer/vulkan/vk_renderer.cpp#L2753-L2761) 返回 `VK_ERROR_INCOMPATIBLE_DRIVER`。当前虚拟设备报告 Vulkan 1.0。仍缺少完整的 Vulkan 1.1 设备支持和通用外部内存共享。默认 GPU 入口使用 ANGLE GLES。
- 在已有镜像的旧盘再运行 `uml-docker-hello --allow-mirror`。`registry-1.docker.io` 等待响应头超时，DaoCloud 返回已锁定的摘要，镜像 ID 与 `linux/arm64` 匹配，输出 `Hello from Docker!` 后返回 0。Docker Hub 直连仍受当前网络限制。正常关机后仅保留 Android 主进程，窗口清除 `KEEP_SCREEN_ON`，系统息屏时间保持 30 分钟。
- [16 KiB 只读自检](../scripts/test-uml-16k) 在 UML 运行中拒绝启动第二个客体。关机后，4 KiB Android 宿主用 16 KiB 内核和 stub 启动 3 核、1024 MiB，输出 `page=16384 cpus=3`、`/dev/root / ext4 ro,relatime,norecovery`、`glibc 2.36` 和 `reboot: Power down`。未验证 16 KiB Android 宿主、模拟器、其他机型或完整 tawcroot 回归。

## 0.3.0-beta9 · ARM64 UML 多核和整数内存，2026-12-16

真机为荣耀 MagicPad3 Pro 13.3（YLP-W00，SM8850P，Adreno 840），Android 17 / API 37，4 KiB 页。PC 模式通过无线 ADB 更新隔离包 `dev.warpterminal.mobile.beta.vkqa`，版本号 26，使用独立的测试盘。标准包用于构建比对。没有发布 Release。

- 在 WSL2 用锁定的 `linux-um-arm64` 源码、现有用户 PC 补丁和 NDK r29 重建 4 KiB、16 KiB 两套内核和 stub。均启用 `CONFIG_SMP=y`，`CONFIG_NR_CPUS=64`，保留 Docker 配置和禁用 io_uring 的设置。检查 ELF LOAD 对齐。复用 Beta8 已校验的 Debian 盘、图形组件和工具。`scripts/doctor`、`scripts/test-host`、两个变体 Gradle clean 构建、20 项 JVM 测试、v2 签名及 9 个 UML 可执行文件检查通过。两包 68 项原生库及 UML 资产摘要一致。
- 标准 APK 903,414,252 字节，SHA-256 为 `c7c7d616a27bcdf8b421d606db140a79fe67aee037f8a1729216b0cf2deb7d9b`。隔离 APK 903,414,268 字节，SHA-256 为 `8cbf7e33204b3ce25fc0366dd0a34697bc441e855a6c9e4688ecb5c813cfa46d`，与设备上的 `base.apk` 相同。
- 在「Linux 环境」实际读出旧盘 `TWO` 为 2048 MiB，范围显示 1–8 核、256–11438 MiB。输入 9 核、11439 MiB 会提示错误，未覆盖原配置。改成 8 核、3073 MiB，点击保存。启动后字段均禁用，关机并重启应用后仍读到保存值。运行中切换常亮开关，窗口 `KEEP_SCREEN_ON` 标志随之消失、恢复。关机后常亮请求释放，系统超时设置保持 1,800,000 毫秒。

| 请求的核心数 | 请求内存（MiB） | 客体在线 CPU | `MemTotal`（KiB） | 验证结果 |
| ---: | ---: | ---: | ---: | --- |
| 1 | 2048 | 1 | 2,050,548 | 临时盘 `UmlSessionTest` 68.145 秒通过 |
| 3 | 2371 | 3 | 2,372,908 | 临时盘 `UmlSessionTest` 68.546 秒通过 |
| 8 | 3073 | 8 | 3,079,864 | 旧盘实际启动，`/sys/devices/system/cpu/online` 为 `0-7` |

- 两次仪器测试分别使用独立偏好和临时镜像，核对安装、启动、文件交换、运行时拒绝调整参数、Adreno GLES 三角形、Android Vulkan、两条客体 SPIR-V 路径、只读重挂载及退出码，均为 `umlStage=verified`、`OK (1 test)`。
- [并行验证程序](../scripts/test-uml-smp.c) 在构建机的 16 核和 UML 的 8 个在线 CPU 逐核校验通过。真机每核一个进程，三轮各 8 个计算结果一致，每轮经过约 350 毫秒，CPU 时间总和 2680、2710、2720 毫秒，重叠倍数 7.65、7.73、7.76。重启后保留 Chromium 再跑三轮，全部通过，重叠倍数 6.02 至 6.47。这些值只描述多进程执行重叠。单个进程内部的线程并行仍受上游 stub 限制。
- 8 核盘上 Docker 未自启，按需启动后 `docker run --rm --pull=never hello-world` 输出 `Hello from Docker!`，用的是前次按摘要拉取的镜像。控制台第一次自动输入 `exit` 后停在未提交的命令行，补按回车后正常关机。再次启动后 Chromium 156 和 Electron 45.7.0 的 WebGL 1/2 双帧校验都通过，ANGLE 识别 `virgl (Adreno (TM) 840)`。关闭内置 Electron 示例后只剩 Chromium 的 3 条 Waypipe 连接和监听器。系统 Vulkan 和 Turnip 分别完成 SHM 及直显各 90 帧，三槽均报告 `slot=30 syncfd=1 sent=1`，`xwayland_running=false`。未测试其他机型、16 KiB 实机、Android 模拟器、仅有 ptrace 的宿主和全套 tawcroot 会话。

### 8 核后台 Chromium 连续运行三小时

客体使用 8 核、3073 MiB，内核日志确认 `Userspace mode: SECCOMP`。开启「UML 前台保持屏幕常亮」后，控制台在前台，Chromium GPU 的 2964×2061 原生 Wayland 窗口在后台持续绘制。平板当地时间 03:30:34 至 06:31:05，采样程序运行 10,830.79 秒，共 240 次，最长间隔 45.83 秒。每次 `awake` 和 `keep_screen_on` 都为 1，Android 主进程和 UML 的 PID 均未变。电量从 69% 降至 44%，末次电池温度 32 ℃。

| 观测项 | 开始 | 结束 | 运行期间 |
| --- | ---: | ---: | --- |
| Android 主进程 RSS（KiB） | 270,092 | 270,840 | 增加 748 KiB，约 0.73 MiB |
| 主进程 RssAnon（KiB） | 78,004 | 78,700 | 线程数固定为 42，文件描述符 257 至 262 个 |
| VirGL 进程 RSS 合计（KiB） | 110,572 | 112,876 | 2 个 VirGL 进程和 4 个 Waypipe 进程 |
| UML 内核进程 RSS（KiB） | 864,040 | 885,800 | 独立采样 91 次，峰值 934,184 KiB 后回落 |

直显计数在开始前已达 480。采样区间内最后一次上报为 `AHB=36720 fallback=0 fence=1`，缓冲池累计分配 5 次、复用 36,715 次。06:31:50 切回窗口前累计达到 36,960 帧，仍无回退。切回后 WebGL 1/2 双帧像素校验通过，ANGLE 识别 Adreno 840。`chrome://gpu` 显示 Canvas、合成、光栅化和 WebGL 硬件加速，浏览器 Vulkan 禁用，视频编解码使用软件。

从窗口菜单关闭 Chromium 后，客体 Chromium 进程从 9 个降到 6 个。间隔 79 秒的两次关窗后检查均有 6 个进程，仍保留 3 条 Waypipe 连接。客体 `MemAvailable` 从关窗前的 2,817,408 KiB 上升到 2,880,772 KiB。控制台执行 `exit` 正常关机后，测试 UID 下只剩 Android 主进程，窗口清除了 `KEEP_SCREEN_ON`，常亮偏好保留，系统息屏超时仍为 30 分钟。关窗后的进程残留仍需排查。

## 0.3.0-beta8 · 前台常亮，2026-12-16

同一台 YLP-W00，Android 17，PC 模式。上一构建单独保留 Chromium 后，前 86 次同负载采样的主进程 RSS 在 269,720 至 270,404 KiB，文件描述符 264 至 265 个。平板熄屏后，01:22 至 01:49 之间直显计数有约 26 分钟停顿，恢复到 `AHB=36960 fallback=0 fence=1`。无线调试断线前最后采样在 9,290 秒。02:31 再连接时，主进程和 UML 仍为原 PID，窗口尺寸变化后 `AHB=37680 fallback=0`。Chromium 仍能显示 WebGL 结果并打开 `chrome://gpu`，合成、光栅化和 WebGL 均报告硬件加速。关窗后仍有 Chromium 子进程，正常关机后该 UID 下只剩 Android 主进程。这轮跨越三小时，包含休眠和采样空档。

增加可选的窗口常亮开关后重新 clean 构建，标准 APK 902,929,300 字节，SHA-256 为 `0259d5805505a572c8ba896f6e3f07f8da107af97af72acb8dc8231b98a0cfd2`。隔离 APK 902,929,316 字节，SHA-256 为 `2684b474c7eb9d09c1c54d913a22da508b1f5897151f3211e4ec4c3591e61c5c`，与设备上的 `base.apk` 一致。签名、镜像和原生库检查通过。`UmlSessionTest` 在新的临时盘上用 70.714 秒完成安装、启动、文件交换、Adreno GLES、系统 Vulkan、客体 SPIR-V、Turnip 及关机检查，`umlStage=verified`，`OK (1 test)`。

打开「UML 前台保持屏幕常亮」后，先进入 Chromium GPU，再切到控制台。持续 2010.22 秒不输入，系统超时仍为 30 分钟。68 次采样的 `awake` 和 `keep_screen_on` 都为 1。主进程 RSS 在 280,440 至 280,712 KiB，文件描述符 257 至 262 个，后台 Chromium 达到 `AHB=11280 fallback=0 fence=1`。切回 Chromium、检查 `chrome://gpu`、关闭窗口并正常关机后 `KEEP_SCREEN_ON` 清除。

## 0.3.0-beta8 · Vulkan 直显和缓冲区复用，2026-12-15

荣耀 MagicPad3 Pro 13.3（YLP-W00、SM8850P、Adreno 840），Android 17 / API 37，ARM64，4 KiB 页，PC 模式。无线 ADB 只安装调试包 `dev.warpterminal.mobile.beta.vkqa` 和配套测试包，版本号 25，使用独立 UID、2 GiB UML 内存和 16 GiB 稀疏测试盘。标准包只做构建和比对。没有覆盖已有会话或发布 Release。

### 构建与主机

- WSL2 分阶段构建，沿用已验证的 UML 内核、Turnip、客体 Mesa 及 Debian 基础盘缓存。重建 VirGL、TAWC、两端 Waypipe、umnetx、ICD 和测试工具，重新封装客体。重放 VirGL 补丁时禁用模糊匹配并逐项核对源文件。`dpkg --audit`、客体动态链接、文件系统检查、两个变体的 Gradle clean 构建、v2 签名、9 个 UML 可执行文件及资产校验通过。没有从空缓存重建全部上游。
- `scripts/doctor` 和 `scripts/test-host` 通过。覆盖 Rust 帧解析、Bash 和控制台 PTY、QEMU 下 ARM64 Waypipe 的分片、SHM 和 scanout、Xvfb 兼容回退、umnetx 及 JVM 测试。WSLg 的 Lavapipe 跑通 1,024 项计算、离屏三角形、清屏和三角形两种 FIFO 窗口各 12 帧，以及 5 个无效协议输入。Unix 套接字测试用真实 `SCM_RIGHTS` 和 eventfd 验证拒绝、回收与空闲重连。池测试用模拟 EGL 和 AHB 验证未完成时禁止复用、尺寸与显示匹配、容量淘汰和导入失败回收。另用 Node.js 回放退出被取消、重复请求和恢复窗口。
- 标准 APK 902,919,992 字节，SHA-256 为 `52332f58f96b6ef64a3baff8fe96f9648d8888cb8000b10faa86939ddaed7862`。隔离 APK 902,920,008 字节，SHA-256 为 `298ccbb5eccdde1c71435db6373328dd9489f08a605d45f93d406e400ef56db7`，与设备上的 `base.apk` 相同。两包共 68 项原生库及 UML 资产摘要一致。压缩盘 835,605,223 字节，SHA-256 为 `e812f08a07521cc50521f44364791685219458a4064f2f50d3c7669aae0522ba`。在支持 `wayland-gpu-v7` 的隔离盘上实际验证了[离线升级](uml-runtime.md#旧盘启用原生-wayland)，正常关机并重启后出现 `wayland-gpu-v8`。

### Vulkan 和图形

- 系统驱动将 RGBA8 交换链图像绑定到 AHB。Turnip 初次导入时，480 像素宽的图像在 gralloc 中每行占 768 像素，驱动默认按 512 像素排列，检查拒绝了不匹配的导入。使用显式线性 DRM modifier 和实际行距后，Turnip 成功导入 Android 本地的 dma-buf。系统驱动测试申请同族两个队列，队列 0 发出 acquire 信号，队列 1 渲染和呈现。Turnip 使用一个队列。两者都通过子组大小 64、专用分配和 1,024 项客体 SPIR-V 结果检查。
- 流量对照使用相同 ICD 和磁盘、缓存上限仍为 32 MiB 的开发包。运行 `uml-gpu-bench --vulkan` 和 `uml-gpu-bench --turnip`，其余应用空闲。各模式 480×320，三图像 FIFO，90 帧。下表单位为客体 `vec0` 双向字节，含协议和其他客体网络流量。降幅只说明该场景减少了跨内核传输，不能据此推断帧率、延迟或功耗。

| 驱动 | 回读到 SHM | 直显 | 流量下降 |
| --- | ---: | ---: | ---: |
| 系统 Vulkan | 107,151,104 | 330,156 | 99.69% |
| Turnip KGSL | 107,084,380 | 324,350 | 99.70% |

- 最终包保留后台 Chromium，两个驱动的 SHM 和直显各再完成 90 帧。两种直显路径的三槽均为 `slot=30 syncfd=1 sent=1`，`surfaces_shm` 从对照的 1 变为 0。另用 `bash scripts/build-uml-vk-triangle --wayland` 生成独立程序，SHA-256 为 `fce2ca989614743b9a9ae65f044891284933bcef63c7e307fecaff17cd1e113a`。将交换链图像作为颜色附件，实际执行顶点着色器、片元着色器与 `vkCmdDraw`。两个驱动分别完成 180 帧，三个槽各 60 次，截图均为蓝底红色三角形。两组窗口均为 `xwayland_running=false x11_surfaces=0`。部分 `socat` 在程序结束时报告 `Broken pipe`，帧数及退出检查通过。
- 2778×1950 的 Chromium 窗口在 32 MiB 池中前 600 次请求未命中。将生产端和合成端各自的名义缓存上限调到 64 MiB 后，最终包前 600 次请求仅分配 5 次、复用 595 次。未绑定 Android Surface 时，合成器仍回收过期纹理和已释放的图像。开发包另测了空闲超过 30 秒的套接字重连，重绑 EGL 窗口后直显继续。
- 最终包 Chromium 156 和 Electron 45.7.0 均显示 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`。WebGL 1/2 的校验像素都从 `[0,0,255,255]` 变为 `[0,255,0,255]`。Electron 报告 `GPU compositing enabled` 和 `rasterization enabled_force`。Chromium 的 `chrome://gpu` 在开发包中显示合成、光栅化、WebGL 硬件加速，浏览器 Vulkan 关闭，视频编解码为软件。

### 第三方 Electron 与 Docker

- 使用 [Pomodoro-App 的固定源码](https://github.com/dhruvnnd/Pomodoro-App/tree/442f1eac2ed1c0726caafd8f9b1fcbbef19c0714)，保留原应用代码，在独立临时目录用包内 Electron 45.7.0 启动，点 Start 观察倒计时，再从窗口菜单关闭。这个应用没有文档保存流程。普通 Wayland 入口的参数 `--ozone-platform=wayland --disable-gpu --ipc-connection-timeout=300` 在 Chromium GPU 同时运行时连续 5 次返回 0，每次只剩 Waypipe 监听器和 Chromium 的 3 条连接。
- 进程内 GPU 模式未加延迟时，最初两轮中一次卡住。可选 `UML_ELECTRON_DRAIN=1` 在隔离单窗口中连续 3 次正常退出。在最终包并行 Chromium 后，5 次有 3 次正常退出、2 次卡住，其中后 3 次额外记录了生命周期事件。有一次已收到 `quit`，主线程和 `wayland-fd` 仍在 `futex_do_wait`。只手动清理本轮挂起的无数据计时器进程。延迟退出不保证消除原生线程竞态，默认关闭。没有给第三方应用增加强制退出或代为确认保存的行为。
- 新盘 Docker 未自启，Debian HTTPS 正常。Docker Hub 直连超时，改用 `docker.m.daocloud.io/library/hello-world@sha256:5099b89d7666cc2186cad769ddc262ddc7c335b33f5fe79f9ffe50a01282b23e`，确认镜像 ID 为 `sha256:eb84fdc6f2a3a064445bb2a2fbc89c515666c428d6c96b6ab68a4cd218819688` 并运行成功。最终包启动同一测试盘，确认 Docker 未自启，按需启动后 `docker run --rm --pull=never hello-world` 再次输出 `Hello from Docker!`。没有调整产品默认源或系统网络设置。

## 0.3.0-beta7 · 原生 Wayland GPU，2026-12-15

荣耀 MagicPad3 Pro 13.3，YLP-W00，SM8850P，Android 17 / API 37，ARM64，4 KiB 页，Adreno 840，PC 模式。无线 ADB 安装独立调试包 `dev.warpterminal.mobile.beta.wgpu`，版本号 24。测试在独立 UID 和新建的 UML 磁盘上进行。标准包只做构建和内容比对。未发布 Release。

### 构建和主机测试

- 在 WSL2 分阶段构建，复用已有 UML 内核、Turnip、依赖缓存和 Debian 基础盘。更新 Android 端的 TAWC、VirGL 和 Waypipe，交叉编译客体 Mesa EGL/GLES、Wayland 1.23.1、Waypipe、Vulkan ICD 和两个窗口程序。按锁定版本重放补丁，核对编译用的源码。`dpkg --audit`、动态链接、16 GiB 文件系统检查、APK 签名 v2、离线资产及原生程序检查通过。未在空缓存环境重建全部上游。
- `scripts/doctor`、`scripts/test-host` 和两个变体的 Gradle clean 构建通过。18 项 JVM、2 项 Rust、控制台与 PTY、umnetx、Xvfb 的 XCB 回退均通过。QEMU 用户态执行两端 ARM64 Waypipe，覆盖两次连接、分片消息、`wl_shm` 局部更新、无文件描述符的 `uml_scanout_v1` 和缓冲区释放。主机标准 Vulkan 加载器及 Lavapipe 完成 1,024 项计算、离屏三角形、Wayland 三图像 FIFO 的 12 帧和错误输入测试。
- 标准 APK 902,680,340 字节，SHA-256 为 `98d047d4cc4ff5a646437496b76fc209f16cc1bbb45b3eab1383757955315d5a`。隔离包 902,680,352 字节，SHA-256 为 `3c4fed1d31b8e6a2a154bbce638c713df06d5ae5e5d4636ea294269ac91c66d8`，与设备上的 `base.apk` 一致。两包 68 个原生库及 UML 资产逐项摘要一致。标准包的 `libcompositor.so` 与用 NDK r27c 去除符号后的构建产物逐字节相符。压缩磁盘 835,399,431 字节，SHA-256 为 `1be554698cd374bc4b72b7b6f71f26e0e185cce5ec03508a96c030fdd9c59fb2`。两个升级包的校验值与[离线升级说明](uml-runtime.md#旧盘启用原生-wayland)一致。

### 真机实测

- `UmlSessionTest` 的 `uml/gpu/vulkan/turnip` 组合用临时盘安装并启动，64.469 秒完成，`umlStage=verified`，`OK (1 test)`。修复了原生会话覆盖 `EGL_PLATFORM=surfaceless` 的问题。客体为 `virgl (Adreno (TM) 840) / OpenGL ES 3.2 Mesa 22.3.6`，宿主为 `Qualcomm / Adreno (TM) 840`。离屏三角形由红变绿，背景保持蓝色。Android Vulkan 1.4.295 交付 256 个计算结果，客体 Vulkan 1.0 的系统驱动与 Turnip 各通过 1,024 个 SPIR-V 结果。还核对文件交换、只读重挂载和退出码。
- 在同包的另一块新盘上启动原生 Wayland。`uml-egl-window` 显示上红下蓝和移动绿块，480×320 渲染器计数 `AHB=240 fallback=0`，合成器记录导入 360 次。对照 `uml-gpu-bench` 的两次 120 帧提交，渲染器均为 `virgl (Adreno (TM) 840)`。客体回传模式的 `vec0` 接收 76,031,376 字节、发送 3,233,983 字节，AHB 模式接收 60,608 字节、发送 207,617 字节。双向总计 79,265,359 降到 268,225 字节，下降约 99.66%。`vec0` 包含所有客体网络活动，这个比例不代表帧率或延迟。
- 在控制台分别执行 `uml-wayland uml-gpu --vulkan uml-vk-window 90` 和 `uml-wayland uml-gpu --turnip uml-vk-window 90`。两次分别报告 `Adreno (TM) 840` 和 `Turnip Adreno (TM) 840`，均完成 `Wayland Vulkan FIFO images=3 frames=90`。Turnip 窗口显示期间采样 `surfaces_shm=1 xwayland_running=false x11_surfaces=0`。两种后端另各通过 1,024 个计算结果检查。
- `Chromium GPU` 和 `Electron GPU` 都显示 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`。WebGL 1 和 2 的两帧 RGBA 均为 `[0,0,255,255]` 和 `[0,255,0,255]`。Chrome 156.0.8078.149 的 `chrome://gpu` 显示 Compositing、Rasterization 和 WebGL 硬件加速，浏览器 Vulkan 关闭，视频编解码为软件。Electron 45.7.0 报告 `GPU compositing enabled` 和 `rasterization enabled_force`。双窗口时 TAWC 采样 `clients=6 toplevels=2 surfaces_shm=0 frames=1723 xwayland_running=false x11_surfaces=0`。
- 保持 Chromium 运行，从程序坞连续三次打开、关闭内置 Electron GPU 示例。每次返回控制台后 Waypipe 都只剩监听器及 Chromium 的三个连接。切回 Chromium 后仍能看到 WebGL 页面并访问 `chrome://gpu`。关闭 Chromium 后只剩渲染器和 Waypipe 的监听器。
- 新盘首次检查时 Docker 未启动，Debian HTTPS 正常。启动 containerd 和 dockerd 后，设备直连 Docker Hub 超时。通过 `docker.m.daocloud.io` 按固定摘要 `sha256:5099b89d7666cc2186cad769ddc262ddc7c335b33f5fe79f9ffe50a01282b23e` 拉取，核对镜像 ID `sha256:eb84fdc6f2a3a064445bb2a2fbc89c515666c428d6c96b6ab68a4cd218819688` 后在测试盘标为 `hello-world:latest`。`docker run --rm --pull=never hello-world` 输出 `Hello from Docker!`。没有修改 APK 的镜像源、系统代理或网络配置。正常关机后重新启动同一块磁盘，确认 Docker 未自启，按需启动并再次以 `--pull=never` 成功运行。第二次正常关机后，本包 UID 下的 UML、umnetx、VirGL 和 Waypipe 进程及对应套接字均已回收。

### 稳定性和范围

- 初期开发包曾被 Android 的 `iAwareK[pssRepair]` 终止。另一轮保留 Chromium 三个多小时后记录到 ANR 和 SIGKILL，退出记录显示 RSS 6.7 GB。合成器没有绑定 Android Surface 时，Smithay 的帧结束清理可能长期不运行。已改为每次导入 AHB 前清理待删除纹理，也调整了客体 EGL 的代理和事件队列销毁顺序。修复后的双窗口测试中，Chromium 在 2778×1950 下记录 `AHB=3360 fallback=0`，Android 主进程 RSS 采样约 260 至 301 MiB，未重做三小时压力测试，不能据此排除长期增长。
- 进程内 GPU 模式偶尔在退出时卡住。真机观察到主线程等待 `wayland-fd`，Electron 的 `quit` 已触发。调试时只结束本轮无保存内容的挂起示例。仅内置 Electron WebGL 示例在正常关闭窗口、触发 `quit` 后用 Node 内部接口 `process.reallyExit` 绕过最后的原生线程收尾。带事件记录的测试版连续五次回到控制台，每次只剩 Chromium 的三个 Waypipe 连接和监听器。第三方 Electron 应用及 Chromium 沿用各自的退出流程，个别轮次关窗后到 UML 关机前仍有 Chromium 进程。
- VirGL 只在符合条件的完整帧上省去 CPU 像素回读，仍有资源分配、`glFinish` 和 GPU 合成。Vulkan WSI 仍通过暂存区回读到 `wl_shm`，只验证单队列、独占、BGRA8、FIFO。测试中 `socat` 在部分程序完成退出时报告 `Broken pipe`，未中断帧数和结果校验。本轮未覆盖 Android 模拟器、16 KiB 页、其他 GPU、通用 Vulkan 一致性或第三方 Electron 应用。

## 0.3.0-beta6 · UML 原生 Wayland，2026-12-15

荣耀 MagicPad3 Pro 13.3，YLP-W00，SM8850P，Android 17 / API 37，ARM64，4 KiB 页，Adreno 840，PC 模式。无线 ADB 安装独立调试包 `dev.warpterminal.mobile.beta.wayqa`，显示为 Mobile Terminal (Wayland)，版本号 23。设备已有其他包运行 UML 和 Xwayland，本轮使用独立 UID、磁盘、控制目录和窗口。标准包只做构建与内容比对。未发布 Release。

### 构建和主机测试

- WSL2 分阶段构建。复用已有 ARM64 UML 内核、TAWC、VirGL、Turnip 和 Debian 基础盘，重新编译 umnetx 和两端的 Waypipe 0.9.2。`libwaypipe.so` 的 LOAD 段均按 16 KiB 对齐。`dpkg --audit`、客体动态链接、`e2fsck -fn`、Gradle clean、签名 v2 和 APK 资源检查通过。初次并行构建时 APK 合并了上一版磁盘，安装前的摘要比对将其拦截。随后等待新镜像校验完成再打包。
- 标准 APK 901,214,432 字节，SHA-256 为 `44e2e45d17983001a74beda8903a7be952583792e5b9cf1e7f24fda274ad1bb8`。独立包 901,214,444 字节，SHA-256 为 `1372a852baf4fa38b7576e21892aff439b43b4da4d8d1b7bf740c089b3e58f64`。两包 68 个原生库及 UML 资产逐项 SHA-256 一致。离线磁盘压缩后 834,013,438 字节，SHA-256 为 `9c6b38e5a34992fe91cab991943cb835ed9f8ea28bf43456b9e9c5f8e81e5b0d`。
- `scripts/doctor`、`scripts/test-host` 通过。包括 18 项 JVM、2 项 Rust、控制台与 PTY、Xvfb 下的 XCB 像素、Vulkan 离屏与错误输入回归。umnetx 的 6000、4050、4051 三条路由均传递数据与 FIN，半关闭后 0.8 秒的 CPU 时间为 0.00 秒。未配置的 Waypipe 或 X11 路由返回 RST。
- QEMU 用户态运行包内 Debian ARM64 Waypipe 两端，模拟客户端与合成器验证两次连接、分片注册表请求、独立 `wl_shm` 文件描述符、局部修改和 `wl_buffer.release`。修正测试程序在 `bind` 和 `listen` 之间抢先连接的竞态后连续运行十次通过。该项不涉及 Android 图形驱动。

### 真机窗口

- 新盘默认原生 Wayland。Mousepad 显示并接收输入，使用窗口菜单关闭时出现保存对话框，选择不保存后回到控制台。Chromium 成功加载 Debian HTTPS 目录。本地 HTML 页输入后同时改变输出和标题。Electron 45.7.0 显示中文标签并接收输入。
- 初版保留 `--in-process-gpu` 时，在 Chromium 保持打开的情况下，Electron 两次在关闭时阻塞，主线程和 `wayland-fd` 处于 futex 等待。仅在独立测试盘内结束这两个挂起的示例。改为原生 Wayland 不传该参数，保持 `--disable-gpu`，X11 兼容模式维持原参数。用修正后的全新磁盘重新启动，连续两次打开 Electron、输入并正常关闭，均只剩 Chromium 的两个转发连接。重新选中 Chromium 后页面输入仍保留。关闭 Chromium 后只剩监听进程，控制台 `exit` 后监听器及套接字清理完成。
- 以上两次双窗口采样在更新设置页 Electron 说明文字前完成，使用与交付包相同的内核、代理、合成器及磁盘。TAWC 的两次计数分别为 `clients=4 toplevels=2 surfaces_shm=2 frames=55` 和 `clients=4 toplevels=2 surfaces_shm=2 frames=111`，均为 `xwayland_running=false x11_surfaces=0`。独立包 UID 下没有 Xwayland 进程，私有 `.X11-unix` 为空。其他应用的 Xwayland 继续运行。
- 交付包再次验证 Mousepad 输入、撤销、关闭，计数为 `clients=1 toplevels=1 surfaces_shm=1 frames=4`。Chromium 页面输入与 Electron 输入均可见，同时打开时采样为 `clients=4 toplevels=2 surfaces_shm=2 frames=43 xwayland_running=false x11_surfaces=0`。先关闭 Electron 再选中 Chromium，检查输入仍保留，正常关闭并关机。
- 关机时在「设置 → 硬件加速」切至「X11 兼容」，确认 xeyes、Chromium GPU 和 Electron GPU 入口出现，切回「原生 Wayland」后隐藏。保留原生模式，没有启动 Xwayland 测试应用。仅启动控制台和 Docker 时该 UID 下无 Waypipe、Xwayland 或 VirGL 进程。

### 离屏 GPU 和容器

- 核对平板安装的 `base.apk` 与独立包摘要一致。在独立临时磁盘运行 `UmlSessionTest`，开启 GPU、Vulkan、Turnip 三个测试参数。VirGL 返回 `virgl (Adreno (TM) 840) / OpenGL ES 3.2 Mesa 22.3.6`，三角形从红色变为绿色，背景保持蓝色。Android Vulkan 1.4.295 校验 256 个结果，客体 ICD 经系统驱动与 Mesa Turnip 各校验 1,024 个 SPIR-V 计算结果，厂商均为 `0x5143`。文件交换、只读重挂载和关机通过，`umlStage=verified`、`OK (1 test)`。
- 本次新临时盘通过内核、文件交换、DNS、Debian HTTPS、APT、Docker 服务启动。经 `scripts/test-uml-docker-relay.py` 的 Docker Hub 拉取阶段失败，构建机直连 Registry 也超时。确认本次 `adb reverse` 端口映射已清除。
- 持久盘初始未启动 Docker。`mobile-terminal-docker` 按需启动成功。Docker Hub 直连等待响应头超时，改从 `docker.m.daocloud.io/library/hello-world@sha256:5099b89d7666cc2186cad769ddc262ddc7c335b33f5fe79f9ffe50a01282b23e` 拉取并核对 ARM64 镜像 ID `sha256:eb84fdc6f2a3a064445bb2a2fbc89c515666c428d6c96b6ab68a4cd218819688`。运行输出 `Hello from Docker!`，添加本地 `hello-world:latest` 标签后 `docker run --rm --pull=never hello-world` 同样成功。正常关机再启动，确认服务最初未运行，按需启动后用 `--pull=never` 再次成功。未修改默认仓库。测试结束后正常关闭 UML，清理测试脚本与临时盘，独立包保留原生模式、新盘及本地镜像缓存。

### 验证范围

以 QEMU 用户态和测试文件检查了离线包摘要、可执行文件、升级备份硬链接和原子替换。未在用户的旧盘上更新 PID 1。本轮未重测完整 tawcroot、Android 模拟器、16 KiB 设备及其他 GPU。原生模式验证的是 Wayland 软件缓冲区显示，像素更新仍要经过两个内核。离屏计算或着色器测试均不代表 Wayland 已支持 Adreno 零拷贝、加速 WebGL 或 Vulkan 窗口。

## 0.3.0-beta5 · AHardwareBuffer 直显、Vulkan ICD 和 Turnip，2026-12-15

荣耀 MagicPad3 Pro 13.3，YLP-W00，SM8850P，Android 17 / API 37，ARM64，4 KiB 系统页，Adreno 840，PC 模式。无线 ADB 安装 `dev.warpterminal.mobile.beta.gpu5`，应用名 Mobile Terminal (GPU 5)，版本号 22。设备原有的 `beta`、`beta.preview` 和 `beta.gpuqa` 均在运行 UML，未覆盖它们的 APK 或磁盘。标准包只做构建和内容比对。未发 Release。

### 构建和主机测试

- 本轮在 WSL2 分阶段构建。复用上次的两个 UML 内核、Xwayland 和 Debian 基础盘，重新编译 TAWC 合成器、virglrenderer、客体 Mesa 前端、Vulkan ICD、Turnip 与 umnetx。Turnip 使用 NDK r29、Mesa 26.3.2 和 KGSL，验证归档签名。最终 APK 使用增量构建的渲染器和客体工具，重新安装离线包并压缩磁盘。`dpkg --audit`、ARM64 链接检查、`e2fsck -fn`、Gradle clean 构建、签名 v2 和 APK 校验通过。压缩磁盘 832,481,842 字节，SHA-256 为 `2d51d6352f01713e866a97c04d10786611e687f28277228d021f34593be98eea`。
- 标准 APK 899,496,257 字节，SHA-256 为 `3834b4292ec9bac1a4f5308bb77133fcad28304cb867e821102f7b1845c8f1bf`。独立包 899,496,273 字节，SHA-256 为 `f5df184776d71cd5503882bf83a3f03f63d038992dcb842f4b7bb7d15c588244`。已核对安装后的 `base.apk`。两个包的 65 个原生库及 UML 资产逐项 SHA-256 一致。
- `scripts/doctor` 和 `scripts/test-host` 通过。后者在私有挂载命名空间内使用 Xvfb，包含 18 项 JVM、2 项 Rust、UML 控制台和 Bash PTY、XCB 像素与回退、umnetx 数据和 FIN 及空闲 CPU 回归。`scripts/test-uml-vulkan` 用 Linux Vulkan 加载器、私有 ICD、独立服务进程和 Lavapipe 测试计算、离屏三角形、超长包、错误对象编号和截断数据。主机 GPU 结果为软件渲染。

### Vulkan 真机结果

等效 `bash scripts/test-device --uml --turnip` 的临时盘测试通过，`Time: 160.188`、`umlStage=verified`、`OK (1 test)`。测试中后台安装一度停止推进，调起该包主界面后继续。验证了文件交换、客体 `virgl (Adreno (TM) 840)` 的 EGL 双帧红绿三角形和蓝色背景、Android 的 Qualcomm 驱动身份、只读重挂载及正常关机。另在新建的 2 GiB 内存、16 GiB 持久盘打开「客体 Vulkan ICD」，分别运行 `vulkaninfo --summary`、`uml-vk-dispatch` 和交叉编译的独立图形程序。

| 路径 | 设备及接口 | 实际结果 |
| --- | --- | --- |
| 固定计算探针 | Android Vulkan 1.4.295，Adreno 840 | 256 个随机输入全部符合预期 |
| 客体 `--vulkan` | Vulkan 1.0.0，Adreno (TM) 840，`0x5143` | 客体提交 SPIR-V，1,024 项通过，离屏图形通过 |
| 客体 `--turnip` | Vulkan 1.0.0，Turnip Adreno (TM) 840，`0x5143` | 另一条独立连接，1,024 项通过，离屏图形通过 |

另在 Android shell 直接加载同一 Turnip 库，识别出一个物理设备，报告 Vulkan 1.4，计算通过。应用内的 Turnip 测试由独立渲染子进程在应用 UID 下执行，不依赖 shell 或 ADB 代理。两种客体后端都使用标准 Linux `libvulkan.so.1`。绘图测试创建 96×64 RGBA8 图像、渲染通道、顶点与片段着色器，绘制后显式复制到 staging buffer 并映射验证。中心像素的 32 位小端值为 `ff0000ff`，角落为 `ffff0000`。首次通过 Windows 管道传输的 ELF 摘要不符，改用 `adb push` 并核对摘要后，两种驱动均退出 0。`bash scripts/build-uml-vk-triangle` 生成的程序 SHA-256 为 `cb0f32769b3e95fdc6909aa7b357158a8cd85cb6e9bd702e4a03e950f8a90b8d`。

### 显示与传输

- 最终包在程序坞启动 VirGL，926×650 齿轮记录 `AHB=1680 XCB=0`。关机关闭直显后再启动，记录 `AHB=0 XCB=1440`。截图中的齿轮颜色、方向一致。测试后恢复直显。独立「Adreno GLES」窗口报告「Adreno 检测通过」和 `Qualcomm · Adreno (TM) 840`。
- Chromium GPU 和 Electron GPU 均显示 `WebGL OK` 和 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`。WebGL 1、2 的右半幅像素依次为 `[0,0,255,255]`、`[0,255,0,255]`。延迟截图仍正常，Electron 45.7.0 另报告 GPU compositing、rasterization enabled。两个窗口分别使用窗口菜单关闭。两者走 ANGLE GLES，未启用浏览器 Vulkan。
- 在合入 Vulkan 前的同版 AHB 测试包上，复用 Beta4 的客体 Mesa 和 `uml-gpu-bench`，同一设备同一窗口每组运行 17 秒，以下是 `vec0` 双向增量和三次约 5 秒提交速度的中位数。窗口初次缩放时 300×300 有 `status=5`，稳定后 926×650 为 `status=0`。计数器包含其他网络流量。

| 程序 | 客体回传字节 | AHB 宿主呈现字节 | 降幅 | 客体回传 FPS | AHB FPS |
| --- | ---: | ---: | ---: | ---: | ---: |
| GLX `glxgears` | 983,980,894 | 4,269,047 | 99.57% | 10.840 | 59.990 |
| GLES `es2gears_x11` | 819,138,514 | 2,352,227 | 99.71% | 9.274 | 60.000 |

这里比较的是客体回传与 AHB 直显。Beta4 的 XCB 路径已能避免双向像素回传，提交速度高于本次等待合成确认的直显路径。直显以减少宿主 CPU 整帧回读为目标，约每 4 秒收到 240 次合成确认。以上数字不衡量显示面板帧率、浏览器性能、功耗或端到端延迟。未对驱动内部拷贝做追踪。局部更新、显式读取、无法匹配的窗口或纹理仍可能触发回读。

### Docker 和测试边界

新盘启动后 Docker 未运行。客体 HTTPS 访问 Debian 正常，`mobile-terminal-docker` 按需启动成功。Docker Hub 直连等待响应头超时。按 [Docker 官方 ARM64 清单](https://github.com/docker-library/repo-info/blob/master/repos/hello-world/remote/latest.md) 的摘要，从 `docker.m.daocloud.io/library/hello-world@sha256:5099b89d7666cc2186cad769ddc262ddc7c335b33f5fe79f9ffe50a01282b23e` 拉取，镜像 ID 为 `sha256:eb84fdc6f2a3a064445bb2a2fbc89c515666c428d6c96b6ab68a4cd218819688`，运行输出 `Hello from Docker!`。关机重启后 Docker 仍按需启动，给该 ID 添加本地 `hello-world:latest` 标签，`docker run --rm --pull=never hello-world` 再次成功。未更改默认镜像源，未使用 ADB 端口转发。独立包已正常关机，仅该包保留本轮新盘、Docker 缓存和已启用的 ICD 选项。新安装默认关闭 ICD。

本轮未复测 APT、完整 tawcroot、Android 模拟器、16 KiB 设备或其他 GPU。尚未验证复杂多窗口重绘、长时间负载、并行队列和 Vulkan 一致性。当前 ICD 不提供 WSI、交换链或跨内核共享显存。详细约束见 [UML 运行说明](uml-runtime.md#vulkan-和-turnip-的范围)。

## 0.3.0-beta4 · UML 宿主呈现和 WebGL，2026-12-15

荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 / API 37，ARM64，4 KiB 系统页，Adreno 840，PC 模式）。独立调试包 `dev.warpterminal.mobile.beta.gpuqa`（版本 21，Mobile Terminal (GPU)）经 USB ADB 覆盖本轮实验包。设备上已有 `beta` 和 `beta.preview` 在运行 UML，本轮没有覆盖这两个包或使用它们的磁盘。标准 beta4 包完成构建和比对，未安装到平板。未发 Release。

### 构建与主机测试

- WSL2 分阶段复用已构建的 4/16 KiB UML 内核、TAWC Xwayland 和 Debian 基础模板。重编 umnetx、控制台、NDK r29 的 libepoxy/virglrenderer 和 Linux ARM64 Mesa 22.3.6 的 GLX 与 EGL/GLES 前端。图形补丁在上一版源码上用 `patch --fuzz=0` 验证。`dpkg --audit`、动态库检查、`e2fsck -fn`、两个变体的 Gradle clean、单元测试、APK v2 签名和打包校验通过。压缩盘 819,576,581 字节，SHA-256 为 `0a4ce6081a24e804f4aeb53cf888e8c6fedc27975d11f2a7faa1d51f09c06beb`。
- 标准包 883,314,725 字节，SHA-256 为 `ef90973240538e35647fb5923f76311197a1ed3e9c986ca66c89bbad6e2917fa`。独立 GPU 包 883,314,741 字节，SHA-256 为 `8bec7700714ab12d02cd0a675ceafc9f6b13faa95644129e6ffca90008b8e378`。已核实设备上的 `base.apk` 摘要。两个 APK 的所有 UML 资产和所有原生库逐项比对 SHA-256 一致。
- `scripts/doctor` 通过。`scripts/test-host` 通过 18 项 JVM、2 项 Rust 测试、两种 PTY 测试及 umnetx 的 X11/VirGL 数据、FIN 和空闲 CPU 回归。WSLg 的 X11 目录只读，另在私有挂载命名空间运行该套件。`test-uml-present.py` 用模拟的 vtest 资源向真实 Xvfb 发送两帧，验证 24/32 位像素、跨块行顺序、单行尾块、未协商、长度错误、尺寸和格式不符、资源不存在和 drawable 已释放。此项无真实 GPU。

### 设备测试

- 等效 `--uml --vulkan` 的独立临时盘测试用时 61.259 秒，`OK (1 test)`。客体报告 `virgl (Adreno (TM) 840) / OpenGL ES 3.2 Mesa 22.3.6`，宿主报告 `Qualcomm / Adreno (TM) 840`。两帧三角形像素从红变绿，背景均为蓝色。宿主 Android Vulkan 1.4.295 的固定计算由客体逐项复核，256 项全部一致。同时验证了文件交换、只读重挂载和 UML 内核退出码 0。图形测试不使用 ADB 转发。
- 在独立包保留的本轮 Beta3 测试盘上，旧版工具可启动齿轮。按[离线升级说明](uml-runtime.md#旧磁盘安装)校验并安装 `virgl-guest.tar`，不替换 PID 1。`uml-gpu --check` 报告 OpenGL 2.1、OpenGL ES 3.2 和 Adreno 840。两帧着色器和 `uml-gpu --vulkan-check` 通过。
- 在该测试盘的 `/tmp` 解包 Debian ARM64 的 `libvulkan1` 1.3.239、`vulkan-tools` 1.3.239 和 `mesa-vulkan-drivers` 22.3.6，使用 `VK_DRIVER_FILES` 分别指定 `freedreno_icd.aarch64.json` 和 `lvp_icd.aarch64.json` 运行 `vulkaninfo --summary`。Turnip 在 `vkEnumeratePhysicalDevices` 报 `ERROR_INITIALIZATION_FAILED`，Lavapipe 只枚举出 `PHYSICAL_DEVICE_TYPE_CPU`、`llvmpipe (LLVM 15.0.6, 128 bits)`。同一设备 Android 有 KGSL、DRM 和系统 `vulkan.adreno.so`，UML 无 `/dev/kgsl*` 或 `/dev/dri/*`。两个 UML 内核都未启用 `CONFIG_VIRTIO_UML`。未将这些诊断用 ICD 打进离线镜像。
- 等效 `--uml --docker-via-adb` 的另一块临时盘用时 284.744 秒，`OK (1 test)`。验证 DNS、Debian HTTPS、APT 更新、按需启动 Docker、拉取并运行 `hello-world`、收到 `Hello from Docker!` 和正常关机。Docker Hub 通过受限的临时 ADB CONNECT 转发，TLS 由客体验证，随后移除转发。未复测设备直连 Docker Hub。

### 同机传输对照

独立测试包从 APK 解压全新持久盘，点击「VirGL 加速」并正常关闭自动打开的齿轮后运行 `uml-gpu-bench`。保持同一套 Mesa、设备和窗口布局，先 `guest` 后 `host`，每组 17 秒。切换只改变完整帧呈现方式。窗口初始 300×300 时记录 `fallback ... status=5`，调整为 926×650 后均记录 `host ... status=0`。记录 `vec0` 收发增量之和及每组 3 次约 5 秒采样的中位数。

| 客户端 | 客体回读双向字节 | 宿主呈现双向字节 | 流量降幅 | 客体回读 FPS | 宿主呈现 FPS | 提交速率比 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| GLX `glxgears` | 1,225,315,393 | 11,510,049 | 99.06% | 13.349 | 186.060 | 13.94× |
| GLES `es2gears_x11` | 1,099,786,877 | 4,839,829 | 99.56% | 12.260 | 160.975 | 13.13× |

缩放到 1110×776 的两帧窗口截图中，任一 RGB 通道变化超过 25 的像素分别为 105,005 和 105,044。齿轮有实际动画。FPS 衡量程序提交吞吐量，不能代表屏幕刷新率、浏览器帧率或游戏性能。网卡计数会包含其他客体流量。宿主仍有 GPU 回读、XCB 上传和同步开销，显式读取像素以及局部更新仍走原路径。

### Chromium 和 Electron

- 适配时普通 ANGLE `gles` 无法生成配置。切到 `gles-egl` 后，关闭 GPU 合成可以通过 WebGL 双帧，开启整窗合成时 Chromium 曾丢失上下文，Electron 报找不到 EGL 配置并退回软件合成。Xwayland 提供 24 位及 32 位 TrueColor visual，专用 Mesa EGL 把 RGBA8 映射到 32 位 visual 后恢复硬件合成。最终启动器保留渲染进程沙箱，未使用 `--ignore-gpu-blocklist`。
- 新盘从「Chromium GPU」启动 Chromium 156.0.8078.149，本地测试页的 WebGL 1/2 都报告 `ANGLE (Mesa/X.org, virgl (Adreno (TM) 840), OpenGL ES 3.2)`，两帧右侧像素分别为 `[0,0,255,255]` 和 `[0,255,0,255]`。延迟检查仍显示 `WebGL OK`。`chrome://gpu` 显示 Canvas、Compositing、Rasterization 和 WebGL 硬件加速，Vulkan 禁用，视频编解码为软件。随后导航到 `https://deb.debian.org/debian/`，确认地址和正文均更新。
- 「Electron GPU」打开 Electron 45.7.0，`app.getGPUFeatureStatus()` 显示 `GPU compositing enabled`、`rasterization enabled`。WebGL 1、2 的渲染器和两帧 RGBA 与 Chromium 一致。两个客户端在首次截图 24 秒后复查仍显示 `WebGL OK`。另外分别采集 6 帧，两块画布右半幅均出现蓝色和绿色。应用显式读回与屏幕动态显示两项都通过。
- 从窗口菜单关闭两个客户端后，`vec0` RX/TX 错误与丢包均为 0，客体无残留的 Chromium、Electron 或齿轮进程。正常关机并检查渲染器退出后，直接点「Chromium GPU」冷启动，UML、VirGL 和 Xwayland 自动启动并再次通过 WebGL 1/2。

本次仅在以上 4 KiB 页真机验证。未运行 Android 模拟器、16 KiB 页设备、其他 GPU、完整 tawcroot 回归或长时间负载测试。默认软件入口保留，硬件结果限于专用启动器与上述应用。未验收任意 Electron 应用、WebGPU 工作负载或视频硬解。Android Vulkan 是独立固定计算测试，尚无通用客体 Vulkan ICD 或 Turnip 直通。

## 0.3.0-beta3 · UML 客体 VirGL，2026-12-15

设备为荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 / API 37，ARM64，4 KiB 页，Adreno 840）。原 `dev.warpterminal.mobile.beta` 正在运行 UML，保留其进程和磁盘。本次通过 USB ADB 安装并测试 `dev.warpterminal.mobile.beta.preview`（版本 20），使用独立应用目录。普通 `beta` 包完成构建和包内校验，未覆盖安装。未发布 Release。

### 修复与对照

- 先在 WSL2 运行 ARM64 Debian 客户端，用 Xvfb 和临时 ADB 数据流连接平板 GPU。原版 `glxinfo` 能显示 `virgl (Adreno (TM) 840)`，实际着色器链接却报 `Output fsout_c1 location or component exceeds max allowed`。在真机 UML 也复现了读回失败。按实际颜色附件数生成片元广播输出后，原程序成功读回两帧。最终 APK 的 GPU 流量全部在平板本地传输。
- Android 实际窗口中，`es2_info` 和 `es2gears_x11` 可直接使用 Debian 的 EGL/GLES，系统 GLX 加载器因 TAWC 不提供 GLX visual 而失败。编译了独立 Mesa 22.3.6 Xlib 前端，修复核心上下文探测和 Xlib 交换缓冲时的两个崩溃。在相同 Xwayland 会话，软件对照组报告 `softpipe`，通过启动器则报告 `virgl (Adreno (TM) 840)`。
- Xwayland 声明支持 MIT-SHM，但跨内核使用时连接断开。VirGL 在 `XLIB_NO_SHM=true` 下持续运行，320×320 的 `glxgears` 共记录 9 组约 5 秒的输出，范围 10.667 至 11.880 FPS。此数据来自适配阶段的测试窗口，包含像素回读和 X11 传输成本。未用作 GPU 原生性能基准。
- 在修复窗口关闭前，用新建的预览测试盘演练手动升级。复制当时的随包 `virgl-guest.tar` 到私有控制目录，客体校验摘要并安装。`uml-gpu --check`、`glxinfo -B` 和 `es2_info` 通过。该盘已有早期 VirGL 工具，未对用户的原 Beta2 盘执行升级。
- Debian 自带的 `glxgears` 和 `es2gears_x11` 没有注册 `WM_DELETE_WINDOW`。用 TAWC 窗口菜单关闭时，前者对已销毁的窗口调用 `X_PutImage`，报 `BadDrawable` 并退出 1。后者在窗口消失后继续运行到测试超时。为启动器单独编译了带关闭事件处理的两个示例，保留 Debian 程序。修补后复测两个程序均退出 0。控制台对异常退出显示退出码。

### 最终包真机结果

- 通过 USB ADB 复核已安装预览版 `base.apk` 的 SHA-256 与构建产物相同。预览版与标准版的镜像、校验文件和客体工具包逐项比对 SHA-256 一致。两个 `UmlSessionTest` 分别使用全新临时盘。运行参数与 `scripts/test-device` 对应选项相同，安装和仪器测试分步执行。
- `--uml --gpu` 耗时 71.434 秒，`OK (1 test)`。客体 `virgl (Adreno (TM) 840) / OpenGL ES 3.2 Mesa 22.3.6`，宿主 `Qualcomm / Adreno (TM) 840`。两帧三角形像素分别为 `(255,0,0)` 和 `(0,255,0)`，背景均为 `(0,0,255)`。通过文件回读、根盘只读重挂载和内核退出码 0 检查。此项离线运行，没有使用 ADB 数据转发。
- `--uml --docker-via-adb` 耗时 114.721 秒，`OK (1 test)`。文件、DNS、Debian HTTPS、APT、容器服务、拉取、运行、`Hello from Docker!`、正常关机和宿主文件回读均通过。Docker Hub 使用临时 ADB 转发，TLS 由客体校验。撤掉转发后从持久盘直连仓库和认证站点，均在 9 秒后超时。**本次未通过设备直连 Docker Hub 验收**。转发只用于临时盘，持久盘没有预拉取镜像。
- 用预览包初始化独立 16 GiB 持久盘，程序坞点「VirGL 加速」后自动检测并显示彩色齿轮。设置页报告 `Qualcomm / Adreno (TM) 840`。关闭后在控制台重新运行两种齿轮程序，`glxgears` 的四组采样为 10.481 至 16.085 FPS，`es2gears_x11` 为 10.344 至 13.831 FPS，每组约 5 秒。两者均从窗口菜单关闭，退出码 0，独立渲染子进程退出。
- 通过 `uml-gpu /usr/bin/es2tri -info` 和 `uml-gpu /usr/bin/glxheads` 运行 Debian 原版二进制。两者都报告 `virgl (Adreno (TM) 840)`，分别为 OpenGL ES 3.2 和桌面 OpenGL 2.1。方向键可旋转彩色三角形，GLX 绿色三角形持续旋转。两者按 Esc 退出，退出码 0。在缩放后的截图中取相同的 980×650 区域，任一 RGB 通道变化超过 25 的像素分别有 48,269 和 150,349 个。
- `vec0` 在密集传输期间出现一次 `Budget exhausted after napi rescheduled` 内核警告。完成图形和网络测试后核对 `ip -s link show vec0`，收发两侧错误数与丢包数均为 0。仍需评估高负载时的调度和传输开销。
- 同一会话从程序坞运行 Electron 45.7.0 和 Chromium 156.0.8078.149。输入英文和数字，再打开 `https://deb.debian.org/debian/`，点击 `dists/` 后地址、标题和内容均更新。关闭 Chromium 后切回 Electron，输入仍保留。两个窗口正常关闭。二者仍使用软件合成。独立「Adreno GLES」示例的 GL 三色与 Android 表面回读同时通过。
- 关闭图形窗口后预览版的服务仍在前台。执行 `exit` 后 UML 内核、VirGL 监听器、子进程及私有套接字均已退出或移除。重新启动同一持久盘时 Docker 和 VirGL 默认关闭，`uml-gpu --check` 提示先启用。启用后在相同 X11 显示和 Xlib 版 libGL 上对照，`GALLIUM_DRIVER=softpipe` 报告 `softpipe`，`uml-gpu glxinfo -B` 报告 `virgl (Adreno (TM) 840)`。再次正常关机后仅保留预览版新盘，实占约 1.9 GiB。原 Beta2 的 UML 进程仍在运行。ADB 正向与反向转发列表均为空。

### 构建与边界

- WSL2 x86_64 分阶段构建，复用 0.2.15 原生依赖、前一版两个 UML 内核和 Debian 基础模板。用 NDK r29 编译 libepoxy 与 virglrenderer，重编 umnetx 和控制台。交叉编译 Linux ARM64 的 Mesa Xlib、窗口示例与 EGL 探针。客体 `dpkg --audit`、动态链接依赖和 `e2fsck -fn` 检查通过。压缩磁盘 814,597,638 字节，SHA-256 为 `927bdbe68d2d4352b789638d782b6f30471c6fa723af29a9eff4b824e2b7ae48`。
- 两个调试 APK 均通过 Gradle clean 构建、v2 签名、七个 UML 可执行程序及随包工具校验。标准包 875,001,993 字节，SHA-256 为 `8866e9da3e0d057e6160ccefb4ede01a39561bb8340d20a8a8db81490c179ed5`。独立预览包 875,002,009 字节，SHA-256 为 `ebe6c4e95f63888f4305dd0e0929866b6fe7d2a89b26b9efa1370b8bc8676712`。
- `scripts/test-host` 通过 18 个 JVM、2 个 Rust 测试及两种 PTY 回归。另通过 8 项脚本语法和 7 项命令行边界检查。私有 X11 和 VirGL 两条 BESS 路由都交付了数据与 FIN，半关闭后 0.8 秒窗口的 CPU 时间均为 0.00 秒。
- GPU 真机验证限于本机 Mesa GLX、EGL 和 GLES。本轮未使用 Android 模拟器。没有向客体直接暴露高通 KGSL 或 Vulkan，未覆盖 16 KiB 页设备、其他 GPU、复杂多目标渲染、Chromium/Electron GPU 合成或完整 tawcroot 回归。独立 Android GLES 示例与客体程序的结果分开记录。

## 0.3.0-beta2 · 荣耀 MagicPad3 Pro 13.3，2026-12-15

本轮通过 USB ADB 在 YLP-W00（SM8850P、ARM64、Android 17 / API 37、4 KiB 页、SELinux Enforcing、PC 模式）安装 `dev.warpterminal.mobile.beta`，从版本 18 覆盖安装到 19。测试使用独立的 beta 数据目录，保留原有正式版和预览版数据。没有发布 Release。

### 真机仪器测试

`bash scripts/test-device --uml --docker-via-adb` 使用全新临时盘，耗时 107.333 秒，结果 `OK (1 test)`。依次收到 `install`、`boot`、`exchange`、`kernel`、`files`、`dns`、`https`、`apt`、`daemon`、`pull`、`run`、`container-output`、`shutdown`、`verified`。通过条件包括容器实际输出 `Hello from Docker!`、根盘打印 `Root remounted read-only.`、进程退出码 0 和宿主回读到客体复制的文件。

平板和 UML 客体直连 `registry-1.docker.io` 超时，认证端点也超时。构建机访问仓库 API 返回预期的 HTTP 401。本次通过 `adb reverse` 临时转发 Docker Hub HTTPS，Docker 保持 TLS 校验。Debian HTTPS 与 APT 直连。测试结束复查 `adb reverse --list` 为空。**设备网络直连 Docker Hub 仍未通过**，转发测试只证明该路径下能够从仓库拉取并运行容器。

### 持久盘和真机界面

以下结果来自独立的持久盘与 ADB 驱动的实际界面操作。图形交互单独验证。

| 项目 | 实测结果 |
|---|---|
| 启动 | 选择 UML 和默认 2 GiB，冷启动保留选择。内核 `7.2.0-rc4-g32e5e10b81d8-dirty` 以 `SECCOMP` 模式启动，PID 1 为 `umarm-init`，`MemTotal` 为 2,052,012 kB。16 GiB 稀疏 ext4 实占约 1.9 GiB。 |
| 文件与网络 | hostfs 双向回读通过。修复 devtmpfs 的描述符链接后，`cat <(printf fd-ok)` 成功。Debian HTTPS 返回 200，APT 获取 15.6 MB，退出码 0。 |
| Docker | 使用临时转发拉取 `hello-world:latest`，摘要 `sha256:8c1bdbe92e92a6c632bd8ece95b3547a40c7607df1e44fd91f649a030a4abdd1`。撤掉转发，关机再启动，未请求时无 Docker 套接字。点击程序坞的 Docker 后，Docker 20.10.24+dfsg1 arm64 使用 overlay2 和 cgroup v2。`docker run --rm --pull=never hello-world` 输出 `Hello from Docker!` 并返回 0。 |
| 会话 | 隐藏最后一个窗口后服务保持前台，系统报告 `isForeground=true`。重连 Bash 后 `docker ps` 正常。运行时禁用内存调整，设置中正常关闭 UML 后恢复可调。 |
| Chromium 156 | 通过 TAWC Xwayland 打开 `https://deb.debian.org/debian/`，核实标题、正文、目录链接。点击 `dists/` 后跳转到对应目录，内容更新。 |
| Electron 45.7.0 | 显示 arm64 和中文提示。输入英文和数字，切换到 Chromium 再切回后文字保留。两个应用均可通过「关闭图形应用」正常关闭，使用软件合成并保留渲染进程沙箱。 |
| 独立 EGL/GLES | UML 请求 Android 绘制三色画面，宿主报告 Qualcomm Adreno (TM) 840、驱动 0842.53。`glReadPixels` 与 `PixelCopy` 的 RGB 校验均通过，结果回到 UML 控制台。此项仅覆盖独立示例，未提供通用客体 GPU 驱动。 |

### 测试盘恢复与关机复查

本轮在新建的 beta1 测试盘运行期间手动替换了 `/umarm-init`，PID 1 仍持有旧 inode，正常关机时根盘无法只读重挂载。停止服务、同步数据并在客体内紧急只读重挂载后关机。保留原盘备份，在离线副本上用 `e2fsck` 修复孤立 inode 165，复查通过后以稀疏文件写回。比对完整 SHA-256 一致后启用该副本。Beta2 冷启动未见 ext4 错误，容器缓存及图形功能正常。通过设置正常关机后，在最终磁盘的另一份离线副本上运行 `e2fsck -fn`，五阶段均通过，`dumpe2fs` 报告 `clean`。常规 APK 更新保留已有盘，未加入自动替换客体脚本的逻辑。

### 主机回归和构建产物

- `bash scripts/test-host` 通过 2 个 Rust 测试、Bash 与 UML PTY 回归、umnetx 回归和 18 个 JVM 单元测试。原 umnetx 在 X11 连接收到 EOF 后持续轮询，主机复现时 0.8 秒消耗 0.78 秒 CPU。修复后数据和 FIN 正常交付，同一测试显示 0.00 秒 CPU。真机关闭窗口后进程进入休眠，3 秒内 CPU 时间无整秒增长。另验临时转发拒绝非白名单域名、非 443 端口和普通 HTTP 请求。
- 共享 Gradle 缓存时，另一套 WSL 的守护进程无法切换到当前工程目录。主机和设备测试脚本均使用 `--no-daemon`，追加 `:app:testDebugUnitTest --rerun` 复查，18 项均通过。模拟 ADB 启动失败时，转发脚本也会移除本次分配的端口。
- WSL2 分阶段构建，复用 0.2.15 原生依赖缓存及上一轮两种页大小的 UML 内核与 stub。重新编译 umnetx 和控制台，更新离线磁盘模板，执行 Gradle clean 构建。压缩镜像 803,769,973 字节，SHA-256 为 `dac17c990309db66c4ec7855740cbaef2f1f3671b93a34e84211c6db2661724f`。
- 调试 APK 858,927,220 字节，v2 签名校验通过。Windows、WSL2 和平板已安装的 `base.apk` SHA-256 均为 `5bd41571bbbf32d262434b029fc64ea3910ae9b7c86628ccc16efce683bda1ed`。
- 本轮没有重跑模拟器或 tawcroot 全量回归。16 KiB 页真机、两环境完整往返切换、系统文件选择器双向交换及其他内存预设仍待验证。

## 0.3.0-beta1 · ARM64 UML，2026-12-15

从 `v0.2.15` 的 `5291821abeb7287fea67279cef3cdc858ae2a643` 创建 `beta`。使用独立包 `dev.warpterminal.mobile.beta`，版本号 18。未发布 Release。下列结果只适用于标明的测试环境。

### 构建主机

- Windows + WSL2 Debian 13 x86_64，JDK 21、Gradle 8.12、Android SDK 36、UML NDK r29。复用了隔离构建副本中的 v0.2.15 tawcroot、Warp 和 TAWC 原生构建缓存。分阶段构建 UML、镜像和 Android 应用，未在空缓存执行整条 `build-debug`。
- 实际编译 4 KiB 和 16 KiB 两种 Linux 7.2.0-rc4 内核、对应 stub、umnetx 及 UML PTY。六个程序均为静态 AArch64 ELF，所有 LOAD 段至少按 16 KiB 对齐。用 `scripts/verify-uml-apk.py` 校验 APK 内文件与编译结果一致。Android 资源合并会自动解开 `.gz`，镜像改以 `.imgz` 保存，clean 构建避免增量打包保留旧镜像空洞。
- 通过 QEMU user-mode 在 ARM64 chroot 中离线安装锁定的 189 个 Debian 包和 Electron 45.7.0。`dpkg --audit` 无输出，四个图形入口的动态链接依赖检查与 `e2fsck -fn` 通过。镜像解压后 17,179,869,184 字节，包内 803,776,341 字节。镜像 SHA-256 为 `833c428dd7c89934f1ceccfdd070647add7c3596826689774ca10219bddcb825`。
- `scripts/test-host` 通过 2 个 Rust 协议测试、原 Bash PTY 回归、UML PTY 分片输入与 256 KiB 双向读写及尺寸测试、18 个 JVM 单元测试。磁盘测试覆盖稀疏写入、超长数据、摘要失败、取消清理与重试。另用 192 MiB JVM 堆运行本次编译的 `UmlDiskImage.inflate`，直接从最终 APK 解出 16 GiB 磁盘，WSL 实际分配约 1.9 GiB。`e2fsck -fn` 通过，`cmp` 与打包前的原始 ext4 逐字节一致。
- Gradle `:app:clean :app:testDebugUnitTest :app:assembleDebug :app:assembleDebugAndroidTest` 成功。调试 APK 858,933,580 字节，APK v2 签名和 Windows 侧 SHA-256 复核通过。APK SHA-256 为 `7ab275437b9d895b2a378fe5417eed87d028b52b7ff35d81a26a8421c2cbb269`。测试 APK 编译成功。

### ARM64 系统模拟

在 QEMU 系统模拟的 ARM64 Linux 6.12.121 上运行 NDK 编译的 4 KiB Bionic UML 和 PTY，使用单独的可写磁盘副本。QEMU 仅用于主机测试。Android APK 直接运行 UML。分阶段测试使用了不同的磁盘副本。图形测试使用 Xvfb，外层通过 Unix 套接字转发显示流量。未把整个 APK 安装到 Android 模拟器。

| 验收项 | 观察记录 |
|---|---|
| 内核与存储 | `seccomp=auto` 进入 SECCOMP，`uname -r` 为 `7.2.0-rc4-g32e5e10b81d8`，打入本地 PC 补丁后版本追加 `-dirty`，PID 1 为 `umarm-init`。默认 2 GiB 时 `MemTotal` 为 2,052,012 kB，根盘显示 16G。两次开机之间保留文件。 |
| 文件通道 | 分开挂载 `exchange` 与 `control`。外层读到客体写入的 `shared`，客体读到宿主写入的 `import`。宿主在启动后创建请求文件可触发 Docker。 |
| 网络 | `vec0` 地址与路由正确。DNS、Debian HTTPS 200、`apt-get -o APT::Update::Error-Mode=any update` 通过，APT 获取 15.6 MB，退出码 0。 |
| Docker | 初次由 dockerd 拉起 containerd 超时。改为先启动 containerd，再启动 dockerd，使用 overlay2 和默认桥。全新拉取 `hello-world:latest`，清单摘要 `sha256:8c1bdbe92e92a6c632bd8ece95b3547a40c7607df1e44fd91f649a030a4abdd1`。`docker run --rm hello-world` 输出 `Hello from Docker!` 且退出码 0。新内核复测有一次 registry TLS 握手超时，重试后拉取和运行通过。 |
| 关机 | 早期版本在 Electron 退出期间曾遇到根盘忙，UML 仍返回 0。修改后必须只读重挂载成功才发起关机。复测中保持 `/var/tmp/hold` 的可写文件描述符 110 秒，确认重试耗尽后回到原控制台，控制目录仍可启动 xeyes。占用释放后再次关机，内核确认 `ubda` 挂为 `ro`，打印 `Root remounted read-only.`，UML 退出码 0。 |
| ARM64 信号 | 修复 `KSTK_EIP` 读取的寄存器后，`scripts/test-uml-sigsys.c` 在不同客体中均返回 0 并输出 `SIGSYS user PC matches`。默认沙箱下未再出现 Chromium 对 SIGSYS 用户 PC 的一致性报错。 |
| X11 | 客体 X11 经 BESS 和补丁后的 umnetx 转至外层私有 Unix 套接字。测试转发到 Xvfb，禁用 MIT-SHM。xeyes 创建 150×100 窗口，Mousepad 创建 640×480 窗口并在输入后显示修改标记。 |
| Electron | 首轮观察到 `io_uring_mmap` 页映射错误，关闭 `CONFIG_IO_URING` 后未复现。独立 GPU 子进程因 SIGSYS 退出，改为进程内软件合成。760×520 示例窗口读到 352,965 个预期背景色 `#182330` 像素。键盘输入后黑色像素从 245 增至 906，背景色数量保持一致。用 `req-electron` 复测时，清空输入框后黑色像素为 0，再输入 `Electron42` 后为 404。 |
| Chromium 本地页面 | 156.0.8078.149 在普通 QEMU 时钟下曾出现 `Terminating current process after 15 seconds with no connection` 和网络服务重启。使用 `--ipc-connection-timeout=300` 后，1050×880 窗口出现 824,917 个预期的 `#182330` 像素，输入 `beta42` 后页面把标题从 `UMLWeb` 改成 `input-beta42`。独立的 QEMU 指令时钟对照组（`-icount shift=1,align=off,sleep=on`）用原超时也通过相同页面和输入测试。两组均保留 Chromium 沙箱。 |
| Chromium 外部网页 | 指令时钟组用现有 Chromium 会话打开 `https://example.com/`，标题变为 `Example Domain - Chromium`。XGetImage 确认原页面的 `#182330` 背景消失。去掉顶部 130 行后的内容区域读到 742,119 个 `#eeeeee` 像素和 804 个黑色像素。使用最终 APK 解压出的磁盘和 `--ipc-connection-timeout=300` 直接加载 `https://deb.debian.org/debian/`（外层 `-icount shift=2,align=off,sleep=on`），标题为 `Index of /debian - Chromium`，内容区读到 7,982 个黑色像素和 3,723 个蓝色 `#0000ee` 链接像素。单核 CPU 模拟加载和绘制需要数分钟，不能据此推断真机性能。 |

最后一次使用打包模板的全新磁盘副本运行 `mobile-terminal-verify`，按顺序观察到 ARM64 信号回归通过、APT 获取 15.6 MB、Docker 守护进程就绪、`Downloaded newer image for hello-world:latest`、`Hello from Docker!` 和单独一行 `UML-TEST-OK`。回读 `/host/guest` 得到 `exchange`。正常关机前打印 `Root remounted read-only.`，UML 退出码为 0。`scripts/test-device --uml` 同样要求观察到容器输出和根盘只读重挂载。显式指定 UML 时，设备不符合要求会报错。

### ARM64 Android 真机

beta1 构建当天的首次检查中，Windows 与 WSL 的 `adb devices` 均无授权设备，`scripts/test-device --uml` 在设备检测处停止。后续真机结果及待验证项见上方 beta2 记录。下方 v0.2.15 的设备结果不计入 beta。

## v0.2.15 程序坞、设置与图形窗口

2026-12-14，荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17、ARM64、Adreno 840）通过 USB ADB 验收。使用并存测试包 `dev.warpterminal.mobile.preview` 从 0.2.13 覆盖升级到 0.2.15。本次通过 11 项仪器测试，涵盖 Debian、Bash、输入、文件交换、图标、GPU 回退和 Wayland/X11 双指手势。

| 真机场景 | 观察结果 |
|---|---|
| 升级与首页 | 升级前后 `.bashrc`、外观配置和快捷方式配置的 SHA-256 一致。冷启动进入程序坞，能打开 Bash 和 Vim。「＋」直接返回程序坞，输入 `xe` 找到 xeyes。 |
| PC 模式与外观 | 窗口缩窄时网格由 8 列改为 3 列，双栏设置切换为逐级页面。切换纸白、薄荷、海蓝和调整透明度可即时预览。 |
| 图形窗口 | xeyes 支持拖动悬浮按钮、贴边、隐藏、恢复、移出和收回。独立窗口能唤起程序坞。与 Mousepad 同时运行时，缩放后 Mousepad 表面从 2430 × 1705 调整为 1670 × 1389。用平板软键盘提交「你好」后取消关闭，切换会话后仍保留草稿。 |
| Electron | OpenCode Desktop 显示会话页。ChatGPT 能记住启动选择，恢复询问后再次弹出确认框。启动时遇到窗口首帧超时，原因待确认。 |
| Chromium | `chrome://gpu` 显示页面合成和 WebGL 硬件加速。检测结果为原生 Wayland，测试页显示 ANGLE / Adreno 840，WebGL 1 和 2 均读回 `[[0,0,255,255],[0,255,0,255]]`。 |

平板的 PATH 中缺少 `opencode`，终端入口最初返回 127。确认桌面版自带的 `/opt/OpenCode/resources/opencode-cli --version` 返回 2.4.2，随后加入启动回退。最终 APK 的回退入口、正式包覆盖安装、分屏、旋转、桌面快捷方式重开和飞行模式冷启动仍待复测。本轮未使用模拟器。

主机通过 `./scripts/test-host` 的 2 项 Rust 协议测试、Bash PTY 回归和 14 项 Android JVM 用例。正式包名 `dev.warpterminal.mobile`，版本 0.2.15（17），ARM64 调试 APK 的 v2 签名通过校验，证书和 87 项原生库及资源与 v0.2.14 一致。SHA-256 为 `be0b5d2771626c433b622db82fb2f6455d8463b9bc58b437bf568fd620752d53`。

## v0.2.14 发布包

2026-11-28，正式包名 `dev.warpterminal.mobile` 的 ARM64 调试 APK 已重新构建，`versionName=0.2.14`、`versionCode=16`、最低 Android 10。APK 的 SHA-256 为 `058080e6cce0c164a2906606d983ac3329eb8dcce3cd82445d5d16a6acb9850f`。APK v2 签名验证通过，签名证书与 GitHub 上的 v0.2.13 相同。

本次构建通过全部 12 项 Android JVM 测试。包内 87 个资源及原生库文件与此前验证 Electron 和手势的构建逐项一致。下节记录了该功能版本并存测试包的 11 项荣耀平板仪器测试。发布时平板未连接，版本号递增后的 APK 未单独进行真机覆盖安装。

## Electron 通用兼容启动与图形触控手势

2026-11-28，荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）并存测试包。平板安装的 ChatGPT 桌面入口使用 `Exec=chatgpt %U`，经 `/usr/bin/chatgpt` 符号链接进入包装脚本，再执行同目录的 ChatGPT。直接从 Debian 启动时报 `No usable sandbox!`。兼容模式保留该包装脚本，经用户确认后添加 Electron 启动参数，在 Wayland 下使用软件渲染。

从「＋ 新标签 → 图形应用」确认启动 ChatGPT（Debian 包版本 `26.1120.50957`）后，图形标签显示 **Sign in to ChatGPT**。随后从相同入口打开 OpenCode（`2.4.2`），进入其会话页。再次选择同一应用会回到已有窗口。ChatGPT 验收截至登录页，未提交账号、消息或模型请求。

主机的 Android JVM 用例覆盖 PATH 中的包装脚本、Debian 绝对及相对符号链接、OpenCode 的两个桌面入口、带空格的命令、环境变量、工作目录、共享 Electron 运行时和自定义启动脚本的显式标识。非 Electron 应用使用普通桌面启动，Chromium 使用自己的兼容及 GPU 选项。

两项真机手势测试分别以 Wayland 和 XWayland 启动独立配置的 Chromium，打开本地测试页。测试向实际图形表面发送 Android 多指触摸事件，并读取 Linux 页面报告的滚动位置和事件计数。双指向左上方滑动后，页面的水平、垂直偏移均增加，点击和右键计数仍为零。双指轻点、单指轻点、单指长按分别产生右键、左键和右键事件，单指拖动产生了带按下状态的移动事件。这是设备自动化验收，真人手感尚待体验。

12 项 Android JVM 测试和 11 项荣耀平板仪器测试通过。正式包名 ARM64 调试 APK 的 SHA-256 为 `76e488bbd20f736b67534089a99d1adc43a61c15c47aabea6f0fd5a0e64c2924`。平板安装的并存测试包为 `cb3411d3d55f4a1e3182864be20bc14c3ec4cd3e87d0400b3a5ea26c3d6e4124`。APK、校验文件、设备日志和登录页截图位于本地 `build/electron-touch/`。

## OpenCode Desktop 与图形应用启动台

2026-11-28，在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，PC 模式）的并存测试包中复现。直接启动 Debian 中的 Electron 版 OpenCode 时，进程以 `Debian`（UID 1000）运行，创建沙箱命名空间时报 `Operation not permitted`，随后 zygote 退出。单独关闭沙箱后，Electron 自带的 ANGLE 仍报告 `EGL_NOT_INITIALIZED`。经确认的兼容启动使用 Wayland 和软件渲染，沿用 OpenCode 自己的配置目录。

| 真机场景 | 结果 |
|---|---|
| 打开图形应用 | 启动台显示 OpenCode、Chromium、Mousepad 等应用的图标与名称。OpenCode 软件包的两个等价桌面入口合并显示，xeyes 使用名称首字。缩窄 PC 模式窗口后，网格从 7 列重排为 3 列。 |
| 启动和操作 OpenCode | 取消兼容启动后可重新选择。确认后进入 OpenCode 会话页，输入框显示草稿 `MobileTerminalDraft`，随后删除草稿。再次点启动台图标回到已有窗口。测试没有发送模型请求。 |
| 其他入口 | 从网格成功打开和关闭 Mousepad。Chromium 显示原有的兼容启动选项。「渲染设置」可打开并返回应用，终端版 OpenCode 仍在「＋ 新标签」菜单。 |
| 快捷方式冷启动 | 保存 OpenCode 的快捷方式配置，在系统桌面确认框取消固定。关闭原会话，用 ADB 发送桌面快捷方式相同的启动 Intent，确认兼容模式后在独立窗口重新看到 OpenCode 会话页。 |

9 项 Android JVM 测试和 9 项真机仪器测试通过。JVM 新增用例覆盖两个桌面入口、主启动命令被改写、仅桌面操作中有匹配命令和缺少 Electron 运行文件的情况。本次以平板并存包验证实际操作。未测试模拟器或在线模型服务。

正式包名 ARM64 调试 APK 的 SHA-256 为 `d9b68ad3a445abf899c3f4f62722d252ac3435de84b606cb0830ba661e3f8c86`，平板并存包为 `8c833bf78e521b2fbfd9ef34604ac2f38d343966e9b0eec3b8afc3761cf72c75`。APK、校验文件、启动台和草稿输入截图位于本地 `build/opencode-gui/`。

## PC 浮窗菜单定位

在荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17）的 PC 模式中，从独立 Chromium 窗口点「窗口」。旧版按钮底部与首个菜单项顶部相距 306 个布局像素。修复后菜单面板从按钮下沿展开，首项保留 8 dp 的菜单内边距，菜单与按钮右边缘对齐。「＋ 新标签」和「更多」也在主窗口内按各自的按钮定位。

保持菜单展开，将浮窗向右移 180、向上移 100 个布局像素，再把窗口从 2430 × 1706 缩至 1850 × 1376。三次测量中，首项顶部均在按钮下沿以下 21 个布局像素，右边缘误差均为 0。点击菜单外、系统返回以及缩窗后按 Esc 均可收起菜单。快捷方式对话框可以从菜单打开并取消。

把手的可见部分贴在内容区上沿中央。隐藏和恢复工具栏时，Chromium 的图形表面在 2430 × 1579 与 2430 × 1705 像素之间切换，保持同一个 GraphicsView。8 项 Android JVM 测试和 9 项真机仪器测试通过。正式包名调试 APK 的 SHA-256 为 `b238f6c52b03f048a14169a884a8869ab1c3dc1d15a351699f6e747e3b05ada8`，真机使用的并存包为 `5f0f6e63796e51a70a7c75d334cdc5de7f53cba86deef97bd82f82bb3adb9886`。APK、截图与日志见本地 `build/menu-position/`。

## 独立窗口工具栏和图形快捷方式图标

2026-11-28，基于 v0.2.13 构建 ARM64 调试 APK，8 项 Android JVM 测试通过。荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17）覆盖安装并存测试包后，9 项仪器测试通过。新增用例验证按桌面入口选择主题图标、等比例缩小位图、从旧主目录路径读取图标，以及文件损坏、缺失和越界时的回退。主机复用 v0.2.13 的 Linux 组件，本次未运行模拟器。

| 荣耀平板 PC 模式 | 实测结果 |
|---|---|
| Chromium 独立窗口 | 应用内只有一行标题，与「键盘」「关闭标签」「窗口」同行。从菜单隐藏工具栏后，图形表面由 2430 × 1579 增至 2430 × 1705 像素。点顶部中央把手后恢复原尺寸，三次读取均为同一 GraphicsView 实例。 |
| 桌面图标 | 荣耀桌面接受了 Chromium 的蓝色图标并加上快捷方式角标。点击图标回到原任务 556。再次创建后，系统更新了同一标识的位图，桌面保留一个 Chromium 快捷方式。 |

正式包名调试 APK 的 SHA-256 为 `a41ec28e2162df6702bf0e81bb755df83d796d17bcaf0c93855f98226447d460`，平板实测的并存 APK 为 `f7cb20242aa4c3ac903b67fb97111dc4c7ca76eaeec790878186c079d8c95dfe`。APK、签名检查、测试日志和截图保存在本地 `build/toolbar-qa/`。

## 0.2.13 Debian 主目录、独立窗口和桌面快捷方式

2026-11-28，Debian / WSL2 完成 ARM64 Linux 后端、TAWC 合成器与 Android 调试 APK 构建。8 项 Android JVM 测试、2 项 Rust 单元测试及 Bash PTY 回归通过，回归覆盖中文和空格目录、工作目录删除后的回退及 `$HOME`。发布 APK 的包名为 `dev.warpterminal.mobile`，版本为 `0.2.13`，版本代码为 `15`，支持 ARM64 Android 10 及以上版本。APK v2 签名通过，签名证书与 0.2.12 一致。SHA-256 为 `d56751c13631f6d735c4efb7a8bb6417fec6e8a0013baff0b31896bad7c1d57a`。

通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）使用并存测试包验收。

| 场景 | 真机结果 |
|---|---|
| 首次安装 | 在新的并存包内通过 USB 预置经 SHA-256 校验的锁定 Debian 归档。新版安装器完成解包、APT 软件包安装和 Bash 自检。默认账户是 `Debian`，主目录为 `/home/Debian`。 |
| 离线覆盖安装 | 从 `/home/warp` 升级后，账户记录、Bash 起点和 `$HOME` 均为 `/home/Debian`，`/home/warp` 兼容入口可读取同一文件。中文文件和隐藏配置的 SHA-256 前后一致。测试确认 `sudo -n id -u` 离线返回 `0`，文件交换的符号链接边界和取消清理通过。 |
| PC 模式 | 主界面和独立 Bash 分别出现在两个 Android 任务中。两次实测的 Bash PID 均为 `7289`，独立窗口报告 `stty size` 为 `27 110`，收回后为 `24 110`。命令草稿和历史随同会话保留。 |
| Vim | Vim 在主界面写入未保存行，移到独立窗口后仍显示该行。使用 Vim 保存，ADB 从测试包主目录读回 `keeponmove`。 |
| Mousepad | 独立窗口显示 Wayland 编辑器。通过荣耀输入法选中「你好」并在编辑器中看到文字。「关闭标签」弹出保存确认，取消后仍显示未保存标记。点击 PC 窗口的 × 后，编辑器带着未保存内容收回主界面。 |
| XWayland 小窗 | xeyes 独立任务从全屏切回 PC 浮动窗口，主界面仍显示 Vim。鼠标事件使瞳孔移动。缩窗后仍可见旧眼睛轮廓，移鼠标重绘后轮廓残影仍在。 |
| 桌面固定快捷方式 | 荣耀桌面显示「添加到主屏幕」并接受 Bash 图标。结束测试包进程后，在飞行模式和关闭 Wi-Fi 的状态下点击图标，Bash 从保存的 `/home/Debian/.window-qa/subdir` 启动。再次点击复用同一个 Android 任务。荣耀系统在该次冷启动中使用全屏呈现独立任务。 |

首次安装测试和离线覆盖后的 8 项 Android 仪器测试均通过。0.2.13 并存包覆盖安装后，飞行模式下再次通过 8 项仪器测试，中文文件和隐藏配置的哈希一致，桌面图标冷启动和重复点击均通过。既有 PC 模式实测的 87 项随包资源和原生库与发布 APK 逐项一致。ADB 日志及截图保存在 `build/window-qa/` 和 `build/release-v0.2.13/`。其余待验收项目为普通 Android 分屏和小窗、最近任务划除、设备重启跨会话、OpenCode 图标、Chromium 图标和应用卸载后的恢复提示。

## Debian 默认用户与 sudo

2026-11-26 验证 Bash、终端应用和桌面应用的默认启动账户。主目录继续挂载于 `/home/warp`，Debian 内的管理命令使用免密码 `sudo`。

- Debian 13 / WSL2 通过 8 项 Android JVM 测试、2 项 Rust 单元测试和 Bash PTY 回归。重新构建了 ARM64 `libtawcroot.so`。在隔离的 x86_64 Debian 环境中验证 `id -un` 输出 `Debian`，`sudo -n id -u` 输出 `0`，并通过 `sudo -n apt-get -s install sudo`。
- 荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17、ARM64）通过 7 项仪器测试。并存测试包使用 SHA-256 匹配的 Debian 基础归档完成首次初始化，APT 安装了 `sudo`。应用界面返回 `Debian:1000`，`sudo -n id -u` 返回 `0`。执行后原 Bash 仍是普通用户。
- 在并存测试包内模拟旧环境缺少账户和 sudo，打开飞行模式、关闭 Wi-Fi 并冷启动后，Bash 创建 `Debian` 用户并读取原有文件。恢复网络和测试用 sudo 二进制后，冷启动自动写入 sudo 配置并可执行管理命令。主目录测试文件 SHA-256 前后均为 `24de9fc5ad20625a9bb5be2b6cdc7d355e0d21edc66af07973b125b1106a919b`。
- 从「图形应用」启动 XWayland `xeyes`，启动脚本记录 `Debian:1000`，图形标签显示后可关闭。安装图形软件包时使用 `sudo apt-get`。
- 本地正式包名调试 APK SHA-256 为 `7d2db5739e665dcf8e0752417692709504455b746e433412fb89a8e9ed1bd724`，并存真机测试 APK SHA-256 为 `e4c435311aefdbf5e28ad8b0b7b20f6d22c0b2f9258206dccd3d8be493654ebf`。两者均通过 APK v2 签名验证。

## 0.2.12 正式版

2026-11-26 在 Debian 13 / WSL2 运行 `scripts/build-debug`，完成 ARM64 原生组件构建和 APK 打包。正式包为 `dev.warpterminal.mobile`，`versionName=0.2.12`，`versionCode=14`，最低支持 Android 10。APK 为 41,715,938 字节，SHA-256 为 `d452846fee5f7d781eb651837f84c93d4952de342ccbce6c1947c946547c7e6c`。APK v2 签名通过，签名证书与已发布的 0.2.11 一致，满足 Android 覆盖安装的包名、签名和版本要求。

- 主机测试通过 8 项 Android JVM 测试、2 项 Rust 单元测试和真实 Bash PTY 回归。Android 设备测试包已编译。
- 对比 0.2.11 的 87 项原生库和生成资源，85 项逐字节相同。重新打包的 `hybris.tar` 和 `xkb.tar` 中全部成员的内容、文件类型、权限和链接目标一致。
- 荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17、ARM64）的 7 项设备自动测试、Bash/Vim 全屏和外观持久化结果来自并存预览包。正式 APK 的覆盖安装、图形标签沉浸模式、旋转、中文输入法及保存流程仍待真机复测。

## 标签全屏与外观设置

2026-11-26，Debian 13 / WSL2（JDK 21、Gradle 8.12、Android SDK 36）运行 `:app:testDebugUnitTest`，8 项通过（外观与全屏状态 3 项、命令块 2 项、帧协议 3 项）。完整原生重建未完成；未运行本次 Rust 和 Bash PTY 主机回归，也未运行模拟器。

USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17、`arm64-v8a`）安装 [Mobile Terminal (Test)](https://github.com/northws/Mobile-Terminal/releases/download/v0.2.12-preview.1/mobile-terminal-arm64-preview-debug.apk)，包名为 `dev.warpterminal.mobile.preview`。测试包通过 v2 签名检查，本地与设备 APK 的 SHA-256 均为 `cfae8cc5f461e44279b10197aaf80f4d928f631bb74485ed36ab7d259b31a6a1`。Android 源码使用当前工作树，87 个原生库及生成资源条目与已安装 0.2.11 APK 逐字节一致。原应用和测试版 UID 不同，原 APK 安装路径和 SHA-256 `5bf6abbabfca9eb37ab89a1eacd86366541c41e9a65bbcc2fa5a36516087eaa5` 保持不变；未改动原应用的 Debian 数据。

- 7 项 ARM64 真机自动测试（本地日志：`build/preview-device-test.txt`）通过，包括新建独立 Debian 环境、Bash/PTY 回归和字号变化触发网格重新布局。
- Bash 命令块进入全屏后可输入并运行命令，返回普通布局后仍保留同一条命令输出。Vim 全屏保留终端快捷键，退出全屏后恢复应用工具栏和关闭确认。
- 选择浅色纸白和大字号，重启测试版后两项仍选中；「恢复默认」恢复薄荷配色和标准字号。
- 图形标签沉浸模式、横竖屏切换、中文输入法及图形窗口保存流程仍待专项实测。

## 0.2.11 Chromium 原生 Wayland 硬件合成

2026-11-25 在荣耀 MagicPad3 Pro 13.3（YLP-W00、ARM64、Android 17、Adreno 840）通过 USB ADB 验证 Debian Chromium `156.0.8078.108-1~deb13u1`。Qualcomm 驱动为 `0842.53`。

没有可用 DRM render node 时，Chromium 的分离式 GPU 进程回退到软件合成。原生 Wayland 模式将 GPU 线程放在浏览器进程内，使 Ozone 能访问原生窗口的 Wayland 连接。libhybris 使用独立连接初始化 Android EGL，并通过该窗口的 Wayland 连接提交硬件缓冲区。原生 EGL 路径使用整数缓冲区缩放，解决了平板分数缩放下的页面裁切。隔离配置的 Wayland 协议日志确认了 `android_wlegl` 与实际的 `wl_buffer` 提交。[Chromium Wayland EGL 输出](https://chromium.googlesource.com/chromium/src/+/main/ui/ozone/platform/wayland/gpu/gl_surface_wayland.cc)

| 场景 | ARM64 真机结果 |
|---|---|
| 原生 Wayland | 「兼容启动」选择「Wayland · 硬件合成」。Chromium 图形标签显示完整页面，`chrome://gpu` 显示 `Compositing: Hardware accelerated` 和 `WebGL: Hardware accelerated`。 |
| WebGL 1 和 2 | 渲染器为 `ANGLE (Qualcomm, Adreno (TM) 840, OpenGL ES 3.2)`。两种 API 均依次读到 RGBA `[0,0,255,255]` 和 `[0,255,0,255]`。 |
| XWayland 回退 | 从确认框选择「XWayland 硬件合成」，`chrome://gpu` 保持硬件合成，两个 API 的像素读回与原生 Wayland 一致。 |
| 软件合成回退 | 从确认框选择「软件合成（保留 WebGL 加速）」。`chrome://gpu` 显示软件合成，两个 WebGL API 仍使用 Adreno 840，读回值一致。 |
| 离线冷启动 | 开启飞行模式并关闭 Wi-Fi，强制停止应用，再从图形菜单启动 Chromium。`chrome://gpu` 仍报告硬件合成，两种 WebGL 的读回结果与在线一致。试验后恢复网络设置。 |
| 覆盖安装 | Debian 主目录测试文件升级前后的 SHA-256 均为 `5e4a6713ee2ab7471c64b3460031b2c2d9faf599006d2bd89bec0eacea594124`。 |

本次 ARM64 调试 APK 为 0.2.11（versionCode 13），通过 v2 签名检查。交付文件和设备上实测 APK 的 SHA-256 均为 `5bf6abbabfca9eb37ab89a1eacd86366541c41e9a65bbcc2fa5a36516087eaa5`。两项 Rust 单元测试、真实 Bash PTY 回放、五项 Android JVM 测试和六项 ARM64 真机自动回归通过。设备测试验证原生 Wayland 失效后选择 XWayland，随后在 XWayland 也失效时采用软件合成。

本地验收附件包括[离线 GPU 页面](../build/wayland-compositing-offline-gpu.png)、[离线 WebGL 测试页](../build/wayland-compositing-offline-webgl.png)、[离线读回记录](../build/wayland-compositing-offline-session.txt)、[XWayland GPU 页面](../build/wayland-compositing-xwayland-gpu.png)和[软件合成 GPU 页面](../build/wayland-compositing-software-gpu.png)。

## 0.2.10 Chromium 页面硬件合成

2026-11-25 在荣耀 MagicPad3 Pro 13.3（YLP-W00、ARM64、Android 17、Adreno 840）通过 USB ADB 测试 Debian Chromium `156.0.8078.108-1~deb13u1`。Qualcomm 驱动为 `0842.53`。

直接开启 Chromium GPU 合成时，XWayland 报告 `No suitable EGL configs found for initialization`，Wayland 则回退到软件合成。XWayland 补丁让 ANGLE 通过 libhybris 查询到 Chromium 窗口使用的 ARGB8888 visual，由 TAWC 的 XWayland EGL 插件提交 Android 硬件缓冲区。应用仅在完整通过 WebGL、实际窗口颜色变化和硬件缓冲区导入检查后启用这条路径。[Chromium 的 X11 EGL 窗口实现](https://chromium.googlesource.com/chromium/src/+/main/ui/gl/gl_surface_egl_x11.cc)

| 场景 | ARM64 真机结果 |
|---|---|
| 硬件合成 | 从「图形应用 → Chromium → 兼容启动」打开。图形标签正常显示页面和测试画布。`chrome://gpu` 显示 `Compositing: Hardware accelerated` 与 `WebGL: Hardware accelerated`，渲染器为 `ANGLE (Qualcomm, Adreno (TM) 840, OpenGL ES 3.2)`。 |
| WebGL 1 与 2 | 两份着色器各绘制两帧，分别通过 `readPixels` 读到 RGBA `[0,0,255,255]` 和 `[0,255,0,255]`。 |
| 离线冷启动 | 飞行模式开启且 Wi-Fi 关闭后，强制停止 Mobile Terminal，再从菜单启动 Chromium。页面合成保持硬件加速，两个 API 的像素读回与在线一致。测试后恢复原网络设置。 |
| 软件合成回退 | 从确认框选择「软件合成（保留 WebGL 加速）」。`chrome://gpu` 显示软件合成，WebGL 仍报告 Adreno 840，两个 API 的读回均正确。 |
| 覆盖安装 | 从 0.2.9 升级后，Debian 主目录测试文件的 SHA-256 保持为 `5e4a6713ee2ab7471c64b3460031b2c2d9faf599006d2bd89bec0eacea594124`。 |

0.2.10 ARM64 调试 APK（versionCode 12）已通过 APK v2 签名检查。交付文件和平板上已安装的 APK 的 SHA-256 均为 `b3739294f05637d1996245ac06d9184552289c27ea936132efdfcee89be19d9a`。主机通过两项 Rust 测试、真实 Bash PTY 回放和五项 Android JVM 测试。六项 Android 真机自动回归通过，包括模拟 XWayland 检测失败后自动选择保留 WebGL 加速的软件合成路径。

本地验收附件包括[离线 GPU 截图](../build/compositing-offline-gpu.png)、[离线 WebGL 测试页](../build/compositing-offline-webgl.png)、[离线读回记录](../build/compositing-offline-session.txt)和[软件合成 GPU 截图](../build/compositing-software-gpu.png)。

## 0.2.9 Chromium WebGL 1 与 WebGL 2

2026-11-25 通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00、Android 17、ARM64、Adreno 840）验证。Debian Chromium 为 `156.0.8078.108-1~deb13u1`，Qualcomm 驱动为 `0842.53`。

0.2.8 的相同测试页在 WebGL 1 创建绘图缓冲时报告 `GL_INVALID_FRAMEBUFFER_OPERATION: glClear: Framebuffer is incomplete: Attachment is not renderable.`。保持 Chromium、驱动、测试页和其余启动参数相同，仅设置 `--disable-angle-features=bgraTexImageFormatsBroken` 后，ANGLE 的扩展列表出现 `GL_EXT_texture_format_BGRA8888`，两个上下文都能绘制和读回像素。ANGLE 上游按 Qualcomm 驱动类型启用这项兼容处理。[ANGLE OpenGL 后端源码](https://github.com/google/angle/blob/main/src/libANGLE/renderer/gl/renderergl_utils.cpp)

应用先尝试 Chromium 默认参数。仅对原生探针识别出的 Qualcomm Adreno 840 测试 BGRA 方案。探针把 BGRA `[211,87,19,255]` 上传到纹理，绑定帧缓冲并以 RGBA 读回 `[19,87,211,255]`。原生检查通过后，Chromium 还须在同一显示后端通过两种 WebGL 的着色器、窗口及像素检查，兼容启动才会采用该方案。

| 场景 | 真机结果 |
|---|---|
| 兼容启动 | 在「图形应用」看到「Wayland · WebGL 1 和 2 可用」。从菜单启动 Chromium，测试页显示两个着色器画布和两组 RGBA 结果。 |
| WebGL 1 和 2 | 在 Wayland、XWayland 分别使用全新 Chromium 配置。每个 API 在两个后端均依次读到蓝色 `[0,0,255,255]`、绿色 `[0,255,0,255]`。页面报告 `ANGLE (Qualcomm, Adreno (TM) 840, OpenGL ES 3.2)`。 |
| `chrome://gpu` | WebGL 显示硬件加速并读回（`enabled_readback`），页面合成显示软件绘制（`disabled_software`）。 |
| 离线冷启动 | 开启飞行模式、关闭 Wi-Fi，强制停止应用，再从图形菜单启动。GPU 报告和本地测试页均可打开。隔离配置复验 Wayland、XWayland，两个 API 的两帧读回值均与在线一致。结束后已恢复原网络设置。 |
| 软件回退 | 关闭硬件浏览器窗口后选择「软件启动」。`chrome://gpu` 显示软件页面合成、OpenGL 和 WebGL 均关闭。设备自动测试另验证 BGRA 能力检查失败、Chromium 升级和仅 WebGL 2 通过时的回退。 |
| 覆盖安装 | 从 0.2.8 覆盖安装，主目录测试文件安装前后的 SHA-256 均为 `5e4a6713ee2ab7471c64b3460031b2c2d9faf599006d2bd89bec0eacea594124`。 |

本次 ARM64 调试 APK 为 0.2.9（versionCode 11），已通过 v2 签名检查。APK 和平板上已安装的 `base.apk` 的 SHA-256 均为 `02f8d48b28da8ce5d98fa2b7efc229f289b32182a34dbc2fa9df1cecbb608e53`。主机通过两项 Rust 测试、真实 Bash PTY 回放和五项 Android JVM 测试，平板通过六项 instrumentation 测试。

本地验收附件包括[离线测试页截图](../build/webgl1-offline-test.png)、[离线 GPU 页面](../build/webgl1-offline-gpu.png)、[离线读回记录](../build/webgl1-offline-session.txt)和[软件启动截图](../build/webgl1-software-gpu.png)。

## 0.2.8 Chromium WebGL

2026-11-25 通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00、ARM64、Android 17、Adreno 840）验证 Debian Chromium `156.0.8078.108-1~deb13u1`。Mobile Terminal 0.2.8 的 Android 版本号为 10，最低 API 为 29。

动态载入日志确认 ANGLE 使用了 `/usr/lib/hybris/libEGL.so.1`。补齐扩展查询后，跟踪到 `eglGetPlatformDisplayEXT` 请求 `EGL_PLATFORM_GBM_KHR`（`0x31d7`）并传入空设备句柄。Chromium 的兼容入口把该请求转接到 Android EGL 离屏显示，`eglInitialize` 成功。Chromium 从启动时使用软件页面合成后，避免了启动中切换合成方式导致的 WebGL 上下文丢失。

| 场景 | ARM64 真机结果 |
|---|---|
| WebGL 2 | 本地页面执行着色器，右半边在蓝、绿之间切换，`readPixels` 依次返回 RGBA `[0,0,255,255]` 和 `[0,255,0,255]`。页面报告 `ANGLE (Qualcomm, Adreno (TM) 840, OpenGL ES 3.2)`。Wayland 和 XWayland 的独立浏览器配置均获得相同结果。 |
| `chrome://gpu` | Chromium 报告 Adreno 840、`webgl=enabled_readback`（硬件加速并读回）及 `gpu_compositing=disabled_software`（软件页面合成）。 |
| WebGL 1 | Wayland 和 XWayland 均无法创建上下文，GPU 日志报告 `GL_INVALID_FRAMEBUFFER_OPERATION`。自动检测选择 Wayland 作为可选的 WebGL 2 硬件路径。兼容启动默认使用软件渲染，检测通过后可手动选择「WebGL 2 硬件启动」。 |
| 原生 EGL/GLES | 图形菜单重新检测通过。Wayland 和 X11 EGL 探针均报告 Adreno 840，通过各自的像素读回和合成器缓冲区导入检查。 |
| 软件回退 | 关闭硬件窗口后，分别从「兼容启动」和「软件启动」打开 Chromium，两次均成功显示本地测试页，页面报告 WebGL 上下文不可用。 |
| 离线冷启动 | 启用飞行模式并关闭 Wi-Fi 后，冷启动 Mobile Terminal，从「WebGL 2 硬件启动」进入 Chromium。再次打开 `chrome://gpu` 和 APK 随附的本地测试页，页面仍报告 Adreno 840，图形标签显示着色器画面。测试结束后恢复网络设置。 |
| 覆盖安装 | Debian 主目录测试文件在覆盖安装前后的 SHA-256 均为 `5e4a6713ee2ab7471c64b3460031b2c2d9faf599006d2bd89bec0eacea594124`。APK v2 签名通过，安装包和本地 APK 的 SHA-256 均为 `81a67e5b2e9995c89fa374d7ccbe536469809e8b02b741eeeafd6af065f88555`。 |

主机通过两项 Rust 单元测试、Bash PTY 回放及五项 Android JVM 测试。USB ARM64 真机通过六项 instrumentation 测试，包括只通过 WebGL 2 时的默认回退、显式硬件启动和 Chromium 更新后重检。[设备测试日志](../build/chromium-device-test.txt)

[ARM64 APK](../build/mobile-terminal-arm64-debug.apk) · [SHA-256](../build/mobile-terminal-arm64-debug.apk.sha256) · [chrome://gpu 截图](../build/chromium-gpu.png) · [蓝绿动画第 1 帧](../build/chromium-webgl2-1.png) · [第 2 帧](../build/chromium-webgl2-2.png) · [离线截图](../build/chromium-offline.png)

## 0.2.7 Adreno 图形加速

2026-11-24 使用 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00、ARM64、Android 17、Adreno 840）验证。安装包为 Mobile Terminal 0.2.7（versionCode 9、minSdk 29），通过 APK v2 签名校验。APK 大小 45,171,789 字节，SHA-256 为 `55182ded4b0dcfea330906992719146b452b5c35956c60add71bac580cca5767`。

| 项目 | ARM64 真机结果 |
|---|---|
| Wayland EGL/GLES | 自动检测通过。Debian 客户端报告 `GL_VENDOR=Qualcomm` 和 `GL_RENDERER=Adreno (TM) 840`，像素读回正确，TAWC 的硬件缓冲区纹理导入计数增长。从新 Bash 打开的图形标签连续绘制 560 帧，两张截图中的红条位置不同。 |
| X11 EGL/GLES | 独立检测通过。通过 XWayland 提交 Android 硬件缓冲区，客户端报告同一渲染器。从 Bash 通过 X11 包装器启动后，在图形标签中连续绘制 560 帧并观察到红条移动。 |
| Chromium WebGL | Debian Chromium `156.0.8078.108-1~deb13u1` 的 Wayland GPU 进程报告 `EGL_NOT_INITIALIZED`。本地测试页未能建立 WebGL 上下文，`chrome://gpu` 显示 WebGL 关闭，页面合成使用软件。兼容启动自动使用软件路径。手动选择「软件启动」也能在图形标签打开 `about:blank`。[TAWC 上游的 Chromium/Electron EGL 相关问题](https://github.com/wmww/tawc/issues/1) |
| 软件回退 | 手动选择「软件」后，新 Bash 的 `LIBGL_ALWAYS_SOFTWARE=1`。xeyes 和 Mousepad 均能显示。另用设备测试模拟 X11 检测失败和 Chromium 升级，验证各路径独立回退。 |
| 图形标签恢复 | Mousepad 的未保存测试文本在 2136×3200 竖屏切换到 3200×2136 横屏后仍在。切到 Bash 再返回、打开 Android 设置再返回，编辑区文本和光标都保留。 |
| 覆盖安装与离线 | 覆盖安装前后，主目录测试文件的 SHA-256 均为 `5e4a6713ee2ab7471c64b3460031b2c2d9faf599006d2bd89bec0eacea594124`。启用飞行模式并关闭 Wi-Fi 后冷启动，Wayland 和 X11 各完成 48 帧并报告 Adreno 840。 |

Linux 主机按 `scripts/build-debug` 构建。两项 Rust 单元测试、Bash PTY 字节流回放和五项 Android JVM 测试通过。六项 USB 真机 instrumentation 测试通过，原始结果在本次交付的 `build/adreno-device-test.txt`。

## 0.2.6 APT 安装进度

0.2.5 将 APT 保留在屏幕底行的安装进度写入了命令块，导致进度和软件包日志挤在同一行。旧后端使用分片回放稳定复现。修复后的两项 Rust 单元测试及 Bash PTY 回归通过。分片回放覆盖光标保存、底行定位、两次重绘和清除，并检查解包、配置日志各自完整。

WSL2 使用隔离的 dpkg 根目录运行实际的 APT 安装。记录到四次独立状态更新，完成后清除。测试包安装成功，解包和配置日志留在命令块中，安装进度留在临时状态行。[APT 3.0.3 状态行源码](https://github.com/Debian/apt/blob/3.0.3/apt-pkg/install-progress.cc#L259-L315)

2026 年 11 月 24 日在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）通过 USB ADB 覆盖安装。APK v2 签名和 SHA-256 校验通过，设备安装包哈希为 `ca8262c5e25a28091a392b0d5bbdb4f21b9c7c22387f98435271c002b4b36894`，与本地一致。五项 Android JVM 测试和五项设备自动测试通过。[0.2.6 SHA-256 文件](../build/mobile-terminal-arm64-debug.apk.sha256) · [设备测试日志](../build/apt-progress-device-test.txt)

在真机命令块中以隔离的 dpkg 根目录安装临时测试包。安装期间只显示一条独立进度状态，捕获了 40% 的进度条。完成后状态行收起，解包和配置日志各自完整，命令退出码为 `0`，Bash 恢复可输入。

## 0.2.5 终端应用标签

2026 年 11 月 24 日通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）覆盖安装。APK v2 签名及 SHA-256 校验通过，设备安装包哈希与本地相同，为 `9439628e786c35fb60f04c85de578adddee4fd7295d6e3310e0ced1767c8dd73`。五项 Android JVM 测试和五项设备测试通过。新增设备用例检查终端画布只修改标签的绘制范围。[0.2.5 SHA-256 文件](https://github.com/northws/Mobile-Terminal/releases/download/v0.2.5/mobile-terminal-arm64-debug.apk.sha256) · [设备测试日志](../build/tui-device-test.txt)

- OpenCode 2.4.1 全屏界面的「＋ 新标签」、标签栏、「键盘」和「关闭标签」可见。用「键盘」输入测试文字，切换至 Bash 后可继续切回 OpenCode，退出状态为 `0`。
- 从菜单直接打开 Vim 并退出。再从 Bash 用 Vim 打开临时文件，确认独立应用标签自动出现。切换至 Bash、暂时关闭并重新打开 Vim 标签后，仍能保存之前输入的文字，并从原 Bash 读回相同文本。
- 通过「其他终端应用」运行 `cat`，在标签内输入并用 `Ctrl+C` 退出。图形应用 `xeyes` 仍可在独立标签打开和关闭。
- 在 Bash 回看 220 行测试输出，切回 Vim 并退出后，原 Bash 仍停在回看位置，可用「回到最新」恢复跟随。
- Bash 显示 `[Y/n]` 时切换标签，返回后发送 `n`，原命令收到回复并以 `0` 退出。单行进程输入和多行 Bash 命令分别恢复滚动状态。

## 0.2.4 OpenCode

OpenCode 2.4.1 的启动探测包含 Kitty 图形查询。0.2.3 的终端后端处理该序列时读取了尚未初始化的 Warp 功能开关，进程以 `101` 退出。修复版在解析终端输出前完成初始化，功能开关使用上游默认值。

WSL2 的两项 Rust 单元测试、真实 Bash PTY 回放和五项 Android JVM 测试通过。回放在两批输出之间切分 Kitty 查询，并覆盖超链接序列和备用屏幕切换。Warp 在 Debian 加载 Bash 配置后追加 `~/.local/bin` 和 `~/.opencode/bin`，两个入口使用相同的搜索路径。最终 ARM64 APK 通过 v2 签名和 SHA-256 校验，哈希为 `4623dcbd25caa4d2df29bbe5d72b17187351a0d5bf12300ebce6f6800892373f`。[0.2.4 SHA-256 文件](https://github.com/northws/Mobile-Terminal/releases/download/v0.2.4/mobile-terminal-arm64-debug.apk.sha256)

2026 年 11 月 24 日通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）覆盖安装，设备安装包与本地哈希一致。四项 Android 设备测试通过，其中 Bash 会话测试核对了两个用户安装目录。[设备测试日志](../build/opencode-device-test.txt)

- 「＋ 新标签 → OpenCode」和普通 Bash 中的 `opencode` 均打开已安装的 OpenCode 2.4.1 全屏界面。
- OpenCode 输入框能接收测试文字。清空文字后用 `Ctrl+C` 退出，两个入口均在原标签显示退出码 `0`，随后 Bash 可执行新命令。本轮验收覆盖终端交互，模型请求和供应商登录待单独验证。

## 0.2.3 进度与滚动

通过 USB ADB 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）覆盖安装。设备安装包与本地 SHA-256 一致，为 `6e32bf8e297eda0ad7c36b8f68a77dfe2868c62482079631926ef2501e788816`。APK v2 签名、两项 Rust 单元测试、真实 Bash PTY 回放、五项 Android JVM 测试和四项设备测试均通过。[0.2.3 SHA-256 文件](https://github.com/northws/Mobile-Terminal/releases/download/v0.2.3/mobile-terminal-arm64-debug.apk.sha256) · [设备测试日志](../build/progress-device-test.txt)

- 在 0.2.2 中，同一次 APT 请求重复显示多个读取进度。0.2.3 中读取列表、构建依赖树和读取状态各保留一行。回复 `n` 仍可取消并返回 Bash。
- 同一 Bash 命令分三批各输出 100 行。界面先跟随第一批末尾。手动回看时，收到第二批后仍停在回看位置。点「回到最新」到达第二批末尾，第三批输出后继续自动跟随。
- 后端回放覆盖分片输出中的回车和清行顺序。Android 用例验证保留已完成的行、当前行覆盖、输出样式和短文本覆盖时留下的行尾。

## 0.2.2 交互输入与 Chromium

ARM64 APK 已通过 APK v2 签名和 SHA-256 校验，设备安装包哈希与本地一致，为 `04a52627aa91a4d96df7004577b46e0936a00eec677b84e17fb367410e1b8f47`。WSL2 的两项 Rust 单元测试、真实 Bash PTY 回归及三项 Android JVM 测试通过。

荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17，ARM64）在 0.2.1 复现了两个问题。APT 类确认能显示在命令块，输入框却不可编辑。Chromium 拒绝以 tawcroot 的虚拟 root 身份启动，普通用户切换和创建用户命名空间也返回权限错误。修复版把「进程输入」送给当前 PTY。Chromium 可经图形应用列表明确选择兼容模式，该模式关闭 Chromium 自身的沙箱，使用独立配置和 Wayland 软件渲染。

- 通过 USB ADB 在 0.2.2 实测 APT 的 `[Y/n]` 提示。输入 `n` 后 APT 显示 `Abort.`，Bash 恢复可输入状态。向测试提示发送空白回车时，程序得到了默认值。
- 从图形应用列表选择 Chromium 时，取消兼容启动会返回 Bash。再次选择并确认后，Chromium 在图形标签中以 Wayland 渲染 `about:blank`，地址栏、工具栏和页面均可见。
- 4 项设备测试通过，其中新增用例在同一个 Bash 命令块先回复 `n`，再发送空行并取得默认值。测试期间发现并修复关闭会话时错误流读管道的崩溃。[设备测试日志](../build/interaction-device-test.txt)

## 0.2.1 名称更新

已检查 ARM64 APK 的显示名为 Mobile Terminal，Android 应用 ID 和签名证书与 0.2.0 一致，可覆盖安装并保留已有 Debian 数据。APK v2 签名、SHA-256 和 3 项 Android JVM 测试通过。[0.2.1 SHA-256 文件](https://github.com/northws/Mobile-Terminal/releases/download/v0.2.1/mobile-terminal-arm64-debug.apk.sha256)

## 0.2.0 图形标签

2026 年 11 月 24 日在荣耀 MagicPad3 Pro 13.3（YLP-W00）、Android 17（API 37）、ARM64 上覆盖安装。当次升级前后，应用私有 Debian 主目录内测试文件的 SHA-256 一致。

WSL2 构建了 TAWC 的 Wayland 合成器、Android XWayland、`xkbcomp` 和键盘映射。APK v2 签名、归档完整性和 SHA-256 校验通过。合成器、XWayland、`xkbcomp`、tawcroot 和 Warp Linux 后端均为 AArch64。Rust 的 2 项单元测试及真实 Bash PTY 测试通过，Android 的 3 项 JVM 测试通过。该版本的验收 SHA-256 为 `2b7c67b6d2fa21e997c31910d580a4bf4a09c08f762ba23897b7a1f864967dea`。

| 场景 | ARM64 真机结果 |
|---|---|
| 安装示例 | 从「＋ 新标签 → 图形应用」发起，APT 安装了 Mousepad、xeyes 和 Noto CJK 字体。平板直连取件较慢，重试时临时通过 USB 转发连接 Debian 官方仓库。软件包由 APT 校验。安装完成后删除了临时 APT 配置并关闭转发。 |
| Wayland 与中文输入 | 从应用列表打开 Mousepad，以百度输入法荣耀版输入「你好」。保存对话框留在 Mousepad 标签。用同一输入法命名为 `~/Downloads/图形测试.txt`。切到 Bash 后读回「你好」，文件为 6 个 UTF-8 字节，覆盖安装最终 APK 后哈希仍为 `670d9743542cae3ea7ebe36af56bd53648b0a1126162e78d81a32934a711302e`。 |
| 关闭确认 | 修改 Mousepad 文档后用 Warp 的「关闭标签」，编辑器弹出保存确认。取消后同一标签及未保存文本均保留。 |
| X11 与 Bash | `xeyes` 打开独立标签，触摸滑动会改变瞳孔位置。关闭窗口后原命令块退出 0。执行 `xeyes &` 时，切回 Bash 可以立即输入。xeyes 首次绘制时在左上角出现了缩小的残影，触摸交互和关闭仍可用。 |
| 多标签与后台 | Bash、Mousepad、xeyes 同时存在。横屏切到竖屏，打开 Android 设置再返回，Warp 进程 PID 一致。Mousepad 的未保存文本保留，回来后可继续输入。 |
| 飞行模式下冷启动 | 飞行模式开启且 Wi-Fi 关闭。用强制停止遗留的 X11 锁和套接字复测，修复版启动后重新创建两项。Bash 启动的 xeyes 成功渲染，关闭后直接回到 Bash，命令退出 0。Mousepad 离线打开同一份中文文件。再次强制停止后，从图形应用列表直接打开 xeyes 也通过。 |
| 终端和文件回归 | 最终 APK 在飞行模式下通过 3 项设备测试，覆盖 Bash 双会话、退出和中断，以及导入取消与越界链接。[测试日志](../build/graphics-device-test.txt) |

Android 可在 XWayland 清理前终止进程。修复版只在新 Android 进程初始化合成器时移除旧的 `:0` 锁和套接字，前台服务在同一进程中重建时继续使用当前的监听套接字。关闭图形标签后回到最近使用的标签。

最终安装在设备上的 `base.apk` 哈希与工作区 APK 一致。Mousepad 的文件编辑与保存通过。缺少会话 D-Bus 时，Mousepad 报告无法写入偏好设置。

验收样本和测试 APK 已清理。飞行模式、Wi-Fi、旋转和输入法已恢复到测试前的设置。平板已从 WSL 分离，应用停在包含 Mousepad 和 xeyes 的图形应用列表。

## 0.1.0 终端首版

## 主机

- Rust 单元测试通过，覆盖帧分片、错误长度和截断。
- Debian WSL2 上的真实 Bash PTY 测试通过。用例覆盖中文管道输出、退出码、目录和环境变量隔离、`stty size`、`Ctrl+C` 和备用屏幕事件。
- 同一套 Bash 用例在 Linux x86_64 的 tawcroot 中再次通过，使用独立 Debian 根目录及临时用户主目录。
- GNU/Linux ARM64 后端和 NDK 编译的 Android ARM64 tawcroot 均通过构建。
- 3 项 Kotlin 单元测试通过，覆盖帧分片、大小边界及文件名约束。设备测试 APK 已编译。

## APK

调试 APK 版本为 0.1.0。通过了 APK v2 签名验证、归档校验和 SHA-256 校验。包内 tawcroot 和 Warp 后端的 ELF 架构均为 AArch64。该版本的验收 SHA-256 为 `db95e0ae3f82efbfa5bf6d31c1867527eccb33910ea5cdcd61842bf2bfa840f6`。

2026 年 11 月 24 日覆盖安装的最终 APK 与工作区归档 SHA-256 一致。

## ARM64 Android

2026 年 11 月 23 至 24 日在荣耀 MagicPad3 Pro 13.3（YLP-W00）、Android 17（API 37）、`arm64-v8a` 真机上验收。Windows ADB 未枚举设备，经 USB/IP 将平板临时转接到专用 Debian WSL2，由 WSL ADB 通过 USB 安装和测试。

| 场景 | 结果 |
|---|---|
| 全新安装与断网恢复 | 无网时应用显示中文错误与重试入口。下载中断后保留部分文件，覆盖安装仍保留 6,315,904 字节，前缀 SHA-256 与完整镜像相同。终止应用后再次初始化，安装器复用了已校验、解包的目录。 |
| 设备直连下载 | 平板从 GitHub 镜像源续传时连续两次超时。通过 USB 补齐同一份固定镜像，应用校验完整 SHA-256 并解包。软件包由 Debian 官方仓库经临时 USB 转发下载并验证，Bash 自检及首次进入终端通过。设备公网直连完成全量初始化仍待复测。 |
| 离线冷启动 | 开启飞行模式并关闭 Wi-Fi，强制停止后冷启动，两个独立 Bash 标签都执行了命令并显示退出码 0。 |
| 中文输入法 | 使用平板自带的百度输入法荣耀版，点按拼音键并选择一次「你好」。命令块中的 `echo 你好` 输出恰好一行「你好」。 |
| 全屏终端与旋转 | `vim` 进入全屏网格。键盘布局稳定后输入一行脚本，保存退出，再从命令块执行并得到 `WARP_VIM_OK`。横屏切到竖屏后会话和命令块仍在。已验证软键盘弹出和收起。 |
| 后台与持久化 | Bash 执行 12 秒任务期间切到系统设置。返回后应用 PID、工作目录和 Bash 环境变量保持，命令输出已更新。APK 覆盖前后，后台任务标记文件、脚本和二进制文件的 SHA-256 一致。 |
| 文件选择器往返 | 中文名脚本和 32,768 字节的二进制文件均经 Android 系统文件选择器导入、导出，原件、主目录副本和导出件的 SHA-256 一致。同名导入生成 `(1)` 副本。导出完成后立即重新打开文件菜单可继续操作，取消选择会返回应用。 |
| 飞行模式下的设备回归 | 3 项通过。覆盖真实 Bash 双会话、管道、退出码、`Ctrl+C`、复制中途取消后原件保留与部分副本清理，以及越界符号链接隐藏和拒绝导出。[ADB 测试日志](../build/device-test.txt) |

## 真机发现与修复

- Android 拒绝应用私有目录内的硬链接。Debian 解包使用延迟设置目录权限的归档读取器，必要时以相对符号链接指向已解包的文件。导入改用独占创建，避免覆盖已有文件。
- 下载超时和断网错误显示为中文，安装重试保留已验证的解包目录。
- 文件传输结束即恢复菜单入口，操作提示可继续显示。深色界面使用浅色系统栏图标。

验收样本、设备测试包和临时 ADB 转发已清理。Wi-Fi、飞行模式和自动旋转已恢复。平板已从 WSL 分离。撤销 Windows USB/IP 共享的管理员确认被取消，共享状态仍为 `Shared`。
