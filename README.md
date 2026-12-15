# Mobile Terminal

Mobile Terminal 是一款 Android 原生终端。它在手机本地运行 Debian Bash，从 Warp 上游获取命令块边界，并使用 Termux 提供的 VT 终端渲染全屏程序。

## beta · 双环境

此分支基于 v0.2.15，调试包 `dev.warpterminal.mobile.beta` 可与正式版并存。首次启动选择环境，之后在「设置 → Linux 环境」切换。两份 Debian 独立保存，正式版的数据也保留在正式版应用内。

- **tawcroot** 支持 ARM64 Android 10 以上，沿用 Debian 13、多标签、Warp 命令块和原有图形路径。
- **UML** 需要 ARM64 Android 11 以上和 4 或 16 KiB 系统页。离线安装前请另留至少 3 GiB 可用空间。默认使用 2 GiB 内存、16 GiB 稀疏磁盘。支持 1、2、4 GiB 内存预设，关机后可调。已有磁盘不会因更新 APK 被替换。
- UML 以一个可隐藏、重连的 Bash 控制台运行。程序坞提供 Docker、Mousepad、Chromium、Electron 和独立 Adreno GLES 示例。文件通过系统选择器导入 `/host/Downloads`，从 `/host` 导出。点击 Docker 可按需启动服务，在控制台用 `mobile-terminal-verify` 验证联网和容器。关闭窗口会保留客体。允许通知后可由前台通知正常关机，也可以在设置中关机或输入 `exit`。

**0.3.0-beta6 新装 UML 默认使用原生 Wayland。** 在程序坞打开 Mousepad、Chromium 或 Electron，客体通过 Waypipe 直接连接 Android 内的 TAWC 合成器。原生模式关闭 Xwayland 和 X11 转发。首次打开图形程序后，当前会话还可在控制台使用 `uml-wayland 程序名`。请只运行可信程序。现阶段客体使用软件绘制，经 `wl_shm` 同步像素，尚无原生 Wayland 的 GPU 零拷贝显示。

