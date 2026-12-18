# UML 同一进程内的用户态多核并行

`beta` 在 ARM64 UML 的 SECCOMP 路径增加了实验性并行模式。同一进程的多个线程可以在不同 Android 宿主 CPU 上同时执行用户指令，不需要应用改用 `fork()`。Linux 仍由 UML 提供，APK 不包含 gVisor、Go 运行时或新的虚拟机后端。实现见[内核补丁](../upstream/uml-parallel-stub.patch)，对照数据和已验证范围见[验证记录](verification.md)。

## 如何启用和确认

1. 首次选择 UML Debian 时，或正常关闭 UML 后进入「设置 → 资源与磁盘」，先填 **4 核**，打开「进程内多线程并行（实验）」，保存后启动。仅支持 2–8 个 vCPU、ARM64、SECCOMP。原配置默认关闭，首次安装仍默认为 1 核。关闭开关再启动即可回到单 stub 模式，无需更换 Debian 盘。
2. 运行时查看资源页的在线核数、`SECCOMP` / `ptrace` 和线程池状态。`ncpus` 是请求值，`seccomp=auto` 还可能退到单核 ptrace。资源页读取本次启动日志的前 8 KiB，提示“已启动并行线程池”表示至少成功创建过一个池，不保证所有进程都在并行，也不表示每个 vCPU 独占一个物理核。若怀疑后续某个进程回退，请核对客体 `dmesg`。
3. 客体内可用 `cat /sys/devices/system/cpu/online` 和 `sudo dmesg | grep -E 'UML parallel stub|UML worker'` 复核。`enabled` 表示支持，`worker pool active` 表示实际创建。检查应用的 `taskset -pc $$` 和库自己的线程数。只看到多核上线或 `top` 的多个线程不能证明同一地址空间的用户指令发生了重叠。

无需编译程序即可做应用内对照：在「文件」中把[压缩脚本](../android/app/src/androidTest/assets/uml-compress.py)导入 UML 的 `~/Downloads`，用 `python3 -I ~/Downloads/uml-compress.py` 运行。选择相同的 4 个 vCPU，分别关闭和开启实验选项后完整重启 UML 各测一次。输出的 `serial_us`、`parallel_us` 是各 5 次计时，`speedup` 是这次启动内单线程中位数除以多线程中位数。用 `taskset -c 0-3 python3 -I ~/Downloads/uml-compress.py` 可在更大的客体内只用前 4 个允许的 CPU；先确认这些 CPU 均在允许集合中。

仅用于可信工作负载。此模式没有把上游 UML 的 SECCOMP 方案变成安全隔离边界。CPU 密集、能释放解释器锁的多线程程序最可能受益。纯 Python 字节码的 GIL、应用内部互斥、串行阶段、I/O、后台冻结和温控限制都仍然存在。

## 为什么只加 vCPU 不行

