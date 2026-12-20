# UML 物理内存后备、空闲页归还与写页预取

**从 v1.1.0 起，正式包默认按宿主内存余量和启动探测结果选择共享内存或临时文件。** [物理内存后备](../upstream/uml-ram-backing.patch)与[空闲页归还](../upstream/uml-memory.patch)适用于 ARM64 的 4 和 16 KiB 内核，无需替换 Debian 盘，也不改变客体配置的 RAM。自适应预取只改动 4 KiB 并行线程池的匿名写缺页。见[真机对照结果](verification.md)。

## v1.1.0 实现

### 启动时选择后备

新版内核第一次创建共享内存时显式传入 `MFD_EXEC`。仅当宿主返回 `EINVAL` 时去掉此标志重试一次，以兼容旧内核。对于 `EACCES` 或 `EPERM`，不重试创建共享内存。能否使用共享可执行映射仍由实际映射和清零探测决定。

Android 上原先的物理内存文件位于应用缓存目录，打开后立即移除文件名，映射仍由底层文件系统管理。测得的 F2FS 设备上，大数组反复跨页写入会触发大量脏页回写和重复写缺页。采用 `memfd` 后，同一物理页在所有 UML 进程中仍共享同一文件描述符对应的偏移，内核以可换出的共享内存保存内容。客体文件系统、虚拟磁盘、HostFS 和其他临时文件保持原状。

| 启动参数 | 行为 |
| --- | --- |
| 不指定或 `uml_ram=auto` | 默认。检查宿主容量和可用内存，再尝试共享内存。 |
| `uml_ram=file` | 直接使用原临时文件。设置 → 资源与磁盘里关闭“优先使用共享内存”会在下次启动传入此参数。 |
| `uml_ram=memfd` | 仅供受控测试。略过容量门槛，仍需通过实际映射与回收检查。 |

自动模式在 UML 解析完内存参数后读取宿主 `/proc/meminfo`。若客体请求量为 R，要求 R 不超过宿主总内存的一半，`MemAvailable` 至少为 R/2 加 512 MiB，且 `MemAvailable + SwapFree/4` 至少为 R 加 512 MiB。这样即使交换空间很大，也至少要有一半客体容量的可用内存和额外余量。无法读出总量或可用量时直接用文件。该门槛是启动时的经验值，不预留宿主内存，也不承诺后续一定有足够空间。

内核用 `MFD_CLOEXEC` 建立稀疏对象，设置大小后封住缩小、增长和继续加封的操作。启动时只向保留区之后的第一页写一个非零标记，在真正的内核地址区间映射完整的共享读写可执行视图，执行 `MADV_REMOVE` 并从同一描述符读回零。创建、定长、封印、写入、映射、移除或读回失败都在交给客体前清理并回退。启动日志中的 `UML RAM backing: memfd` 或 `UML RAM backing: file` 表示最终选择。已运行的实例需要正常关闭后再启动，运行中不迁移物理页。

内存紧张时，Android 仍可能换出共享页或终止进程。页面回收不能防止全部 OOM。若遇到后台进程容易被回收或宿主明显变慢，先减少客体内存或关闭共享内存偏好。普通文件也会消耗缓存和存储空间。

### 批量归还物理页

