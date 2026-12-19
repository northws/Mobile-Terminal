# UML 同一进程内的用户态多核并行

从 v1.0.0 起，ARM64 UML 的 SECCOMP 路径提供实验性并行模式。同一进程的多个线程可以在不同 Android 宿主 CPU 上同时执行用户指令，不需要应用改用 `fork()`。Linux 仍由 UML 提供，APK 不包含 gVisor、Go 运行时或新的虚拟机后端。实现见[内核补丁](../upstream/uml-parallel-stub.patch)，对照数据和已验证范围见[验证记录](verification.md)。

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

**创建与升级。** `arch/um/kernel/process.c:copy_thread()` 在成功处理共享 `CLONE_VM` 的任务时标记该 `mm`，排除会暂停父线程的 `CLONE_VFORK`。单线程和独立进程仍走原始单 stub。下一次进入用户态时，`kernel/skas/mmu.c:enter_stub()` 在 `turnstile` 内重新检查并选出唯一的建池者。建池者设置 `promoting`，放开互斥锁再创建和握手。等待者用 `wait_var_event` 休眠，取得互斥锁后再次确认状态。建池完成或回退时都要清标志并唤醒等待者。

`promote_stub()` 先创建替代 stub，完成所有线程的首次 `SIGSYS` 握手，并清空替代进程的初始映射。准备失败时原 stub 仍可用。切换时同时保护 TLB 状态和子进程跟踪表，发布新的线程池，标记 `[0, TASK_SIZE)` 需要重建。新地址空间的首次同步重放所有 present PTE，不能只看上一个 stub 留下的 `_PAGE_NEEDSYNC`。切换后旧进程才进入回收队列。全量重放失败时终止受影响的 stub，避免继续使用不完整的映射。

**线程私有状态。** `kernel/skas/stub_exe.c` 在安装本地过滤器前用 ARM64 `clone` 创建同一线程组中的 worker。每个 worker 的启动栈暂借自身不用于映射批处理的数组，按 16 字节对齐。每个线程注册独立的 `sigaltstack` 并安装过滤器。普通客体指令发起的系统调用仍会被拦截；执行线程在 stub 代码页内仅需 `futex` 和 `rt_sigreturn`，映射、接收和关闭 FD 由控制线程处理。没有把 `clone`、`mmap` 等操作开放给客体直接调用宿主。

`kernel/skas/stub.c` 从信号帧的 `uc_stack.ss_sp` 定位本线程的 `stub_data`，不再仅用同一代码页地址推导。通用寄存器、FPSIMD、FPCR、`TPIDR_EL0`、信号信息、等待字和自旋状态分别保存。客体任务迁移后由目标 vCPU 恢复该任务的状态，worker 并不永久绑定某个客体 TID。

**普通交接。** 线程池发布后，`enter_stub()` 不再获取 `turnstile`。在选择当前 vCPU 对应的 worker 到拷贝完返回的信号帧之间，UML 禁止该客体任务被抢占。`resume_worker()` 只在检查映射和交出运行权时持有 `sync_tlb_lock` 读锁。多个 vCPU 可以同时交接，等待宿主 worker 和执行用户代码都不持该锁。原来的 futex release/acquire 协议继续生效。定时器和 IPI 使用 `tgkill(TGID, TID, SIGALRM)` 通知本 vCPU 正在执行的线程，避免进程级信号随机打断其他 worker。

**futex 与连续页号。** 只禁用当前 vCPU 的抢占无法让用户线程的原子指令和 UML 的普通读改写互斥。`skas/uaccess.c` 的 `FUTEX_WAKE_OP` 改用 CAS 循环执行 SET、ADD、OR、ANDN 和 XOR，返回成功那次的旧值。连续 128 次比较不匹配返回 `-EAGAIN`，由通用 futex 调用方解锁重试。比较交换入口直接返回 CAS 观察到的值，不再返回预读值。原子访问用 `mmap_read_trylock`、VMA 写权限检查和 `pte_offset_map_lock` 固定可写的普通内存页，直到解除本地映射。缺页交回调用方处理，不在 futex 桶锁下睡眠补页。该保证仅针对这两个入口，不涵盖全部通用 usercopy 路径。`set_ptes` 逐项增加一个 PFN，不按剩余页数跳跃。

