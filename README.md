# Mobile Terminal

Mobile Terminal 是一款 Android 原生终端。它在手机本地运行 Debian Bash，从 Warp 上游获取命令块边界，并使用 Termux 提供的 VT 终端渲染全屏程序。

## beta · 双环境

此分支基于 v0.2.15，调试包 `dev.warpterminal.mobile.beta` 可与正式版并存。首次启动选择环境，之后在「设置 → Linux 环境」切换。两份 Debian 独立保存，正式版的数据也保留在正式版应用内。

- **tawcroot** 支持 ARM64 Android 10 以上，沿用 Debian 13、多标签、Warp 命令块和原有图形路径。
- **UML** 需要 ARM64 Android 11 以上和 4 或 16 KiB 系统页。离线安装前请另留至少 3 GiB 可用空间。默认 1 核、2048 MiB 内存、16 GiB 稀疏磁盘。首次安装或正常关机后，在「设置 → Linux 环境」按整数填写 CPU 核心数和内存（MiB），点击「保存核心数和内存」后启动。可选 1 至设备逻辑核心数，内核上限 64。内存可选 256 MiB 至 Android 报告的物理内存总量。请给 Android 留足内存。详见[多核验证](docs/uml-runtime.md#多核和客体内存)。已有磁盘不会因更新 APK 被替换。
- UML 以一个可隐藏、重连的 Bash 控制台运行。程序坞提供 Docker、Mousepad、Chromium、Electron 和独立 Adreno GLES 示例。文件通过系统选择器导入 `/host/Downloads`，从 `/host` 导出。点击 Docker 可按需启动服务，在控制台用 `mobile-terminal-verify` 验证联网和容器。关闭窗口会保留客体。允许通知后可由前台通知正常关机，也可以在设置中关机或输入 `exit`。

**0.3.0-beta17** 在 Android 12 及以上按连接复用 AHB 句柄，Android 16 及以上可将单个原生 Wayland 图像直接交给 SurfaceControl。合成线程按系统支持启用 ADPF。构建和验证入口为 `scripts/build-debug`、`scripts/test-host` 和 `scripts/test-device`。本轮真机使用隔离包。Vulkan 更新支持 128 MiB 映射、差量传输、分块复制大图和跨队列时间线信号。已有磁盘可按[升级说明](docs/uml-runtime.md)安装客体工具。窗口动画和 Bing 首页首次滚动仍有长帧，详见[验证记录](docs/verification.md)。

Beta17 的 `v17r8` 客体工具支持 [Vulkan 跨进程图像、缓冲区、信号量和 VkFence](docs/uml-external.md)。UML 内核提供可合并的 `sync_file`。在 Adreno 840 上，Turnip 能双向共享 NV12 和 I420 图像。系统 Vulkan 可将 MediaCodec 的 PRIVATE AHB 作为外部格式采样，直接写入 VirGL 纹理。详见 [多平面 YUV 的驱动限制与测试](docs/uml-yuv.md) 和 [Vulkan CTS 子集](docs/uml-cts.md)。使用 Beta17 最终版 Chromium ARM64 时，原生 Wayland 的 ANGLE GLES 启动器默认尝试 [MediaCodec AHB 与 SharedImage](docs/uml-chromium.md#网页-sharedimage-实验入口)。仅 Android 13 及以上的宿主接受模式 6，受支持的网页 H.264 视频无需将解码像素传回客体。

**0.3.0-beta16** 在 Android 13 及以上增加本地 H.264 的 [AHardwareBuffer 直显](docs/uml-chromium.md#视频验收)。用 `uml-wayland uml-gpu --chromium-video-ahb 1280 720 24 /tmp/clip.h264` 打开控制页，参数需与实际裸流一致。画面由 Android 独立图层合成。该版本的网页硬解经 I420 返回 Chromium。[实测记录](docs/verification.md) 分开列出各条路径的结果。

**新盘默认以 `desktop` 登录。** 预装 `sudo`，`~/Downloads` 对应系统选择器的交换目录。为便于离线使用，`desktop` 可免密 `sudo` 并加入 `docker` 组。该账号下的应用也能获得客体 root 权限，请只运行可信软件。Android 无需 root。旧盘保留原登录设置，未改动的 beta13 盘可[手动离线升级](docs/uml-runtime.md#升级-beta13-桌面)。

首次启动 UML 后，程序坞自动收录带可见 `.desktop` 入口的图形应用。安装、卸载或修改图标后，保持程序坞打开即可看到更新。独立窗口失去焦点后，只要 Android 仍保留显示表面，TAWC 就会继续呈现。最大化和还原时，独立窗口在当前布局结束后发送合并后的尺寸。

**新装 UML 默认使用原生 Wayland。** 客体通过 Waypipe 连接 Android 内的 TAWC 合成器，关闭 Xwayland 和 X11 转发。普通 Mousepad、Chromium 和 Electron 入口保留软件绘制。已有磁盘请先备份并[离线更新客体工具](docs/uml-runtime.md#旧盘启用原生-wayland)。正常关机后可在「设置 → 硬件加速」切换原生 Wayland 和 X11 兼容模式，后者保留 xeyes 和 GLX。

**原生 Wayland GPU。** 在程序坞点「VirGL 加速」检查 Adreno 并打开 EGL 示例，或点「Chromium GPU」「Electron GPU」直接验证 ANGLE 的 WebGL 1/2。仅使用可信客体和应用。VirGL 向 Android 硬件缓冲区绘制，TAWC 通过对应窗口提交的 `wl_buffer` 直接采样。符合条件的完整帧无需 CPU 回读，导入失败时仍可经 `wl_shm` 传输。关闭示例后可在当前 UML 控制台执行下列命令。

```sh
uml-gpu --check
uml-wayland uml-gpu uml-egl-window 120
uml-gpu-bench
uml-wayland uml-gpu --chromium
uml-wayland uml-gpu --electron
```

**客体 Vulkan ICD 默认关闭。** 先正常关闭 UML，在「设置 → 硬件加速」启用该选项，再启动「VirGL 加速」。关闭示例后分别用系统驱动和 APK 内的 Mesa Turnip KGSL 测试。只在可信环境中启用。

```sh
uml-gpu --vulkan uml-vk-dispatch
uml-gpu --turnip uml-vk-dispatch
uml-gpu --vulkan14 uml-vk-dispatch
uml-gpu --turnip14 uml-vk-dispatch
uml-webgpu vulkan14
uml-webgpu turnip14
uml-wayland uml-gpu --vulkan uml-vk-window 90
uml-wayland uml-gpu --turnip uml-vk-window 90
uml-gpu-bench --vulkan
uml-gpu-bench --turnip
uml-wayland uml-gpu --chromium-vulkan vulkan
uml-wayland uml-gpu --chromium-vulkan turnip
```

**Vulkan 1.4 实验入口** `--vulkan14` 和 `--turnip14` 分别使用系统驱动和 Turnip。两者均使用私有加载器，普通入口保留 1.1 兼容路径。实验 ICD 可查询锁定的 `vk.xml` 中 234 个核心命令入口。功能取决于驱动、支持的格式和 `pNext` 链。已在主机和真机运行 [Vulkan CTS 子集](docs/uml-cts.md)，完整一致性测试尚未完成。`uml-webgpu` 用随盘安装的 Node 和 Dawn 验证独立 WGSL 计算与三角形像素，两套驱动均已验证可变数量描述符。浏览器 WebGPU 另走下面的实验入口。

构建机装有支持 Vulkan 1.4 的 Lavapipe、加载器和 Khronos 验证层时，可执行 `WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan`。验证层未加载、跳过 1.4 属性测试或发现验证错误都会导致测试失败。可同时设置 `WARP_TEST_WAYLAND_WSI=1` 以使用本机 Wayland 显示。

原生 Wayland 的 RGBA8 FIFO 交换链优先让 `VkImage` 和 TAWC 共享同一个 AHardwareBuffer。系统驱动直接导入 AHB，Turnip 通过 Android 本地的线性 dma-buf 导入。BGRA8 在宿主 GPU 上转换到 RGBA8。直显不可用时，小窗口可回退到 `wl_shm`。程序坞仍使用 ANGLE GLES。`--chromium-vulkan` 用 ANGLE Vulkan 加速 WebGL 1/2，窗口合成和页面光栅化走软件。两个驱动各用独立浏览器配置目录，命令末尾可以加网址。详见[接口与限制](docs/uml-runtime.md#vulkan-和-turnip-的范围)。

**H.264 硬件编解码。** 点击「VirGL 加速」后，在 UML 控制台执行 `uml-media --check`，用 12 帧图像检查 Android MediaCodec 硬件编码、解码和像素误差。无需打开客体 Vulkan ICD。独立命令支持 I420 与 Annex B H.264 转换。用 `uml-media play 640 360 24 < clip.h264` 可直接在 Android 播放窗口显示解码结果。重编版 Chromium 的模式 6 在 Android GPU 上将解码 AHB 转成 RGBA8 SharedImage，模式 4 则仍将 I420 传回客体。荣耀 MagicPad3 Pro 13.3 上，20 秒、30 fps 的网页 H.264 测试中，默认模式 6 的 720p 片段丢 0/596 帧，1080p 片段丢 3/596 帧。参见[使用方法和限制](docs/uml-runtime.md#mediacodec-硬件编解码)及[实测记录](docs/verification.md)。

**Beta17 的 Chromium GPU。** 本次调试 APK 的新磁盘同时包含 Debian Chromium 和重编的 Chromium ARM64 156.0.8078.149。原生 Wayland 的「Chromium GPU」优先打开重编版，默认用 ANGLE GLES 合成，并为此归档启用分数缩放。普通「Chromium」继续使用 Debian 版。覆盖安装保留原盘。旧盘可自行选择[更新 Wayland 和 GPU 工具](docs/uml-runtime.md#旧盘启用原生-wayland)，再[离线安装重编浏览器](docs/uml-chromium.md#在已有测试盘上试用)。已有重编版可先保留备份，安装过程保留用户配置。自行构建须指定归档和 SHA-256 才包含重编版。

先关机，在设置中启用原生 Wayland 和客体 Vulkan ICD。打开「VirGL 加速」，关闭示例后在控制台逐条试用。每次切换驱动或 ANGLE 后端前先关闭所有重编版窗口。

```sh
uml-wayland uml-gpu --chromium-uml https://www.bing.com/
uml-wayland env UML_VK_DRIVER=vulkan uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
uml-wayland env UML_VK_DRIVER=turnip UML_ANGLE_VK_WAYLAND=1 uml-gpu --chromium-uml --use-angle=vulkan file:///usr/local/lib/uml-gpu/webgl.html
```

系统 Vulkan 和 Turnip 均通过浏览器 WebGPU 计算及画布像素测试。Dawn 和 ANGLE GLES 合成器之间仍需通过 Skia 复制纹理。第三条单独测试 ANGLE Vulkan 的 WebGL、硬件合成和光栅化，沿用客体 Vulkan WSI 的尺寸限制。两种测试均可替换 `UML_VK_DRIVER`。Electron GPU 独立使用 Electron 45.7.0 与 ANGLE GLES，已验证内置 WebGL 1/2 示例和正常关窗。超过 4 核的原生 Wayland 客体默认限制 Chromium 在 CPU 1–3 上运行，给网络和中断留出时间。Bing 首页首次滚动仍会卡顿。详见[交叉编译和测试](docs/uml-chromium.md)及[真机记录](docs/verification.md)。

在荣耀 MagicPad3 Pro 13.3（Android 17，Adreno 840，4 KiB 页）上，原生 Wayland 的 480×320 EGL 示例两次各提交 120 帧，开启 AHB 后 `vec0` 双向流量减少约 99.66%。ANGLE GLES 下 Chromium 156 和 Electron 45.7.0 的 WebGL 1/2 双帧读回、硬件合成与光栅化通过。系统 Vulkan 和 Turnip 分别完成 90 帧 FIFO 直显，较同驱动的 SHM 对照减少约 99.7% 的 `vec0` 双向流量。16 KiB 客体内核已在 4 KiB 宿主上启动只读 Debian。其他设备和 16 KiB Android 宿主仍待验证。

长时间运行时，可在「设置 → Linux 环境」打开「UML 前台保持屏幕常亮」。开关默认关闭，保存在本机。仅当 UML 正在运行且本应用窗口处于前台时阻止自动息屏。可以手动锁屏，切换应用或正常关机后恢复系统策略。长时间亮屏会增加耗电。

后台测试可用 `python3 scripts/uml-gpu-soak.py --package dev.warpterminal.mobile.beta --check-display --retry-seconds 120 > soak.csv` 记录已启动的调试包。默认每 30 秒采一次，持续 3 小时。使用 `--seconds` 和 `--interval` 调整时间。`--check-display` 附加屏幕唤醒状态和窗口常亮标志。`--retry-seconds` 允许 ADB 中断后等待重连，默认不重试。重连时报告采样空档，若 Android 应用或 UML 的 PID 变化则停止。Beta10 调整了两个 GPU 入口的 [Wayland 事件轮询](docs/uml-runtime.md#chromium-和-electron-关窗)。第三方 Electron 仍可单独测试退出延迟，可用 `node scripts/test-uml-electron-drain.cjs` 回放取消退出和重新打开窗口等情形。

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
    xvfb libx11-xcb-dev libgl-dev:arm64 libegl-dev:arm64 libgles-dev:arm64 libwayland-dev:arm64 libx11-dev:arm64 \
    libffi-dev:arm64 libwayland-egl-backend-dev:arm64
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
bash scripts/test-device --uml --media
bash scripts/test-device --uml --vulkan
bash scripts/test-device --uml --turnip
```

APK 和 SHA-256 默认位于 `build/mobile-terminal-arm64-debug.apk` 和 `build/mobile-terminal-arm64-debug.apk.sha256`。只运行 Rust 和真实 Bash 主机测试时使用 `bash scripts/test-host --backend-only`。`--uml` 在专用目录内初始化临时磁盘并联网验证 APT、Docker 和关机。设备测试需要授权的 USB 或无线 ADB 设备。多台设备同时连接时可使用 `ANDROID_SERIAL` 指定目标。

`bash scripts/test-device --uml` 默认直连 Docker Hub。`bash scripts/test-device --uml --docker-hello` 在临时盘上单测锁定摘要的 ARM64 镜像，允许直连失败后从 DaoCloud 拉取。在已升级的 UML 控制台也可运行 `uml-docker-hello --allow-mirror`。详见[拉取范围](docs/uml-runtime.md#网络与-docker)。若设备无法访问 Docker Hub 而构建机可以，使用 `bash scripts/test-device --uml --docker-via-adb` 单独验证拉取和运行。该选项仅给本次仪器测试的临时磁盘提供 Docker Hub HTTPS 转发，保留 TLS 校验，结束后移除端口映射。测试输出包含 `umlStage`，最终应出现 `umlStage=verified` 和 `OK (1 test)`。图形操作需另外在真机上验证。

`--uml --gpu` 使用另一块临时盘，离线检查 Adreno 与客体着色器读回，和 Docker 测试分开执行。`--uml --media` 在离屏 GL 检查后运行硬件 AVC 往返测试。`--uml --vulkan` 在离屏 GL 检查后追加系统 Vulkan 固定计算和客体 ICD 提交。`--uml --turnip` 再使用私有 Turnip 驱动复测客体提交。`scripts/build-uml-gpu` 和 `scripts/build-uml-glx` 使用 TAWC 的 XCB 与 NDK r29 的 `glslc`，构建 Android 渲染器和客体 Xlib GLX、EGL、GLES 库，校验五个源码归档及七个 Debian 包。`scripts/build-uml-turnip` 另校验和交叉编译 Mesa 26.3.2。装有 `libvulkan-dev mesa-vulkan-drivers` 的 Linux 构建机可运行 `bash scripts/test-uml-vulkan`，用 Lavapipe 验证序列化、计算、离屏图形和错误输入。Mesa 默认使用 8 个编译任务，可用 `WARP_JOBS` 调整。

`scripts/build-uml-waypipe` 从校验过的 Waypipe 0.9.2 归档交叉编译 Android 和 Debian 两端，完整构建自动执行。安装 `qemu-user-static` 和 `libc6-arm64-cross` 并准备好 `wayland-guest.tar` 后，`scripts/test-host` 会测试 Wayland 消息分片、共享内存重建、局部更新和 `uml_scanout_v1` 消息转发。在有 Wayland 显示的构建机上执行 `WARP_TEST_WAYLAND_WSI=1 bash scripts/test-uml-vulkan`，用 Lavapipe 验证标准加载器、交换链和 12 帧窗口呈现。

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

若标准 beta 和预览包都在使用，改传 `-PwarpGpuTest=true`（或 `ORG_GRADLE_PROJECT_warpGpuTest=true`）可生成 **Mobile Terminal (GPU)**，包名为 `dev.warpterminal.mobile.beta.gpuqa`。也可用 `-PwarpGpu5Test=true` 生成独立的 **Mobile Terminal (GPU 5)**，包名为 `dev.warpterminal.mobile.beta.gpu5`。使用 `-PwarpWaylandTest=true` 生成 **Mobile Terminal (Wayland)**，包名为 `dev.warpterminal.mobile.beta.wayqa`。`-PwarpWaylandGpuTest=true` 生成 **Mobile Terminal (Wayland GPU)**，包名为 `dev.warpterminal.mobile.beta.wgpu`。各应用的数据互相独立。运行 `scripts/test-device` 前请先正常关闭对应测试包内的会话，仪器测试会重启该应用。

## 工程资料

- [项目计划](docs/project-plan.md)
- [终端协议](docs/protocol.md)
- [上游与许可证](upstream/README.md)
- [验收记录](docs/verification.md)