1. `scripts/build-uml` 为两种页大小启用并检查 `CONFIG_PAGE_REPORTING`。UML 启动时从自己的物理内存分配一个测试页，写入非零值，尝试释放并检查重新读取为零。不支持、分配失败、关闭功能或开启页毒化时不注册。不会改动 Android 全局参数或 Debian 镜像。
2. Linux 的延迟工作在收到通知后约两秒开始，从伙伴分配器隔离至少 64 KiB 的空闲块。只有报告框架可重新将它们交给分配器。原框架每次最多隔离 32 块，16 KiB 客体最大块达 16 MiB，仅靠块数无法保证小内存客体仍有足够空闲页。ARM64 UML 在每个 order 上将容量再限制为 `min(32, 16 MiB / 块大小)`。按小到大扫描，换到更大 order 时已有的条目也算在内。每次隔离前按高水位再保留 16 MiB 余量，达不到就停止从该链表取页。解锁后报告，返回前再交还页面。非 UML 架构保持原容量。
3. 回调先校验整个批次的长度、对齐和普通物理内存 PFN 范围，再按物理偏移排序。只合并相邻且都在本批隔离列表内的区间。每次最多处理 4 MiB。普通文件根据 `mincore` 裁掉两端未驻留的页，整段未驻留时跳过。共享内存则对完整的隔离区间执行 `MADV_REMOVE`，连同已换出的内容一起丢弃。`mincore` 仍用于统计操作前的驻留量。所有共享别名都会清零，因此只能释放客体已经隔离的空闲页，回调不保留任何地址。
4. 失败的批次不标记为已报告，框架收回隔离页。`EINTR` 和 `EAGAIN` 可在后续扫描重试，其他宿主错误由独立工作项注销报告器，避免在回调内等待自己结束。`/proc/uml_reclaim` 仅允许客体 root 读取。`resident_bytes` 累加成功操作前观测到的驻留字节，`calls` 只计成功处理且观察到驻留页的区间，`errors` 统计宿主调用错误。重复利用同一物理页可被多次计入，计数不是净节省量，也不等于 PSS。完全不驻留的文件块可能仍占磁盘空间。

### 自适应写页预取

保留原有每线程状态。第一处缺页只处理自身，后续缺页如果正好落在上一窗口末尾，才将上一段长度记为已走过的跨度。遇到与预期地址相差至少 64 页的跳转，若连续序列的已走过跨度重复且小于 64 页，就启用短窗口。短窗口从至少 4 页的总跨度开始，在再次命中已知边界时只向前额外预取 3 页。更长的顺序访问继续扩大窗口，已证实的长流回到原策略。读缺页、创建线程与 exec 清除对应的写历史。

此判断看不到窗口内部的真实访问，不将推测页误计为实际写入。原来的 VMA 末尾、页表边界、已存在 PTE、userfaultfd 排除和映射批次容量限制继续生效。`prefault=` 的显式上限仍优先。它不是根据整个应用或包名硬编码的策略。

### 复测与关闭

