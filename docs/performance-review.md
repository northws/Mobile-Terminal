# beta 性能审查：改动、实测与限制

基线为 `ce0b79d54481444ec572a27902a675492cbaa504`。本轮在荣耀 MagicPad3 Pro 上确认了两件事：8 线程交替撤销和恢复内存权限时，等待变短；编译时，UML 现在能把时间计入用户态，但 Android 并没有因此给它更多物理核。高频系统调用和 Chromium 播放仍需优化。这里按原审查编号说明实现和取舍，表中“已实现”指代码路径已改，不代表每项性能预期都经实测证实。

## 在 UML 内选择编译并发

新版 Debian 模板已带 `uml-jobs`。旧盘不需要格式化：用文件交换导入仓库的 [scripts/uml-jobs](../scripts/uml-jobs)，在 Debian 中运行 `sudo install -m755 ~/Downloads/uml-jobs /usr/local/bin/uml-jobs`。升级内核后正常关闭并重新启动 UML。仅复制这个工具不会更新 Mesa、Vulkan ICD、VA 驱动或 Chromium；图形链路的测试使用配套新模板。不要用测试盘覆盖个人盘。

```bash
nproc
grep -o 'uml_host_cpus=[0-9]*' /proc/cmdline
uml-jobs
make -j"$(uml-jobs)"
make -j"$(uml-jobs --interactive)"
make -j"$(UML_JOB_MIB=512 uml-jobs)"
```

- Android 读取 `online`、`core_ctl/global_state` 和各簇 `enable/max_cpus`。界面分别显示在线、当前未暂停数和策略上限。启动参数 `uml_host_cpus` 传的是**上限快照**，不把空闲停核视作永久限制。厂商接口不可读则按在线数估计，连在线数也不可读则不传值。应用权限与 ADB shell 可读范围可能不同。
- 默认取 `min(nproc, 上限 + 2, (MemAvailable MiB − 256) / UML_JOB_MIB)`，向下取整，至少 1。每任务默认预留 256 MiB。允许最多两个额外任务用于覆盖等待，不保证最快。`--interactive` 先限制到上限内，再留出一个核，若客体 CPU PSI 的 `some avg10` ≥20% 再少一个任务。两种模式都受内存限制。未提供上限时按客体可用核数计算。
- 每次调用只建议一次，并不在编译中改变作业数。工具只在调用 `nproc` 时忽略两个 OpenMP 限制，不改全局环境、Android 亲和性或系统策略。内存预算是经验值，链接大型目标应单独限并发。下文 GCC 测试刻意固定 `-j8`，不是该策略与固定并发的胜负测试。

## 对照审查逐项核对

### 1. 内核、内存、同步与中继

[内核增量补丁](../upstream/uml-runtime-perf.patch) 应用于既有九个补丁之后。宿主多线程仍使用同地址空间 worker，不靠增加进程模拟同一进程内并行。锁定的 ARM64 UML 上游为 `32e5e10b81d8882bdaf77b71e4106a941840c750`。