**撤销与 COW。** UML 用宿主映射模拟 TLB。`flush_tlb_page/range/mm` 先在 `sync_tlb_lock` 写锁内标记脏区间和空洞清理，关闭发放入口。首个撤销者开始新的 `stop_seq`，并发撤销者增加 `revocations` 引用。首个撤销者放开这把锁后向正在执行的槽发送定向中断，等宿主信号处理程序交还 `FUTEX_IN_KERN`，再发布 `stop_done`；同一代的其他撤销者等待这个确认。在允许重新执行之前，`workers_quiet` 让重复撤销复用确认。调用者仍可能持有页表锁，不能在这里依赖另一个客体任务先获得调度。停组不是异步失效，撤销返回时不能仍有 worker 使用被撤掉的映射。客体任务通过当前 `mm` 保持池存活，旧一代结束、引用归零并提交全部映射前不会重新发放执行权。

**映射提交。** 新建映射不必停组。`enter_stub` 在复制寄存器之前检查是否有待同步工作，提示可能过时，`resume_worker` 必须在读锁内复检。在写锁内只有一个调用者能设置 `syncing`，其他调用者释放执行槽后用 `wait_var_event` 等待。并行提交由 `um_tlb_sync_workers` 完成，单 stub 和内核页表保留 `um_tlb_sync`。

1. 每个池缓存最多 8 个有序半开区间，相邻或重叠时合并。单区间、溢出、重建或撤销一律扫描包围区间。锁内把本轮范围取到局部变量，之后的新更新写入已清空的索引。
2. 在 RCU 读区内按 `page_table_lock`、`sync_tlb_lock` 的顺序取锁，分片检查最多 1,024 个 PTE。`stub_queue_map/unmap` 只排队，命令或 FD 满时返回未处理地址。只有成功入队才在这两把锁内清该项的同步标记。下一片从地址重新查表，不保留跨解锁的页表指针。
3. 退出双锁后，唯一提交者再交给控制线程执行。单纯达到扫描上限不强制发出半空批次；普通缺页若队列有余量，可顺带合并最多三批新到范围，不跨越撤销或重建。关闭发放期间，新的页表修改会再次标记，旧提交返回时不再写 PTE。即使页号已经改变，也必须处理新标记才能恢复执行。该路径依赖锁定上游 `phys_mapping` 只引用 UML 整个运行期间有效的 `physmem_fd`；若引入可关闭的其他后备，需先改造生命周期管理。
4. 提交失败终止对应 stub。提交结束释放 `syncing`，在完整内存屏障后唤醒等待者。所有调用者必须重新选槽和复查状态。构建检查禁止拆分 PTE 锁，要求 `CONFIG_MMU_GATHER_RCU_TABLE_FREE=y`，并检查 `.syscall_stub` 不超过一个客体页。

**并发首次写页。** 已建池的 `mm` 按客体线程记录顺序流，状态随任务迁移，在创建和 `exec` 时清零。4 KiB 匿名写入不再每次多取固定页数：第一处缺页只处理当前页；下一处恰好命中前一窗口末端时，默认把从流起点算起的覆盖长度扩展到 16、32、64、128 页，此后每次最多再覆盖 64 页（含本次缺页）。保留 `prefault=` 字节上限、匿名 VMA 末端、userfaultfd、空 PTE 和命令槽余量检查。提前遇到非空 PTE 或出错时不发布预测末端。单 stub、16 KiB 和读预取沿用原有阶梯。

同一线程开始新流时，只用上一流**再次发生相邻缺页**所确认的跨度作为提示。这不是已写页计数。首个缺页仍不预取，第二个缺页最多扩到 64 页。刚好到达短流的历史跨度后，先试探 16 页，再向下一个二次幂边界扩展。读缺页清空写历史。这样可减少长流的交接，又避免把一次长预取直接当作下一次需求。长短流交替仍可能多占页，尤其是连续写两页就跳走的负载。`prefault=0` 可以关闭推测分配。

**高频系统调用。** 每个执行槽的 UML 端与 stub 端各自判断 futex 所有权交接是否在自旋期内命中。默认上限 10 µs，连续两次命中后才允许 32 µs。普通超时会清零命中计数并跳过后续 16 次自旋。若此前已连续命中至少 8 次，默认 worker 在一次超时后允许下一次交接立刻用普通预算试一次，不延长本次等待。第二次仍超时就正常退避；恢复 32 µs 需要重新命中两次。`resume_worker` 在原有锁内检查停组代号；每次观察到新一代撤销，接下来 32 次发放都禁止加长等待和快速重试，避免与 `mprotect` 争用宿主 CPU。映射控制线程、单 stub 及显式给出的 `seccomp_spin=` 不启用这些加速。没有缓存系统调用结果、改变 futex 所有权协议或跳过客体内核。

