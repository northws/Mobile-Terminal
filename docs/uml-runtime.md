# Android 上的 ARM64 User-Mode Linux

## 内核如何运行

[linux-um-arm64](https://github.com/zalexdev/linux-um-arm64/tree/32e5e10b81d8882bdaf77b71e4106a941840c750/tools/um-arm64) 把 Linux 的 UML 架构移植到 AArch64。以 `ARCH=um SUBARCH=arm64 LLVM=1` 构建，得到 Android 应用 UID 可以执行的 Bionic ELF。Android 继续调度宿主进程，UML 用宿主文件和 `mmap` 提供客体内存，用 SKAS 和 `stub_exe` 管理客体用户地址空间。ARM64 用户程序直接执行指令，系统调用经 seccomp 或 ptrace 交给 UML 内核处理。`seccomp=auto` 在启动时探测可用路径。ARM64 用户 PC 补丁让客体对应用报告的 `SIGSYS.si_call_addr` 与信号帧一致，详见[上游补丁说明](../upstream/README.md)。客体有自己的调度、系统调用实现、PID 1、VFS、网络栈、命名空间和 cgroup。Android 无需 root、KVM 或加载内核模块。

Android 对应用可写目录中的程序执行有限制。APK 保留 `libuml[16k].so`、`libstub[16k].so`、`libumnetx.so` 和 `libumlconsole.so`，安装时由系统解压到 `nativeLibraryDir`。这些文件是独立的静态可执行程序。内核启动时接收 `stub_exe=` 的绝对路径。`Os.sysconf(_SC_PAGESIZE)` 决定使用 4 KiB 或 16 KiB 内核及对应 stub。两者均使用单核配置。r29 的 Bionic `statx` 声明要求 API 30，Android 10 仍可选 tawcroot。

`ubd0=` 指向应用私有 `files/uml/debian.ext4`。UBD 驱动将其映射成 `/dev/ubda`。`init=/umarm-init` 运行本项目的 Bash PID 1，挂载 proc、sysfs、devpts、tmpfs 和 cgroup v2，启动独立会话的交互式 Bash。镜像不运行 udev，PID 1 在挂载 devtmpfs 后创建 `/dev/fd`、`/dev/stdin`、`/dev/stdout` 和 `/dev/stderr` 到 `/proc/self/fd` 对应位置的链接，使 Bash 进程替换可用。控制台默认是客体 root。客体和 Android 共享应用的资源限额，UML 和 hostfs 不应视为运行不可信工作负载的安全边界。

## 持久化、会话与文件

- APK 含 Debian 12 ARM64、Docker、containerd、Chromium、Mousepad、xeyes、中文字体和独立 Electron 示例。安装器边读 gzip 边验 SHA-256，跳过全零块，确认解压长度为 16 GiB 后同步并原子重命名。被取消、校验失败和重试只处理 `.next`。已有正常磁盘优先使用，长度异常时拒绝覆盖。新 APK 内的软件模板只影响新安装，现有磁盘由用户在 Debian 内升级。
- 一块可写磁盘对应一个 UML 进程和一个可重连的原始控制台。`con0=fd:0,fd:1` 连接宿主 PTY。控制台输入由 Kotlin 和 `uml-console.c` 使用 4 字节大端长度封包，1 到 8192 表示原始字节，0 后接两个 16 位大端整数表示列数和行数。输出直达 Termux VT。tawcroot 继续独占每标签的 Bash、PTY 和 Warp 命令块协议。
- `hostfs=` 指向 `files/uml/shared`。`exchange` 只挂载到 `/host`，`/root/Downloads` 链接到 `/host/Downloads`。Android 使用系统选择器和既有的目录描述符校验。客体根磁盘、运行缓存和 tawcroot 主目录都不在这个挂载目录中。
- `control` 单独挂载到 `/mnt/mobile-terminal-control`。Android 创建固定名称的空请求文件，PID 1 的后台循环按白名单启动服务或应用。主目录和交换目录的文件不会被当成指令，同名重复请求可合并。没有开放控制端口。关机请求先向 dockerd、containerd 和剩余客体进程发送 TERM，再执行 `sync`。根盘只读重挂载成功才会关机。若仍有文件被占用，客体每秒重试一次，最多重试 30 次，然后恢复控制台和控制目录。释放占用后可再次请求关机。关闭控制台仅隐藏，服务持续显示前台通知，Android 13 以上需允许通知。
- 选择其他环境时，先保存并关闭图形窗口、结束活动终端程序。确认后应用关闭空闲的 tawcroot 会话或请求 UML 关机，等原环境退出后才写入新默认值。切换时两份 Debian 和主目录均保留。

已有盘升级时请先正常关机并备份。APK 更新会更新宿主的 umnetx，客体内的 `/umarm-init` 和 `mobile-terminal-verify` 随初始磁盘安装。不要在客体运行中直接替换 PID 1 正在读取的脚本。旧 inode 可能会保持打开，导致 ext4 无法只读重挂载。

## 网络与 Docker

[umnetx](https://github.com/AAQWQ11/umnetx/tree/b8a0db56d827bd21f776cb5ef1835383bfcf1d9b) 先在私有目录建立 `AF_UNIX/SOCK_SEQPACKET` 监听。UML 的 `vec0:transport=bess` 通过该连接交付以太网帧。客体使用 `10.0.2.15/24`、MAC `02:00:00:00:00:01`、网关 `10.0.2.2` 和 DNS `10.0.2.3`。辅助进程负责 ARP、DNS、TCP 和 UDP，使用 Android 普通网络套接字，无需宿主 TAP 或管理宿主 iptables。IPv6 未转发。ICMP 回应由辅助程序合成，不能用 ping 判断互联网可用性。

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

### 诊断 Docker Hub 连接

若 `umlStage=pull` 失败，先分别在 Android 和客体中检查 `https://registry-1.docker.io/v2/` 与 `https://auth.docker.io/` 的 DNS、TCP 和 TLS。未登录访问 Registry 的 `/v2/` 返回 HTTP 401 表示已连接到认证入口。Debian HTTPS 可用只能说明相应站点可达。

`bash scripts/test-device --uml --docker-via-adb` 在构建机回环地址启动临时 HTTP CONNECT 服务。`adb reverse` 分配设备端口，客体通过 umnetx 的 `10.0.2.3` TCP 映射访问 Android 回环地址。测试只为临时盘的验证命令设置 `HTTPS_PROXY` 和 `NO_PROXY`，Debian HTTPS 和 APT 保持直连。服务仅允许 `scripts/test-uml-docker-relay.py` 中列出的 Docker Hub 认证、仓库和镜像下载地址的 443 端口。Docker 继续验证服务端证书。测试结束后脚本移除本次映射，可用 `adb reverse --list` 复核。此选项不改变 APK 的默认网络行为或系统代理。

## 显示和硬件验证

两个内核无法直接共享 Wayland 套接字或 GPU 文件描述符。图形入口准备原有 TAWC 合成器，客体以普通用户 `desktop` 运行 X11 客户端。`DISPLAY=10.0.2.2:0` 经 `scripts/patch-umnetx.py` 的固定目标规则转到应用私有 Xwayland `share/xtmp/.X11-unix/X0`，不会在宿主监听 TCP 6000。TAWC 的原生窗口回调建立标签并负责输入、表面重绑及窗口关闭。Chromium 和 Electron 使用 `--in-process-gpu --disable-gpu` 进行软件合成，保留渲染进程沙箱。Chromium 使用 `--ipc-connection-timeout=300`，给慢速启动的子进程留出连接时间。应用不把 UML PID 当成 Android PID 保存快捷方式。

「Adreno GLES」是一个独立示例。客体收到请求后发起固定三色画面绘制，Android `GLSurfaceView` 创建 EGL 上下文并执行 GLES 2 绘制。只有厂商和渲染器包含 Qualcomm 和 Adreno、三色 `glReadPixels` 与 Android `PixelCopy` 均正确，界面才显示通过。关闭示例会将结果返回控制台。该路径只验证一次跨内核请求和宿主绘制，没有为任意客体 OpenGL 应用提供 GPU 驱动。

## 图形回归步骤

先通过程序坞启动 Chromium，等 Xwayland 就绪。在 UML 控制台生成一个本地网页，再在 Chromium 地址栏打开 `file:///tmp/uml-web.html`。输入 `beta42` 后检查页面标题从 `UMLWeb` 变成 `input-beta42`。随后打开 `https://example.com/`，检查标题、正文和背景是否一起变化。单看窗口出现或标题变化无法判断内容区是否完成绘制。

```sh
cat >/tmp/uml-web.html <<'HTML'
<!doctype html><title>UMLWeb</title><body style="background:#182330;color:white"><h1>Mobile Terminal</h1><input autofocus oninput="document.title='input-'+this.value">
HTML
chmod 644 /tmp/uml-web.html
```

在 Electron 示例中确认能看到版本、架构和中文输入提示，输入、清空后再次输入，核对文字确实发生变化。用 Mousepad 打开未保存的文件，确认关闭窗口时可以取消，再保存并关闭。独立 GLES 示例需要在 Adreno 真机上分别核对渲染器、GL 回读和表面回读。

## 构建和验证

见 [构建说明](../README.md)、[验收记录](verification.md) 与 [上游清单](../upstream/README.md)。主机交叉编译、QEMU 内运行实际 ARM64 UML 和 Android 真机结果分开记录。模拟显示使用独立的 Xvfb 代替 Android Xwayland，不能验证 Android 合成或 Adreno。
