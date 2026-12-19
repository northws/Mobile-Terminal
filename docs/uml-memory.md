# UML 内存优化调研：哪些页值得少分配，哪些页可以还给 Android

**下一步建议先做空闲物理页的批量归还，再做短写入的自适应预取。** 在荣耀 MagicPad3 Pro 13.3（HONOR YLP-W00，Android 17，4 KiB 系统页）上，回收同一段 32 MiB 临时文件，按 1 MiB 分批比逐页快约 5.7 倍。另一组 36 次 UML 启动说明，缩小预取窗口能省下短写入的额外驻留页，却会拖慢长写入，有时甚至多占页。两项都是实验依据，不是 v1.0.1 已实现的功能。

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