| 项目 | 实现和保留的边界 |
|---|---|
| 1.1 worker 恢复 | 每个 worker 用按缓存行对齐的授权锁，交接完成后再做宿主唤醒。撤销方先公布撤销，再逐个同步授权锁，确认停组。恢复时检查撤销、静默、提交和未提交区间，仍有共享状态读取。 |
| 1.2 映射 FD | 无 FD 的批次跳过 `recvmsg`，需要 FD 时核对实际接收。不让全客体 RAM 的 `physmem_fd` 常驻执行客体代码的进程，普通映射仍有 `SCM_RIGHTS` 成本。 |
| 1.3 映射提交 | `flush_worker_batch` 后允许当前提交者最多再收四轮新范围；重建、清洞或撤销必须遵循原有同步边界。没有仅靠页表存在或代次猜测就放行非缺页线程，同址撤销再映射必须可区分。 |
| 1.4 信号上下文 | 批量复制通用寄存器；`SIGSYS` 只取系统调用号，计时器和缺页不用复制整个 `siginfo_t`。逐寄存器比较和比较 FP 数据的试验无稳定收益，未保留。任务迁移、信号返回和调试路径仍完整恢复 FPSIMD，未使用未验证的所有者缓存。 |
| 1.5 停组 | 等待方使用带超时的 futex，worker 停止按 50 ms 窗口重查、保留 2 s 截止条件；唤醒覆盖交接和撤销等待者，避免轮询 `sched_yield` 长期争抢运行时间。 |
| 1.6 sync_file | 注册后在进程上下文先尝试非阻塞探测，后续使用高优先级工作队列，已解除监听时直接释放。不在持有 socket/waitqueue 锁的回调中执行任意 fence 回调。 |
| 1.7 umnetx | [网络补丁](../upstream/umnetx-perf.patch) 使用带头游标的队列、栈内组包、按 poll 就绪事件处理、非阻塞待写队列和半关闭。解析对端窗口缩放，自身通告 scale 0。通道阻塞时有界排队，超限或致命错误中断，不能无限缓存。转发空队列直接尝试发送，UDP 有界排空；未另接 recvmmsg。 |
| 1.8 其他 | 内核自旋状态移出共享页，撤销冷却只在切换时写标志；NAPI 部分批不再多排一次。空闲轮询 32→8 µs、退避门槛 16→4，保留时钟读数。HostFS 每个打开目录保留 16 KiB 缓冲和位置，短读不吞条目。并行预取不读在途槽位；低映射余量恢复最多 64 页、8 个物理连续段，PCP 在高水位下依次尝试 5/4/3 阶。回收按 mincore 裁剪首尾、单次上限 4 MiB，提前查水位。复用每 vCPU 跳板栈，推迟计算等待截止时间。保留 futex 用户地址访问检查，RCU 页表存活不等同于 VMA 权限有效。 |

**CPU 记账**：在 SECCOMP 或 ptrace 等待用户执行返回期间，通过线程局部标志让 UML 定时器识别用户态。它修复了本次 GCC 负载的 user 恒为零问题；被宿主抢占或等待交接的时间仍可能计入客体。实际占用要和 Android 进程树、每核时间及调度数据一起看。

### 2. Wayland 和视频

| 项目 | 实现和保留的边界 |
|---|---|
| 2.1 Mesa | 仅 VirGL、Wayland 和单采样直显使用上一帧 fence 节流；失败及非直显路径保留当前帧同步。回读前还有 VirGL 同步，不能推算为固定每帧节省 5–22 ms。 |
| 2.2 Vulkan 视频槽 | 8 个执行槽和输入、输出各 16 项图像缓存分离，描述符随输入、帧缓冲随输出。淘汰前等待相关引用，定期清理，不取消资源生存期约束。 |
| 2.3 Mode 6 | `textures.sock` 在同一安装包内使用 32 字节头、每连接 16 项缓存；接收方核对注册 ID，后续可只发槽和 ID，无法取得 ID 时仍传递完整句柄。断连清理，保留逐帧 fence。不能只替换其中一个私有端点。 |
| 2.4 Chromium | 空闲 SharedImage 上限 6→12，仍等待已验证的释放令牌；移除导入后重复 GL flush。Mode 4 以整平面复用缓冲代替逐行 socket 读取。扩大空闲池不等于帧都能及时回收。 |
| 2.5 直显 | SurfaceControl 只在几何、层次、可见性或透明度改变时下发相应属性。先检查已完成的 release fence，否则继续异步等。未在 TAWC 确认接管前跨线程回复成功，未移除 X11 回退中的所有等待。 |
| 2.6 MediaCodec | 输入先以零超时尝试，拥塞时先排输出并缩短等待；操作率受编解码器能力约束，配置失败降级。Mode 5 改用细粒度等待及几何缓存。未假定所有 ImageReader 输出都可接收 setFence，仍保留真正释放前的等待。未全面改成回调式解码器。 |
| 2.7 VA-API | 新客户端用 Mode 8 直接传 NV12，旧 Mode 7 保留 I420。合并色度行处理并核对 stride 和最后一个样本；不假设两个 Java 平面可连续越界访问。合发头和包体，复用 udmabuf 设备，连续 PRIME 平面整块复制。外部 DMA-BUF 未做跨生命周期常驻映射。 |
| 2.8 GL 同步 | 池命中时不重复查 GL 错误。未跳过上下文切换时的跨上下文等待，未实现完整 GLES EGLImage 缓存和按退役状态优先的池淘汰；缓冲退役前不能复用。 |

