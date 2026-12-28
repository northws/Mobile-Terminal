# 上游来源

完整提交号见 `revisions.env`。Android 应用的构建输出中包含上游清单和随包组件的许可证。构建过程将应用的 Rust 后端加入 Warp 的本地构建缓存，并从锁定提交读取 Bash 启动资源。

| 来源 | 使用范围 | 许可证 |
|---|---|---|
| [Warp](https://github.com/warpdotdev/warp) | `warp_terminal`、终端依赖和 Bash 资源 | AGPL-3.0，`warpui_core` 与 `warpui` 使用 MIT |
| [TAWC](https://github.com/wmww/tawc) | `tawcroot`、Wayland 合成器、输入法桥接、Android XWayland 构建 | TAWC 自有代码使用 MIT，原生依赖按上游 `deps/deps.list` 锁定 |
| [Winlator](https://github.com/brunodev85/winlator) 与 [winlator-app 运行时归档](https://github.com/brunodev85/winlator-app/tree/d8a1a25084afa1530e76cf2739b8aa730624b7f3/app/src/main/assets) | 独立的 Wine 根文件系统、补丁、Box64 和容器模板 | Winlator 项目采用 LGPL-2.1，运行时内各组件适用各自的许可证 |
| [zstd-jni 1.5.7-4](https://github.com/luben/zstd-jni) | Android 安装器解压 Winlator 的 Zstandard 数据流 | [上游许可](https://github.com/luben/zstd-jni/blob/master/LICENSE) |
| [KDE plasma-wayland-protocols v1.3.0](https://invent.kde.org/libraries/plasma-wayland-protocols/-/tree/0b07950714b3a36c9b9f71fc025fc7783e82926e) | `src/protocols/text-input-unstable-v2.xml`，以原文件和 SHA-256 固定 Qt 5 使用的 Wayland 协议 | MIT-CMU，随包附 `text-input-v2-LICENSE.txt` |
| [TAWC 的 libhybris 分支](https://github.com/wmww/libhybris) | ARM64 Debian EGL、GLES 和图形平台桥接，提交 `ac17d9e228788f7da745609b7a6362d6242bbd71` 由 TAWC 清单锁定 | 随包附上游 Apache、BSD、GPL、ISC、LGPL 和 MIT 许可证 |
| [Termux](https://github.com/termux/termux-app) | `terminal-emulator` 与 `TerminalRenderer` | Apache-2.0 |
| [Apache Commons Compress](https://commons.apache.org/proper/commons-compress/) | Debian 和 Wine 的 tar 归档读取 | Apache-2.0 |
| [Debian 镜像源码](https://github.com/debuerreotype/docker-debian-artifacts) | 首次安装所用 Debian 13 ARM64 基础文件 | Debian 各软件包的许可证见 guest 的 `/usr/share/doc` |
| [linux-um-arm64](https://github.com/zalexdev/linux-um-arm64) | beta 的 UML ARM64 内核，提交 `32e5e10b81d8882bdaf77b71e4106a941840c750`，合并上游 Docker 配置 | GPL-2.0-only，随包记录对应源提交 |
| [umnetx](https://github.com/AAQWQ11/umnetx) | beta 的 BESS 用户态网络桥，提交 `b8a0db56d827bd21f776cb5ef1835383bfcf1d9b` | GPL-2.0-or-later，本地补丁停用跟踪并将虚拟网关的显示连接转至私有 Unix 套接字 |
| [Wayland 1.23.1](https://deb.debian.org/debian/pool/main/w/wayland/wayland_1.23.1.orig.tar.gz) | `uml-gpu` 专用 `libwayland-client.so.0`，按 `wl_proxy_get_display` 选择窗口所属连接 | MIT，源码 SHA-256 见 `revisions.env`，客体附 `Wayland-COPYING` |
| [Waypipe 0.9.2](https://deb.debian.org/debian/pool/main/w/waypipe/waypipe_0.9.2.orig.tar.gz) | 在 UML 与 Android 之间转发 Wayland 协议及共享内存更新 | MIT，源码 SHA-256 见 `revisions.env`，APK 附 `waypipe-COPYING` |
| [Mesa Demos 8.5.0](https://deb.debian.org/debian/pool/main/m/mesa-demos/) | 为两个示例增加 X11 窗口关闭事件处理 | MIT，源码归档 SHA-256 见 `revisions.env`，客体随工具附 `mesa-demos-COPYING` |
| [Mesa 26.3.2](https://archive.mesa3d.org/mesa-26.3.2.tar.xz) | Android ARM64 Turnip KGSL，独立于客体 Mesa | SHA-256 见 `revisions.env`，APK 附 `mesa-26.3.2-license.rst` |
| [Mesa 22.3.6](https://deb.debian.org/debian/pool/main/m/mesa/) | 与客体 Mesa 版本匹配的 Xlib GLX、EGL/GLES 前端和 Gallium virpipe | MIT、SGI Free Software License B 等，随库附 `docs/license.rst`，源码归档 SHA-256 见 `revisions.env` |
| [virglrenderer 1.3.0](https://deb.debian.org/debian/pool/main/v/virglrenderer/) | UML 客体 GL 指令的 Android 端渲染器 | MIT，源码归档 SHA-256 见 `revisions.env`，随 APK 附 COPYING |
| [libepoxy 1.5.10](https://deb.debian.org/debian/pool/main/libe/libepoxy/) | 在 Android 上解析 EGL 和 GLES 入口 | MIT，源码归档 SHA-256 见 `revisions.env`，随 APK 附 COPYING |
| [linux-um-arm64 Debian Docker image](https://github.com/zalexdev/linux-um-arm64/releases/tag/prebuilt-20260816) | 离线 UML 初始磁盘，SHA-256 锁定在 `revisions.env` | Debian 与所含 Docker 软件包依各自上游许可证 |
| [Electron](https://github.com/electron/electron/releases/tag/v45.7.0) | ARM64 独立示例，发行包 SHA-256 见 `revisions.env` | MIT 及 `/opt/electron` 内第三方许可 |

`uml-debs.sha256` 记录从 Debian Bookworm 和 Bookworm Security 签名源取得的 ARM64 与架构无关的离线包。构建时按文件名逐项校验，只将清单中的包交给客体 APT。内核构建保留单个 stub 装载段，替换上游 `-n` 来满足 ELF 对齐要求。ARM64 模拟测试中 `io_uring_mmap` 出现错误页映射，beta 在两个页大小配置中关闭 `CONFIG_IO_URING`。测试范围见 [验收记录](../docs/verification.md)。

tawcroot 首次安装下载的 Debian 镜像必须与锁定的 SHA-256 一致。基础软件的安装通过 Debian 软件包管理器验证软件包签名。

Beta 的 Android ARM64 内核构建使用 NDK `29.0.14206865` 和 API 30。`scripts/build-uml` 从固定提交构建 UML 与 umnetx，检查 AArch64 ELF、静态链接及 16 KiB load segment 对齐，并验证 Docker 所需 Kconfig。构建过程保留实际 `.config`、源提交、工具链版本和构建日志。

- `uml-ram-backing.patch` 在 `uml-runtime-perf.patch` 后应用。Android 的普通文件后备在反复跨页写入时会引发回写和重复写缺页。补丁只替换 UML 主物理内存的后备，检查内存预算、共享可执行映射及 `MADV_REMOVE` 清零，保留文件回退。见[策略及复测](../docs/uml-memory.md)。
- `uml-ram-exec.patch` 接在 `uml-ram-backing.patch` 后，便于已有 11 个补丁的内核树增量升级。创建内存后备时显式请求 `MFD_EXEC`，只有参数不受支持时才按旧参数重试。权限拒绝沿用文件回退。
- `uml-worker-reprobe.patch` 接在 `uml-ram-exec.patch` 后。启用突发自旋的工作线程连续命中 2–7 次再失手时，休眠两轮后重新探测。连续命中至少 8 次时保留立即重试，冷启动、显式覆盖及撤销抑制期仍退避 16 轮。用 `scripts/test-uml-mapping-model.py` 从已打补丁的内核提取实际逻辑做两种页大小的回归。

- `tawc-text-input-v2.patch` 注册 v2 管理器，`scripts/text-input-v2.rs` 复用 TAWC 的 Android 输入法桥接。QtWayland 5.15.8 只绑定 v2。合成器按焦点和 surface 选择资源，v3 已启用时优先用 v3。`scripts/build-graphics` 校验协议原文并在锁定的 Cargo 依赖下编译。真机回归覆盖 Konsole、KDE 系统设置和 GTK Mousepad，见[验证记录](../docs/verification.md)。
- `mesa-demos-close.patch` 为单窗口客户端 `glxgears` 和 `es2gears_x11` 注册 X11 `WM_DELETE_WINDOW`，收到请求后分别走原有 EXIT 和 Esc 清理路径。原版退出时可能出现 XPutImage 对已销毁窗口返回 BadDrawable，或 EGL 循环留在后台。补丁只用于启动器的私有示例。回归时通过 TAWC 窗口菜单关闭，检查进程退出码和渲染器子进程。
- `mesa-virpipe-xlib.patch` 修复 Xlib 前端探测未知核心配置和提交交换缓冲时的两个崩溃。创建核心上下文前查询驱动支持的版本，Xlib 已经 flush 且未传入 pipe context 时跳过重复 flush。`scripts/build-uml-glx` 生成客体程序专用的 libGL 与独立 EGL 构建，交叉编译时使用 Debian 12 可用的 strtol 和 scanf 符号。使用未修改的 `glxinfo -B` 和 `glxgears` 验证。`XLIB_NO_SHM=true` 避免向 Android 传递客体的 SysV 共享内存 ID。
- `scripts/build-uml-gpu` 校验 Debian Bookworm `libva-dev` 2.17.0-1 ARM64 包，版本和 SHA-256 固定在 `revisions.env`。仅用头文件编译项目自己的 `uml_drv_video.so`，将上游 MIT 等许可原文 `usr/share/doc/libva-dev/copyright` 作为 `libva-COPYING` 装入工具包和 `/usr/local/lib/uml-va/`。未修改或捆绑 libva 运行库。FFmpeg、Piglit 和 CTS 仅作外部验证，详见[测试说明](../docs/uml-cts.md)。
- `uml-vgem-syncobj.patch` 在同一份 GPL-2.0-only UML 内核的 VGEM 驱动中启用 DRM syncobj 和时间线标志。`scripts/build-uml` 对 4 KiB 和 16 KiB 配置检查 DRM、VGEM、DMA、I/O 和 udmabuf。普通用户运行 `scripts/test-uml-drm.c` 检查同步文件与客体内 DMA-BUF 往返，见[驱动兼容性验证](../docs/uml-cts.md#桌面-opengl-和-gles)。Zink 来自已有 Debian `libgl1-mesa-dri`。Piglit、CTS、VS Code 仅用于测试，不随 APK 分发。
- `mesa-uml-present.patch` 在上一个 Mesa 补丁之后应用。给 Xlib 和私有 swrast loader 增加 XID 查询，补上无 DRI3 构建保护，让 ANGLE 在 Xwayland 选择 32 位 RGBA visual。通过 vtest 版本回显启用完整帧提交，保留局部更新与显式读回。`scripts/build-uml-glx` 分开构建静态 GLAPI 的 Xlib 和共享 GLAPI 的 EGL/GLES。用 `uml-gpu-bench`、WebGL 1/2 双帧和 Electron 合成状态复测。
- `tawc-resize-surface.patch` 在直显和输入法补丁之后应用。Android EGL 可能在首次交换后才返回新尺寸，合成器仅在新尺寸就绪时补画一次父层。稳定直显不额外交换，合成路径复用同一组窗口元素。用 `scripts/analyze-uml-resize.py --geometry` 检查最大化和还原后的静止画面。
- `tawc-uml-raster.patch` 最后应用。宿主注册时记录缓冲区比例，等主窗口提交首帧后再通知客户端切换，保留原始布局密度。直显把 acquire fence 交给 SurfaceFlinger，走 GLES 时再由合成器等待。验证时从锁定提交反复应用补丁，检查冷启动、清晰度切换、弹窗和内容层滚动。
- `mesa-uml-resize.patch` 在私有 Mesa Wayland、ANGLE 和 vtest 补丁后应用。swrast 没有普通 DRI2 的 flush 扩展，使用可选的 `UML_RESIZE` 接口通知 Gallium 重新校验绘制目标。尺寸改变时只撤销未提交的后缓冲预留，已提交的帧仍等待 Wayland 释放。测试覆盖 Chromium GPU 首次缩放及还原。
- `mesa-uml-wayland.patch` 扩展 vtest 与 EGL swrast 的完整帧提交，导出后更换渲染目标。`mesa-uml-angle.patch` 随后应用，在 GPU 浏览器进程内兼容 ANGLE 的平台选择，并为实际 `wl_egl_window` 建立独立事件队列。通过 EGL 色块、`chrome://gpu` 和 Electron 的 WebGL 1/2 验证。
- `virgl-uml-pool.patch` 在 `virgl-uml-scanout.patch` 后应用。VirGL 为 Wayland 导出 EGL 原生 fence，保留 AHB 与 EGLImage，等资源销毁和 TAWC 消费完成后再复用。`uml-send-frame.c` 让 VirGL 和 Vulkan 共用 Android 私有套接字。以 `--fuzz=0` 回放，在真机用 `uml-gpu-bench`、`uml-gpu-bench --turnip` 和 `uml-gpu-bench --vulkan` 检查直显、回退及后台重绑。Turnip 复用已锁定的驱动，不修改私有 gralloc 支持。
- `virgl-uml-scanout.patch` 把 VirGL 资源关联到一次性标识。`waypipe-uml-scanout.patch` 让两端识别 `scripts/uml-scanout.xml` 的无文件描述符请求。`tawc-uml-scanout.patch` 在合成器注册该协议，`scripts/uml-present.rs` 导入 AHB 并交给 Smithay。回归覆盖协议分片、`wl_buffer.release`、后台纹理回收与同机 `uml-gpu-bench`。
- `tawc-multiwindow.patch` 应用在 `tawc-uml-present.patch` 和 `tawc-uml-scanout.patch` 之后。原实现仅给焦点窗口发送帧回调，导致 Android 自由窗口模式下仍可见的失焦窗口停帧。补丁按 EGL 表面绑定状态发送回调，按窗口提交呈现反馈，缩放仅重配对应窗口。真机对照同一独立窗口前台、失焦和最大化后的 SurfaceFlinger 时间戳。
- `uml-hostfs-getdents.patch` 在 `uml-exchange-owner.patch` 之后应用。六核 ARM64 上反复列出交换目录可在 Bionic 的 `opendir` 或 `closedir` 返回时触发 UML 内核信号 4。改用目录 fd 和 `getdents64`，复用路径缓冲区，校验记录长度与终止符，只有 `dir_emit` 成功才推进目录偏移。4 KiB 和 16 KiB 内核编译通过。六核真机 250,000 次枚举和 `UmlSessionTest` 跨页长文件名比对通过。
- `uml-exchange-owner.patch` 仅为 `hostfs=<共享根>/exchange` 投影客体 UID/GID 1000，支持普通用户访问 Android 应用私有交换文件，控制目录不做映射。`UmlSessionTest` 同时检查文件往返和普通用户对控制目录的读权限。
- `virgl-uml-ahb.patch` 和 `tawc-uml-present.patch` 把 VirGL 显示纹理与 TAWC 的 EGLImage 导入器连接起来。用齿轮和浏览器核对颜色、方向、帧计数与窗口关闭。原 XCB 回退继续用 `scripts/test-uml-present.py` 验证。
- `virgl-uml-icd.patch` 在渲染器独立子进程中增加可选的 Vulkan 连接。`scripts/uml-vulkan/generate.py` 使用锁定的 Mesa 22.3.6 中的 Vulkan 注册表，生成匹配的客体与宿主实现。`uml-gpu-debs.sha256` 另锁定 Debian 加载器 `libvulkan1` 与 `vulkan-tools`。回归命令为 `bash scripts/test-uml-vulkan` 和 `bash scripts/test-device --uml --turnip`。
- `turnip-uml.patch` 用于 APK 私有的离屏 Turnip。移除对系统私有 gralloc HAL 的初始化，关闭对应 Android 缓冲区扩展，额外导出 ICD 查询函数。保留上游 KGSL 设备表和检测。构建脚本检查符号和动态依赖。本次核对了 [Mesa 发布维护者密钥](https://docs.mesa3d.org/download.html)，归档签名指纹为 `71C4 B756 20BC 7570 8B4B DB25 4C95 FAAB 3EB0 73EC`。
- `virgl-uml-present.patch` 在 `virgl-android.patch` 之后应用。`scripts/uml-x11-present.c` 在 vtest 当前上下文验证资源并使用 TAWC 编译的 XCB 向固定私有显示发送像素。`scripts/uml-vk-host.c` 仅在独立连接上运行固定的 Vulkan 计算验证。着色器由 NDK r29 的 `glslc` 从 `scripts/uml-vk.comp` 生成。用 `scripts/test-device --uml --vulkan` 验证实际计算和正常关机。
- `virgl-android.patch` 在无 GBM 的 Android NDK 环境中用 EGL 默认显示和 GLES 上下文，避免依赖系统私有头文件。vtest 固定使用数据流协议，渲染子进程跟随监听进程退出。Adreno 840 拒绝把单输出着色器广播到所有可能的颜色附件，报 `Output fsout_c1 location or component exceeds max allowed`。把当前颜色缓冲数加入着色器缓存键，只为绑定的附件生成广播声明和赋值，保留多目标能力。回归用 `scripts/uml-gpu-probe.c` 在两帧之间改变 uniform 并实际读取三角形和背景色。`uml-gpu-debs.sha256` 锁定 Debian Bookworm 的 socat、libwrap0、libgles2 和 Mesa 工具，包内许可证见 `/usr/share/doc`。
- `waypipe-android.patch` 允许 Android 直接使用 Bionic 的实时函数。Android 每个转发子进程在 `fork` 后设置 `PR_SET_PDEATHSIG` 并复核父 PID，监听器退出后一起回收。两端关闭 DMABUF、视频和可选压缩库。`scripts/test-uml-wayland.py` 通过 QEMU 用户态运行两份实际 ARM64 客体程序，使用模拟的客户端与合成器验证独立 FD、像素和释放事件。Android 侧另以原生程序实测。
- `scripts/umnetx-forward.inc` 替换 umnetx 入站 TCP 转发循环，保留原有命令行和 BESS 编码。原实现握手未完成就读取宿主数据，收到 ACK 后没有推进发送窗口，短写时又提前确认，导致长请求停顿或响应截断。补丁按窗口限制双向队列，重发未确认段，处理半关闭，最多保留 64 个连接。监听结果仅在 Android 私有缓存目录传递端口号。`scripts/test-umnetx.py` 检查端口冲突、零窗口、重复段、超过 64 KiB 的请求与响应和 FIN。
- `scripts/patch-umnetx.py` 把客体到 `10.0.2.2:4054` 的连接转到 Android 应用私有的 `UMNETX_SHELL_PATH`。附加 Bash 不占用控制台或宿主 TCP 端口。`scripts/test-umnetx.py` 验证这条路由、数据传输和半关闭，`scripts/test-uml-shell.py` 验证 PTY 协议分片与子进程回收。更新 umnetx 后必须重新编译，不能只替换 Debian 盘。
- `scripts/patch-umnetx.py` 将虚拟网关的 X11、VirGL 和 Waypipe 连接分别转至私有 Xwayland、渲染器和 Waypipe 套接字，关闭跟踪并支持指定日志路径。宿主读到 EOF 后，`poll` 会持续返回可读或 `POLLHUP`，即使 `events` 为 0 也可能唤醒。补丁移除已读到 EOF 或待发队列已满的连接的读轮询，待队列腾出空间后恢复读取，并停止无条件刷新半关闭连接的活动时间。`scripts/test-host` 在已有锁定源码缓存时运行 `scripts/test-umnetx.py`，经 BESS 向模拟显示服务建连，检查数据和 FIN 的交付以及半关闭后的 CPU 时间。
- `uml-arm64-user-pc.patch` 让 `KSTK_EIP` 读取客体用户寄存器中的 PC。原路径取自 UML 内核线程切换缓冲区的 x30，导致 `SIGSYS` 的 `si_call_addr` 与用户信号帧里的 PC 不一致。补丁保持 Chromium 沙箱开启。使用 `aarch64-linux-gnu-gcc -static -O2 scripts/test-uml-sigsys.c -o test-pc` 生成回归程序，放入客体交换目录并在客体内执行。它只在自身进程中拦截一次 `getppid`，预期输出 `SIGSYS user PC matches` 并返回 0。
- `tawc-debian-sudo.patch` 让 Debian 自带的 `/usr/bin/sudo` 在 tawcroot 中获得虚拟 root。执行时核对 ELF 的实际位置和 setuid 位，初始化辅助向量沿用虚拟用户 ID 并启用 glibc 的安全执行环境。Android 进程权限仍由应用 UID 决定。验证覆盖 `id -un`、`sudo -n id -u`、APT 和会话返回后的身份。
- `tawc-tabs.patch` 在锁定版合成器上添加按主窗口关闭的 JNI 入口，并将 Warp 独立主目录纳入桌面应用扫描。通过原生 ARM64 编译、两种协议的窗口启动以及取消关闭场景验收。
- `tawc-window-origin.patch` 将 Wayland 客户端凭据或 X11 窗口提供的 PID 随窗口元数据传给 Android。创建快捷方式时，应用用它查找 Debian 内的工作目录，供从 Bash 打开时使用。通过 ARM64 合成器构建及图形窗口启动验证。
- `tawc-libtool.patch` 适配新版 Libtool 移除的宏。Bionic 使用 ELF 的无前缀 C 符号。通过 XWayland 全量交叉编译验证。
- `tawc-libhybris.patch` 让 Debian 构建复用 XWayland 依赖中锁定的私有 Wayland EGL 头文件，并在头文件路径变动时刷新配置。通过 ARM64 交叉编译验证。
- `libhybris-chromium-egl.patch` 为 Chromium 的硬件探测和启动提供 Android 离屏 EGL 显示。ANGLE 会在缺少 DRM render node 时传入空的 GBM 设备句柄。补丁仅在 Chromium 启动器启用此适配时接受该请求，并通过 `eglGetProcAddress` 返回桥接库的扩展查询和签名匹配的 EXT 入口。
- `libhybris-chromium-x11-compositing.patch` 让 ANGLE 通过 libhybris 查询 X11 的 EGL visual。Chromium 硬件合成模式会选择与 XWayland 合成窗口匹配的 ARGB8888 visual。窗口桥接失败时返回 EGL 错误，让 Chromium 可以回退。通过 `chrome://gpu`、TAWC 标签的动态图像以及 WebGL 1 和 2 像素读回验证。[Chromium X11 visual 选择](https://chromium.googlesource.com/chromium/src/+/main/ui/gfx/x/visual_manager.cc)
- `libhybris-chromium-wayland-compositing.patch` 为 Chromium 进程内 GPU 打开原生 Wayland EGL 显示。ANGLE 将非空显示句柄标记为 GBM 时，应用显式启用的桥接会忽略该句柄，使用独立连接初始化 EGL，再通过原生窗口所属的 Wayland 连接提交缓冲区。通过 `chrome://gpu`、`android_wlegl` 缓冲区提交和 WebGL 1、2 像素读回验证。[Chromium Wayland EGL 输出](https://chromium.googlesource.com/chromium/src/+/main/ui/ozone/platform/wayland/gpu/wayland_surface_factory.cc)

## beta 的 Wine 版本与驱动切换

- `revisions.env` 记录归档路径、字节数、SHA-256 和源码提交。Android 下载与 `scripts/pack-wine --runner` 使用同一清单。下载 [Kron4ek Wine-Builds](https://github.com/Kron4ek/Wine-Builds/releases) 的 Wine 11.23 和 Wine-Proton 11.0-3 amd64-wow64、[GE-Proton 11-20](https://github.com/GloriousEggroll/proton-ge-custom/releases/tag/GE-Proton11-20) 和 [Proton-CachyOS 11.0 SLR](https://github.com/CachyOS/proton-cachyos/releases/tag/cachyos-11.0-20261204-slr) 的 x86_64 原始包。使用 [XZ for Java 1.10](https://tukaani.org/xz/java.html) 和 GZIPInputStream 流式解压。运行时归档不进入 APK。GE 和 CachyOS 只使用 `files/` 下的运行时。Proton 发行包内各组件分别适用自己的许可，转发归档时应保留许可和对应源码信息。
- `scripts/build-wine-runners` 校验 [Wine 11.23](https://dl.winehq.org/wine/source/11.x/wine-11.23.tar.xz)、[Valve Wine](https://github.com/ValveSoftware/wine/tree/957ac7cfa4f533fe995b3cccdddf9646b25f16f0) 和 [CachyOS Wine](https://github.com/CachyOS/wine-cachyos/tree/deb9b85fce70bf6198128499891cea28a2641978) 源码，构建版本对应的 Unix 模块，保留 `licenses/build11-LGPL`、`buildp-LGPL` 和 `buildc-LGPL`。分发这些修改过的 LGPL 模块时须一并提供对应源码与补丁或满足相应的源码提供义务。
- `wine11-box64-preload.patch` 仅将完整的 64 KiB 单元标为预留区，避免 Box64 页边界触发 Wine 11.23 断言。`wine11-x11-resize.patch` 和 `wine11-wayland-parent.patch` 按新版接口适配屏幕和从属窗口。Wine 11.23 与 Valve Wine 共用剪贴板补丁，Valve 的 Wayland 模块链接对应发行包的 ntdll 和 win32u。`wine-cachyos-epoll.patch` 使 wineserver 使用已有的 epoll_wait 路径，避开 Box64 上出错的 epoll_pwait2。
- `wine11-box64-vulkan.patch` 在 11.23 的 win32u 过滤 Box64 0.4.4 缺少封装的函数查询。真机在查询 `vkGetPhysicalDeviceCooperativeMatrixProperties2EXT` 时发生异常，导致 Explorer 和 DXVK 启动卡住。名单由 Wine 头文件 `USE_VK_FUNC` 与锁定的 Box64 二进制中的 Vulkan 名称差集确定。更新两端时需重新比对，复验 D3D11 读回和 D3D12 围栏。共享内存呈现沿用关闭 present_id 和 present_wait 的约束。
- `scripts/build-wine-turnip` 还构建 [Mesa 26.3.3](https://archive.mesa3d.org/mesa-26.3.3.tar.xz)，两个版本在独立目录中构建、按 ICD 清单选择，均应用 Adreno 840 清屏补丁。`mesa-wine-zink.patch` 在 Mesa 22.3.6 Xlib 目标链接 Zink 和 Freedreno。Zink 通过 Turnip 使用 KGSL，原生 Freedreno 需要可访问的 MSM DRM 节点，渲染结果映射后用 XPutImage 呈现。APK 保留两版 Mesa、Mesa Xlib 和 libdrm 许可。用 `scripts/pack-wine --drivers` 导出校验清单和共享库。自定义驱动只接受用户指定的摘要，按内容分目录并以只读方式挂载，需手动选用。验证边界见[真机记录](../docs/verification.md)。

## beta 的 Wine4Office 插件与 Bottles 选项

- 2.0.7 和 2.0.8 继续使用下方锁定的 Wine4Office 11.14。`wine4office-swapchain.patch` 参考 Wine 11.23 的 `dlls/wined3d/swapchain.c`，在 Vulkan 表面失效、重建失败时清理旧句柄和数组，避免重复释放或访问未创建的交换链。保留 Wine4Office 的窗口大小和透明度处理。`wine4office-popup.patch` 为 `user32.dll` 补上 `CalculatePopupWindowPosition`，用显示器或工作区边界、对齐标志和排除矩形确定弹窗位置，解决 Word 登录时的延迟加载异常 `0xc06d007f`。2.0.8 在同一补丁中为 Word、Excel 和 PowerPoint 主窗口重新启用或激活时安排异步重绘，清除关闭登录对话框后残留的黑块。只处理 `OpusApp`、`XLMAIN` 和 `PPTFrameClass`，保留窗口过程返回的错误码。`wine4office-locale.patch` 调整 `kernelbase.dll` 的 `LCMapStringEx`。普通大小写转换沿用默认字符表，只验证区域名称，避免 App-V 在打开 `Sorting\Ids` 注册表项时递归调用 `_towlower_l`。语言相关的大小写规则和排序键仍查找对应的排序表。三个补丁与 `wine4office-d2d-effects.patch` 共同决定构建缓存目录。只更新专用运行时的 x86_64 模块，保留已有前缀自定义 DLL。构建和分发遵守下方 LGPL 要求。
- 只读映射 Android 系统根证书目录到 Wine4Office 的 `/etc/security/cacerts`，优先使用 Conscrypt APEX。仅在原有 DLL 存在且缺少映射时，按 `windows.security.authentication.onlineid/classes.idl` 补注册两个 Web.Core 工厂。没有更改 Microsoft 许可、登录实现或证书校验。设备探针检查根证书枚举、弹窗位置、D 盘覆盖保存和内置 DLL，详见[验证记录](../docs/verification.md)。

- 2.0.6 保留 11.14 的 Wine 加载器、Unix 模块和图形适配。从 [Wine4Office 0.2.2-beta.2 发布包](https://github.com/ttv20/wine4office/releases/tag/0.2.2-beta.2) 取未改动的 x86_64 `wintrust.dll` 和 `crypt32.dll`，修复 Microsoft 365 Current `16.0.20729.20116` 的 ClickToRunSvc 访问异常。对应[源码提交](https://github.com/ttv20/wine4office/tree/a8ca0f9e2bc17a9e504d27403b04007433bc349d) 为 LGPL-2.1-or-later。`WINE4OFFICE_C2R_*` 锁定版本、提交和归档及许可证的 SHA-256。`wine-tools.tar` 携带 `licenses/Wine4Office-C2R-LICENSE`，LGPL 正文与 11.14 相同。分发须履行对应源码提供义务。两个 PE 模块仅用于专用 Wine4Office 运行时，已有前缀里的文件保留。未引入 11.17 的许可组件。通过 `scripts/verify-uml-apk.py` 检查归档内容，设备用例核对内置文件、运行时和新前缀。完整安装、启动及 LTSC 限制见[验证记录](../docs/verification.md)。

- 2.0.3 的 `scripts/build-wine-runners` 校验 `WINE4OFFICE_SOURCE_SHA256`，在 11.14 源码上应用 `wine4office-d2d-effects.patch`，仅编译 x86_64 的 `d2d1.dll`。3D Transform 的属性定义参考上方锁定的 Wine 11.23。补丁处理平面仿射变换、Atlas 的原点偏移及 Tile 的首块回放，未实现透视变换、图集边缘填充和无限平铺。Word 首次设置请求这些效果，缺少时许可页会空白。Wine 优先从运行时加载内置模块，所以应用只原子替换专用运行时的 `lib/wine/x86_64-windows/d2d1.dll`，保留已有容器中的 DLL。许可证随 `wine-tools.tar` 存放在 `licenses/Wine4Office-LGPL` 和 `licenses/Wine4Office-LICENSE`。分发修改后的模块时须满足对应源码提供义务。执行 `bash scripts/test-device --wine --office` 验证加载器实际返回的效果属性，完整应用的测试结果见[验证记录](../docs/verification.md)。

- [Wine4Office 源码](https://github.com/ttv20/wine4office/tree/5e763e7f23ff2596292a0b0de64416b93411bd9a) 采用 LGPL-2.1-or-later。使用 [0.1.11 RC2 官方归档](https://github.com/ttv20/wine4office/releases/tag/wine4office-v0.1.11-rc.2) 中的 Wine 11.14 x86_64 WoW64 构建。`revisions.env` 锁定源码提交、发布标签、文件名、字节数和 SHA-256。APK 不包含该归档、Linux 桌面管理器或任何 Microsoft Office 文件。重新分发插件时需保留许可和版权声明并履行对应源码提供义务。
- Android 检查归档和版本，解压后单独存放，用 tawcroot 把专用运行时只读挂载到新容器的 `/opt/wine`。Box64 和根文件系统仍来自 Winlator。预置前缀关闭了 wineboot 更新，初始化时须同步两套 PE 模块和 WinSxS 中的 common-controls v6。旧 DLL 会使 Wine 11.14 属性页静默退出。专用前缀注册 Mono 10.1.0 共享路径，禁用 XVidMode，保留上游 X11 驱动，避免混用 Wine 10.10 的 Wayland 和 GPU 模块。测试范围见 [验证记录](../docs/verification.md)。
- `scripts/build-wine-turnip` 复用 `revisions.env` 锁定的 Mesa 22.3.6 源码和 SHA-256，另行构建 Xlib GLX 与 Gallium softpipe，随 `wine-tools.tar` 保留 `licenses/Mesa-Xlib`。Winlator 根文件系统内的 `libGL` 链接不能满足 Click-to-Run 的要求，根窗口独立的 XWayland 也没有可用的服务端 GLX。部署时固定加载内置 softpipe。普通容器也可在图形设置中选择 Mesa Xlib。
- `scripts/wine-pe.c` 的 Office 版本针对 Box64 下 App-V 加载 PE 文件的写入请求。在 `mprotect` 请求读、写、执行权限且内核返回 `EACCES` 时，用读写权限重试。x86 指令由 Box64 翻译，无需为这些页授予执行权限。仅部署期间参考 [Wine4Office 管理器](https://github.com/ttv20/wine4office/blob/5e763e7f23ff2596292a0b0de64416b93411bd9a/tools/wine4office-manager/wine4office_backend.py) 的 CLR 和 MSHTML 设置，日常启动保留 Mono。安装调用用户提供的 [Office 部署工具](https://learn.microsoft.com/zh-cn/microsoft-365-apps/deploy/office-deployment-tool-configuration-options)，使用本地安装源和临时配置，不打包 Microsoft 程序和数据。
- [Bottles 容器详情、版本管理及任务管理器](https://github.com/bottlesdevs/Bottles/tree/07d6ff5360d7c2ca075e9929e0d8e44c4558ea65/bottles/frontend/views) 仅作交互参考。Android 端自行实现四个 Compose 入口及本地完整快照，未引入 GTK、Python 代码或 Bottles 的快照格式。

## beta 的 Wine 扩展

- [Winetricks 固定配方](https://github.com/Winetricks/winetricks/blob/cee3f9a8dccb085f0a432dfa27fc5a20064f2700/src/winetricks) 使用 LGPL-2.1-or-later。Winlator 根文件系统没有运行完整脚本的工具链。`scripts/build-wine-addons` 校验提交和文件哈希后只读取 `cjkfonts` 的 `fakechinese`、`fakejapanese`、`fakekorean`、`unifont` 四项依赖，生成 65 条映射。Android 将缺少的映射写入每个停止的前缀，保留用户原值。思源黑体 2.004R 采用 SIL OFL，GNU Unifont 13.0.06 使用带字体例外的 GPL。另三款字体取自 Debian 13，保留各包的 copyright 文件。
- Wine 10.10 的 `mscoree` 和 `mshtml` 检测 [Wine Mono 10.1.0](https://dl.winehq.org/wine/wine-mono/10.1.0/) 和 [Wine Gecko 2.47.4](https://dl.winehq.org/wine/wine-gecko/2.47.4/)。Android 验证 APK 中共享包的长度与 SHA-256，用临时目录切换至 `/usr/share/wine`，由 Wine 自动发现双架构运行库。共享字体链接到 Wine 数据目录。许可与源码见 [wine-addons.txt](wine-addons.txt) 及 APK 内的 `assets/generated/winetricks/`。公开分发前须逐项核对许可证、署名和对应源码提供义务。
- 其他运行库来自 [Winlator 11.3 的 wincomponents](https://github.com/brunodev85/winlator-app/tree/d8a1a25084afa1530e76cf2739b8aa730624b7f3/app/src/main/assets/wincomponents)。按 `revisions.env` 的文件名、长度及哈希下载或离线导入，按容器解包至系统目录和 WinSxS，并在下次启动时为对应 DLL 加入 `native,builtin` 加载顺序。第三方 Windows 二进制适用各自条款，APK 不包含这九个归档。离线包仅供有权使用这些组件的用户本地生成。设备测试用独立前缀验证回滚、注册表、GDI、MSHTML、Mono 和 VC100。

## beta 的 Winlator 运行时与窗口归属

`revisions.env` 的 `WINLATOR_REV` 固定 Winlator 11.3 对应的 winlator-app 提交，另按路径、字节数和 SHA-256 锁定 `rootfs.tzst`、`rootfs_patches.tzst`、`box64/box64-0.4.4.tzst` 和 `container_pattern.tzst`。在线安装与 `scripts/pack-wine` 生成的离线包使用同一清单。Android 端校验各归档，在暂存目录解包并探测 Wine 10.10 版本，通过后才启用。对外分发离线包前须逐项核对 Wine、Box64、字体、7-Zip 等组件的再分发条款、许可文本及对应源码要求。

- `scripts/wine-pe.c` 只在 ARM64 glibc 客体中为 Box64 预加载。若内核以 `EACCES` 拒绝把页面设为可读可执行，兼容库以只读权限重试，供 Box64 读取模拟的 x86 代码。用 `wine --version` 和 `cmd /c ver` 检查启动。
- `WineRuntime` 通过 `explorer.exe /desktop` 启动图形程序，不指定虚拟桌面尺寸。这样能保持容器的桌面进程和指针裁剪窗口，避免同一前缀的后续启动令首个窗口消失。容器无窗口后，用 `wineboot.exe -e -s` 请求正常结束会话。
- 在 tawcroot 绑定的用户目录中，内核直接解析 `dosdevices` 链接。使用相对路径把 D 盘指向共享交换目录，把 Z 盘指向版本化运行时，避免把客体绝对路径解析到 Android 文件系统。用带空格文件名的 EXE 和记事本保存测试检查路径。
- `tawc-wine-xres.patch` 启用 XRes，从 XWayland 查询本地客户端的 Unix PID，避免不同 Wine 容器上报相同的 Windows PID 时把窗口分错容器。查询失败时沿用窗口上报的 PID。更新此补丁后用 `bash scripts/build-graphics` 同时重建合成器和 XWayland，再用 `bash scripts/test-device --wine` 回归同名窗口的归属与关闭。

### Wine 窗口缩放与兼容性

- `SMITHAY_REV` 与 TAWC 的 `deps/deps.list` 对齐。`smithay-wm-state.patch` 在映射受管理的 X11 窗口时按 ICCCM 写入 `WM_STATE`，撤销映射时删除。未确认时 Wine 10.10 会一直等待映射序列号，忽略后续尺寸变化。
- `tawc-wine-resize.patch` 依赖 `tawc-wine-xres.patch` 和此前的窗口补丁。JNI 注册及调整表面时传递独立缩放系数，0 沿用系统密度。合成器用同一比例配置主窗口、绘制和反算指针与触摸坐标，并确认 X11 最大化及全屏状态。共享内存格式没有 alpha 通道时，着色器强制不透明，避免原生 Wayland 的黑色被合成背景替代。修改后需同步重建合成器和 APK。
- `wine-x11-resize.patch` 针对多个 Android 窗口共享一个 XWayland 输出。Wine 会按缓存的虚拟屏幕裁剪 GDI 表面并限制拖动范围。仅在设置 `WINE_TAWC_MAX_EDGE` 时使用设备长边（限制在 1024 到 8192 像素）作为两轴范围，避免聚焦小窗后大窗出现黑边。实际每个主窗口仍由 TAWC 配置。此模式不枚举 XRandR 模式，独占全屏兼容性待验。使用 `scripts/test-device --wine --resize` 和 `--wayland-resize` 同时检查尺寸、像素和点击，另用 `--mixed` 回归弹窗和多容器。
- Box64 预设参考 [Winlator 的 Box64PresetManager](https://github.com/brunodev85/winlator-app/blob/d8a1a25084afa1530e76cf2739b8aa730624b7f3/app/src/main/java/com/winlator/box64/Box64PresetManager.java)。服务专用 rc 文件使用 [Box64 0.4.4 参数默认值](https://github.com/ptitSeb/box64/blob/v0.4.4/src/include/env.h)，避免应用的翻译策略阻塞 Wine 服务启动。升级时应复核默认值、Box64 对可执行文件名的匹配和各预设的启动测试。

### Wine 双后端、GPU 和输入桥

- `WINE_VERSION` 和 `WINE_SOURCE_SHA256` 锁定 [Wine 10.10 源码](https://dl.winehq.org/wine/source/10.x/wine-10.10.tar.xz)。用同版本构建 32 / 64 位 `winewayland.drv`、x86_64 Unix 侧的 `winex11.so`、`winewayland.so` 与 `winevulkan.so`。升级 Winlator 时要复核 Wine Unix ABI、Box64 包装函数及两个后端的测试。Wine 采用 LGPL-2.1-or-later。
- `wine-wayland-clipboard.patch` 避免注册 Box64 0.4.4 无法转发的 `zwlr_data_control_manager_v1` 监听器，保留核心 `wl_data_device`。原生路径的剪贴板行为受合成器焦点限制。`wine-wayland-parent.patch` 在首次提交前按 `GW_OWNER` 设置 xdg_toplevel 父窗口，让保存提示随主标签显示。用 `scripts/test-device --wine --wayland` 和 `--mixed` 检查多容器、窗口归属、保存提示和中文输入。
- `scripts/build-wine-turnip` 从锁定的 [Mesa 26.3.2](https://archive.mesa3d.org/mesa-26.3.2.tar.xz) 交叉编译 glibc ARM64 Turnip，启用 KGSL、X11 和 Wayland。构建时校验 `wayland-protocols 1.49`。Winlator 的加载器缺少 Wayland 呈现函数，故使用构建机 ARM64 版 `libvulkan1`，打包前检查 Wayland 和 XCB 符号。预览包使用 Debian 13 的 1.4.309.0-1。Wine 工具归档的 `licenses/` 包含 Wine、Mesa 和所带 Debian 动态库的许可文本。
- `mesa-wine-a840-clear.patch` 仅应用于 Wine 专用 Mesa 源码树，对 Adreno 840 的两个芯片 ID 关闭 `has_generic_clear`，改走 Turnip 的 CP blit 清屏路径。此前 DXVK 交替清空 RGBA8 纹理并复制到暂存资源时会偶发读到旧颜色。两种架构和两个窗口后端都用 2,048 次 D3D11 读回回归。更新 Mesa 时先复测上游默认行为。此补丁不改变 UML 的驱动。
- `WINLATOR_DXVK` 和 `WINLATOR_VKD3D` 锁定同一 Winlator 提交下的 DXVK 2.4.1（zlib）与 VKD3D-Proton 2.14.1（LGPL-2.1 系列），独立导入。TAWC 使用共享内存输出，缺少 DRM 呈现完成事件。`wine-vulkan-present.patch` 隐藏 present ID 和 present wait 扩展，避免 DXVK 等待无法收到的通知。X11 路径强制即时呈现。用 `scripts/test-device --wine --gpu` 和 `--wayland-gpu` 对比 D3D11 连续帧、D3D12 队列及 DLL 恢复。分发前需核对依赖组件及对应源码义务。
- `scripts/wine-ime.c` 通过私有管道接收 XWayland 侧提交的 UTF-16LE 文本，不借用剪贴板。原生路径使用 text-input-v3。`scripts/wine-xinput.c` 读取每个容器独立的 20 字节映射文件，只提供一个手柄槽。`WineAudio` 在每个容器的 `/tmp/a` 提供 Winlator ALSA 插件使用的本地流套接字，使用 Android AudioTrack 输出。组件测试使用合成手柄事件和静音 PCM。

## beta 的 UML 多核补丁，2026-12-19

`uml-parallel-stub.patch` 在 `revisions.env` 锁定的 linux-um-arm64 `32e5e10b81d8882bdaf77b71e4106a941840c750` 上、既有六份 UML 补丁之后应用。内核和 `stub_exe` 共同修改了私有启动协议，两套页大小分别配对打包，留在原内核 GPL-2.0-only 代码树。`parallel_stub=1` 仅在 2–8 核 ARM64 SECCOMP 模式下按需升级共享地址空间，默认关闭。回收路径命中待销毁 stub 后不再重复扫描活动地址空间。

设计借鉴 [gVisor systrap](https://github.com/google/gvisor/tree/9a0f24d632d086609f83fa4dd4080c4dcad678e8/pkg/sentry/platform/systrap) 的执行线程与控制线程分工，没有复制其代码或增加运行时依赖。升级上游时重点核对 `stub_data`、ARM64 信号帧、过滤器公共前缀、页表锁、`flush_tlb_*`、vCPU 中断与 SIGCHLD 回收，再跑[同进程并行与异常路径测试](../docs/uml-parallel.md#复现)。

## beta 的视频与呈现补丁，2026-12-18

`chromium-uml-video-preroll.patch` 限定在专用浏览器启用 `UML_VIDEO_PREROLL=1` 时生效。对使用硬件 ABGR SharedImage、平均帧间隔不超过 20 ms 的点播流，首次启动时至少准备六帧。保留低延迟模式、显式延迟提示和欠载后的原有策略。用 `scripts/build-uml-chromium` 重编，源文件缓存键包含补丁摘要。用 `UML_VIDEO_PREROLL=0` 对照测试，保留原始帧丢弃算法和浏览器计数器。

`chromium-uml-shared-image.patch` 和 `scripts/uml_video_decoder.h` 让已获消费者释放确认的纹理在同一视频流内复用。ANGLE 缓存 Mesa 导入入口。解码器合并发送并按 GPU 序列交付最多四个在途请求。收到 UMV1 令牌后即可投递，解码完成回调和重置也使用同一队列。对于 Chromium 识别为低延迟的分片 H.264，只允许模式 6，保留低延迟缓冲策略。失效的上下文、未验证的同步令牌和尺寸不符的图像不能复用。视频纹理通过 SharedImage 保留原始 AHB 与 EGLImage，独立于按显示释放信号回收的窗口池。

`mesa-uml-video.patch` 与 `scripts/uml-video-render.c` 保留 7 字命令的状态回复。新客体以资源 0 和标记 `0x554d4131` 探测一次，收到相同标记后才可在原有序 vtest 连接发送带该尾字的 8 字命令。独立渲染进程先发布 GPU 栅栏再处理后续采样，导入失败时立即终止该进程。`UML_VIDEO_ASYNC=0` 可关闭探测。运行 `bash scripts/test-uml-video-sync` 检查协商、消息长度、错误退出和跨上下文等待。

Android 私有扫描输出协议把尺寸、令牌、64 位缓冲区标识和可选文件描述符合并到一次 36 字节 `sendmsg`，首次 AHB 句柄另传。必须配套构建 `uml-send-frame.c` 和 `uml-present.rs`。客体 `uml_scanout_v1` 接口保持不变。Vulkan ICD 继续保留每条命令的回复语义，合并已预读的连续空回复。主机和设备结果见[验证记录](../docs/verification.md)。

`chromium-uml-video-trace.patch` 为 ARM64 客体 Chromium 156.0.8078.149 增加逐帧跟踪，用来区分 GPU 任务排队、导入以及 Viz 提交后的延迟。仅在 `UML_VIDEO_TRACE=1` 时记录元数据。计时从客体收到 PTS 和 16 字节 UMV1 令牌后投递任务开始，关联 Viz 提交和 Chromium 呈现反馈，未包含 Android 解码器输出和物理面板时间。串行对照 `UML_VIDEO_SERIAL_IMPORT=1` 和每轮任务数受限的 `UML_VIDEO_BOUNDED_IMPORT=1` 默认关闭。详见[运行方法](../docs/uml-chromium.md#gpu-trace-分析)与[验证记录](../docs/verification.md)。