**短任务的调度唤醒。** 线程在屏障处进入客体睡眠后，负责它的 vCPU 可能马上变空闲。此时继续让执行线程在 futex 上自旋不能替客体调度器接收新工作。ARM64 SMP 版本改用 Linux 的 [idle polling 协议](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/kernel/sched/idle.c)：在 `TIF_POLLING_NRFLAG` 已设置的 `arch_cpu_idle_enter()` 内短暂检查 `need_resched()`。其他 vCPU 可直接标记待调度，省掉部分调度 IPI 及宿主休眠与唤醒。真正休眠前仍由通用内核原子清除 polling 位、复查待调度标志，退出 idle 时处理排队的远端唤醒。UML 保留原有的信号、`signalfd` 和休眠路径。

- `__switch_to()` 仅在切向 idle 任务时检查出让任务的 `mm` 和本槽。vCPU 只记一次性标记，不保留任务、线程池或寄存器指针。未建池、已失联、显式自旋预算、撤销暂缓期、待提交映射、同步或停组期间，以及时间旅行模式均不申请轮询。状态读取仅用于性能提示，不参与页表同步和运行权发放。
- 每次切换至多试一次，单调钟预算 32 µs。已有调度请求或计时器待处理时不等；轮询中发现任一条件也立即退出。每个 vCPU 连续 16 次未见调度请求后跳过 32 次符合条件的机会，命中会清零连续未命中数。显式 `seccomp_spin=0` 同时禁用交接自旋和这段轮询。通用 polling 位是 ARM64 SMP 构建能力，即使关闭线程池也存在，不能把关闭模式当成旧内核。
- 轮询会消耗宿主 CPU，且处于客体 IRQ 关闭区。它不在钩子中开中断。32 µs 是检查时的预算，不是宿主抢占时的延迟保证；其他中断仍可能推迟到通用 idle 路径处理。

**故障与退出。** 停组等待上限为 2 秒，启动及控制交接使用约 5 秒的截止时间。正常计算没有这一时间上限。失联时不猜测寄存器状态或强行复用 worker；终止受影响的宿主进程，唤醒所有等待者，让对应的客体任务得到致命信号。正常销毁时先把资源交给 `SIGCHLD` 回收队列，确认宿主线程组退出后才释放共享页。命中待回收队列后跳过活动 `mm` 扫描。单独的 `ptrace` 路径继续使用上游单核策略。

## 宿主映射与物理页连续性