### 3. Vulkan 转发

| 项目 | 实现和保留的边界 |
|---|---|
| 3.1 RPC | 同步请求捎带已录制命令，服务端把待发 ACK 和回复合发。256 KiB 有界批处理，新增描述符更新、释放命令缓冲、重置查询池、裁剪命令池四类无返回值命令。不能预先伪造 VkResult。 |
| 3.2 描述符模板 | 每批至多 64 项，紧密且满足对齐要求时直接使用对应数据，避免逐项同步交接。 |
| 3.3 多映射 | 上传随批发送，差分下载最多合并 16 个请求，按原序收回复。只对连续查询同一信号量且计数不变的情况去重。未将 TRANSFER_DST 当作唯一 GPU 写来源；尚无覆盖全部间接写入的脏区追踪。 |
| 3.4 WC 内存 | DOWNLOAD_RANGE 用已发数据更新影子，压缩差分减少重复扫描，较大显式上传用 iovec。保留双向并发修改的冲突合并，未一律覆盖宿主新写入，也未将所有扫描手写为 NEON。 |
| 3.5 客户端预读 | 64 KiB 预读，连接边界重置游标，大包处理剩余数据后直接收取。 |
| 3.6 映射内存 | 大映射按需分配匿名页，已绑定、显式同步且不回读的映射只分配一份客户端存储。不能证明不读回时仍保留影子，未删除所有服务端副本。 |
| 3.7 WSI 和查询 | 缩窄 scanout 屏障；SHM 每槽复用命令、栈内 stage 和 ARM64 NEON 转色，内部 acquire 不触发无关同步。每队列复用尾 fence，设备销毁前清理；fence 分片等待去掉固定睡眠，timeline 保留退避。大纹理按多层/深度打包。仅缓存部分扩展信息，未做全部格式、临时探测设备和函数地址缓存，未把所有 scanout 等待移出锁。 |

### 4. 终端与 Android

| 项目 | 实现和保留的边界 |
|---|---|
| 4.1 Rust | 64 KiB 写缓冲、最多 32 KiB 连读，复用文本和编码容量、消除不变的样式事件。子进程状态由 SIGCHLD 门控，整头读取，输入立即尝试写 PTY。release 开启 fat LTO、单 codegen unit、panic abort。启动事件新增可选命令 ID；截断并封存后只静默匹配 ID 的命令块，下一次 preexec 恢复。原始终端、状态、结束、提示符仍转发。备用屏幕沿用已有抑制，不把所有 TUI 永久静默。 |
| 4.2 流处理 | 64 KiB 帧缓冲，不查询 available；合并已到齐的相邻原始帧，不跨 JSON 边界。IO 线程用 JsonReader 解析有类型事件，握手和发送仍兼容协议 2。容量 4 的通道施加背压，主线程每批发布一次输出修订，累计约 7 ms 后让出执行，不宣称硬帧时限。移除纯丢弃 stderr 的协程，写缓冲 16 KiB。 |
| 4.3 命令块 | 惰性物化当前行，1024 字符构建器、BMP 快路、分段文字及有界样式缓存。同步提供首帧，完成后不常驻观察。仍按真实换行冻结；没有把无换行长串强行分成多个展示行，否则可能改变回车覆盖、自动折行和复制结果。 |
| 4.4 Compose | IME 只按可见状态变化更新，菜单只更新活动项边界，拆分工具栏、输出、状态和输入区域；独立窗口只读所需标题。修正入口及热路径 baseline profile。未以调试包推断发行包 AOT 收益。 |
| 4.5 启动和安装 | 延迟初始化，普通 Bash 启动与图形准备重叠，提前建 X11 目录，缓存 runner，不永久缓存可变账户。服务持有 UML 程序坞快照与图标，文件观察替代定时重扫，启动等待改用 Deferred。去重鼠标/指针通知，触控避免基本类型装箱。稀疏盘用 128 KiB 缓冲、LongArray 扫描，完整下载边收边校验，续传重验。tar 块读仍做 canonicalPath 检查。控制台按信号收子进程、保留分片输入。 |