在 Linux/WSL 按[构建说明](uml-parallel.md#宿主映射与物理页连续性)生成两套内核和测试 initramfs。以下测试不访问用户盘。`--no-reclaim` 与 `--no-adaptive-write` 分别传入内核参数 `uml_reclaim=0` 和 `uml_adaptive_write=0`，可独立关闭两项。`--ram-backing` 检查内核实际选用的后备，指定 `memfd` 时若回退到文件，测试会报错。

```sh
python3 scripts/test-uml-parallel.py --cpus 4 --guest-kib 4 --free-pages --ram-backing auto
python3 scripts/test-uml-parallel.py --cpus 4 --guest-kib 4 --free-pages --ram-backing memfd
python3 scripts/test-uml-parallel.py --cpus 4 --guest-kib 4 --free-pages --ram-backing file
python3 scripts/test-uml-parallel.py --cpus 4 --guest-kib 16 --free-pages
python3 scripts/test-uml-parallel.py --cpus 4 --pin --steady spread --steps 3 --rounds 7 --no-adaptive-write
python3 scripts/test-uml-parallel.py --cpus 4 --pin --steady spread --steps 3 --rounds 7
python3 scripts/test-uml-parallel.py --cpus 4 --stress --no-reclaim
```

另可在独立调试包的应用权限下运行 `UmlRamTest`。用 `scripts/build-uml-parallel-test` 生成 `build/uml/parallel-initrd.gz`，在临时构建副本里将它复制为 `android/app/src/androidTest/assets/parallel-initrd.bin`，避开打包工具对 `.gz` 的自动解压。打包测试 APK，在独立测试包的 AndroidJUnitRunner 上指定 `-e class dev.warpterminal.mobile.UmlRamTest`，先传 `-e umlRam memfd` 检验默认选择，再传 `-e umlRam file` 检验兼容模式。前者要求设备有足够可用内存。未传参时跳过该测试。

[回收测试](../scripts/test-uml-free-pages.c)写满 64 MiB 匿名内存，两侧各保留 8 MiB 不同内容。两轮丢弃后检查报告计数、左右存活区的每个字节及丢弃区每页首字节。计数是全局的，故另用[Android 采样程序](../scripts/test-uml-memory-sample.c)直接测量整个 UML 后备对象。采样进程只读打开同 UID 的 `/memfd:uml-ram (deleted)` 或 `cache/um` 下已解除文件名的临时文件，以 `PROT_NONE` 映射后执行 `mincore`，不读取客体页内容。`blocks_kib` 来自分配块数，对共享内存不能解释为存储写入量。`pss_kib` 汇总 UML 内核和可读的直接子进程 `uml-userspace`，不含 Android UI、GPU 服务或其他应用。各指标分时采样，不能相减得到精确的空闲页数。

在 Linux 上编译采样程序。以下例子只针对自己构建、已启动 UML 的可调试预览包。确认设备只有一个对应 UML 内核，使用临时目录，采完后移除探针。若设备不允许 `run-as` 执行测试程序或读取该 UID 的统计，不要改安全策略。

```sh
set -eu
pkg=dev.warpterminal.mobile.beta.preview
kernel=$(adb shell pidof libuml.so | tr -d '\r')
case "$kernel" in ''|*[!0-9]*) exit 1 ;; esac
cc="$WARP_UML_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang"
temp=$(mktemp -d)
"$cc" -O2 -Wall -Wextra -Werror scripts/test-uml-memory-sample.c -o "$temp/measure"
remote=$(adb shell run-as "$pkg" mktemp -d cache/uml-sample.XXXXXXXX | tr -d '\r')
printf '%s\n' "$remote" | grep -Eq '^cache/uml-sample\.[A-Za-z0-9]{8}$'
trap 'adb shell "run-as $pkg rm -f $remote/measure && run-as $pkg rmdir $remote"; rm -f "$temp/measure"; rmdir "$temp"' EXIT
adb shell -T "run-as $pkg sh -c 'cat > $remote/measure && chmod 700 $remote/measure'" < "$temp/measure"
adb shell run-as "$pkg" "$remote/measure" "$kernel"
```

## v1.0.1 期间的原型调研

以下是设计前的独立测量，并非 beta 内核的应用节省比例。在荣耀 MagicPad3 Pro 13.3（HONOR YLP-W00，Android 17，4 KiB 系统页）上，回收同一段 32 MiB 临时文件，按 1 MiB 分批比逐页快约 5.7 倍。另一组 36 次 UML 启动说明，缩小预取窗口能省下短写入的额外驻留页，却会拖慢长写入，有时甚至多占页。

## 先区分三种现象

| 现象 | 应看什么 | 对应措施 |
| --- | --- | --- |
| 单个宿主进程的映射区域（VMA）接近上限 | 每个执行进程的 `/proc/<pid>/maps` 行数、stub 操作及 errno、进程是否更换 | v1.0.1 保留物理页连续性，宿主映射耗尽时撤销映射并按需恢复。保留客体页表和数据，不等于释放物理内存。 |
| 客体在写少量数据时分配过多页 | 写入页数和客体 `mincore` 的驻留页数、缺页与提交耗时 | 控制顺序写入的推测分配，按访问模式调整，不全局关闭。 |
| 客体已释放内存，宿主的文件页仍驻留 | 客体空闲页、后备文件驻留页、Android 进程组 PSS、系统可用内存和压力信号 | 隔离确实空闲的物理页，批量归还宿主。不能把多个进程映射同一文件的 RSS 相加当作物理内存。 |

[ChatGPT 复测](verification.md)定位的是第一类。旧版在 Android 仍有 2.28–2.39 GiB 可用内存时出现 `mmap` 返回 `ENOMEM`，同机独立实验也重现了映射数量限制。不要单凭 OOM 提示推断 Android 杀进程或客体 RAM 不足。下一次复现时需同时看客体 OOM 日志、宿主映射失败和 Android 进程退出原因。增加客体 `mem=`、启用 swap 或调整线程数都不能提高宿主的[单进程映射上限](https://docs.kernel.org/admin-guide/sysctl/vm.html#max-map-count)。[Android lmkd](https://source.android.com/docs/core/perf/lmkd) 处理的是系统内存压力。

## 空闲页归还：不要在每次 free 时调用宿主

[独立探针](../scripts/test-uml-reclaim.c)在 Android shell 专用目录创建临时文件，立即解除文件名，在中间 32 MiB 建立两个共享视图并写满。两端各留一页检查边界。预热后轮换顺序执行五轮，表中是每轮处理完整 32 MiB 的系统调用累计墙钟中位数，不含准备、驻留检查与读回。每次操作前 8,192 页全部驻留，在第二个视图重新读取之前先取样。

| 操作 | 每次处理 | 次数 | 操作后驻留页 | 耗时（ms） |
| --- | ---: | ---: | ---: | ---: |
| `MADV_DONTNEED` | 32 MiB | 1 | 8,192 | 0.902 |
| `MADV_REMOVE` | 4 KiB | 8,192 | 0 | 31.761 |
| `MADV_REMOVE` | 64 KiB | 512 | 0 | 7.861 |
| `MADV_REMOVE` | 1 MiB | 32 | 0 | 5.588 |
| `MADV_REMOVE` | 32 MiB | 1 | 0 | 5.712 |

`MADV_DONTNEED` 后，另一个视图仍读到原数据。`MADV_REMOVE` 后，每页首字节读回零，两侧标记未变。后者会[删除共享文件对应范围的内容](https://man7.org/linux/man-pages/man2/madvise.2.html)，不能用于仍在使用的页。这里的 [mincore](https://man7.org/linux/man-pages/man2/mincore.2.html) 只记录采样瞬间的驻留状态，**不是应用 PSS 降幅**。临时文件位于 `/data/local/tmp`，没有直接操作 Android 应用的私有后备文件或 Debian 盘。应用目录的文件系统、权限和二次缺页代价还要另测。

### 建议的内核原型

1. UML 在 [physmem.c](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/arch/um/kernel/physmem.c) 建立物理内存后备文件。现有 [mconsole](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/arch/um/drivers/mconsole_kern.c) 的 `mem=-` 路径主动占住客体页，再逐页调用 `os_drop_memory`。它不是自动回收机制。v1.0.1 两套内核都启用了 `MCONSOLE`，未开启 `PAGE_REPORTING`。
2. 实验版启用 [Linux 空闲页报告](https://github.com/zalexdev/linux-um-arm64/blob/32e5e10b81d8882bdaf77b71e4106a941840c750/mm/page_reporting.c)，注册 `page_reporting_dev_info`。先在同一私有目录探测共享后备文件是否支持删除、别名读零和重新写入。仅处理 buddy 分配器已隔离、对应普通物理内存后备文件的空闲块。排除保留区、设备映射、stub、页表和使用中的数据。不得对 Debian 镜像打洞。
3. 起步用 64 KiB 最小块（4 KiB 页 order 4，16 KiB 页 order 2），只合并同一后备文件中偏移相邻且全部在本批内的范围，先试 1 MiB 上限。在报告回调内、释放 zone 锁后同步完成，返回前不能把地址留给异步线程。否则页重新分配后仍可能被清零。错误时让框架归还隔离页，不能标记未成功处理的页为已报告。永久不支持时在回调外停用。
4. 先比较空闲后归还与持续归还，测二次启动、窗口切换 P95、重新缺页、写回量和能耗。前台出现分配压力时暂停，保留低水位余量。若重用成本抵消收益，不默认启用。回归需覆盖 fork/COW、共享别名、权限切换、并发分配和异常中断。**这不是释放活跃映射的替代方案。**

## 写页预取：短序列省内存，长序列要保吞吐

同一台真机，4 KiB 客体、512 MiB、4 vCPU、SECCOMP、开启并行、4 个工作线程只绑客体核。每轮新建匿名区，96 个单元分别连续写入指定页数。离散布局的单元起点相距 8 MiB，紧密布局没有间隔。每组独立启动三次，三种策略轮换先后顺序，每次预热一轮后取七轮中位数，再取三次启动的中位数，共 252 轮正式计时。表内每格为**客体驻留页数 / 写入墙钟 ms**，不含 `mincore`、内容检查和释放。

| 布局与每单元页数 | 实写页 | 默认 | 预取上限 16 KiB | 关闭预取 |
| --- | ---: | ---: | ---: | ---: |
| 离散 3 | 288 | 1,523 / 35.761 | 573 / 30.479 | 288 / 34.482 |
| 离散 17 | 1,632 | 3,057 / 72.106 | 2,012 / 89.302 | 1,632 / 162.650 |
| 离散 80 | 7,680 | 7,680 / 117.398 | 8,060 / 280.441 | 7,680 / 702.074 |
| 紧密 80 | 7,680 | 7,680 / 121.592 | 7,680 / 283.285 | 7,680 / 688.706 |

短序列中，限制预取少驻留 950 页（3.71 MiB）。默认组的三次启动耗时为 16.978、40.784 和 35.761 ms，不能据此认定短序列稳定提速。离散 80 页时，限制预取反而多出 380 页。固定上限控制的是**单次额外预取页数**，不是应用实际写入的总长度，最后一个窗口仍可能越过写入末尾。紧密 80 页时关掉预取不省页，耗时约为默认的 5.66 倍。

现有[并行补丁](../upstream/uml-parallel-stub.patch)在 `arch/um/kernel/trap.c` 中按线程跟踪写入序列。4 KiB 并行写路径初始目标跨度 16 页，最大窗口 64 页。建议只在反复出现大跨度跳转且上个窗口没有后续顺序缺页时，尝试将下一次初始目标降到 4 页。连续命中窗口边界后快速恢复原策略。窗口内写入不会再次缺页，所以不能把未见下一次缺页当作已知浪费页数。要增加 2、3、9、17、33、80 页与交错长短写入对照，同时检查 VMA 数、驻留页、提交次数和尾延迟。不要直接全局设置 `prefault=16384`，该启动参数也改变读预取。

## 复现

使用项目锁定的 NDK r29、已授权的 ARM64 Android 设备和独立临时目录。以下命令使用 Linux 环境的 `adb`。仅有一个设备时可省略 `ANDROID_SERIAL`。

```sh
set -eu
cc="$WARP_UML_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang"
"$cc" -O2 -Wall -Wextra -Werror scripts/test-uml-reclaim.c -o build/uml-reclaim
remote=$(adb shell mktemp -d /data/local/tmp/mt-reclaim.XXXXXXXX | tr -d '\r')
printf '%s\n' "$remote" | grep -Eq '^/data/local/tmp/mt-reclaim\.[A-Za-z0-9]{8}$'
trap 'adb shell "cd $remote && rm -f probe && cd / && rmdir $remote"' EXIT
adb push build/uml-reclaim "$remote/probe"
adb shell "cd $remote && chmod 700 probe && ./probe"
```

按[内核和探针构建说明](uml-parallel.md)生成 `parallel-initrd.gz` 后运行以下命令。分别省略最后一个选项、设为 `16` 或 `0`，替换 `--steps` 和 `--steady` 即可复核表中各组。测试参数只传给独立 UML，不写入应用设置。

```sh
python3 scripts/test-uml-parallel.py --dir "$WARP_BUILD_DIR/uml" \
  --cpus 4 --pin --steady spread --steps 3 --rounds 7 --prefault-kib 16
```