ARM64 UML 用同一个后备文件表示客体物理内存。执行进程通过 `MAP_SHARED | MAP_FIXED` 把客体页映射到对应的用户虚拟地址。相邻页只有在权限、文件和偏移等条件都相容时才能合并。若物理页次序颠倒，增加一批中的请求数也不会减少持久的宿主虚拟内存区域（VMA）。达到宿主的 [vm.max_map_count](https://docs.kernel.org/admin-guide/sysctl/vm.html#max-map-count) 上限时，即使还有可用内存，[mmap 也会返回 ENOMEM](https://man7.org/linux/man-pages/man2/mmap.2.html#ERRORS)。调整客体内同名参数不能改变 Android 的上限。

[uml-host-maps.patch](../upstream/uml-host-maps.patch) 在并行补丁之后应用，支持单执行线程和共享地址空间工作线程。它不改变页大小、客体进程的映射布局或用户选择的核数。

1. **减少离散分配。** ARM64 UML 为每 CPU 缓存补充可移动的单页时，如果请求至少有 8 页、整块空闲页充足且补充后仍能保留高水位，尝试从同一迁移类型的伙伴链表取 8 页，按物理页号递增放入缓存。取不到的部分走原分配器。归还的可移动单页排到队尾，避免连续释放后反向复用。每页仍单独检查、分配、计费和回收。该策略可以惠及匿名页和使用这一分配路径的文件缓存页，不承诺所有文件映射都连续。
2. **在宿主映射耗尽时恢复。** ARM64 stub 的 `mmap` 或 `munmap` 返回 `-ENOMEM` 时，尝试解除本执行进程中从零到 stub 代码起点之前的用户映射。stub 代码、控制页、信号栈以及 UML 内核持有的共享后备文件保留。解除成功后，原 `munmap` 的范围已经清除，原 `mmap` 按相同的地址、权限、文件和偏移重试一次。清除或重试失败仍走原错误路径。其他错误不触发回收。这里的上限是每条失败命令一次，同一应用运行期间可能发生多次。
3. **按访问重建。** 客体的页表和内容仍然有效。当用户访问发生缺页，Linux 按原有规则处理权限和写时复制。若 PTE 无待同步标记，UML 在页表锁内检查同一 VMA 和 PMD 中从故障地址开始最多 8 页，遇到空洞、未访问或不可读的页就停止。将需要重建的页交回原映射提交路径，逐页计算权限和偏移。多个工作线程仍由原有同步协议统一提交。SECCOMP 成功回收后在 UML 启动日志记录 `UML host mappings recycled after ENOMEM`，不记录应用内容。

回收会让热点页重新缺页，极端离散访问可能变慢。实际内存不足、Android 系统回收和应用自身堆耗尽仍需独立诊断。`UML ran out of memory on the host side!` 是最终失败提示，单凭这行不能确定是否命中映射上限。

在 Linux 构建环境中使用锁定的 NDK 和静态 ARM64 BusyBox。真机脚本使用独立的 512 MiB UML 和临时 initramfs，不使用应用的 Debian 盘。多设备时设置 `ANDROID_SERIAL`，非默认 ADB 服务端口可传 `--adb-port`。

```bash
bash scripts/build-uml --core-only
bash scripts/build-uml-parallel-test "$BUSYBOX_ARM64"
python3 scripts/test-uml-parallel.py --map-pressure --cpus 4 --mode on
python3 scripts/test-uml-parallel.py --map-pressure --cpus 4 --mode off
```

`map_distribution` 统计 32 MiB 匿名区按虚拟地址排列的连续物理页段数，先测首次分配，再测两次 `MADV_DONTNEED` 后重写。`map_pressure` 隔页读取 70,000 个零页，两轮访问期间另一个线程反复检查共享别名。之后验证私有页、共享写入、`fork` 写时复制和 `PROT_NONE`。最后一个子进程预期收到 `SIGSEGV`，父进程必须完成检查并报告 `map pressure PASS`。`host_map_recycles` 是观察到的恢复日志数，宿主上限较高时可以为零。下方 QEMU 脚本会在一次性外层虚拟机中暂时将上限设为 4,096，用 6,144 个离散页触发恢复，并校验恢复日志。它不会改动 Android 或开发机的内核参数。

## 代价与兼容性

- 每个已升级且仍存活的 `mm` 额外创建 `N` 个宿主线程，`N` 是本次 UML 的可能 CPU 数，不是编译上限 64。4 KiB 页内核每个 worker 使用 4 页，16 KiB 页内核每个使用 2 页。4 核分别多用 64 / 128 KiB 客体物理内存，8 核多用 128 / 256 KiB，另有宿主线程和内核元数据。ARM64 预留的 stub 虚拟地址范围按最多 8 个 worker 计算，不等于为每个进程预分配物理页。池保留到 `mm` 销毁，不在短暂降到单线程时反复重建。
- 第一次创建线程需要替换 stub 和重放页表。大量 `fork`、`mprotect`、`munmap`、内存回收或极短任务可能抵消收益。比较时同时看 `wall_us` 与包含创建和回收的 `e2e_us`。过多 vCPU 会增加宿主调度压力；长自旋可能多占 CPU。没有改变全局线程数、Android 亲和性或网络 RPS。
- 内核与 `stub_exe` 共享初始化布局，必须使用同一次构建的同页大小配对。开关和内核来自 APK，不依赖新盘。独立的 Chromium 修复位于 [uml-gpu](../scripts/uml-gpu)，旧盘要更新该工具才会生效。只在 Wayland 自动模式、忽略 `OMP_NUM_THREADS` 后的 `nproc > 4` 且真实允许集合为 `0-N`、`N >= 4` 时才收窄到 `1-3`，不会把受限父进程扩展到更多 CPU。

## 如何选择核数

| 负载 | 建议与依据 |
| --- | --- |
| 单进程 pthread、OpenMP 等长时间计算 | 先试 4 核开启，确认程序确实创建多个工作线程。需要更高吞吐时再比较 6–8 核。不要只看 CPU 占用，应比较完成同一批数据的时间。 |
| 分阶段短任务，反复等待其他线程 | 先复用 4 个工作线程，即使配置 8 个 vCPU 也不必开满线程。额外线程会增加屏障等待和宿主调度竞争；用 `--case barrier:4 --case barrier:8` 在同一 8 核配置上对照。 |
| Python 压缩或在原生库中释放 GIL 的任务 | 用实际库的线程数做对照。真机 zlib 在 4 核接近 3 倍，6 与 8 核相近；同样条件下纯 Python 循环仍可能受 GIL 限制。 |
| 短命令、大量缺页或频繁更改权限 | 优先比较关闭模式。若可修改应用，复用线程和已有映射，避免让每次短工作都承担第一次创建池的成本。 |
| 多进程 `make -j` 和多应用桌面 | 进程之间本就能并行。先固定工作总量比较 4、6 核，避免进程数与每进程线程数相乘后超过宿主可调度容量。不能将整数基准的加速比当成编译或浏览器加速比。 |

## 复现

Linux 构建条件见 [README](../README.md)。保留一份未修改基线的内核和配对 stub。每次变更补丁内容应使用新的 `WARP_UPSTREAM_DIR`，避免把新补丁叠到旧实验版本。测试额外需要 `aarch64-linux-gnu-gcc`、交叉 glibc 和 libgomp 静态库、静态 ARM64 BusyBox。以下均在仓库根执行。

```bash
bash scripts/test-uml-parallel-host
bash scripts/build-uml --core-only
python3 scripts/test-uml-mapping-model.py "${WARP_UPSTREAM_DIR:-.upstream}/uml-kernel"
python3 scripts/test-uml-mapping-model.py "${WARP_UPSTREAM_DIR:-.upstream}/uml-kernel" --sanitize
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
python3 scripts/test-uml-parallel.py --cpus 4 --mode on --futex
```

`--core-only` 生成两套内核、stub、console 和 umnetx，不会构建完整 APK。`--dir` 指向含这组文件及 `parallel-initrd.gz` 的目录。`--mode stock` 必须另传 `--dir` 指向**未应用本补丁**的内核与配套 stub，保留原六份补丁，用相同测试内存盘。要在同一份新内核上做 A/B，请用 `--mode off` 和 `--mode on`。`--pin` 只绑定客体 vCPU，去掉即为自由调度。单次试验用临时 initramfs，不挂载 Debian 盘。所有 Android 命令只应在允许执行临时测试二进制的设备上使用。

`--workload cold` 每个样本新建一个进程，在写入指定大小的匿名内存后开始计时；省略 `--resident-mib` 即为 0 MiB 对照。默认每个单元 5,000 步，比较 `e2e_us` 才会计入首次创建线程和重放映射。用 `--workload compute --steps 5000 --rounds 15` 测复用同一进程时的短任务。

`--workload fault` 每轮映射一片新的匿名内存，默认总计 32 MiB。每个单元顺序写每页的一个字节，`--steps` 是每单元的页数。计时后逐页比对并解除映射。这测的是首次写入的缺页成本，不是连续内存拷贝吞吐。`--observe` 另启宿主采样，会引入扰动，不能用该轮的速度替代正式计时。

### 并发复核矩阵

[steady 探针](../scripts/test-uml-steady.c)另用 96 个等量单元，允许 1、2、3、4、6、8 线程，在固定 vCPU 数内改变宽度。`packed` 和 `spread` 均按线程编号轮转分工、每轮新写 30 MiB 匿名内存，前者连续排列，后者每个单元起点相隔 8 MiB。计时后每页比对，虚拟跨度不是物理驻留量。`revoke` 默认每轮做 128 次权限切换，轮换一个线程验证访问结果，所有线程确认后才开始下一次。`cold` 每轮在新进程内创建线程，按 `e2e_median_us` 比较；其他项目按 `wall_median_us` 比较。不要与旧的 32 单元成绩直接合并。

`syscall` 固定做 96,000 次 `SYS_gettid`，`mixed` 同总量轮换 `gettid/getpid/getuid/clock_gettime/sched_getaffinity`，直接发起系统调用并检查结果。写页用例可通过 `--unit-kib` 调整每个单元大小（默认 320 KiB），`--prefault-kib 0` 禁用预取。每轮停止计时后先用 `mincore` 统计客体驻留页，再读回校验；`startup-summary.csv` 中的 `pages_written/pages_median/pages_max` 分别为每轮写入页数、实测轮驻留页中位数和最大值，不能当作 Android 整个进程的 RSS。

`--case barrier` 单独测试短任务同步，不加入默认七项。复用同一进程的固定线程组，默认每轮 256 个阶段；每阶段共 96 个整数任务，每个任务迭代 32 次，末尾调用一次 `pthread_barrier_wait`。不同线程数的总工作量保持一致。计时外核对每个线程的计算结果、共同 PID 和不同 TID。直接运行 `scripts/test-uml-parallel.py --steady barrier --steps 32` 可以改变阶段数，范围 1–4,096。它测的是整轮计算与同步，并非单个 futex 的延迟。

[矩阵脚本](../scripts/test-uml-review.py)交错轮换配置和负载的顺序，默认每组独立启动 3 次，每次预热 1 轮、正式 9 轮。以下 `$old` 指保存了 `bfbab85` 内核和匹配 stub 的目录；将本轮生成的 `parallel-initrd.gz` 也放入其中。若设置了自定义构建目录，相应调整 `new`。不要并发运行两个 ADB 矩阵。输出目录保留原始日志、输入哈希、启动中位数和撤销延迟 CSV，输入未改变时可用原命令续跑。`matrix.json` 含设备序列号和本机路径，请勿直接公开。

```bash
new=build/uml
python3 scripts/test-uml-review.py --cpus 4 --pin --variant base="$old" --variant cohort="$new" \
    --case barrier --case syscall --case mixed --case packed --case spread --case compute --case revoke --output build/timed4
python3 scripts/test-uml-review.py --cpus 8 --pin --variant base="$old" --variant cohort="$new" \
    --case barrier:4 --case barrier --case syscall --case mixed --case packed --case spread --case compute --case revoke --output build/timed8
python3 scripts/test-uml-review.py --cpus 8 --pin --variant base="$old" --variant final="$new" \
    --case revoke --case syscall --case mixed --case packed --case spread --case compute \
    --case syscall:4 --case mixed:4 --output build/parallel8
python3 scripts/test-uml-review.py --cpus 4 --pin --variant reference="$old" --variant final="$new" --output build/review4
python3 scripts/test-uml-review.py --cpus 4 --pin --mode off --case compute --case syscall --case packed \
    --variant reference="$old" --variant final="$new" --output build/review-off
python3 scripts/test-uml-review.py --cpus 8 --pin --variant final="$new" --case compute:1 --case compute:4 \
    --case compute:6 --case compute:8 --case syscall:4 --case syscall:8 --output build/review8
python3 scripts/test-uml-review.py --cpus 4 --pin --variant split="$new" --tune split=0 \
    --variant ranges="$new" --tune ranges=1 --variant early="$new" --tune early=2 \
    --variant combined="$new" --tune combined=3 --output build/review-factors
python3 scripts/test-uml-review.py --cpus 4 --pin --variant final="$new" --metrics --resident-mib 32 \
    --case cold --case packed --case spread --case revoke --case syscall --output build/review-stats
python3 scripts/test-uml-parallel.py --cpus 8 --width 4 --steady syscall --steps 2000 --pin --observe --metrics
```

`uml_parallel_tune=0..3` 是诊断掩码，低位启用稀疏索引，高位启用复制前提示，默认 3。四组共用正确性修复、停组、分片提交及当前预取策略。`0` 不是旧内核。`--futex` 单独检查私有、共享、别名计数，旧值比较、PI、robust 持有者退出和 COW。重映射测试每轮在撤映射时确认 `EFAULT`，重建后确认可写，共 64 轮，最多用 4 个测试 CPU。

`--metrics` 打开默认关闭的聚合统计。客体 root 可读 `/proc/uml_parallel_stats`，按 vCPU 累积直方图，测试盘在用例前后各读一次。关机时 `UML parallel stats:` 是本次启动总计，包含预热和启动开销。`n` 为事件数，`sum` 为总值，`p95_le/p99_le` 是直方图桶上界，不等于应用延迟的实测分位数。未发生的事件不输出。关闭时不分配直方图。

- `promote_*_ns` 区分内存分配、启动进程、握手、清理、页表重放。`promote_first_ns` 从发布池到首次发放运行权，已包含重放，不能再加一次。
- `idle_poll` 的 `n` 是进入短轮询的次数，`sum` 是退出时看到调度请求的次数，不等于省去的 IPI 数。`idle_poll_ns` 按各 vCPU 累加经过时间，包含宿主调度延迟，不是整机功耗或应用墙钟。
- `map_ptes/map_dirty` 记录检查和实际排队的 PTE 项，`map_ranges/map_overflow` 记录扫描区间数和索引溢出。`map_lock_ns` 只计取得两把锁后的扫描时间，`map_wait_ns` 是等待提交者的时间。`map_batch_commands/fds/final` 按提交原因分别计数，耗时见 `map_command_ns/map_fd_ns/map_final_ns`。
- `stop_active/stop_reuse/stop_error` 记录发信号的槽数、复用和失败。`stop_ns` 包含等同代确认，`stop_lock_ns` 只计第一段写锁。`resume_early/retry/copy` 区分提前跳过、锁内拒绝和复制次数。
- `kernel_*` 和 `stub_*` 分别统计执行槽两端的自旋命中、futex 调用、实际睡眠和从交还执行权到被观察的延迟。`map_kernel_*` 和 `map_stub_*` 单列映射控制线程的应答，避免混入执行槽。`--observe` 的 `sampled_tgid` 累加相同 worker 集合的有效窗口，不包括映射控制线程。`--steady syscall` 和 `--steady mixed` 只报告采样结果，不要求系统调用密集程序达到计算基准的并行阈值。浏览器指标另见[亲和性对照](uml-chromium.md#chromium-亲和性对照)。

### 映射批次和宿主调度

固定 8 个 vCPU，分别测试 4、6、8 个客体线程。第一条命令固定工作量比较速度，第二条只切换稀疏索引和单区间，另加 `--metrics` 换输出目录重跑可分析成本。后两条独立采样，分别对照 4 / 8 线程。不要把诊断和正式计时混算。

```bash
python3 scripts/test-uml-review.py --cpus 8 --pin --variant cohort=build/uml --output build/load8 \
    --case barrier:4 --case barrier:6 --case barrier --case compute:4 --case compute:6 --case compute \
    --case syscall:4 --case syscall:6 --case syscall --case mixed:4 --case mixed:6 --case mixed
python3 scripts/test-uml-review.py --cpus 8 --pin --variant range=build/uml --tune range=2 \
    --variant cohort=build/uml --tune cohort=3 --case packed --case spread --rounds 7 --output build/ranges8
python3 scripts/test-uml-parallel.py --cpus 8 --width 8 --steady packed --rounds 7 --pin --observe
python3 scripts/test-uml-parallel.py --cpus 8 --width 8 --steady syscall --steps 3000 --rounds 7 --pin --observe
```

`--observe` 只采集本次启动的 stub。`host_schedule` 按 `controller` 和 `workers` 分别汇总 Android `/proc/<tgid>/task/<tid>/schedstat` 的三列增量：运行纳秒、已就绪但等待调度的纳秒、调度次数。线程集合必须相同，时间窗口至少 90 ms，累加器不得倒退。原有重叠判据仍只统计执行线程；`--steady barrier/packed/spread/revoke` 只报告样本，不强制计算负载的重叠门槛。队列等待不包括 futex 阻塞，未包含 UML 内核线程，也不是整机负载。若设备禁用调度统计，计数为零不代表没有竞争。

`--metrics` 的探针前后快照可按 vCPU、事件先相减，再累加 `count` 和 `sum`。平均末批命令数是 `map_batch_final.sum/count`，平均末批时间是 `map_final_ns.sum/count`。另查 `map_batch_commands` 与 `map_batch_fds` 的提前提交次数。`map_wait_ns` 汇总等待提交者的各线程时间，能相互重叠；不要和提交耗时相加或相减来推断宿主 `mmap` 用时。

### 模拟和隔离 APK

有 `qemu-system-aarch64` 时，可用开启 SECCOMP、cgroup v2 PIDs 控制器并支持 `virt` 的 ARM64 Linux 内核做全系统回归。脚本启动一次性外层虚拟机，在其中执行 UML，覆盖多线程、零自旋、单个测试 stub 丢失后的恢复、9 核越界和强制 `seccomp=off` 时的单核回退。另一次在 OpenMP 单线程预热时限制该 UML 进程的 `pids.max`，验证启动线程池返回 `EAGAIN` 后原有串行 stub 仍能完成计算。再运行 futex 和带统计的离散缺页测试。最后在外层将 `pid_max` 降到 512，用 4 组并发压力测试增加 PID 复用和异步回收压力。故障注入和参数调整只发生在这台不挂宿主盘的虚拟机内。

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