## 复测

先按 [构建说明](../README.md) 准备 SDK、固定依赖和环境变量。`test-host` 运行主机测试；`test-uml-jobs.py` 可单跑。Linux 主机提供 GNU patch，使用独立源码树；内核增量可在已应用完整旧九补丁的树上继续。`--core-only` 不会重建 Chromium 和图形驱动，图形测试要用配套镜像与本地库。不要把本轮镜像的 SHA 用作旧版已发布资产的下载校验值。

```bash
bash scripts/test-host
python3 scripts/test-uml-jobs.py
bash scripts/build-uml --core-only
bash scripts/test-uml-parallel-qemu "$ARM64_KERNEL_4K" "$BUSYBOX_ARM64" 4
bash scripts/test-uml-parallel-qemu "$ARM64_KERNEL_16K" "$BUSYBOX_ARM64" 16
```

按[多核复测流程](uml-parallel.md#复现)准备新旧两套含 initramfs、内核和匹配 stub 的输出目录，设置 `ANDROID_SERIAL`，保持 ADB 连接，重复下列负载。`old` 是已支持并行、回收、预取的 beta 内核，不是单核上游。不要开启额外统计再与无统计结果混合。

```bash
for workload in syscall packed mixed revoke; do
    for directory in "$OLD" "$NEW" "$NEW" "$OLD"; do
        python3 scripts/test-uml-parallel.py --dir "$directory" --cpus 8 --width 8 \
            --mode on --steady "$workload" --rounds 9
    done
done
python3 scripts/test-uml-parallel.py --dir "$NEW" --cpus 8 --mode on --stress
```

安装 `-PwarpPerfTest=true` 生成的 debug 和 AndroidTest APK（与已有用户包分开），运行下列前台测试。测试会创建临时盘并占用设备前台；测试前确认设备空闲，期间不要切换窗口。`--perf` 选择隔离包。`uml-default-video` 只播放，不发送输入或创建后台计算；`--first` 改变客体亲和性策略测试顺序。`--parallel` 控制进程内并行，和 `--first off` 不是同一个开关。

```bash
python3 scripts/test-uml-chromium-affinity.py --perf --pairs 1 --cpus 6 --workers 2 \
    --memory-mib 2048 --mode uml-affinity --video "$VIDEO" --output build/mixed.json
python3 scripts/test-uml-chromium-affinity.py --perf --pairs 1 --cpus 6 \
    --memory-mib 2048 --mode uml-default-video --video "$VIDEO" --output build/video.json
python3 scripts/test-uml-chromium-affinity.py --perf --pairs 1 --cpus 6 --parallel off --first off \
    --memory-mib 2048 --mode uml-default-video --video "$VIDEO" --output build/serial.json
```

[真机、模拟和主机结果](verification.md)记录了环境、数据、失败和范围。下一步优先在同一片源和功耗条件下把 release token、Viz 提交、Wayland 交接和 Android 呈现按帧关联；不靠关闭同步来“消除”等待。系统调用应分别测 worker 交接、宿主可运行队列和 UML 内核处理时间，再决定是否改同步策略。
