# Android 上的 ARM64 User-Mode Linux

> v1.0.0 正式包保留图形驱动、浏览器和 Electron 运行时，Chromium 默认打开空白页。「VirGL 加速」只启动渲染服务。下文的 beta 示例窗口、测试页、探针及 `mobile-terminal-verify`、`uml-docker-hello`、`uml-webgpu` 等验收工具仅适用于相应调试镜像。正式版启动方法见 [README](../README.md)。

## systemd 与 Flatpak

beta 的新镜像由 `/umarm-init` 准备基础挂载，在 `/run/systemd/system` 写入临时的 `mobile-terminal.service`，再由 systemd 接管 PID 1。该服务启动系统 D-Bus、logind 和 UID 1000 的用户管理器。控制台仍以 desktop 登录，使用 `/run/user/1000/bus`。Docker 保持按需启动。点「正常关闭 UML」会先停止 Docker，随后由 systemd 处理关机。主控制台输入 `exit` 时，如果其他 Bash 仍在运行，控制台重新登录，否则正常关机。

在「资源与磁盘」关闭 systemd 后，下次启动使用原有精简模式。旧磁盘缺少总线组件时也会回退。更新 APK 不会覆盖已有磁盘。升级前请备份，先按[旧盘启用原生 Wayland](#旧盘启用原生-wayland)更新启动脚本，并在 Debian 12 的客体中安装以下依赖。已自行配置启动流程的磁盘应先核对本地改动。

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends systemd systemd-sysv dbus-user-session libpam-systemd flatpak fuse3 xdg-desktop-portal-gtk
```

正常关机再启动，检查 `cat /proc/1/comm`、`systemctl --failed`、`systemctl --user is-active dbus.socket` 和 `flatpak --version`。镜像未预设公共 Flatpak 远程仓库。应用目录包含用户和系统级 Flatpak 的导出路径。每个 Wayland 应用使用独立显示套接字，依赖特定桌面门户的应用仍需分别验证。

Android 继续以固定名称的空文件合并重复请求。umnetx 将客体网关的 TCP 4053 映射到应用私有的 `wake.sock`。仅同 UID 的连接能接收唤醒字节。客体只扫描原有白名单标记，每 5 秒补扫一次，连接失败时恢复 1 秒间隔。旧磁盘仍可独立读标记。调试包的 `UmlLaunch` 记录创建和删除事件，按时间关联首帧时应单独启动一个窗口，避免混淆并行请求。

## 虚拟磁盘扩容

在首次安装或正常关机后的「设置 → 资源与磁盘」填写整数 GiB，范围为已有容量至 256 GiB。初始模板为 16 GiB。稀疏文件随实际写入分配空间，不能代替设备上的可用空间。扩容前请备份，不能缩小。

启动前 Android 校验文件长度和 ext4 超级块，在文件末尾写入一个字节并同步。若文件系统仍小于磁盘，Android 会写入 `grow-root` 请求。启动脚本在根分区读写挂载后执行 `resize2fs /dev/ubda`。失败时保留请求并记录 `grow-failed`，下次启动重新核对块数。可用 `df -h /` 核实容量，文件系统元数据会占用部分空间。旧盘缺少支持标记时先[更新启动脚本](#旧盘启用原生-wayland)，启动一次再关机。

## 内核如何运行

[linux-um-arm64](https://github.com/zalexdev/linux-um-arm64/tree/32e5e10b81d8882bdaf77b71e4106a941840c750/tools/um-arm64) 把 Linux 的 UML 架构移植到 AArch64。以 `ARCH=um SUBARCH=arm64 LLVM=1` 构建，得到 Android 应用 UID 可以执行的 Bionic ELF。Android 继续调度宿主进程，UML 用宿主文件和 `mmap` 提供客体内存，用 SKAS 和 `stub_exe` 管理客体用户地址空间。ARM64 用户程序直接执行指令，系统调用经 seccomp 或 ptrace 交给 UML 内核处理。`seccomp=auto` 在启动时探测可用路径。ARM64 用户 PC 补丁让客体对应用报告的 `SIGSYS.si_call_addr` 与信号帧一致，详见[上游补丁说明](../upstream/README.md)。客体有自己的调度、系统调用实现、PID 1、VFS、网络栈、命名空间和 cgroup。Android 无需 root、KVM 或加载内核模块。

Android 对应用可写目录中的程序执行有限制。APK 保留 `libuml[16k].so`、`libstub[16k].so`、`libumnetx.so`、`libumlconsole.so`、`libwaypipe.so` 和 `libvirgl.so`，安装时由系统解压到 `nativeLibraryDir`。这些文件均为独立可执行程序。内核、stub、umnetx 和控制台静态链接，Waypipe 和 VirGL 程序使用 Android 系统动态链接器。内核启动时接收 `stub_exe=` 的绝对路径。`Os.sysconf(_SC_PAGESIZE)` 决定使用 4 KiB 或 16 KiB 内核及对应 stub。两者均启用 SMP，并从启动参数读取 CPU 数量。r29 的 Bionic `statx` 声明要求 API 30，Android 10 仍可选 tawcroot。

`ubd0=` 指向应用私有 `files/uml/debian.ext4`。UBD 驱动将其映射成 `/dev/ubda`。`init=/umarm-init` 先挂载 proc、sysfs、devpts、tmpfs 和 cgroup v2，随后按设置执行 systemd 或保留 Bash 作为 PID 1。启动脚本在挂载 devtmpfs 后创建 `/dev/fd`、`/dev/stdin`、`/dev/stdout` 和 `/dev/stderr` 到 `/proc/self/fd` 对应位置的链接，使 Bash 进程替换可用。控制台服务保留客体 root 权限，用 `setpriv` 和 `--init-groups` 以 `desktop`（UID/GID 1000）启动控制台。主目录为 `/home/desktop`，运行目录在 systemd 模式下为 `/run/user/1000`，精简启动时为 `/run/desktop`。离线镜像预装 `sudo`，授予 `desktop` 免密管理权限和 `docker` 组成员资格。同一账号下的进程也能获得客体 root 权限，请只安装可信软件。客体和 Android 共享应用的资源限额，UML 和 hostfs 不应视为运行不可信工作负载的安全边界。

## 多核和客体内存

Beta9 的两个 UML 内核都使用 `CONFIG_SMP=y`、`CONFIG_NR_CPUS=64`。首次选择环境时填写 CPU 核心数和内存，默认值为 1 和 2048。首次安装后，正常关闭客体，在「设置 → 资源与磁盘」保存修改，下次启动生效。内核由 APK 提供，多核无需替换已有 Debian 磁盘。旧版 `ONE`、`TWO`、`FOUR` 内存设置按 1024、2048、4096 MiB 读取。新值保存时一起写入 `cpus` 和 `memoryMiB`。空值、小数、负数、越界和溢出会禁用保存。

- `ncpus=N` 的范围为 1 到 Android `_SC_NPROCESSORS_CONF` 报告的逻辑 CPU 数，最高 64。UML 用宿主线程模拟每个虚拟 CPU。宿主的调度、温控和应用 CPU 配额仍然生效。启动参数为 `seccomp=auto`，只能使用 ptrace 时回退到单核。资源页会显示本次上线核数和实际模式，可用 `getconf _NPROCESSORS_ONLN` 和 `cat /sys/devices/system/cpu/online` 复核。
- 内核及独立进程本来就能并行。同一地址空间的用户线程默认串行执行。在 2–8 核启用「进程内多线程并行（实验）」会保存 `parallelStub` 并传入 `parallel_stub=1`。SECCOMP 下按需创建共享地址空间的执行线程池。池有额外内存开销，创建失败时对应进程保留原路径。设置不会覆盖其他程序的线程数。只对可信程序启用，详见[设计与限制](uml-parallel.md)。
- `mem=NM` 以整数 MiB 传入。设置范围从 256 MiB 到 Android `ActivityManager.MemoryInfo.totalMem` 向下取整的 MiB 数。低内存仅适合轻量控制台任务，图形应用和 Docker 建议从 2048 MiB 起。靠近上限可能导致 Android 回收应用。`grep '^MemTotal:' /proc/meminfo` 显示扣除内核保留区后的客体容量。
- 「UML 前台保持屏幕常亮」可在运行时切换。开关默认关闭，保存后跨启动有效。主窗口和独立会话窗口共用同一偏好，只给正在运行 UML 且位于前台的 Activity 添加 `FLAG_KEEP_SCREEN_ON`。关机、切到后台和关闭开关时释放。不会替换 Android 息屏时限或阻止手动锁屏。

设备测试可用 `WARP_TEST_UML_CPUS=3 WARP_TEST_UML_MEMORY_MIB=2371 bash scripts/test-device --uml --turnip`。该测试使用独立磁盘和临时偏好，要求客体在线 CPU 数等于请求值并核对内存。仅支持 ptrace 的设备请使用单核。若要检查各个虚拟 CPU 的实际执行情况，在构建机运行以下命令。

```sh
mkdir -p build
aarch64-linux-gnu-gcc -std=c11 -O2 -static scripts/test-uml-smp.c -o build/uml-smp-test
```

通过系统文件选择器导入，在三核 UML 内运行 `install -m755 /host/Downloads/uml-smp-test /tmp/uml-smp-test` 和 `/tmp/uml-smp-test 3`。按实际请求替换最后一个参数。程序在每核绑定一个独立进程，同时开始整数运算，校验每个进程的执行 CPU 和结果。`overlap` 表示各进程 CPU 时间之和除以实际经过时间，受客体计时精度影响，不能据此推算具体应用的加速比。

### 16 KiB 客体只读自检

在至少三核且支持 seccomp 的测试设备上，先正常关闭 UML，再从构建机运行 `bash scripts/test-uml-16k`。可在命令末尾指定测试包名 `dev.warpterminal.mobile.beta.vkqa`，通过 `WARP_ADB` 选择 ADB 可执行文件。脚本需要调试包和一块已完成安装的测试盘。它用 APK 中的 16 KiB 内核和 stub 启动 3 核、1024 MiB UML，设置 `ubd0r`、`ro` 和 `rootflags=noload`，以 Bash 为 PID 1，检查页大小、在线 CPU 数和根盘只读状态后关机。测试期间不要从应用再启动该盘。此测试不覆盖正常 PID 1、图形和网络。判断 Android 宿主兼容性还要核对脚本输出的宿主页大小。

## 持久化、会话与文件

- APK 含 Debian 12 ARM64、Docker、containerd、Chromium、Mousepad、中文字体和 Electron 运行时。安装器边读 gzip 边验 SHA-256，跳过全零块，确认解压长度为 16 GiB 后同步并原子重命名。被取消、校验失败和重试只处理 `.next`。已有正常磁盘优先使用，长度异常时拒绝覆盖。新 APK 内的软件模板只影响新安装，现有磁盘由用户在 Debian 内升级。
- 一块可写磁盘对应一个 UML 进程和一个可重连的原始控制台。`con0=fd:0,fd:1` 连接宿主 PTY。控制台输入由 Kotlin 和 `uml-console.c` 使用 4 字节大端长度封包，1 到 8192 表示原始字节，0 后接两个 16 位大端整数表示列数和行数。输出直达 Termux VT。tawcroot 继续独占每标签的 Bash、PTY 和 Warp 命令块协议。
- `hostfs=` 指向 `files/uml/shared`。`exchange` 只挂载到 `/host`，新盘的 `~/Downloads` 链接到 `/host/Downloads`，不会覆盖已有目录。内核只将 `exchange` 挂载的属主映射到客体 UID/GID 1000，保留 Android 私有目录权限和 `control` 原有属主。Android 使用系统选择器和既有的目录描述符校验。客体根磁盘、运行缓存和 tawcroot 主目录都不在这个挂载目录中。
- `control` 单独挂载到 `/mnt/mobile-terminal-control`。Android 创建固定名称的空请求文件，控制台服务按白名单启动服务或应用。主目录和交换目录的文件不会被当成指令，同名重复请求可合并。umnetx 的内部网关 `10.0.2.2:4053` 仅传递唤醒字节，客体随后扫描请求文件。连接有效时每 5 秒补扫，断线后每秒重试。关机会先停止 dockerd 和 containerd，再交给 systemd 处理。精简模式会向剩余客体进程发送 TERM，再执行 `sync`。根盘只读重挂载成功才会关机。若仍有文件被占用，客体每秒重试一次，最多重试 30 次，然后恢复控制台和控制目录。释放占用后可再次请求关机。关闭控制台仅隐藏，服务持续显示前台通知，Android 13 以上需允许通知。
- 选择其他环境时，先保存并关闭图形窗口、结束活动终端程序。确认后应用关闭空闲的 tawcroot 会话或请求 UML 关机，等原环境退出后才写入新默认值。切换时两份 Debian 和主目录均保留。

已有盘升级时请先正常关机并备份。APK 更新会更新宿主的 umnetx，客体内的 `/umarm-init` 和 `mobile-terminal-verify` 随初始磁盘安装。不要在客体运行中直接替换 PID 1 正在读取的脚本。旧 inode 可能会保持打开，导致 ext4 无法只读重挂载。

### 多 Bash 和登录浏览器

主控制台使用 `con0`。再次点击「Bash」时，Android 通过私有控制目录发出一次性请求，客体以 `desktop` 身份启动 `uml-shell`。它连接内部网关 `10.0.2.2:4054`，由 umnetx 转到应用私有套接字。Android 校验连接 UID 和随机请求标识，不在 Android 网络接口上监听端口。每个附加标签通过 `pty.fork()` 独占一套 Bash 和 PTY，复用原始控制台的输入和尺寸协议。关闭附加标签时只挂断对应 PTY。图形应用、Docker 和正常关机仍走主控制台。关机前请保存所有标签中的工作。

图形应用的 Wayland 套接字仅对当前中继有效。直接从 Electron 启动系统 Chromium 不能依赖该套接字，也不能直接沿用应用私有的 Mesa 环境。启动脚本在 `/run/mobile-terminal/applications` 注册临时 HTTP 和 HTTPS 处理器，同时设置 `BROWSER` 和用户总线激活环境，不写用户的 `mimeapps.list`。`uml-browser` 只接收 HTTP(S) 地址，按参数原样传递，清理私有 GPU 环境并为 Wayland 建立独立中继。X11 模式使用现有显示。浏览器使用 Debian Chromium 的普通配置，与 Chromium GPU 的专用配置不同。已有自定义默认浏览器时先检查其关联。外部登录页能打开不代表应用已经注册回调协议或完成登录。

### 剪贴板和触控板

前台图形窗口只在 Android 剪贴板变化时通告类型和时间，Linux 请求粘贴时才读取文本。Linux 反向复制标记来源，避免反复同步。只传纯文本，每次最多 1 MiB UTF-8，不同步图片、文件或历史记录。运行不信任的程序前，请在「外观与输入」关闭同步。Bash 前台网格可用 OSC 52 写入文本，不向客体提供读取剪贴板的终端查询。手动粘贴、复制可见文本分别用 `Ctrl+Shift+V` 和 `Ctrl+Shift+C`，也可使用底部快捷键。

触控板模式默认关闭。图形窗口可在悬浮菜单单独切换，触屏改为相对指针，外接键盘优先向客体转交按键。切回直接触控可恢复 Android 输入法优先处理。原装键盘的触控板也可直接使用系统鼠标事件，Android 14 起另处理按像素报告的双指滚动。系统保留的导航手势和快捷键仍由系统决定。参考[荣耀平板键盘触控手势](https://www.honor.com/cn/support/content/zh-cn15886874/)和 [Android MotionEvent](https://developer.android.com/reference/android/view/MotionEvent#AXIS_GESTURE_SCROLL_Y_DISTANCE)。

### 旧盘更新会话工具

仅适用于已经安装 v1.1.1 客体工具的原装 Debian 12 盘。更老的盘先核对[原生 Wayland 升级步骤](#旧盘启用原生-wayland)。备份并正常关机，安装同包名、同签名且含新版 umnetx 的 APK。**独立预览包不能升级正式版的盘**。在新版程序坞点击「VirGL 加速」，或请求第二个 Bash，等待提供 `wayland-guest.tar`。如手工修改过 `/umarm-init`，请先比较并合并修改，不要直接替换。

以下 SHA-256 对应 v1.2.0、v1.2.1 正式包和[本次预览包](verification.md#beta-登录跳转与输入)内的会话工具。已经更新到 v1.2.0 的磁盘无需重复执行。其他构建请先在构建机执行 `unzip -p "$APK" assets/generated/uml/wayland-guest.tar | sha256sum`，按实测值替换。先关闭图形窗口，在主控制台执行 `sudo -i`，再运行以下命令。脚本会保留原启动文件，已有备份时停止。

```sh
(
    set -eu
    test ! -e /umarm-init.before-sessions
    test ! -e /umarm-init.next
    dir=$(mktemp -d /tmp/uml-sessions.XXXXXXXX)
    cd "$dir"
    cp /mnt/mobile-terminal-control/wayland-guest.tar .
    echo 'e578e9557d7a432cea3b2e5825c3a4c5cf2c689d23fc56f13bbb55f3ecb8674d  wayland-guest.tar' | sha256sum -c -
    tar xf wayland-guest.tar
    bash -n umarm-init
    bash -n uml-browser
    python3 -I -m py_compile uml-shell
    ./uml-waypipe --version
    ln /umarm-init /umarm-init.before-sessions
    install -m755 uml-shell uml-browser uml-waypipe uml-wayland /usr/local/bin/
    install -m755 umarm-init /umarm-init.next
    mv -T /umarm-init.next /umarm-init
    sync
)
```

正常关闭 UML 并重新启动。打开一个图形应用后，在 Bash 中执行 `xdg-open https://example.com/`。再次点击「Bash」，执行 `tty` 应看到独立的 `/dev/pts/*`。无需删除 ext4 盘。

## 自由窗口和正常关机

UML 原生 Wayland 图形窗口在获得焦点后，向 Android 请求同分辨率下最高 120 Hz 的刷新模式。只有 90 Hz 和 60 Hz 时优先请求 90 Hz，只有 60 Hz 时沿用系统选择。窗口失焦或销毁时撤回请求。Wayland 输出、合成周期和性能提示跟随 Android 实际分配给应用的刷新率。系统可能限制高刷，应用本身也可能来不及每个刷新周期提交新帧。静止窗口不主动重复绘制。

高密度设备的 UML 原生 Wayland 自由窗口会按窗口限制客户端的缓冲区比例。Android 仍按实际密度换算逻辑大小、输入坐标和弹窗位置。悬浮菜单中的「使用原始清晰度」和「恢复自适应清晰度」只影响当前窗口。最大化、占满一边的分屏和 X11 保留原有比例。自适应在部分屏幕上会稍微降低文字锐度。客户端如果只读取全局输出比例，多个窗口同时显示时会采用其中最高的需求。

关机前先保存所有会话的工作并关闭图形窗口。隐藏窗口或打开程序坞会保留应用。设置页显示还需关闭的窗口数，通知栏也可发起正常关机。启动后如果 45 秒内客体还没取走关机标记，Android 会尝试撤回并提示重试。客体接收后，UML 仍要关闭服务和文件系统。超过 120 秒会提示检查控制台，不强制终止进程。等到显示「UML 已关机」再覆盖安装或操作磁盘。

## 程序坞和独立窗口

首次启动客体后，`uml-desktop` 以 `desktop` 身份通过 GIO 枚举 XDG 应用目录，包括 `/usr/share/applications`、`/usr/local/share/applications` 和 `~/.local/share/applications`。隐藏、仅终端运行或缺少启动命令的条目不会显示。支持绝对图标路径、hicolor、Adwaita 和 pixmaps 下的 PNG、SVG、XPM。扫描过程不执行启动命令。更新事件合并约 1.2 秒，应用目录另有 3 秒轮询。Android 在程序坞中每 1.5 秒检查一次原子替换的 `apps.json`。最多显示 512 条，每个图标转为不超过 128×128 的 PNG，图标编码总量限制为 6 MiB。Chromium 和 Mousepad 复用内置入口。

点击普通条目时传递 `.desktop` ID 的 SHA-256，有单独设置时附加一个固定的渲染模式名。客体重新校验可见性，由 GIO 解析参数并启动应用。普通用户无法直接访问控制目录。需要特定 X11 扩展的程序仍可能需要切换兼容模式。调试时可用 `uml-desktop scan` 查看当前列表。

独立窗口各自绑定 Android Surface。TAWC 对仍绑定的窗口发送帧回调，按窗口记录损伤、绘制和呈现反馈。焦点控制输入。Android 销毁 Surface 后停止呈现，重建后再绑定。最大化和还原时 Android 合并同一轮布局中的新尺寸，合成器只重新配置对应窗口，保留原始分辨率。

`upstream/tawc-resize-clock.patch` 只在尺寸改变后 900 毫秒内检查待处理的帧。如果客体已经提交画面且距离上次回调已超过一个刷新周期，TAWC 可以先处理该帧，并跳过随后到达的过期回调。呈现仍由 EGL 和 SurfaceFlinger 调度。没有新的客体提交时不会为了缩放轮询绘制。

## 第三方应用的图形驱动

在程序坞长按图标，菜单中带勾的是当前选择。点选渲染方式后，短按图标启动应用。若应用还在运行，请先保存工作并完整退出该应用，单实例程序可能会复用已打开的进程。菜单不会终止或重启任何窗口。选「默认」会清除 Android 侧的覆盖设置，恢复内置入口或 `.desktop` 原有的启动方式。应用改名、图标刷新和更新后只要桌面 ID 不变，就保留设置。UML 与 tawcroot 分别保存偏好。

| 程序坞入口 | 可选渲染方式 |
| --- | --- |
| UML 新装和已有的图形应用、Mousepad | 默认、VirGL、Zink · 系统 Vulkan、Zink · Turnip、软件渲染 |
| UML Chromium、Chromium GPU | 各自默认、ANGLE · VirGL、ANGLE · 系统 Vulkan、ANGLE · Turnip、软件渲染。Vulkan 选项使用 WebGL 加速与软件界面合成，浏览器配置沿用对应入口 |
| tawcroot 普通图形应用 | 自动选择、完全软件渲染。Chromium 复用已有的检测结果和设置，Electron 兼容入口仅支持软件渲染 |

UML 的单独选择要求原生 Wayland，Zink 和 ANGLE Vulkan 还需启用「客体 Vulkan ICD」。更改这两项全局设置前须关闭 UML。若关闭原有选择依赖的功能，可长按恢复默认。不会为单个应用自动开启全局 ICD，也不会给 Flatpak、Snap 或脚本启动器添加权限。应用自带的 GPU 参数和沙箱仍可能限制最终使用的驱动。

新工具在启动时发布 `dock-render-v1`。默认沿用旧启动请求，有选择时由 Android 在同一个请求文件名中携带应用 ID 和模式。已保存的选择优先于 `X-UML-GPU`。未升级的磁盘可以继续用默认模式，指定其他模式会提示[更新工具](#旧盘启用原生-wayland)。

原生 Wayland 模式下，更新后的 `/umarm-init` 和 `uml-desktop` 发布 `desktop-gpu-v1` 能力。用户点击程序坞桌面条目时，Android 按需启动本次 UML 的渲染器。服务启动成功后客体才收到 VirGL 标记。只有开启「客体 Vulkan ICD」才会为桌面条目提供 Vulkan 1.4 加载器和 ICD 路径。默认模式遇到旧盘或渲染服务启动失败时保留原来的启动路径。控制台普通命令和 X11 保持原行为。

- 客体在完整发布本次启动的应用目录后创建 `apps-render-v1`。Android 读取最新目录，默认启动已明确标注软件渲染或不适合注入的程序时跳过 VirGL。目录尚未更新、解析失败或使用旧盘时保留原启动流程，客体按实际 `.desktop` 再判断。简单的 `/usr/bin/env CHECK=1 /绝对路径/程序 %U` 可传递显式选择，仍由 GIO 解释原始命令。带环境选项、修改 PATH 或驱动变量、嵌套 env、shell、Snap、Flatpak、D-Bus 激活或 `--disable-gpu` 的条目只提供默认启动。未设置 `SHELL` 时提供 `/bin/bash`。
- systemd 原生 Wayland 会话为 Debian 原装 `xdg-desktop-portal-gtk.service` 写入仅本次启动有效的用户级配置，按需用独立 `uml-wayland` 连接运行门户。这样 GTK 应用不再等待没有显示的门户超时。启动脚本跳过已自定义的服务、X11 与精简 init。用 `systemctl --user status xdg-desktop-portal-gtk` 检查。
- 默认使用系统 GLVND 和私有 Mesa `virpipe`。`LIBGL_ALWAYS_SOFTWARE=1` 选择 swrast 装载器，最终渲染器以 GL 查询和真机日志为准。普通程序不加载私有的 Xlib `libGL.so.1`。
- 对可执行文件旁有 `icudtl.dat` 和 `resources/app.asar` 或 `resources/app/package.json` 的 Electron 程序，启动器尝试 Wayland、ANGLE GLES/EGL 和 GPU 光栅化。在有 VGEM 节点的客体中使用进程内 GPU 和显式渲染节点，避免 Ozone 退出时卡住。进程内 GPU 与浏览器主进程共享地址空间，渲染页面的沙箱仍保留。程序设置的 `--disable-gpu` 优先。脚本包装器、D-Bus 激活、含 `%k` 或自带 GL 或 Ozone 参数的命令不能保证自动适配。启动器不改安装文件。
- 将发行包的 `.desktop` 文件复制到 `~/.local/share/applications/`，保持同名，在 `[Desktop Entry]` 中设置 `X-UML-GPU=software` 可退出自动加速。`X-UML-GPU=zink` 选择系统 Vulkan，`X-UML-GPU=zink-turnip` 选择 Turnip。Zink 要求开启 ICD 且 Debian 的 `libgl1-mesa-dri` 包含 `zink_dri.so`。设置仅影响下次启动。移除该键恢复默认。不要为所有应用全局设置 `LD_LIBRARY_PATH`。
- 使用命令行时先在程序坞点击「VirGL 加速」。`uml-wayland uml-gpu --zink turnip PROGRAM` 使用 Zink。`uml-wayland uml-gpu --flatpak APP_ID` 对这一次运行授予 `/tmp/.virgl_test` 的只读挂载，套接字本身允许双向传输 GPU 命令。只对可信应用启用。运行时要自带支持 `virpipe` 的 Mesa，图形窗口需应用已有 Wayland 权限。启动器优先选择用户级安装，不写持久 override，不自动扩大普通 Flatpak 条目的权限。

内核沿用 `upstream/revisions.env` 固定的 Linux UML `32e5e10b81d8882bdaf77b71e4106a941840c750` 和原许可证。构建开启 DMA、I/O 仿真、DRM、VGEM 和 udmabuf。补丁 `upstream/uml-vgem-syncobj.patch` 为 VGEM 开启 DRM 核心已有的二进制和时间线同步对象。`renderD128` 与 `/dev/udmabuf` 仅向 `desktop` 组开放。它们提供客体内存与同步对象，Adreno 仍由 Android 渲染进程访问。客体 DMA-BUF 文件描述符不能直接跨内核传给 Android。现有 Chromium 专用 MediaCodec 通道也不能当作通用 VA-API 驱动使用。

### 实验性 VA-API 解码

在 Android 11 及以上、具有低延迟硬件 AVC 解码器的设备上，启动 UML 和「VirGL 加速」。使用 `desktop` 用户，应用需要自己的 libva 2.17 或兼容的驱动加载器和 DRM 后端。Debian 可用 `sudo apt install ffmpeg libva-drm2`。镜像随附 `uml_drv_video.so`，启动器仅为本次命令设置 `LIBVA_DRIVER_NAME` 与 `LIBVA_DRIVERS_PATH`。未覆盖系统的 VA-API 配置，也未自动改变 Electron 和浏览器的解码策略。

```sh
uml-gpu --vaapi ffmpeg -nostdin -threads 1 -hwaccel vaapi \
  -hwaccel_device /dev/dri/renderD128 -hwaccel_output_format vaapi -i input.h264 \
  -vf hwdownload,format=nv12 -pix_fmt nv12 -f rawvideo output.nv12
```

- VA-API 暴露 H.264 Constrained Baseline VLD，限逐行 8 位 4:2:0、偶数宽高、64×64 至 1920×1080、至多一个参考帧、PPS ID 0、I/P 完整切片。只处理顺序播放，每个驱动实例一个上下文，首幅图片需 IDR。当前不支持 B 帧、交错、多参考帧、Main/High、编码或后处理。部分解码器将 1080 行对齐为 1088 行，超出当前上限。用 `ffmpeg -v debug` 核实驱动和实际选用的像素格式。
- UMV1 模式 7 将重组后的 Annex B 访问单元交给 Android，逐帧等待硬件解码应答，检查长度和时间戳。输入大小上限 4 MiB，等待输出上限 1.5 秒。等待新帧首字节最多 60 秒，半包超时 15 秒。先检查断连或残留应答。发送或接收失败时丢弃旧连接，只有带重建 SPS/PPS 的完整 IDR 可在新会话重送一次，P 帧等待下一次 IDR。复制 NV12 整图前核对格式、宽高、平面数、行距、偏移和容量。Android 端分别为模式 7 和既有模式保留一个会话名额。
- Android 的 I420 像素经套接字返回，客体转换为 NV12。`vaDeriveImage` 可直接映射，`vaGetImage` 可复制整幅图。先 `vaSyncSurface`，再使用 `vaExportSurfaceHandle` 导出线性 `DRM_PRIME_2`。客体以 `/dev/udmabuf` 创建 DMA-BUF，消费者用完前需持有对应表面，最后关闭导出的 fd。
- `/usr/local/include/uml-prime.h` 提供 `uml_prime_nv12`，把一个线性双平面 DMA-BUF 与应用已映射的 Vulkan 暂存区按行互拷。调用方先等生产者栅栏，按需执行 Vulkan 非一致映射的 flush 和 invalidate。函数检查对象大小、平面边界、行距并执行 `DMA_BUF_IOCTL_SYNC`。VkImage 跨进程共享走既有 `OPAQUE_FD`、Android AHB、外部队列族所有权与同步文件。它保留暂存复制，未发布 `VK_EXT_external_memory_dma_buf`。

### Zink 和映射同步

新旧两端分别协商维护扩展与映射传输。宿主只有在驱动支持时才返回镜像边缘采样、间接绘制计数和几何流能力。没有设置 Mesa 版本覆盖。对按页同步的映射，双方支持短记录时按 64 字节裁去未变的首尾块，每个 4 KiB 页最多一条记录。非一致显式范围仍按请求传输。可用 `UML_VK_MAP_STATS=1` 统计上传与下载字节，用 `UML_VK_PAGE_DELTA=1` 对照原整页模式。两者均仅影响当前进程。诊断时启用 `UML_VK_MAP_PROFILE=1`，记录上传脏页数、实际变化字节、传输跨度、中间连续 128 字节未变的页数和包含额外扫描的序列化耗时。默认关闭。

## 升级 beta13 桌面

更新 APK 不会改写已有 ext4。以下离线包适用于原版 beta13 Debian 12 ARM64 盘，提供新版控制台、程序坞和 Docker 脚本。若先前自行修改过 PID 1、Docker 脚本、用户或 sudo 权限，请手动合并。升级会授予 `desktop` 免密 sudo 和 Docker 管理权限。旧文件保留在 `/root`，可用 `sudo` 访问。

先正常关机并备份磁盘，再安装 beta14 APK。构建机完成镜像构建后，运行 `bash scripts/build-uml-desktop-update`，在 `$WARP_BUILD_DIR/uml`（默认 `build/uml`）取得 `desktop-guest.tar` 和校验值。用系统文件选择器导入 tar，启动旧盘并以客体 root 执行以下命令。以下 SHA-256 对应该次测试产物，自行构建时改用自己的校验值。

```sh
(
    set -eu
    cd "$(mktemp -d /tmp/desktop.XXXXXXXX)"
    cp /host/Downloads/desktop-guest.tar .
    echo '4110bd1e641d5453b86b17cac295281c8fa63e2532a40959222c3e6cbbd86e0c  desktop-guest.tar' | sha256sum -c -
    tar xf desktop-guest.tar
    bash uml-update-desktop.sh --enable-passwordless-sudo
)
```

脚本核对原版脚本和包摘要，离线安装依赖，保留 `/umarm-init.before-desktop` 并原子替换启动路径。确认成功后输入 `exit`，待正常关机再启动。用 `id`、`sudo -n id` 和 `ls -ld ~/Downloads` 检查新登录环境。

## 端口映射

UML 与 Android 使用不同的网络栈。要从 Android 浏览器访问 UML 里的网页服务，先正常关闭 UML，然后在「设置 → 端口映射 → 添加映射」填写 Android 端口 `18081` 和 UML 端口 `8080`，保存后启动 UML。在客体控制台用单独目录启动示例服务。

```sh
dir=$(mktemp -d)
printf '%s\n' 'Hello from UML' >"$dir/index.html"
python3 -m http.server 8080 --bind 10.0.2.15 --directory "$dir"
```

在 Android 浏览器打开 `http://127.0.0.1:18081/`，应显示 `Hello from UML`。按 Ctrl+C 停止网页服务。关闭 UML 会释放监听端口，保存的规则在下次启动时恢复。关机后可编辑、停用或删除规则。

- 仅支持 IPv4 TCP，默认无规则。最多保存 16 条，Android 端口为 1024–65535 且不能重复，UML 端口为 1–65535。Android 只监听 `127.0.0.1`。同一设备的其他应用也可能连接，敏感服务请启用身份验证。
- 「正在监听」表示 Android 成功绑定本机端口。若连接失败，先检查客体服务是否监听 `10.0.2.15` 或 `0.0.0.0`，仅监听客体的 `127.0.0.1` 无法映射。Docker 服务需将容器端口发布到 UML 网卡。若设置中提示监听失败，请关闭 UML，改用空闲的 Android 端口。失败规则不影响其他规则及 UML 启动。
- 规则由 Android 侧的 umnetx 转发到 `10.0.2.15`，无须更新旧盘、ADB 转发或 Android root 权限。tawcroot 与 Android 共享网络栈，无此设置。

## 网络与 Docker

Beta16 的 BESS `vec0` 支持 7600 字节 MTU。umnetx 只在通往私有网关 4050、4051 和 4052 的 VirGL、Waypipe 和媒体 TCP 连接上使用 7560 字节 MSS。其他 TCP 连接继续使用 1460，UDP 仍受 1500 字节 MTU 限制。新启动脚本将默认路由 MTU 设为 1500。旧盘保留旧路由设置，升级启动脚本后生效。

配套的 `uml-gpu` 默认设置 `UML_VTEST_TCP=1`。原生 Wayland Mesa 和 Vulkan ICD 通过既有 UML 网关 `10.0.2.2:4050` 直连 Android 私有渲染器，启用 `TCP_NODELAY`。Mesa 连接失败时重试原 Unix 套接字。设置 `UML_VTEST_TCP=0` 可让两者使用原转发路径。保留 `socat` 监听器供 X11、旧版工具和外部句柄租约使用。Waypipe 和 MediaCodec 使用各自的连接。

[umnetx](https://github.com/AAQWQ11/umnetx/tree/b8a0db56d827bd21f776cb5ef1835383bfcf1d9b) 先在私有目录建立 `AF_UNIX/SOCK_SEQPACKET` 监听。UML 的 `vec0:transport=bess` 通过该连接交付以太网帧。客体使用 `10.0.2.15/24`、MAC `02:00:00:00:00:01`、网关 `10.0.2.2` 和 DNS `10.0.2.3`。辅助进程负责 ARP、DNS、TCP 和 UDP，使用 Android 普通网络套接字，无需宿主 TAP 或管理宿主 iptables。IPv6 未转发。ICMP 回应由辅助程序合成，不能用 ping 判断互联网可用性。

Beta13 的 `scripts/patch-umnetx.py` 引入 `umnetx-udp.inc`。网络线程用同一个 `poll` 等待 UDP、TCP、Waypipe、VirGL 和媒体流。DNS 请求逐个尝试配置的上游，每次最多等待约 3 秒，核对响应标记和事务 ID。普通 UDP 按四元组复用，空闲 30 秒回收。总计最多保留 128 条，超过上限丢弃新请求。UDP 不再同步等回包，避免拖住并行的 TCP 和图形流。平板连续滚动 Bing 时曾触发 `vec0: Budget exhausted after napi rescheduled`。`upstream/uml-vector-napi.patch` 修复 UML 驱动的轮询预算处理。零预算时只处理发送，收满预算时将重新轮询交给网络核心，避免驱动同时完成并重新调度。两个页大小的内核共用此补丁。Beta13 的虚拟网卡 MTU 为 1500，SYN 应答声明 MSS 1460，减少客体使用 536 字节保守分段的开销。

构建脚本合并上游 Docker 配置，显式检查 namespaces、cgroup BPF、overlayfs、veth、bridge、iptables 和 nftables 等选项。Docker 的网络规则作用在客体内核。首次点击 Docker 或执行 `mobile-terminal-docker` 时，脚本取得启动锁，先等待 containerd 套接字出现，再通过 `--containerd` 启动 dockerd，轮询本地 Unix API。服务就绪后可执行以下命令。

```sh
uname -a
cat /proc/1/comm
ip route
getent ahostsv4 registry-1.docker.io
curl -4fI https://deb.debian.org/
apt-get -o APT::Update::Error-Mode=any update
mobile-terminal-docker
docker pull hello-world
docker run --rm hello-world
```

`mobile-terminal-verify` 串行执行这些检查并核对 `Hello from Docker!`。两个服务的日志在客体 `/var/log/mobile-terminal-{containerd,dockerd}.log`。Android 侧禁用 umnetx 的跟踪和网络日志。

Beta10 在客体提供 `uml-docker-hello`，按需启动 Docker 并直接从 Docker Hub 拉取锁定的 ARM64 `hello-world`。执行 `uml-docker-hello --allow-mirror` 可允许直连拉取失败后再从 `docker.m.daocloud.io` 获取同一摘要。每次拉取最多等 45 秒，成功后核对镜像 ID 与 `linux/arm64`，仅运行已核对的 ID。校验不通过就停止。脚本不修改 `daemon.json`、系统代理或已有的 `latest` 标签。使用第三方镜像会向该服务发送拉取请求。

在主机运行 `bash scripts/test-device --uml --docker-hello` 可用全新临时盘测试上述备用拉取和运行路径。此测试跳过 APT 检查。默认 `--uml` 仍执行完整网络、APT 和 Docker Hub 测试。

### 诊断 Docker Hub 连接

若 `umlStage=pull` 失败，先分别在 Android 和客体中检查 `https://registry-1.docker.io/v2/` 与 `https://auth.docker.io/` 的 DNS、TCP 和 TLS。未登录访问 Registry 的 `/v2/` 返回 HTTP 401 表示已连接到认证入口。Debian HTTPS 可用只能说明相应站点可达。

`bash scripts/test-device --uml --docker-via-adb` 在构建机回环地址启动临时 HTTP CONNECT 服务。`adb reverse` 分配设备端口，客体通过 umnetx 的 `10.0.2.3` TCP 映射访问 Android 回环地址。测试只为临时盘的验证命令设置 `HTTPS_PROXY` 和 `NO_PROXY`，Debian HTTPS 和 APT 保持直连。服务仅允许 `scripts/test-uml-docker-relay.py` 中列出的 Docker Hub 认证、仓库和镜像下载地址的 443 端口。Docker 继续验证服务端证书。测试结束后脚本移除本次映射，可用 `adb reverse --list` 复核。此选项不改变 APK 的默认网络行为或系统代理。

## 显示和硬件验证

### 原生 Wayland

从 Beta6 起新装磁盘默认使用此模式。已有磁盘保留原选择，未声明支持 Wayland 的旧盘默认使用 X11。正常关机后在「设置 → 图形与显示」切换，重新启动 UML 后生效。TAWC 的 Smithay 合成器运行在 Android 进程内，负责输入、应用标签、窗口关闭和 Android Surface 绑定。原生模式下，应用关闭 TAWC 的 X11 激活监听及 Xwayland，umnetx 不接收 X11 路径。单独启动控制台或 Docker 不会启动 Waypipe。

1. Android 在开机前清理过期标志并按显示设置创建 `native-wayland`。客体启动脚本检查两个可执行文件，发布 `wayland-v6`，清除 `DISPLAY`。点击 Mousepad、Chromium 或 Electron 后，Android 检查能力标志，启动 `libwaypipe.so client`。它在私有目录监听 `cache/um/way.sock`，连接 `share/wayland-0`。Waypipe 是协议代理，实际窗口由 TAWC 合成。
2. UML 以 `desktop` 用户启动独立的 D-Bus 会话和 `uml-wayland`。每次启动通过 `socat` 在 `/run/desktop` 下建立私有套接字，经客体 `10.0.2.2:4051` 转发到宿主。Android 不对外监听 TCP 4051。Waypipe server 为该应用分配 `WAYLAND_DISPLAY`，每个应用可建立多个连接。GTK 使用 `GDK_BACKEND=wayland`，普通 Chromium 与 Electron 入口使用 `--ozone-platform=wayland --disable-gpu`，保留沙箱。这些普通入口采用独立 GPU 进程，避免 Chromium 与 Electron 并用时 Electron 遇到的关闭卡顿。
3. 两个内核不能互传 Unix 文件描述符。Waypipe 在接收端重建独立文件，传递本地 `SCM_RIGHTS`，同步 `wl_shm` 的修改区域，转发释放、输入与窗口协议事件。Waypipe 关闭跨内核 DMA-BUF、视频和压缩。普通软件窗口及 Vulkan SHM 回退仍需传输像素。VirGL 完整帧和 Vulkan RGBA8 交换链可通过下述 `uml_scanout_v1` 协议单独呈现。
4. 每次开机先从程序坞打开一个原生图形程序，然后可在控制台执行 `uml-wayland mousepad` 等命令。它会切到 `desktop` 用户，程序须支持 Wayland。关闭窗口后对应中继退出，当前 UML 会话保留 Waypipe 监听器，正常关机后 Android 清理进程与套接字。代理与合成器处理客体传入的协议和数据，请只运行可信程序。

调试包可在打开图形窗口时用 `adb logcat -s UmlWayland:I` 查看 TAWC 计数。多包共存时用当前包的 PID 过滤。检查 `xwayland_running=false`、`x11_surfaces=0`，同时核对窗口内容和交互。浏览器提交空表面或释放缓冲区后，单次 `surfaces_shm` 计数可能为零。

### 原生 Wayland 的 VirGL 呈现

Beta13 保留早期的兼容标记。更新 PID 1 和两份工具包并重启后，控制目录会出现 `wayland-gpu-v13`。「VirGL 加速」先做离屏 Adreno 检测，再启动 480×320 的 EGL/GLES 窗口。检查上红下蓝、绿色标记横向移动。打开 GPU 入口后，可在控制台运行以下命令。

```sh
uml-wayland uml-gpu uml-egl-window 120
uml-wayland env UML_GPU_PRESENT=guest uml-gpu uml-egl-window 120
uml-gpu-bench
```

1. 客体 Mesa 通过 vtest 回显 `0x554d4c32` 协商完整帧直显。EGL 从 `wl_egl_window` 取得实际表面。Mesa 为一次提交生成 128 位随机标识，随 VirGL 资源号及尺寸交付宿主。Android 渲染子进程校验资源和格式，插入 EGL 原生 fence 并用 `glFlush` 提交。通过同 UID Unix 套接字发送 AHB、回收用的 eventfd 和可选的 sync_file。TAWC 导入 fence，在 GPU 上等待后再采样。缺少导出能力时 VirGL 保留 `glFinish`。
2. TAWC 预先将 AHB 导入为 EGLImage 和外部 GLES 纹理，登记成功后应答。待领取表最多存放 8 张图，15 秒后过期。Waypipe 只需转发 `uml_scanout_v1.create_buffer` 和一次性标识。TAWC 将它兑换为 Smithay `ExternalBuffer` 支持的 `wl_buffer`。客户端通过常规的 `wl_surface.attach` 和 `commit` 决定显示在哪个窗口，无需 XID 或按大小猜测窗口。
3. 客体在 `wl_buffer.release` 后销毁本次提交的代理。Smithay 释放最后一个引用后，TAWC 在合成线程插入 EGL fence，事件循环在 GPU 完成采样后通知生产者。VirGL 还要求本次资源已销毁，按 EGLDisplay 和尺寸复用 AHB 与 EGLImage。每个渲染子进程最多缓存 6 个。TAWC 在系统提供 `AHardwareBuffer_getId` 时按分配 ID 缓存最多 8 个外部纹理，闲置 5 秒后可淘汰。两级缓存的名义 RGBA 预算为 64 MiB 或当前尺寸的三帧容量，取较大值，上限 120 MiB。实际 gralloc 对齐、在用图像及其他驱动对象另计。后台无 Android Surface 时仍清理 Smithay 的延迟删除队列。此处直显仅指 GPU 共享渲染结果，仍需 TAWC 合成。
4. 关闭直显、协商失败、局部更新或导入失败时保留 `wl_shm` 路径。应用主动调用 `glReadPixels` 仍返回像素。`adb logcat -s UmlDisplay:I UmlWayland:I tawc-native:I` 可查看渲染器的 AHB 与回退计数、合成器的 `UML-WL AHB import` 和 X11 状态。两端计数的时点不同，须结合窗口内容判断。`uml-gpu-bench` 对两个模式各提交 120 帧，`vec0` 包含整个客体的其他网络流量。

### beta17 宿主呈现

对于 VirGL 原生 Wayland，单帧仍限每边 4,096 像素，总面积上限提高到 10,485,760 像素。Android 的 3200×2052 窗口在 2.625 倍密度下，使用整数 DPR 3 的 Chromium 会提交约 3657×2346，超过旧 8,388,608 像素限制，并回退到跨内核 SHM。新版允许这一尺寸走 AHB。X11 与 Vulkan WSI 的单帧上限保持旧值。超过限制的新日志会给出帧尺寸和总次数。

参考 [iDroid 显示协议](https://github.com/tiann/iDroid/blob/b8ea48182cfe902732d334400d9440bcad430fc5/kernel/display_link.h) 的注册和逐次释放设计。实现沿用 `uml_scanout_v1` 和每帧一次性随机键。Android 私有 socket 的 Wayland 深度字新增互斥位 `0x10`（注册）和 `0x20`（复用）。两者都在七个小端 32 位字后追加小端 64 位 `AHardwareBuffer_getId`，再传本次 eventfd 和可选 acquire fence。首次注册再传 AHB 句柄，由接收端核对分配 ID、格式和尺寸。只有确认导入后两端才更新最近使用顺序，每连接最多 8 个分配，按同样的 64–120 MiB 预算同步淘汰。断线清表，无法取得稳定 ID 时逐帧传句柄。UML 客体和 X11 帧格式不变。

`upstream/tawc-uml-direct.patch` 把图层与各自的 ANativeWindow 绑定。API 36 起，单个完整、无旋转、无调试着色的 Wayland AHB 使用 `ASurfaceTransaction_setBufferWithRelease`，沿用窗口的缩放和位置。父层只在路径切换或尺寸变化时刷新背景。多元素、对话框、裁剪或低版本回到 EGL。每次提交独占一份引用。Binder 回调只转交 release fence，事件循环等它可读，Smithay 与显示层都释放后再等待 EGL 采样完成。失败时放弃该次复用。提交仍需一次同步导入确认，EGLImage 缓存仍用于回退。

合成线程动态加载 Android ADPF，目标为刷新周期的四分之一，限制在 2 至 8.33 ms，报告 `render_frame` 的实际墙钟耗时。原生 Wayland 窗口按 Android 实际刷新率更新目标，60 Hz 时约为 4.17 ms，120 Hz 时约为 2.08 ms。其他后端的独立窗口仅在改变尺寸时临时请求最高 120 Hz，最后一次变动后 1.4 秒撤销。该会话不覆盖 UML 中的浏览器脚本线程。

### 旧盘启用原生 Wayland

**最大化后有黑边或工具栏缺失**：更新 Android 端可修复 SurfaceView 裁切。已有 UML 盘还需更新客体 Mesa、`uml-gpu` 和启动脚本，才能修复静止页面的首次重绘，并避免随包 Chromium 在 Wayland GLES 模式反复发出 GPU 时间戳查询。新建磁盘已包含这些改动。更新后重启 UML，在控制台执行 `test -f /mnt/mobile-terminal-control/wayland-gpu-resize-v1 && echo OK` 核对版本。不要删除原磁盘。

先备份并正常关闭旧盘，升级 APK，在设置里选择「原生 Wayland」，然后点击「VirGL 加速」。缺少原生 Wayland 或本版 GPU 标记时，应用会在私有控制目录放置 `wayland-guest.tar` 和 `virgl-guest.tar`，并提示升级。旧版启动脚本的检测可能需要约 20 秒。Beta7 至 Beta12 的磁盘保留原先的图形路径。升级两份工具包和启动脚本后才会使用新的浏览器参数、Vulkan 扩展。旧盘不自动替换 PID 1，也不会自动启动 Xwayland。以下步骤适用于原始 Debian 12 ARM64 磁盘，需要 `desktop` 账号和 `socat`。GPU 工具包包含 `socat`，如已自行升级 Debian 或 GLVND，请先检查包版本以免降级。自定义过 `/umarm-init` 的用户请先合并自己的修改。自行构建时使用对应 APK 的 `assets/generated/uml/` 中两个 tar 文件的 SHA-256。

应用还会检查 `desktop-gpu-v1`、`wayland-gpu-gl43-va1` 和 `dock-render-v1`。早期 Beta17 盘仍可使用原有图形协议，升级两份工具并重启后才能使用新版 Zink 和 VA-API。以下散列对应 v1.1.1 正式 APK，其他构建请先在构建机核对相应归档的 SHA-256。请在构建机把 `APK` 设为对应安装包路径，提取以下两个文件，通过系统选择器导入。此方法也适用于未收到工具的旧盘。更新客体工具后，仍需自行选择是否[安装重编的 Chromium](uml-chromium.md#在已有测试盘上试用)。

```sh
unzip -j "$APK" assets/generated/uml/{wayland,virgl}-guest.tar
```

关闭图形应用。在 UML 控制台用 `sudo -i` 进入 root shell，已经是 root 可跳过。下列命令使用导入的两个文件。如果本次由应用提供工具，请将 `src` 改成 `/mnt/mobile-terminal-control`。命令为当前 PID 1 脚本保留硬链接，以新文件原子替换启动路径，下一次开机才使用新脚本。已有备份时会停止。

```sh
(
    set -eu
    id desktop
    dir=$(mktemp -d /tmp/wayland.XXXXXXXX)
    cd "$dir"
    src=/host/Downloads
    cp "$src"/{wayland,virgl}-guest.tar .
    echo '46d981b091f634d0428fbd5baa16450a3293c2a1d7b5ccaceebbbae1b792e921  virgl-guest.tar' | sha256sum -c -
    echo 'dc32721af169a948a9fa18dcb11a85a7d5e20e1904ed300b9c6fe69c97088518  wayland-guest.tar' | sha256sum -c -
    tar xf wayland-guest.tar
    ./uml-waypipe --version
    bash -n umarm-init
    bash -n uml-wayland
    test ! -e /umarm-init.before-v040
    mkdir gpu
    tar xf virgl-guest.tar -C gpu
    bash gpu/install.sh
    command -v socat
    install -m 755 uml-waypipe uml-wayland /usr/local/bin/
    ln /umarm-init /umarm-init.before-v040
    install -m 755 umarm-init /umarm-init.next
    mv -T /umarm-init.next /umarm-init
    sync
)
```

确认成功后退出 root shell，再在登录控制台输入 `exit`，等待正常关机，再从程序坞打开「VirGL 加速」。若要使用旧的显示路径，可直接在关机后选择「X11 兼容」。

### X11 兼容模式

图形入口准备原有 TAWC 合成器，客体以普通用户 `desktop` 运行 X11 客户端。`DISPLAY=10.0.2.2:0` 经 `scripts/patch-umnetx.py` 的固定目标规则转到应用私有 Xwayland `share/xtmp/.X11-unix/X0`，不会在宿主监听 TCP 6000。TAWC 的原生窗口回调建立标签并负责输入、表面重绑及窗口关闭。普通 Chromium 和 Electron 入口使用 `--in-process-gpu --disable-gpu` 进行软件合成，保留渲染进程沙箱。Chromium 使用 `--ipc-connection-timeout=300`，给慢速启动的子进程留出连接时间。应用不把 UML PID 当成 Android PID 保存快捷方式。

「Adreno GLES」是一个独立示例。客体收到请求后发起固定三色画面绘制，Android `GLSurfaceView` 创建 EGL 上下文并执行 GLES 2 绘制。只有厂商和渲染器包含 Qualcomm 和 Adreno、三色 `glReadPixels` 与 Android `PixelCopy` 均正确，界面才显示通过。关闭示例会将结果返回控制台。该路径只验证一次跨内核请求和宿主绘制，没有为任意客体 OpenGL 应用提供 GPU 驱动。

## VirGL 客体图形加速（实验性）

原生模式的 EGL 命令见[原生 Wayland 的 VirGL 呈现](#原生-wayland-的-virgl-呈现)。在 X11 兼容模式的程序坞点击「VirGL 加速」，Android 为本次 UML 会话启动 Xwayland 和独立的 `libvirgl.so`。新装磁盘会运行检测，通过后以 `desktop` 身份打开 `glxgears`。在「设置 → 图形与显示」可以查看宿主驱动。关机后需要再次点击。只有明确使用 `uml-gpu` 的进程和它的子进程选择 VirGL，普通启动的图形应用保持原配置。

```sh
uml-gpu --check
uml-gpu glxinfo -B
uml-gpu es2_info
uml-gpu glxgears
uml-gpu es2gears_x11
```

可把最后两行的程序名替换为其他使用系统 Mesa 的 GLX 或 EGL/GLES 应用，参数原样传给程序。测试非交互式命令时也可使用 `EGL_PLATFORM=surfaceless uml-gpu /usr/local/bin/uml-gpu-probe`。程序自带的 ANGLE、SwiftShader 或 Vulkan 实现不一定经过 Mesa。Chromium 和 Electron 的默认入口仍保留软件合成。

### Chromium 和 Electron

X11 模式从 Beta4 起、原生 Wayland 从 Beta7 起，「Chromium GPU」和「Electron GPU」会按需启动 VirGL 并加载本地 `webgl.html`，无需先运行齿轮。原生 Wayland 程序坞检测到重编版时用它启动「Chromium GPU」。普通入口保留软件合成。已启用 VirGL 时也可在原生 Wayland 会话的控制台运行以下命令。`--chromium` 选 Debian 版，`--chromium-uml` 选 `/opt/chromium-uml/chrome`。Electron GPU 示例用内置 Electron 45.7.0，测试页没有输入框，打开后可直接验色。最后两条展示如何打开指定网址或已有应用。

```sh
uml-wayland uml-gpu --chromium
uml-wayland uml-gpu --chromium-uml
uml-wayland uml-gpu --electron
uml-wayland uml-gpu --chromium https://example.com/
uml-wayland uml-gpu --electron /home/desktop/my-app
```

浏览器通过 `desktop` 用户及独立 D-Bus 会话运行，保留渲染进程沙箱。Wayland 下使用 `--ozone-platform=wayland`，清除 `DISPLAY`。私有 Mesa 仅在 `UML_ANGLE_WAYLAND=1` 下兼容 ANGLE 的 GBM 平台选择，避免选到仅支持 pbuffer 的设备。查询配置与创建窗口可使用不同连接，`wl_proxy_get_display` 取得实际窗口连接，独立事件队列处理缓冲区释放，Ozone 负责调度。Chromium 使用独立配置目录 `~desktop/.config/uml-gpu-chromium`，避免任务被已经运行的软件合成进程接手。`--use-gl=angle --use-angle=gles-egl` 让 ANGLE 选择专用的 EGL/GLES 实现。启动器禁用 Vulkan 和软件光栅后备，未修改系统 Mesa。`--in-process-gpu` 将 GPU 服务放入浏览器进程。仅在可信客体中使用实验路径。

[Chromium 156.0.8078.149](https://github.com/chromium/chromium/blob/156.0.8078.149/DEPS) 所用的 [ANGLE 在初始化时要求 Vulkan 设备至少支持 1.1](https://github.com/google/angle/blob/250a40ec4842c7e9cad8b3693bd34e1814aad112/src/libANGLE/renderer/vulkan/vk_renderer.cpp#L2753-L2761)。[ANGLE 的 ES 能力检查](https://github.com/google/angle/blob/250a40ec4842c7e9cad8b3693bd34e1814aad112/src/libANGLE/renderer/vulkan/vk_renderer.cpp#L5289-L5410) 还要求 `VK_KHR_image_format_list`，ES 3 依赖 `VK_EXT_provoking_vertex` 等条件。Beta11 按驱动实际支持情况转发这两个扩展。关闭 UML，打开「客体 Vulkan ICD」和「原生 Wayland」，重新启动「VirGL 加速」，然后逐条运行。

```sh
uml-wayland uml-gpu --chromium-vulkan vulkan
uml-wayland uml-gpu --chromium-vulkan turnip
```

省略驱动名时使用系统驱动，末尾可以追加网址。两个驱动的配置目录分别以 `-vulkan` 和 `-turnip` 结尾。验收时检查默认页面是否显示 `WebGL OK`、`Vulkan 1.1` 和对应的 Adreno 名称，两个 WebGL 版本都应读到 `[0,0,255,255]` 和 `[0,255,0,255]`。这条兼容入口选择 `--use-angle=vulkan`，保留渲染进程沙箱，关闭软件 WebGL 后备。Chromium 156 尝试在该配置下创建硬件合成窗口时会在进入 ICD 的 Wayland surface 创建之前退出，因此启动器禁用 GPU 合成和光栅化。`chrome://gpu` 中独立的 Vulkan 项指浏览器自身的 Vulkan 功能，可能显示 Disabled。用页面渲染器和像素确认 ANGLE 后端。要使用硬件窗口合成，请选择程序坞「Chromium GPU」。

Beta13 的原生 Wayland Chromium GPU 在 `nproc` 大于 4 且父进程允许从 CPU 0 连续使用多个 CPU 时，以 `taskset` 将浏览器进程及其子进程放到 CPU 1–3。可在命令前通过 `uml-wayland env UML_CHROMIUM_AFFINITY=off` 关闭。先正常退出相同配置目录的浏览器，避免复用已运行的实例。Electron、普通软件入口、Docker 及其他客体进程保留原有调度。参见 [Bing 对照测试、WebGPU、硬件视频和重编浏览器](uml-chromium.md)。

#### Chromium 156 的 ANGLE Wayland 实验补丁

[Chromium 156.0.8078.149 的 Ozone 实现](https://github.com/chromium/chromium/blob/9f3bdf990179fe1c34dbeb23fef51d8b854c6410/ui/ozone/platform/wayland/gpu/wayland_gl_egl_utility.cc#L49-L68) 在 `WAYLAND_GBM` 下设置 `EGL_PLATFORM_GBM_KHR`。ANGLE 的 [Vulkan 平台选择](https://github.com/google/angle/blob/250a40ec4842c7e9cad8b3693bd34e1814aad112/src/libANGLE/Display.cpp#L740-L760) 区分 GBM 和 Wayland。`upstream/chromium-uml-angle-wayland.patch` 仅在显式设置 `UML_ANGLE_VK_WAYLAND=1` 时为 Vulkan 选择 `EGL_PLATFORM_WAYLAND_EXT`，保留 GLES 和 SwiftShader 的路径。

`bash scripts/test-uml-angle-patch` 下载锁定文件，校验摘要，独立编译并验证属性选择。可传入原始 `wayland_gl_egl_utility.cc` 的路径离线执行。`scripts/build-uml-chromium` 在锁定版本上应用此补丁、Dawn、MediaCodec 和 V8 补丁，构建开启 Wayland 的 ARM64 浏览器。保留 Chromium 的 BSD 许可证。APK 中 Debian 浏览器仍为上游预编译版，单独设置此环境变量对它无效。

以下命令用于重编的 ARM64 浏览器。先启用客体 Vulkan ICD 和「VirGL 加速」，关闭所有重编版窗口。`--chromium-uml` 已选择进程内 GPU、Wayland 和私有 1.4 加载器，另指定 ANGLE Vulkan 来测试硬件合成。可将 `turnip` 改为 `vulkan` 测系统驱动。检查 `chrome://gpu` 的 Compositing、Rasterization、WebGL 和 Android 日志中的 `bgra=1`、`sent=1`，确认窗口关闭后 GPU 连接正常释放。选择符合[客体 Vulkan WSI 尺寸限制](#vulkan-和-turnip-的范围)的窗口。这里仍关闭 Chromium 自身的 Vulkan 合成器，浏览器 WebGPU 的 Dawn Vulkan 单独测试。

```sh
uml-wayland env UML_VK_DRIVER=turnip UML_ANGLE_VK_WAYLAND=1 uml-gpu --chromium-uml \
    --use-angle=vulkan file:///usr/local/lib/uml-gpu/webgl.html
```

### MediaCodec 硬件编解码

在 Android 侧点击「VirGL 加速」，然后在 UML 控制台使用 `uml-media`。自检生成 320×240 的 12 帧 I420，编码后重新解析 Annex B 访问单元，送回硬件解码。每帧按 Y、U、V 全部样本计算平均绝对误差，上限为 8。普通命令从标准输入读取数据，二进制结果写到标准输出，诊断走标准错误。

```sh
uml-media --check
uml-media encode 352 288 24 1000000 < input.i420 > encoded.h264
uml-media decode 352 288 24 < encoded.h264 > decoded.i420
uml-media play 352 288 24 < encoded.h264
```

宽高必须为偶数，范围 64×64 至 1920×1080，帧率 1 至 60，编码比特率 64,000 至 20,000,000 bit/s。解码要求尺寸一致的逐行 Annex B H.264 裸流，按首个宏块识别普通 I/P 图像和后续切片，不处理 MP4、交错扫描、分辨率切换或时间戳重排。单个访问单元最多 4 MiB。可用分辨率和帧率还取决于设备。当前支持单路执行，先完成编码再执行解码。

`play` 模式只传压缩流。MediaCodec 直接输出到 Android `SurfaceView`，不获取解码后的 Image。界面等待上限为 5 秒，通过 `releaseOutputBuffer` 的纳秒时间戳控制帧率。结束时返回提交数和渲染回调数，标准输出应为 0 字节。回调可能比提交少，需同时核对画面。点击「停止播放」、关闭窗口或销毁 Surface 将终止当前流，客体命令返回非零。当前只显示视频，不处理音频、Wayland 窗口嵌入或浏览器解码。可在有 FFmpeg 的机器生成测试文件，再用系统文件选择器导入。FFmpeg 负责封装转换或生成码流，无需修改解码库。

```sh
ffmpeg -f lavfi -i testsrc2=size=640x360:rate=24 -t 12 -c:v libx264 -bf 0 -pix_fmt yuv420p -f h264 clip.h264
# 在 UML 内运行
uml-media play 640 360 24 < /host/Downloads/clip.h264
```

umnetx 把客体 `10.0.2.2:4052` 转发到本应用私有 `media.sock`，宿主核对连接端 UID，不对外开放 TCP。`UmlMediaBridge` 只选择系统报告为硬件加速的 AVC 编解码器。`encode` 和 `decode` 还要求灵活 YUV420，按裁剪范围、行距和像素步长转换 Android Image。流末尾发送 EOS 并排空缓冲区，失败或断开时释放编解码器。UMV1 模式 1、2 分别接收、发送 I420，模式 3 直接送入 Android Surface。Beta13 新增模式 4，输入为按解码顺序排列的 Annex B 访问单元，输出为 I420。双向非空包在 32 位大端长度后插入 64 位大端有符号微秒 PTS，长度只计算负载。零长度输入表示 EOS，零长度输出结束本轮，可有零帧或多帧。Chromium 适配器使用实际输出时间戳处理 B 帧。详见[视频验收](uml-chromium.md#视频验收)。

Beta17 新增 UMV1 模式 6。MediaCodec 通过 `ImageReader` 交出 AHB，客体收到 PTS 和 16 字节一次性令牌。VirGL 在 Android 侧导入图像，用宿主 Vulkan 或共享 GLES 上下文将 YUV 采样到 RGBA8 纹理，通过释放栅栏归还 AHB。最终 Chromium ARM64 归档带有 `mediacodec-ahb-v1` 标记，原生 Wayland 的 ANGLE GLES 启动器据此默认尝试 [SharedImage 路径](uml-chromium.md#网页-sharedimage-实验入口)。Android 宿主仅在 API 33（Android 13）及以上接受模式 6。若探测或能力握手失败，普通流只在发送首个访问单元前尝试模式 4。低延迟流不使用此回退。[临时忙碌与清理中](protocol.md#uml-视频会话交接)单独处理。流中导入失败会报告解码错误。设 `UML_MEDIACODEC_AHB=0` 可显式使用模式 4。早期重编归档的硬解仍用模式 4。模式 6 已通过独立 EGL 和重编浏览器的 720p 真机测试，未覆盖 ANGLE Vulkan、HDR 和受保护视频。

Beta16 在 API 33 起支持 UMV1 模式 5。`uml-media play-ahb` 将压缩访问单元发给 MediaCodec。`ImageReader` 用 `PRIVATE` 格式接收帧，按裁剪、尺寸和色彩空间通过 `SurfaceControl.Transaction` 提交硬件缓冲区和获取栅栏。释放栅栏在单独线程等待，持有图片直到合成器归还。EOS 时返回一个 8 字节负载，两个大端无符号 32 位整数分别记录提交帧数和已确认事务数。整个过程中不会把解码后的像素传回 UML。此模式只用于本地直显示例，网页播放器使用上文的模式 4 或 6。

### Chromium 和 Electron 关窗

Chromium 156 和 Electron 45 使用进程内 GPU 与原生 Wayland 时，[Ozone](https://chromium.googlesource.com/chromium/src/+/main/ui/ozone/platform/wayland/ozone_platform_wayland.cc) 在没有 DRM 渲染节点的设备上启动独立的 `wayland-fd` 线程。[事件分发代码](https://chromium.googlesource.com/chromium/src/+/main/ui/events/platform/wayland/wayland_event_watcher.cc) 会向 UI 线程投递任务并等待。关窗时实测两个线程都处于 futex 等待，窗口消失后仍保留进程与连接。

Beta10 的 `uml-gpu` 在没有 `/dev/dri/renderD128` 的 Wayland 客体中使用 `--render-node-override=/dev/dri/renderD128`。这两个版本的 Ozone 根据路径是否为空选择轮询方式，路径打开失败后仍可在 UI 线程分发事件。应用继续通过 ANGLE、VirGL 和 `wl_egl_window` 绘图，无需创建或映射 DRM 节点。Chromium GPU 另加 `--disable-background-mode`，需要持续运行扩展的用户请留意。Electron 示例使用普通 `app.quit()`。第三方应用自行处理关闭、取消和保存。

此行为依赖浏览器实现。UI 线程轮询与同步 EGL 调用在复杂菜单或拖动时仍有互相等待的风险。若遇到问题，可以在 `uml-wayland` 后添加 `env UML_WAYLAND_THREADED=1` 恢复原先的轮询策略，或用普通软件入口。原有 `UML_ELECTRON_DRAIN=1` 仍可显式启用，它会在没有窗口时延迟 700 毫秒、再次检查窗口并重试退出，应用可能收到两次 `before-quit`。默认关闭。

测试页分别创建 WebGL 1 和 2 上下文，要求渲染器包含 Adreno，并对两帧的右半幅像素作蓝、绿读回校验。确认页面显示 `WebGL OK` 后仍交替变色。Electron 还显示 `app.getGPUFeatureStatus()` 中的合成和光栅化状态。Electron 45.7.0 的验证范围包括原生 Wayland 的 ANGLE GLES、内置示例和关窗。浏览器自报的其他能力没有逐项测试。第三方应用自带的 ANGLE 版本和启动参数可能影响结果。

### 跨内核调用路径与 X11 兼容呈现

1. `uml-gpu` 用 `LIBGL_ALWAYS_SOFTWARE=1` 选择 Mesa 的 swrast 装载路径，再用 `GALLIUM_DRIVER=virpipe` 选择远程 Gallium 驱动。单看第一个变量不能确定实际渲染设备。Mesa 22.3.6 将 GPU 命令写入客体的 `/tmp/.virgl_test`。套接字由 `desktop` 持有，权限 0600。
2. 客体 `socat` 将字节流送到 `10.0.2.2:4050`，umnetx 只在这个虚拟地址和端口上路由到应用私有 `gpu.sock`。Android 不监听 TCP 4050。只有用户启用后才有渲染器接收连接。UML 与 Android 无法互传 `SCM_RIGHTS` 文件描述符，因此基础协议使用 vtest 0。X11 前端请求 `0x554d4c31`，只有宿主原样回显才启用本地呈现扩展。
3. 宿主 virglrenderer 通过 libepoxy 调用 Android 系统 EGL 和 GLES。它把客体的 Gallium 状态、资源和着色器翻译成宿主 GL 调用。每次客户端连接有独立的渲染子进程。结束会话会关闭监听器，子进程随父进程退出。
4. 对符合条件的完整 BGRA/BGRX 帧，Mesa 将资源号、X11 drawable、宽、高发给宿主。宿主从当前连接的资源表查找并核对格式、尺寸和窗口深度。每边最多 4096 像素，总计最多 8388608 像素。对于单层、无多重采样、无 mipmap 的 BGRA/BGRX UNORM 显示纹理，VirGL 通过 EGLImage 直接绑定 RGBA8 `AHardwareBuffer`。客户端无需在两个内核间传递 GPU 描述符。
5. Android 渲染子进程通过同 UID 私有 `cache/uml-display.sock` 将硬件缓冲区交给 TAWC。合成器校验尺寸、格式、活动窗口 XID 和唯一匹配的表面，在 GL 线程直接采样这块缓冲区。生产者与消费者分别 `glFinish`，收到合成确认后生产者才重用缓冲区。该路径没有整帧 CPU 像素回读或 XCB 上传，仍有同步等待和 GPU 合成。这里的零拷贝指 VirGL 颜色附件到合成器纹理的共享，不代表 SurfaceFlinger 直接扫描输出。
6. 不能分配、导入或直接显示时，宿主回读到可复用的缓冲区并通过 XCB 分块送往私有 Xwayland。关闭「AHardwareBuffer 直显」可强制用此路径。设置页显示最近一次上报的单个渲染子进程计数。`AHB` 是已确认直显次数，`XCB` 是尝试宿主读回次数，首次及每 240 帧更新。计数不包括客体回退和应用显式读取。
7. 未协商、局部更新、尺寸暂时不符或宿主拒绝请求时，Mesa 仍走客体回读和 XPutImage。窗口刚建立时的 `fallback ... status=5` 可能来自首次缩放。显式 `glReadPixels` 保持原行为。`UML_GPU_STATS=1 uml-gpu glxgears` 在状态或尺寸变化时打印诊断，`host ... status=0` 表示宿主呈现成功。用 `UML_GPU_PRESENT=guest uml-gpu glxgears` 强制走旧路径。

在独占的 X11 兼容测试会话中运行 `uml-gpu-bench`，不要手工关闭测试窗口。它对 GLX、GLES 分别按 guest、host 顺序运行 17 秒，输出两个方向的 `vec0` 字节增量。该计数器包含其他网络活动。齿轮报告的 FPS 表示程序提交吞吐量，不能推算屏幕刷新率或浏览器性能。

### Vulkan 和 Turnip 的范围

Beta17 的 Vulkan 更新为系统驱动和 Turnip 增加以下功能。旧盘按上文升级两个工具包，保留原有用户目录。设置中需开启客体 Vulkan ICD，然后从程序坞启动 VirGL。关闭 ICD 时宿主直接结束对应连接。

- 新 ICD 创建设备前通过 `QUERY_EXTENSIONS` 协商差量映射。单次映射上限 128 MiB，每个宿主连接的映射快照共用 256 MiB 配额。客体另需工作副本及快照。协议每块最多 8 MiB，每页 4096 字节，末页只传有效长度。旧客体继续用原协议，新客体连接旧宿主时也选用原协议。`UML_VK_LEGACY_MAP=1` 可强制旧路径。
- `vkFlushMappedMemoryRanges` 和 `vkInvalidateMappedMemoryRanges` 在新协议中只同步指定范围。提交和完成时仍扫描对应设备的映射。两端按上次传输的内容合并同一页不同字节的修改。该机制需要显式同步，不能替代跨内核共享内存。非一致内存、多队列下持续改写同一缓冲区仍需测试。`UML_VK_MAP_STATS=1 uml-gpu --vulkan14 uml-vk-dispatch` 在进程退出时输出累计差量包体长度，包含页偏移和对齐，不含请求头、网络开销和其他命令。`wl_shm` 暂存回退仍用原窗口大小限制。
- `vkWaitForFences` 最多占用连接锁约一个 4 ms 等待片段加传输时间。`vkWaitSemaphores` 以零超时查询驱动，在客体用单调时钟计算剩余时间，允许同一进程的其他线程发信号。启用时间线信号量的设备在 `vkQueueWaitIdle` 前向队尾提交临时 fence，在 `vkDeviceWaitIdle` 前对每个已取得的队列做同样的处理。等待 fence 时分段让出连接锁，允许其他线程在同一连接发信号或向另一队列提交。最后仍调用驱动的原生等待并同步映射。临时 fence 省去重复的映射扫描，仍有额外的同步往返。未启用时间线的设备保留直接等待。
- `vk.xml` 生成 Vulkan 1.2 至 1.4 共 38 种独立布尔特性结构与聚合结构的双向转换，查询和创建设备使用同一组过滤规则。请求未开放的 `bufferDeviceAddressMultiDevice` 会返回 `VK_ERROR_FEATURE_NOT_PRESENT`。结构数不代表已支持的特性数。未覆盖任意扩展链、跨内核外部 fd 和完整 CTS。
- 1.4 路径支持 `VkPhysicalDeviceVulkan11Features`、`VkPhysicalDeviceVulkan11Properties`，从 ID、子组、多视图、维护属性等独立查询组合结果。受保护内存保持关闭。生成器还根据 `vk.xml` 将 1.2 至 1.4 聚合属性回填到 17 种定长结构，主机图像复制的变长布局数组单独处理。`VK_KHR_format_feature_flags2` 只在 1.4 路径公布，允许使用 `VkFormatProperties3` 查询 64 位格式能力。
- ICD 只合并录制时没有输出的 `vkCmd*`，每组最多 64 条且不超过 64 KiB。每条命令仍使用原协议，按序核对所有空回复。超出组大小的命令、结束录制和其他同步调用会先发完前一组。`UML_VK_COMMAND_STATS=1` 在退出时输出合并的命令数及组数。`UML_VK_SERIAL_CMDS=1` 关闭合并。

在构建机运行 `bash scripts/build-uml-vk-triangle --mapping`，通过文件选择器导入 `build/uml-vk-mapping` 后，在已启用 ICD 和 VirGL 的 UML 控制台执行以下命令。测试录制 515 条命令并验证 GPU 写入结果。计时包含 `vkEndCommandBuffer`，不含提交和显示。

```sh
install -m755 /host/Downloads/uml-vk-mapping /tmp/uml-vk-mapping
for driver in vulkan14 turnip14; do
    UML_VK_SERIAL_CMDS=1 uml-gpu --"$driver" /tmp/uml-vk-mapping
    UML_VK_COMMAND_STATS=1 uml-gpu --"$driver" /tmp/uml-vk-mapping
done
```

Beta12 在兼容入口之外提供独立的 1.4 实验入口。先启用客体 ICD 并启动 VirGL，选择以下命令。

```sh
uml-gpu --vulkan14 uml-vk-dispatch
uml-gpu --turnip14 uml-vk-dispatch
uml-webgpu vulkan14
uml-webgpu turnip14
uml-wayland uml-gpu --vulkan14 uml-vk-window 90 2964 2061
uml-wayland env UML_VK_BGRA=1 uml-gpu --turnip14 uml-vk-window 90 2964 2061
```

- `--vulkan14` 和 `--turnip14` 只为目标进程选择 Vulkan-Loader 1.4.328 和 `uml14.json`。ICD 创建实例前协商宿主版本，物理设备版本受驱动限制。普通命令继续使用 Debian 加载器和 `uml.json`。同一连接可创建多个实例，渲染器按对象所属实例分派调用。版本号表示本实验允许的最高 API，尚未覆盖全部核心功能，不能据此认定通过 CTS。
- 1.4 入口协商支持后，同一驱动上的两个进程可以共享 `VkBuffer`、专用 2D `VkImage` 的存储和时间线信号量。客体 `OPAQUE_FD` 引用宿主资源，不能直接传入 Android 的 fd。按驱动能力开放二进制 `SYNC_FD` 和 `OPAQUE_FD`。客体同步文件代理支持 `poll` 与本 ICD 临时导入。详见[外部内存与同步](uml-external.md)和 [Vulkan CTS 对照测试](uml-cts.md)。
- 从 Mesa 26.3.2 的 `vk.xml` 生成新增命令，并为 `vkMapMemory2`、`vkUnmapMemory2` 处理客体映射。`vkCmdBindDescriptorSets2` 和 `vkCmdPushConstants2` 向计算管线输入存储缓冲区与常量，`vkCmdPipelineBarrier2` 和 `vkQueueSubmit2` 配合时间线信号量和 fence 完成同步。`VkPhysicalDeviceVulkan12/13/14Features` 仅公开已接入的特性。拒绝请求不支持的聚合特性，包括多设备地址。外部内存、host image copy 和任意扩展链仍有限制。封送代码覆盖动态渲染和复制命令，未逐项验收。
- Beta13 的两套 1.4 驱动支持 `VkPhysicalDeviceDescriptorIndexingFeatures`、`VkPhysicalDeviceDescriptorIndexingProperties` 及聚合结构。20 个细分特性按宿主能力过滤。布局创建与查询转发 `VkDescriptorSetLayoutBindingFlagsCreateInfo`，布局支持返回 `VkDescriptorSetVariableDescriptorCountLayoutSupport`，分配时转发 `VkDescriptorSetVariableDescriptorCountAllocateInfo`。数量必须和所属数组匹配。兼容旧客体没有附加数据的请求。布局上限还受实际资源、池大小与设备限制约束。
- `uml-webgpu` 以 `desktop` 身份运行独立 Node 22.22.0 与 Dawn `webgpu` 0.6.2。`vulkan` 和 `turnip` 参数用于复测兼容入口。脚本拒绝软件适配器，读取并校验 1,024 个 WGSL 结果和 64×64 三角形的非边缘像素。仅此测试显式读回结果。重编版浏览器的 `navigator.gpu` 已用 Dawn Vulkan 和 Skia 纹理拷贝验证，详见[浏览器 WebGPU](uml-chromium.md#浏览器-webgpu)。
- `scripts/build-uml-vk14` 交叉编译加载器，提取已锁定摘要的 ARM64 依赖和许可证，无需在平板上运行 npm。编译需要 CMake、Ninja 和 AArch64 GCC/G++。离线升级包额外包含约 135 MiB 未压缩的 Node 与 Dawn。

先正常关闭 UML，在「设置 → 图形与显示」启用「客体 Vulkan ICD」，再从程序坞启动「VirGL 加速」。只在可信环境使用。此选项允许客体内能接触 GPU 通道的进程向宿主驱动发出命令并提交着色器。协议检查包长、对象类型和映射边界，不能替代 Vulkan 有效用法检查或隔离恶意程序。关闭开关后，渲染器仍提供原有 GL 和固定计算探针。

```sh
uml-gpu --vulkan vulkaninfo --summary
uml-gpu --vulkan uml-vk-dispatch
uml-gpu --turnip vulkaninfo --summary
uml-gpu --turnip uml-vk-dispatch
# 以下窗口命令需要原生 Wayland
uml-wayland uml-gpu --vulkan uml-vk-window 90
uml-wayland uml-gpu --turnip uml-vk-window 90
```

- 客体 Debian 的 `libvulkan.so.1` 按进程读取 `/usr/local/lib/uml-gpu/uml.json`。`libvulkan_uml.so` 用 Mesa 22.3.6 自带的 `vk.xml` 生成 Vulkan 1.0 及部分 1.1 调用的封送代码。宿主解析长度受限的数据包，重建嵌套结构，用本连接的整数 ID 查找对象。每条连接独占一个 Android 子进程。程序退出时回收该进程和驱动对象。
- `--vulkan` 调用系统 Vulkan。`--turnip` 在 Android 子进程中直接加载 APK 的 `libvulkan_freedreno.so`，通过 `vk_icdGetInstanceProcAddr` 调用 Mesa 26.3.2 Turnip。Turnip 直接访问 Android KGSL，加载或识别失败时不改用系统驱动。设备名添加 `Turnip` 前缀用于区分后端。UML 不需要 `/dev/kgsl*` 或 DRM 节点。当前字节流无法传递 Venus 所需的共享映射和文件描述符。
- 客体 ICD 本地提供 `VK_KHR_surface`、`VK_KHR_wayland_surface` 和 `VK_KHR_swapchain`。只支持独占、FIFO、2 至 4 张图像，直显的宽高各不超过 4096，且可见区域总计不超过 8,388,608 像素，实际受分配和格式支持限制。Turnip 的 AHB 存储高度向上对齐到 16 行，合成器按原始 `wl_buffer` 尺寸取样。选取第一个已申请的图形队列族，队列 0 提交 acquire 信号，可用同族的其他已申请队列 present。客体用私有 Wayland 队列处理帧回调和 `wl_buffer.release`。`wl_display`、`wl_surface` 及所有文件描述符始终留在各自内核。
- 优先选择 `R8G8B8A8_UNORM`。系统驱动通过 `VK_ANDROID_external_memory_android_hardware_buffer` 和专用内存导入 AHB。Turnip 仅在宿主用 `VK_EXT_external_memory_dma_buf`、`VK_EXT_image_drm_format_modifier` 和显式线性行距导入本地 AHB 的存储，检查偏移、行距、大小和内存类型。该路径依赖高通设备的 gralloc 布局。两者让交换链 `VkImage` 和合成器采样同一块存储，省去 `vkCmdCopyImageToBuffer`、映射与整帧像素传输。
- `vkQueuePresentKHR` 消耗应用提供的等待信号量，释放图像到 `VK_QUEUE_FAMILY_FOREIGN_EXT`，将二进制 semaphore 导出为 sync_file。不可导出时等本槽的 fence。TAWC 接受图像后才用 `uml_scanout_v1` 一次性标识提交窗口。复用时检查消费端通知和本槽的完成 fence，再取回所有权。直显每个连接最多 16 个槽，每次最多等待 64 个信号量。连接丢失或帧提交被拒绝会返回表面错误，应用需重建。
- `B8G8R8A8_UNORM` 先在宿主创建 BGRA8 图像，释放提交时通过 `vkCmdBlitImage` 在 GPU 内转换到 RGBA8 AHB。日志的 `bgra=1` 表示这一次 GPU 复制。Turnip 预乘透明图像高度未按 16 行对齐时保留直显保护，转为 `wl_shm`。支持差量映射的宿主按 8 MiB 分块同步，旧协议超出单次映射时依次映射同一暂存区的各个分块，每块完成复制或通道转换后解映射。声明的 4096×4096 范围仍受可用内存限制。回退路径等单次复制的 fence，使用暂存区回读。`uml-gpu-bench --vulkan` 与 `uml-gpu-bench --turnip` 分别运行 90 帧回退与直显测试。用 `UmlDisplay` 的 `vk AHB` 或 `vk dma`、`syncfd`、`sent` 及 `UmlWayland` 的 `surfaces_shm` 核对实际路径。
- 兼容入口的实例与设备上限均为 Vulkan 1.1，按物理设备能力报告。Beta11 增加单设备组、`vkGetDeviceQueue2`、设备掩码、带基址的计算调度、multiview、YCbCr 采样器转换和描述符更新模板。模板在客体按偏移与步长展开为有类型的描述符写入。非细分图形管线忽略 ANGLE 留空的细分状态。`pNext` 仅处理指定类型，包括 `VkPhysicalDeviceFeatures2`、ID、子组属性和专用内存需求。属性回填保留原链及未知节点。Beta10 还提供 `VK_KHR_maintenance3`、`VK_KHR_storage_buffer_storage_class`、`VK_KHR_16bit_storage` 和 `VK_KHR_variable_pointers`。16 位存储和可变指针的 6 个能力位从物理设备读取，创建设备时按请求在宿主重建特性链。维护扩展提供描述符集布局支持查询与分配上限查询。旧版客体仍可发送原格式的创建设备请求。这是一条实验路径，尚未通过 CTS。多物理设备组、任意外部内存 fd 和未列出的扩展链仍不支持。不能直接运行需要 XCB surface 的 `vkcube`。每连接最多同时使用 65,535 个对象 ID。采用同字节序 LP64，单包上限 16 MiB。映射在客体保留副本，旧协议单个映射最多 16 MiB 减 4 KiB，新协议单个映射最多 128 MiB，提交前同步修改，等待完成后取回结果。适合串行、显式同步的任务，跨队列族并发、持久映射和非一致内存的复杂同步尚未验证。建议使用 `HOST_VISIBLE | HOST_COHERENT` 和 fence。应用显式映射内存仍会传输数据。
- 新客体通过 `QUERY_EXTENSIONS` 检查 `UML_RESOURCE_BIT`，显式发送 `ENABLE_REUSE` 才开始回收编号。旧客体继续单调分配 ID。宿主按父对象跟踪命令缓冲区、描述符集、队列和物理设备。销毁父对象或重置描述符池会释放相应子对象，重置命令池保留命令缓冲区。重复获取同一队列或物理设备时保留加载器分发表。客体私有数据槽只保存于 Linux 进程，销毁槽时清理数据。隐式释放的对象在编号复用前清理旧值。
- 1.4 实验入口要求同版或更新宿主。创建资源前可查询缓冲区和图像的内存要求、专用分配偏好、稀疏图像需求和子资源布局。`vkGetPhysicalDeviceToolProperties` 由驱动枚举。`vkCmdPushDescriptorSetWithTemplate` 和 `vkCmdPushDescriptorSetWithTemplate2` 在客体展开模板，沿用驱动的推送描述符命令。用 `uml-gpu --vulkan14 env UML_VK_PUSH=1 uml-vk-dispatch` 和 `UML_VK_PUSH=2` 分别检查两种入口，可换成 `--turnip14`。用 `bash scripts/build-uml-vk-triangle --mapping` 构建独立测试，在客体加 `UML_VK_STRESS=1` 可在计算前循环分配两类池对象，各 66,560 个。
- `hostImageCopy` 取决于驱动。通过 `VkFormatProperties3` 检查格式，通过 1.4 聚合属性或 `VkPhysicalDeviceHostImageCopyProperties` 查询可用布局。驱动负责布局转换和图像间复制。客体内存与图像间的复制按 `vk.xml` 记录的块大小、行跨度和层数打包有效数据，不传递客体指针。每次调用最多 4,096 个区域，预先校验所有区域后每包合并至多 64 个区域。超出 16 MiB 包体预算时，按层、深度和完整的块行拆分。单行仍需装入一包。若驱动中途返回错误，先前完成的分块仍然有效。暂不支持多平面和带 `VK_HOST_IMAGE_COPY_MEMCPY_BIT` 的内存传输。此路径会传输像素，和 Wayland AHB 直显、网页视频解码分别验收。
- GPU 设备地址只在使用新协议且物理设备为 Android 高通集成 GPU 时按驱动能力开放。地址只供同一设备上的着色器使用，不能在客体 CPU 解引用或在新连接复用。`uml-gpu --vulkan14 env UML_VK_ADDRESS=1 uml-vk-dispatch` 用推送常量传入 GPU 地址，由 SPIR-V 读写缓冲区，也可以用 `--turnip14`。若驱动还支持 `bufferDeviceAddressCaptureReplay`，测试会重复查询缓冲区和内存的 opaque capture address，不输出数值。跨进程捕获与重放仍待验证。虚拟渲染器只适用于可信客体。
- `uml-vk-dispatch` 是只链接标准 Linux Vulkan 加载器的计算程序。它在客体创建缓冲区、描述符、管线和命令缓冲区，提交自己的 SPIR-V、等待 fence 并逐项校验 1,024 个随机输入的计算结果。`uml-gpu --vulkan-check` 仍是单独的宿主固定计算探针，验证 256 项。`bash scripts/test-device --uml --vulkan` 同时验证固定探针与系统驱动的客体提交，`--uml --turnip` 再检查 Turnip。离屏三角形的独立回归代码位于 `scripts/uml-vulkan/triangle.c`，`bash scripts/test-uml-vulkan` 在主机用 Lavapipe 运行。

要复测独立 Linux 图形程序，在构建机有 UML 源码和包缓存时执行 `bash scripts/build-uml-vk-triangle`。用系统文件选择器导入 `build/uml-vk-triangle`，在 UML 控制台运行以下命令。校验用的显式像素回读仅用于确认渲染结果。

```sh
install -m755 /host/Downloads/uml-vk-triangle /tmp/uml-vk-triangle
uml-gpu --vulkan /tmp/uml-vk-triangle
uml-gpu --turnip /tmp/uml-vk-triangle
```

两个后端都应输出 `Offscreen RGBA8 center=ff0000ff corner=ffff0000` 并返回 0。若 root 控制台运行 `vulkaninfo` 出现 `XDG_RUNTIME_DIR` 警告，可以给该命令加 `XDG_RUNTIME_DIR=/run/desktop` 前缀。

要检查窗口的实际光栅化结果，运行 `bash scripts/build-uml-vk-triangle --wayland`。用文件选择器导入 `build/uml-vk-draw`，先从程序坞启动一次原生 Wayland 图形程序和 VirGL，再在控制台执行下列命令。两个窗口都应显示蓝底红色三角形。检查 Android 日志中的 `vk AHB`、`vk dma` 和 `syncfd`，仅看窗口无法确认是否走直显。

```sh
install -m755 /host/Downloads/uml-vk-draw /tmp/uml-vk-draw
uml-wayland uml-gpu --vulkan /tmp/uml-vk-draw 180
uml-wayland uml-gpu --turnip /tmp/uml-vk-draw 180
```

### Xwayland 兼容性

TAWC 使用 `-Dglx=false` 的 Xwayland。客体系统的 GLX 加载器无法从它取得 GLX visual，程序会报告 `couldn't find RGB GLX visual or fbconfig`。`uml-gpu` 临时在 `LD_LIBRARY_PATH` 前加入 `/usr/local/lib/uml-gpu`。该目录提供 Mesa 22.3.6 Xlib 版 `libGL.so.1`。Xlib 在客户端实现常用 GLX 接口。另一套构建提供 `libEGL.so.1`、`libGLESv2.so.2` 和 `swrast_dri.so`，共用 Debian 的 GLAPI。带 alpha 的 RGBA8 配置绑定 Xwayland 的 32 位 visual，避免 ANGLE 在创建合成窗口时匹配到 24 位 visual。这里没有为 X 服务器添加 GLX 扩展，直接查询服务端扩展或要求 GLX 服务器端功能的程序仍可能不兼容。

Xwayland 虽然声明了 MIT-SHM，UML 与 Android 仍然各有独立的 System V 共享内存 ID。启动器设置 `XLIB_NO_SHM=true`，避免把客体的共享内存段交给宿主。不要去掉这个变量。GLX 诊断时在同一显示上对照 `uml-gpu glxinfo -B` 和 `uml-gpu es2_info`，再分别打开窗口确认内容实际在变化。

`uml-gpu` 把 `/usr/local/lib/uml-gpu/bin` 放在 `PATH` 最前面。该目录只包含 `glxgears` 和 `es2gears_x11`。这两个 Mesa Demos 8.5.0 示例补上了 `WM_DELETE_WINDOW` 处理，使用「关闭图形应用」时会停止绘制并释放窗口和上下文。渲染代码保持原样。Debian 原程序仍在 `/usr/bin`，可用绝对路径对照，建议按 Esc 退出原版齿轮程序。`glxinfo` 和 `es2_info` 使用原包程序。

### 旧磁盘安装

Beta1 至 Beta4 磁盘继续使用原来的 PID 1，更新 APK 不会覆盖它们。先正常关闭 UML 并备份磁盘，安装新版 APK。Beta4 旧盘要先在关机状态打开「客体 Vulkan ICD」，再点击「VirGL 加速」获取工具包。Beta1 至 Beta3 也请点击该入口，即使已有 `uml-gpu` 也需要更新。若启动了旧版齿轮，先从窗口菜单关闭。Beta1、Beta2 请等待约 20 秒，Android 会把随包工具放入私有控制目录。下列步骤针对本项目原始 Debian 12 ARM64 磁盘，先核对工具包摘要再安装。若已自行更换 Debian 版本或升级过 GLVND，请先核实包版本，避免降级。以下摘要适用于 v1.0.0 正式包，自行编译时使用对应 APK 的 `assets/generated/uml/virgl-guest.tar` 摘要。

```sh
(
    set -eu
    dir=$(mktemp -d)
    cd "$dir"
    cp /mnt/mobile-terminal-control/virgl-guest.tar .
    echo '3a91c459b1c7a4b3888998dae4156adcc057e9775a43628a18106372363016ec  virgl-guest.tar' | sha256sum -c -
    tar xf virgl-guest.tar
    bash install.sh
)
uml-gpu --check
```

这条升级路径只安装客体工具，保留 `/umarm-init`。Beta4 保留程序坞的浏览器 GPU 入口。Beta1 至 Beta3 启动脚本无法处理这些请求。每次冷启动先从程序坞启用渲染器，再从终端手动运行 `uml-gpu --chromium` 或 `uml-gpu --electron`。升级后仍会看到旧磁盘提示，无需重复安装同一个工具包。磁盘使用 `/tmp` 的 tmpfs 存放临时安装目录，关机后释放。

### 如何判定加速生效

`bash scripts/test-device --uml --gpu` 在独立临时盘运行离屏 EGL 检测。需要宿主报告 Qualcomm Adreno、客体报告 `virgl` 和 Adreno、两帧着色器实际绘制的三角形从红色变为绿色且背景保持蓝色。三个条件同时满足，并且文件回读、关机后 ext4 状态和正常退出通过，才会报告 `verified`。此测试无需 ADB 端口转发或外部网络。GLX 与 GLES 窗口还需在程序坞验证。检测失败时，可直接运行原始程序以使用软件渲染。

## 图形回归步骤

先通过程序坞启动 Chromium，等所选显示模式的窗口就绪。在 UML 控制台生成一个本地网页，再在 Chromium 地址栏打开 `file:///tmp/uml-web.html`。输入 `beta42` 后检查页面标题从 `UMLWeb` 变成 `input-beta42`。随后打开 `https://example.com/`，检查标题、正文和背景是否一起变化。单看窗口出现或标题变化无法判断内容区是否完成绘制。

```sh
cat >/tmp/uml-web.html <<'HTML'
<!doctype html><title>UMLWeb</title><body style="background:#182330;color:white"><h1>Mobile Terminal</h1><input autofocus oninput="document.title='input-'+this.value">
HTML
chmod 644 /tmp/uml-web.html
```

在 Electron 示例中确认能看到版本、架构和中文输入提示，输入、清空后再次输入，核对文字确实发生变化。用 Mousepad 打开未保存的文件，确认关闭窗口时可以取消，再保存并关闭。独立 GLES 示例需要在 Adreno 真机上分别核对渲染器、GL 回读和表面回读。

## 构建和验证

见 [构建说明](../README.md)、[验收记录](verification.md) 与 [上游清单](../upstream/README.md)。主机交叉编译、QEMU 内运行实际 ARM64 UML 和 Android 真机结果分开记录。模拟显示使用独立的 Xvfb 代替 Android Xwayland，不能验证 Android 合成或 Adreno。