**切换显示模式。** 正常关闭 UML 后，在「设置 → 硬件加速」选择「原生 Wayland」或「X11 兼容」。已有磁盘保留 X11，使用原生模式前请[离线升级](docs/uml-runtime.md#旧盘启用原生-wayland)。

**X11 兼容模式保留 xeyes、VirGL、AHardwareBuffer 直显和实验性 Vulkan ICD。** 点击「Chromium GPU」或「Electron GPU」可直接打开本地 WebGL 1/2 示例。普通入口保留软件合成。点击「VirGL 加速」会检测 Adreno 并启动齿轮。在控制台用 `uml-gpu --check` 检查驱动，用 `uml-gpu 程序名` 启动其他 GLX 或 EGL/GLES 应用。请仅在可信客体中启用。已有 Beta1 至 Beta3 磁盘请先[离线更新工具](docs/uml-runtime.md#旧磁盘安装)，再使用 `uml-gpu --chromium` 和 `uml-gpu --electron`。

符合条件的完整帧由 VirGL 写入 Android 硬件缓冲区，TAWC 直接采样，无需 CPU 读回整帧。在「设置 → 硬件加速」查看最近的 AHB 和 XCB 计数。窗口不匹配时自动回退。`uml-gpu-bench` 对照客体回传与宿主呈现的传输量和提交速度。

**Vulkan 仅供可信客体使用，默认关闭。** UML 关机后，在「设置 → 硬件加速」选择「X11 兼容」并打开「客体 Vulkan ICD」。点击「VirGL 加速」并关闭齿轮窗口，再到控制台运行下列命令。已有 Beta4 盘需在打开 ICD 后[升级工具](docs/uml-runtime.md#旧磁盘安装)。

```sh
uml-gpu --vulkan vulkaninfo --summary
uml-gpu --vulkan uml-vk-dispatch
uml-gpu --turnip uml-vk-dispatch
```

`--vulkan` 选择 Android 系统驱动，`--turnip` 选择 APK 中的 Mesa Turnip KGSL。两者均通过 Debian Vulkan 加载器接受客体着色器，当前限于 Vulkan 1.0 核心调用的实验性子集，支持计算和离屏绘制。暂不提供 Vulkan 窗口、交换链和扩展。Chromium 和 Electron 继续用 ANGLE GLES。详见[接口与限制](docs/uml-runtime.md#vulkan-和-turnip-的范围)。

此前在荣耀 MagicPad3 Pro 13.3（Android 17，Adreno 840，4 KiB 页）实测 X11 兼容路径，926×650 齿轮窗口的 `vec0` 双向字节数在 GLX、GLES 下分别减少 99.06% 和 99.56%。Chromium 156 与 Electron 45.7.0 的 WebGL 1/2 双帧读回、窗口合成和光栅化通过。Docker 通过临时 ADB 转发拉取并运行 `hello-world`。其他设备和 16 KiB 页仍待验证。

当前版本和验证边界见 [UML 实现](docs/uml-runtime.md) 和 [测试记录](docs/verification.md)。下方正式版下载链接指向稳定版，不包含本分支的 UML 功能。

## 正式版与 tawcroot 使用

[GitHub 正式版下载](https://github.com/northws/Mobile-Terminal/releases/latest)提供 ARM64 调试 APK 和 SHA-256 校验文件，适用于 Android 10 及以上设备。已有同签名版本可覆盖安装以保留 Debian 和主目录。首次安装 Debian 需要联网及至少 600 MB 可用空间。应用会校验镜像，安装 `vim`、`less` 和 `sudo`，并检查终端。

### v0.2.15 程序坞与会话

- 完成初始化后进入程序坞。搜索框支持中英文名称。点图标启动 Bash、OpenCode 终端版、Vim 或已安装的 Linux 图形应用。「自定义命令」可输入其他终端程序及参数。
- 底部会话栏用于切换标签和唤起独立窗口。点 **＋** 直接打开程序坞，按系统返回键可回到之前的会话。最后一个标签关闭后自动回到程序坞。
- **Bash** 以普通用户 `Debian` 进入 `/home/Debian`。旧路径 `/home/warp` 指向同一份文件。用 `sudo apt install 软件包名` 安装软件。sudo 使用 tawcroot 的虚拟 root，实际文件访问受 Android 应用权限限制。
- **OpenCode 终端版** 优先运行 PATH 中的 `opencode`，其次尝试桌面版附带的 `/opt/OpenCode/resources/opencode-cli`。**OpenCode Desktop** 打开图形客户端。
- 从 Bash 运行进入备用屏幕的程序时，应用会另开标签。临时关闭此标签后，点原 Bash 的「打开终端应用」可继续操作。程序退出后，原 Bash 显示退出状态。
- 在 **Bash 命令** 输入框中输入命令并点「运行」。APT 等待确认时，在「进程输入」中输入回复再点「发送」。留空发送等同按回车。回看命令块时会暂停跟随输出，点「回到最新」恢复。
- 终端页右上角 **⋯ → 当前标签全屏** 隐藏系统栏、标题栏和会话栏。点「退出全屏」或使用系统返回还原布局。**文件** 可以导入到 `~/Downloads` 或将主目录文件导出到系统文件选择器指定的位置。

### 窗口与快捷方式

- 图形程序铺满内容区。点右下角 **⋯** 可显示软键盘、打开程序坞、切换会话、创建桌面快捷方式、移入独立窗口或关闭应用。关闭时会先请求 Linux 程序退出，编辑器可提示保存或取消。
- 拖动悬浮按钮后松手可吸附到左右边缘。选「隐藏悬浮按钮」后，点边缘细条恢复。每个图形窗口独立记住位置。如果 PC 模式浮动键盘遮住按钮，先收起键盘再拖动按钮。
- 单指轻点或拖动可操作应用。双指左右或上下滑动可滚动，双指轻点或单指长按相当于鼠标右键。
- 终端使用右上角 **⋯ → 在独立窗口打开**。在 Android 系统窗口控件中选择分屏、小窗或 PC 桌面布局。独立窗口从悬浮菜单或终端的「窗口」菜单选「收回到主界面」。关闭系统窗口也会将运行中的会话收回主界面。
- 在窗口菜单选 **创建桌面快捷方式** 并在系统桌面确认。原会话仍在时会打开同一窗口。会话结束后可在原目录打开 Bash，或重新启动对应程序。图形应用优先使用 Debian 图标。

### 设置与兼容启动

- **外观** 提供薄荷、海蓝、纸白配色和三档终端字号。玻璃透明度可在 0% 到 80% 之间实时调整，默认 35%。外观同步到已打开的窗口。
- **Linux 环境** 可查看安装状态、补装 sudo 或联网安装 Mousepad、xeyes 和中文字体。安装后也可以从 Bash 执行 `mousepad`、`xeyes` 或 `xeyes &`。
- **硬件加速** 默认自动检测 Wayland、X11 和 Chromium，显示实际渲染器或回退原因。安装图形依赖后可点「重新检测」。全局「强制软件渲染」优先于应用偏好，渲染设置对新进程生效。
- **Chromium** 默认依次尝试通过检测的原生 Wayland 硬件合成、XWayland 硬件合成、保留 WebGL 加速的软件合成。也可选择完全软件渲染。只有 WebGL 2 通过时提供单独选项。切换前先关闭已有浏览器窗口。用 `chrome://gpu` 查看合成状态，用 `file:///usr/lib/hybris/webgl.html` 验证像素读回。
- **Electron 应用** 使用 Wayland 软件渲染。Chromium 和 Electron 兼容启动均会关闭相应的应用沙箱，请只打开可信内容。首次确认时可勾选「记住此应用的选择」，程序坞和桌面快捷方式共用该偏好。可在对应设置页单独「恢复启动询问」。启动入口变化后会重新确认。
- 对自定义 Electron 启动脚本，可在 `.desktop` 文件的 `[Desktop Entry]` 段添加 `X-Mobile-Terminal-Electron=true`。脚本需要将收到的参数传给 Electron。
- 新建 Bash 会继承检测通过的 Wayland EGL/GLES 环境。X11 加速可用时，可运行 `/usr/lib/hybris/warp-x11-egl 程序名`。如果 Wayland 加速也已启用，可用 `HYBRIS_EGLPLATFORM=x11 程序名`。

## Linux 构建

构建主机采用 Linux x86_64。Windows 可使用 WSL2。Debian 13 主机所需的原生包和 ARM64 库如下。

```sh
sudo dpkg --add-architecture arm64
sudo apt-get update
sudo apt-get install git curl unzip file make build-essential pkg-config python3 \
    openjdk-21-jdk-headless g++-aarch64-linux-gnu libc6-dev-arm64-cross \
    libfontconfig-dev libfontconfig-dev:arm64 libssl-dev libssl-dev:arm64 \
    meson ninja-build autoconf automake libtool libtool-bin bison flex gperf \
    gettext libexpat1-dev libxml2-dev xsltproc xz-utils patch python3-mako \
    libx11-xcb-dev:arm64 libxcb-dri2-0-dev:arm64 libxcb-xfixes0-dev:arm64 \
    libxext-dev:arm64 libxcb-randr0-dev:arm64 libdrm-dev:arm64 libexpat1-dev:arm64 zlib1g-dev:arm64 \
    patchelf libvulkan-dev libwayland-dev libwayland-bin wayland-protocols \
    xvfb libx11-xcb-dev libgl-dev:arm64 libegl-dev:arm64 libgles-dev:arm64 libwayland-dev:arm64 libx11-dev:arm64
```

通过 rustup 安装 Rust 1.94.0 及 `aarch64-unknown-linux-gnu`、`aarch64-linux-android` 目标。通过 Android SDK Manager 安装 `platforms;android-36`、`build-tools;36.0.0`、`ndk;27.2.12479018` 和 `platform-tools`。将 `ANDROID_SDK_ROOT` 指向 SDK。TAWC 的构建包装器使用 Gradle 8.12，已有同版本 Gradle 时可设置 `WARP_GRADLE` 为其绝对路径。

beta 的 UML 额外需要 NDK `29.0.14206865`，可将 `WARP_UML_NDK` 指向解压后的 Linux r29。使用独立的 Linux x86_64 或 WSL2 构建环境。Mesa 26.3.2 需要 Meson 1.5.0 或以上。安装 `glslang-tools xz-utils python3-yaml python3-packaging bc libelf-dev e2fsprogs util-linux qemu-user-static binfmt-support cpio unzip curl gzip`，确认 `qemu-aarch64` 的 binfmt 注册带 `F`。`scripts/build-uml-image` 需要在该环境内以 root 挂载 loop 镜像并运行 ARM64 chroot，Android 端无需 root。为内核和镜像预留足够的 Linux 文件系统空间。`upstream/uml-debs.sha256` 锁定 Debian 软件包，如镜像站已经轮换版本，应从可信缓存补齐或审核后更新整个锁文件。

```sh
bash scripts/doctor
bash scripts/build-debug
bash scripts/test-host
bash scripts/test-device
bash scripts/test-device --uml
bash scripts/test-device --uml --gpu
bash scripts/test-device --uml --vulkan
bash scripts/test-device --uml --turnip
```

APK 和 SHA-256 默认位于 `build/mobile-terminal-arm64-debug.apk` 和 `build/mobile-terminal-arm64-debug.apk.sha256`。只运行 Rust 和真实 Bash 主机测试时使用 `bash scripts/test-host --backend-only`。`--uml` 在专用目录内初始化临时磁盘并联网验证 APT、Docker 和关机。设备测试需要授权的 USB 或无线 ADB 设备。多台设备同时连接时可使用 `ANDROID_SERIAL` 指定目标。

`bash scripts/test-device --uml` 默认直连 Docker Hub。若设备无法访问 Docker Hub 而构建机可以，使用 `bash scripts/test-device --uml --docker-via-adb` 单独验证拉取和运行。该选项仅给本次仪器测试的临时磁盘提供 Docker Hub HTTPS 转发，保留 TLS 校验，结束后移除端口映射。测试输出包含 `umlStage`，最终应出现 `umlStage=verified` 和 `OK (1 test)`。图形操作需另外在真机上验证。

`--uml --gpu` 使用另一块临时盘，离线检查 Adreno 与客体着色器读回，和 Docker 测试分开执行。`--uml --vulkan` 在离屏 GL 检查后追加系统 Vulkan 固定计算和客体 ICD 提交。`--uml --turnip` 再使用私有 Turnip 驱动复测客体提交。`scripts/build-uml-gpu` 和 `scripts/build-uml-glx` 使用 TAWC 的 XCB 与 NDK r29 的 `glslc`，构建 Android 渲染器和客体 Xlib GLX、EGL、GLES 库，校验四个源码归档及七个 Debian 包。`scripts/build-uml-turnip` 另校验和交叉编译 Mesa 26.3.2。装有 `libvulkan-dev mesa-vulkan-drivers` 的 Linux 构建机可运行 `bash scripts/test-uml-vulkan`，用 Lavapipe 验证序列化、计算、离屏图形和错误输入。Mesa 默认使用 8 个编译任务，可用 `WARP_JOBS` 调整。

`scripts/build-uml-waypipe` 从校验过的 Waypipe 0.9.2 归档交叉编译 Android 和 Debian 两端，完整构建自动执行。安装 `qemu-user-static` 和 `libc6-arm64-cross` 并准备好 `wayland-guest.tar` 后，`scripts/test-host` 会测试 Wayland 消息分片、共享内存重建和局部更新。

`scripts/test-host` 在可用时启动临时 Xvfb，用模拟的 VirGL 资源测试实际 XCB 呈现、24/32 位像素、分块和回退。WSLg 的 `/tmp/.X11-unix` 可能为只读，此时会跳过该项。在专用的 root 构建环境可用私有挂载命名空间单独运行，不改动桌面显示。

```sh
unshare --mount --propagation private bash -c 'mount -t tmpfs -o mode=1777 tmpfs /tmp/.X11-unix && python3 scripts/test-uml-present.py'
```

工程需要联网获取锁定的上游提交、Gradle 依赖和 Cargo 依赖。上游缓存默认在 `.upstream/`，通过 `WARP_UPSTREAM_DIR` 可指定 Linux 文件系统上的专用缓存。构建产物目录可通过 `WARP_BUILD_DIR` 指定。

### 与已安装版本并存的测试包

给 Gradle 传入 `-PwarpIsolatedTest=true`，调试包将使用独立包名 `dev.warpterminal.mobile.beta.preview`，桌面显示为 **Mobile Terminal (Test)**。不传该参数时包名不变。两个应用各有自己的设置和 Debian 数据目录，不会共享主目录。用项目脚本从源码构建独立包时，可将产物另存到独立目录：

```sh
WARP_BUILD_DIR="$PWD/build/preview" ORG_GRADLE_PROJECT_warpIsolatedTest=true bash scripts/build-debug
adb install -r build/preview/mobile-terminal-arm64-debug.apk
```

若标准 beta 和预览包都在使用，改传 `-PwarpGpuTest=true`（或 `ORG_GRADLE_PROJECT_warpGpuTest=true`）可生成 **Mobile Terminal (GPU)**，包名为 `dev.warpterminal.mobile.beta.gpuqa`。也可用 `-PwarpGpu5Test=true` 生成独立的 **Mobile Terminal (GPU 5)**，包名为 `dev.warpterminal.mobile.beta.gpu5`。使用 `-PwarpWaylandTest=true` 生成 **Mobile Terminal (Wayland)**，包名为 `dev.warpterminal.mobile.beta.wayqa`。各应用的数据互相独立。运行 `scripts/test-device` 前请先正常关闭对应测试包内的会话，仪器测试会重启该应用。

## 工程资料

- [项目计划](docs/project-plan.md)
- [终端协议](docs/protocol.md)
- [上游与许可证](upstream/README.md)
- [验收记录](docs/verification.md)