本次以 Mobile Terminal `389b0c79479dca2ede556be259317c534858c5e1`、锁定的 [linux-um-arm64 `32e5e10`](https://github.com/zalexdev/linux-um-arm64/tree/32e5e10b81d8882bdaf77b71e4106a941840c750) 和既有本地补丁为基线。调度审查指出的串行区间可以直接在以下代码中确认。

- [Kconfig 的 SMP 说明](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/arch/um/Kconfig#L126)区分了内核、独立进程和共享地址空间的线程。每个 UML vCPU 是一个宿主线程，负责运行客体内核。
- [init_new_context](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/arch/um/kernel/skas/mmu.c#L43) 为每个 `mm_struct` 建立一套 stub 执行状态和 `turnstile`。正常的 `fork()` 有不同的 `mm`，`pthread_create()` 共享同一个 `mm`。
- [userspace()](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/arch/um/os-Linux/skas/process.c#L812) 持有 `turnstile`，完成映射同步、寄存器交接、**整个用户态运行区间**和停止后的状态回读。之后才释放锁、处理系统调用。把自旋时间调成 0、换客体调度器或提高 `CONFIG_NR_CPUS` 都不会增加执行槽。直接删除锁会让多个 vCPU 同写同一份信号帧、TLS 和 futex。

## 借鉴 gVisor 的部分

对照 [gVisor systrap](https://github.com/google/gvisor/blob/9a0f24d632d086609f83fa4dd4080c4dcad678e8/pkg/sentry/platform/systrap/README.md)、[sysmsg 线程与信号栈](https://github.com/google/gvisor/blob/9a0f24d632d086609f83fa4dd4080c4dcad678e8/pkg/sentry/platform/systrap/sysmsg_thread.go#L30)和[控制线程及消息页](https://github.com/google/gvisor/blob/9a0f24d632d086609f83fa4dd4080c4dcad678e8/pkg/sentry/platform/systrap/syscall_thread.go#L83)。两条路径都可以用 `SECCOMP_RET_TRAP` 把宿主系统调用转为 `SIGSYS`，借信号帧保存和恢复执行状态。这里采用共享地址空间中**多个执行线程、一个映射控制线程**的分工，沿用 UML 现有的寄存器转换、Linux 缺页处理和 futex 交接。

没有照搬 gVisor 的调度方式。systrap 的 [subprocess](https://github.com/google/gvisor/blob/9a0f24d632d086609f83fa4dd4080c4dcad678e8/pkg/sentry/platform/systrap/subprocess.go#L167) 管理 `sysmsgThreads` 和待返回用户态的 `contextQueue`；UML 已有 Linux 调度器来选择每个 vCPU 当前的 `task_struct`。再次排队会增加交接，并要求重新处理定时器和 IPI 到执行线程的路由。因此本补丁按 vCPU 编号选择执行槽，只有控制线程共享。它处理的是 UML 为模拟页表而发起的宿主调用，不是代替 Linux 处理客体程序的所有系统调用。

| 路线 | 取舍 |
| --- | --- |
| 本补丁 | 一个 `mm` 对应一个宿主进程，所有 worker 共享宿主页表。线程数按 vCPU 限制，不按客体线程数增长。继续使用 UML 的 `task_struct`、systemd、Docker、hostfs、VGEM 和图形驱动。 |
| 每 vCPU 复制一个独立 stub 进程 | 多份宿主页表需要对每个进程重放映射、撤销权限和处理退出。即使页内容来自同一后备文件，也不能省略跨进程的映射一致性协议。 |
| 直接换成 gVisor | systrap 服务于 Sentry 的执行上下文和内存管理。Sentry 本身实现 Linux 系统调用语义，不能直接嵌入 UML 当作调度器。替换整个后端还需重新验证容器、文件系统及设备接口。本次未移植其代码，也没有对 gVisor 做性能排名。 |

gVisor 对控制消息的读写权限有额外分区。本实现收窄了 worker 过滤器，但 UML stub 的共享内存仍不是对抗恶意代码的安全边界；这两者的隔离保证不同。

## 内核执行协议

```text
客体同一 mm：    task A             task B              task C …
                   ↓                  ↓                   ↓
UML 内核：       vCPU 0             vCPU 1              vCPU N-1
                   ↕ 独立 futex       ↕                   ↕
Android 同一 TGID：worker 0         worker 1            worker N-1
                └────────── 共享一份宿主页表 ────────────────┘
                       控制线程提交 mmap / munmap 和 FD 批次
```

**创建与升级。** `arch/um/kernel/process.c:copy_thread()` 在成功处理共享 `CLONE_VM` 的任务时标记该 `mm`，排除会暂停父线程的 `CLONE_VFORK`。单线程和独立进程仍走原始单 stub。下一次进入用户态时，`kernel/skas/mmu.c:enter_stub()` 在 `turnstile` 内重新检查并按需升级。

`promote_stub()` 先创建替代 stub，完成所有线程的首次 `SIGSYS` 握手，并清空替代进程的初始映射。准备失败时原 stub 仍可用。切换时同时保护 TLB 状态和子进程跟踪表，发布新的线程池，标记 `[0, TASK_SIZE)` 需要重建。新地址空间的首次同步重放所有 present PTE，不能只看上一个 stub 留下的 `_PAGE_NEEDSYNC`。切换后旧进程才进入回收队列。全量重放失败时终止受影响的 stub，避免继续使用不完整的映射。

**线程私有状态。** `kernel/skas/stub_exe.c` 在安装本地过滤器前用 ARM64 `clone` 创建同一线程组中的 worker。每个 worker 的启动栈暂借自身不用于映射批处理的数组，按 16 字节对齐。每个线程注册独立的 `sigaltstack` 并安装过滤器。普通客体指令发起的系统调用仍会被拦截；执行线程在 stub 代码页内仅需 `futex` 和 `rt_sigreturn`，映射、接收和关闭 FD 由控制线程处理。没有把 `clone`、`mmap` 等操作开放给客体直接调用宿主。

`kernel/skas/stub.c` 从信号帧的 `uc_stack.ss_sp` 定位本线程的 `stub_data`，不再仅用同一代码页地址推导。通用寄存器、FPSIMD、FPCR、`TPIDR_EL0`、信号信息、等待字和自旋状态分别保存。客体任务迁移后由目标 vCPU 恢复该任务的状态，worker 并不永久绑定某个客体 TID。

**普通交接。** 线程池发布后，`enter_stub()` 不再获取 `turnstile`。在选择当前 vCPU 对应的 worker 到拷贝完返回的信号帧之间，UML 禁止该客体任务被抢占。`resume_worker()` 只在检查映射和交出运行权时持有 `sync_tlb_lock` 读锁。多个 vCPU 可以同时交接，等待宿主 worker 和执行用户代码都不持该锁。原来的 futex release/acquire 协议继续生效。定时器和 IPI 使用 `tgkill(TGID, TID, SIGALRM)` 通知本 vCPU 正在执行的线程，避免进程级信号随机打断其他 worker。

**缺页、撤销与 COW。** UML 用宿主映射模拟 TLB。新建映射由 `set_ptes` 标记脏区间，不为每次缺页停止全组。`flush_tlb_page/range/mm` 在写锁下禁止新的交接，向处于 `FUTEX_IN_CHILD` 的 worker 发送定向中断，并等待它们交还运行权。等待的是宿主信号处理程序写回 `FUTEX_IN_KERN`，不依赖另一个客体任务先拿到同一把锁。撤销时也检查空洞和已消失的上层页表，避免旧映射在新页表中失去待同步标记。

检查到脏区间或正在提交时，vCPU 释放自己的执行槽，在可睡眠的上下文中进入 `sync_worker_maps()`。在 `sync_tlb_lock` 写锁内，只有一个调用者能把 `syncing` 从假置为真。它负责提交，其余调用者释放锁后用 `wait_var_event()` 等待，不再对正在等宿主回复的 vCPU 做 mutex 持有者自旋。`um_tlb_sync()` 按 `page_table_lock`、`sync_tlb_lock` 的顺序遍历页表，`syscall_stub_flush()` 完成宿主映射批次。`syncing` 覆盖“页表已遍历但宿主尚未提交”的间隙。提交者清除标志，在完整内存屏障之后 `wake_up_var()`。所有调用者都必须重新选取当前 vCPU 的槽并复查区间，期间新到的修改不会被一次旧提交放行。构建脚本拒绝开启 `CONFIG_SPLIT_PTE_PTLOCKS` 的配置，并检查 `.syscall_stub` 不超过一个客体页。

**并发缺页预取。** 上游 `arch/um/kernel/trap.c` 通过下一预期地址和连续命中级别识别顺序访问。两个线程各自顺序写入不同区域时，如果共用一套记录，交错的地址会反复重置预取窗口。已升级的 `mm` 改用当前客体任务 `thread_struct` 内的两项记录，随线程迁移，在创建线程和 `exec` 后清零。仍使用原来的 0、4、16、32 页窗口上限、匿名页检查和批次剩余容量；只改变预测状态归属，不把未授权的区域映射进来。串行模式仍用原地址空间的记录。页表提交本身仍是串行的，不能从计算加速比推导出内存分配带宽。

**故障与退出。** 停组等待上限为 2 秒，启动及控制交接使用约 5 秒的截止时间。正常计算没有这一时间上限。失联时不猜测寄存器状态或强行复用 worker；终止受影响的宿主进程，唤醒所有等待者，让对应的客体任务得到致命信号。正常销毁时先把资源交给 `SIGCHLD` 回收队列，确认宿主线程组退出后才释放共享页。命中待回收队列后跳过活动 `mm` 扫描。单独的 `ptrace` 路径继续使用上游单核策略。

## 代价与兼容性

- 每个已升级且仍存活的 `mm` 额外创建 `N` 个宿主线程，`N` 是本次 UML 的可能 CPU 数，不是编译上限 64。4 KiB 页内核每个 worker 使用 4 页，16 KiB 页内核每个使用 2 页。4 核分别多用 64 / 128 KiB 客体物理内存，8 核多用 128 / 256 KiB，另有宿主线程和内核元数据。ARM64 预留的 stub 虚拟地址范围按最多 8 个 worker 计算，不等于为每个进程预分配物理页。池保留到 `mm` 销毁，不在短暂降到单线程时反复重建。
- 第一次创建线程需要替换 stub 和重放页表。大量 `fork`、`mprotect`、`munmap`、内存回收或极短任务可能抵消收益。比较时同时看 `wall_us` 与包含创建和回收的 `e2e_us`。过多 vCPU 会增加宿主调度压力；没有改变全局线程数、自旋预算、Android 亲和性或网络 RPS。
- 内核与 `stub_exe` 共享初始化布局，必须使用同一次构建的同页大小配对。开关和内核来自 APK，不依赖新盘。独立的 Chromium 修复位于 [uml-gpu](../scripts/uml-gpu)，旧盘要更新该工具才会生效。只在 Wayland 自动模式、忽略 `OMP_NUM_THREADS` 后的 `nproc > 4` 且真实允许集合为 `0-N`、`N >= 4` 时才收窄到 `1-3`，不会把受限父进程扩展到更多 CPU。

## 如何选择核数

| 负载 | 建议与依据 |
| --- | --- |
| 单进程 pthread、OpenMP 等长时间计算 | 先试 4 核开启，确认程序确实创建多个工作线程。需要更高吞吐时再比较 6–8 核。不要只看 CPU 占用，应比较完成同一批数据的时间。 |
| Python 压缩或在原生库中释放 GIL 的任务 | 用实际库的线程数做对照。真机 zlib 在 4 核接近 3 倍，6 与 8 核相近；同样条件下纯 Python 循环仍可能受 GIL 限制。 |
| 短命令、大量缺页或频繁更改权限 | 优先比较关闭模式。若可修改应用，复用线程和已有映射，避免让每次短工作都承担第一次创建池的成本。 |
| 多进程 `make -j` 和多应用桌面 | 进程之间本就能并行。先固定工作总量比较 4、6 核，避免进程数与每进程线程数相乘后超过宿主可调度容量。不能将整数基准的加速比当成编译或浏览器加速比。 |

## 复现

Linux 构建条件见 [README](../README.md)。保留一份未修改基线的内核和配对 stub。每次变更补丁内容应使用新的 `WARP_UPSTREAM_DIR`，避免把新补丁叠到旧实验版本。测试额外需要 `aarch64-linux-gnu-gcc`、交叉 glibc 和 libgomp 静态库、静态 ARM64 BusyBox。以下均在仓库根执行。

```bash
bash scripts/test-uml-parallel-host
bash scripts/build-uml --core-only
bash scripts/build-uml-parallel-test "$BUSYBOX_ARM64"
export ANDROID_SERIAL='已授权的 ARM64 设备序列号'
python3 scripts/test-uml-parallel.py --cpus 4 --mode off --pin
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin --workload openmp
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin --workload syscall --steps 1000
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin --workload fault
python3 scripts/test-uml-parallel.py --cpus 4 --mode off --pin --workload cold --resident-mib 32
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin --workload cold --resident-mib 32
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --pin --observe --steps 16000000 --rounds 2
python3 scripts/test-uml-parallel.py --cpus 8 --mode on --stress
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --guest-kib 16 --stress
```

`--core-only` 生成两套内核、stub、console 和 umnetx，不会构建完整 APK。`--dir` 指向含这组文件及 `parallel-initrd.gz` 的目录。`--mode stock` 必须另传 `--dir` 指向**未应用本补丁**的内核与配套 stub，保留原六份补丁，用相同测试内存盘。要在同一份新内核上做 A/B，请用 `--mode off` 和 `--mode on`。`--pin` 只绑定客体 vCPU，去掉即为自由调度。单次试验用临时 initramfs，不挂载 Debian 盘。所有 Android 命令只应在允许执行临时测试二进制的设备上使用。

`--workload cold` 每个样本新建一个进程，在写入指定大小的匿名内存后开始计时；省略 `--resident-mib` 即为 0 MiB 对照。默认每个单元 5,000 步，比较 `e2e_us` 才会计入首次创建线程和重放映射。用 `--workload compute --steps 5000 --rounds 15` 测复用同一进程时的短任务。

`--workload fault` 每轮映射一片新的匿名内存，默认总计 32 MiB。每个单元顺序写每页的一个字节，`--steps` 是每单元的页数。计时后逐页比对并解除映射。这测的是首次写入的缺页成本，不是连续内存拷贝吞吐。`--observe` 另启宿主采样，会引入扰动，不能用该轮的速度替代正式计时。

有 `qemu-system-aarch64` 时，可用开启 SECCOMP、cgroup v2 PIDs 控制器并支持 `virt` 的 ARM64 Linux 内核做全系统回归。脚本启动一次性外层虚拟机，在其中执行 UML，覆盖多线程、零自旋、单个测试 stub 丢失后的恢复、9 核越界和强制 `seccomp=off` 时的单核回退。另一次在 OpenMP 单线程预热时限制该 UML 进程的 `pids.max`，验证启动线程池返回 `EAGAIN` 后原有串行 stub 仍能完成计算。最后在外层将 `pid_max` 降到 512，用 4 组并发压力测试增加 PID 复用和异步回收压力。故障注入和参数调整只发生在这台不挂宿主盘的虚拟机内。

```bash
bash scripts/test-uml-parallel-qemu "$VMLINUX_4K" "$BUSYBOX_ARM64" 4
bash scripts/test-uml-parallel-qemu "$VMLINUX_16K" "$BUSYBOX_ARM64" 16
```

以下命令安装或更新独立包 `dev.warpterminal.mobile.beta.preview`，验证应用 UID、临时 Debian 盘和 VirGL，不要把 `WARP_BUILD_DIR` 指向日常使用的安装包。部分系统会冻结后台测试进程，测试期间让 Mobile Terminal (Test) 保持前台。

```bash
export WARP_BUILD_DIR="$PWD/build/preview" ORG_GRADLE_PROJECT_warpIsolatedTest=true
bash scripts/build-debug
WARP_TEST_UML_CPUS=4 WARP_TEST_UML_PARALLEL=0 bash scripts/test-device --uml --gpu
WARP_TEST_UML_CPUS=4 WARP_TEST_UML_PARALLEL=1 bash scripts/test-device --uml --gpu
```

省略 `WARP_TEST_UML_PARALLEL` 沿用常规设备测试。`uml-compress.py` 只进入测试 APK，不随应用运行；它在一个 Python 进程内用可释放 GIL 的 zlib 压缩相同的 32 个 512 KiB 数据块，逐块解压并比对，交错测量 1 与 N 线程，排除预热轮。
