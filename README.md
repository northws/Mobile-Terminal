# Mobile Terminal

Mobile Terminal 是一款面向 ARM64 Android 设备的原生终端与本地运行环境。应用采用 Jetpack Compose（Material 3）界面，结合 [Warp](https://github.com/warpdotdev/warp) 命令块边界解析、[Termux](https://github.com/termux/termux-app) 终端渲染器与 [TAWC](https://github.com/wmww/tawc) 图形窗口合成器，在设备本地提供多套相互独立的 Linux 与 Windows 应用运行环境。

[下载最新版本与更新日志（Releases）](https://github.com/northws/Mobile-Terminal/releases) · [真机验证记录](docs/verification.md) · [UML 运行说明](docs/uml-runtime.md) · [上游与许可证](upstream/README.md)

---

[下载 v2.1.0 正式 APK 和 SHA-256](https://github.com/northws/Mobile-Terminal/releases/tag/v2.1.0) · [本版验证记录](docs/verification.md#v210-正式包)

## 运行环境概览

首次启动应用时可选择运行环境，后续可随时在「设置 → 运行环境」切换。三种环境的数据与磁盘相互独立。

| 环境 | 系统要求 | 存储与初始化 | 核心特性 |
| --- | --- | --- | --- |
| **tawcroot** | ARM64 Android 10 及以上 | 首次联网安装 Debian 13，建议预留至少 600 MB | 共享 Android 内核；轻量启动，支持命令块、多标签、虚拟 root（`sudo`）、libhybris 图形加速及 Chromium / Electron 兼容启动。 |
| **UML** | ARM64 Android 11 及以上，4 或 16 KiB 系统页 | 离线部署 Debian 12 与独立内核，安装 APK 后另留至少 3 GiB | 独立 ARM64 内核；支持 systemd、Docker、Flatpak、多开 Bash、端口映射、原生 Wayland、VirGL / Zink / Vulkan 加速、专用 Chromium GPU 与实验性进程内多核并行。 |
| **Wine（实验）** | ARM64 Android（已在 Android 17 / 4 KiB 页设备试用） | 需另装基础包（约 78 MiB）及运行时（默认 Wine 11.23 约 94 MiB），默认扩展解包约 564 MiB；建议为首个容器预留 4 GiB | 基于 Winlator 11.3 根文件系统与 Box64 0.4.4；与 Debian 并列、无需先装 Debian，支持多容器隔离、按容器切换 Wine / Proton、XWayland 与原生 Wayland、Turnip / DXVK / VKD3D、容器快照、Winetricks 与实验性 Wine4Office 插件。 |

> 切换环境时，离开 Debian（tawcroot / UML）前请保存工作并正常关闭会话与服务；从 Wine 切换到 Debian 时，已打开的 Windows 应用窗口会留在后台，切回 Wine 可继续操作。

---

## 安装与升级

### 下载与安装

从 [GitHub Releases](https://github.com/northws/Mobile-Terminal/releases) 下载对应版本的 `mobile-terminal-arm64-release.apk` 与 `.sha256` 文件，可在本地校验完整性后侧载安装：

```sh
sha256sum -c mobile-terminal-arm64-release.apk.sha256
```

### 覆盖升级注意事项

- **保留数据**：升级前请备份重要文件，保存工作并关闭所有会话；若使用 UML，请在设置页等待界面显示「UML 已关机」后再覆盖安装 APK。**请勿卸载正式版或删除虚拟磁盘**，已有 tawcroot 环境、UML 磁盘与 Wine 容器数据都会保留。
- **旧盘客体组件**：升级 APK 会更新 Android 端程序与 UML 内核，但不会自动替换已有 UML 磁盘内的 Debian 工具、驱动或浏览器。是否需要更新客体工具，请查阅对应版本的 [Releases 说明](https://github.com/northws/Mobile-Terminal/releases) 与 [UML 旧盘升级文档](docs/uml-runtime.md)。
- **正式版与测试包隔离**：正式包（`dev.warpterminal.mobile`）与各类独立测试包（`dev.warpterminal.mobile.beta.*`，如 Mobile Terminal (Test)）各自保存数据，不会自动迁移。卸载测试包前请自行导出需要的文件。

### 安全边界

请仅运行可信软件并打开可信内容：UML 新盘默认用户具备免密 `sudo` 和 `docker` 权限；tawcroot 下的 Chromium / Electron 兼容启动会关闭应用沙箱；Wine 容器可直接执行外部 EXE / MSI。

---

## 界面、窗口与通用操作

### 程序坞、多标签与独立窗口

- **程序坞**：初始化完成后进入程序坞，集中显示终端（Bash、Vim、OpenCode 终端版等）、自定义命令以及带可见 `.desktop` 入口的图形应用，支持中英文搜索。
  - **移除与恢复入口**：Wine 程序坞点击应用旁的 **×**，tawcroot / UML 程序坞长按应用图标即可移除入口。移除不会卸载应用、删除文件或关闭已打开窗口；Linux 环境可点击「恢复已移除的应用」，Wine 各容器可单独恢复内置和 Office 入口（手动添加的 EXE 需重新选择路径）。
- **多标签与全屏**：底部会话栏用于切换标签和唤起独立窗口，点 **＋** 返回程序坞，按系统返回键回到上一会话。终端右上角 **⋯ → 当前标签全屏** 可隐藏系统栏、标题栏和会话栏。
- **独立窗口与桌面快捷方式**：在终端右上角 **⋯** 或图形窗口悬浮菜单中，可将当前会话移入 Android 独立窗口（适配分屏、小窗及 PC 桌面模式），并可随时「收回到主界面」；关闭系统窗口也会将运行中的会话收回。通过 **创建桌面快捷方式** 可在系统桌面生成图标：原会话存活时直达同一窗口，结束后按原目录打开 Bash 或重启对应应用。

### 文件交换

通过顶部「文件」菜单可将 Android 文件导入到运行环境的下载目录，或将环境内的文件导出到系统文件选择器指定的位置：

- **tawcroot / UML**：对应 `~/Downloads`（UML 中映射至 `/host/Downloads`）。
- **Wine**：对应所有容器共用的 `D:\Downloads`。

### 输入、剪贴板与触控手势

- **图形窗口悬浮按钮**：图形程序铺满内容区。拖动右下角 **⋯** 悬浮按钮松手可贴边吸附，隐藏后点击边缘细条恢复，各窗口独立记忆位置。菜单支持调出软键盘、打开程序坞、切换会话、窗口缩放/清晰度调节、创建快捷方式、移入/收回独立窗口和优雅关闭（先通知应用退出以保留保存提示）。
- **默认触控手势**：单指点击或拖动操作界面；双指上下/左右滑动滚动；双指轻点或单指长按触发鼠标右键。
- **触控板模式**：可在「设置 → 外观与输入」全局开启，或从图形窗口悬浮菜单按窗口单独切换。支持单指相对移动光标、轻点左键、长按或双指轻点右键、双击后按住拖动、双指滚动，并优先将外接键盘按键交给图形程序；外接触控板可沿用系统指针。
- **剪贴板同步**：「设置 → 外观与输入 → 与 Linux 同步文本剪贴板」默认开启，前台图形窗口支持双向纯文本同步。Bash 支持 `Ctrl+Shift+C` 复制可见文本、`Ctrl+Shift+V` 粘贴及 OSC 52 复制，`Ctrl+C` 保持中断功能。
- **中文软键盘**：原生 Wayland 集成 Android 输入法桥接，支持 GTK 与 Qt 5（`text-input-v2`）应用的中文拼音输入与候选词选择。

### 设置分类

设置页在手机端通过右上角菜单展开分类抽屉，宽屏常驻左侧边栏，并按当前运行环境显示对应项：

| 设置分类 | 说明 |
| --- | --- |
| 运行环境 | 切换 tawcroot / UML / Wine；tawcroot 下可补装 `sudo` 或联网安装 Mousepad 与中文字体。 |
| 外观与输入 | 主题与配色、终端字号、快捷键、紧凑程序坞、图形应用自动键盘（默认关闭）、文本剪贴板同步与触控板模式。 |
| 资源与磁盘（UML） | UML 关机后配置 CPU 核心数、内存、虚拟磁盘容量、启动方式、内存后备及实验性多核并行。 |
| 端口映射（UML） | UML 关机后配置本机端口转发规则。 |
| 图形与显示 | 硬件加速开关、显示协议（Wayland / X11）、UML 客体 Vulkan ICD 与前台常亮等。 |
| 应用启动（tawcroot） | 管理 Chromium 渲染模式与 Electron 兼容启动偏好。 |
| Wine 扩展（Wine） | 管理 Wine4Office 插件与各容器的 Winetricks / Winlator 扩展组件。 |
| 关于 | 查看应用与系统版本信息。 |

---

## 使用指南

### tawcroot（轻量 Debian 13）

- **Bash 与命令块**：以普通用户 `Debian` 进入 `/home/Debian`（旧路径 `/home/warp` 指向同一份文件）。使用 `sudo apt install <软件包>` 安装软件，其中 `sudo` 为 tawcroot 提供的虚拟 root，实际权限仍受 Android 应用沙箱限制。
- **命令输入与 TUI**：在命令输入框运行命令；当 APT 等程序等待交互确认时，通过「进程输入」回复（留空发送等同回车）。回看历史命令块时会暂停跟随输出，点「回到最新」恢复。运行 Vim、OpenCode 终端版等进入备用屏幕的程序时会自动开启独立标签，退出后在原 Bash 显示退出状态。
  - **OpenCode**：程序坞区分终端版与图形版。终端版优先调用 `PATH` 中的 `opencode`，否则回退到桌面版附带的 `/opt/OpenCode/resources/opencode-cli`。
- **图形加速与兼容启动**：
  - 「图形与显示」支持自动检测 Wayland、X11 与 Chromium 硬件加速，关闭后新进程回退软件渲染。新建 Bash 自动继承通过检测的 Wayland EGL/GLES 环境；X11 加速可用时，命令行可运行 `/usr/lib/hybris/warp-x11-egl 程序名`（Wayland 加速同时启用时使用 `HYBRIS_EGLPLATFORM=x11 程序名`）。
  - **Chromium** 默认按检测结果依次尝试原生 Wayland 硬件合成、XWayland 硬件合成、仅保留 WebGL 加速的软件合成或完全软件渲染（切换前需先关闭已有浏览器窗口，可在 `chrome://gpu` 检查状态）。
  - **Electron 应用**默认使用 Wayland 软件渲染。首次确认兼容启动时可勾选「记住此应用的选择」，后续可在「应用启动」中逐项恢复询问。若使用自定义 Electron 启动脚本，可在 `.desktop` 的 `[Desktop Entry]` 段添加 `X-Mobile-Terminal-Electron=true` 并将参数透传给 Electron。

### UML（独立内核 Debian 12）

#### 系统、多开 Bash 与 Docker

- **系统与用户**：新盘默认使用 `systemd`，预装 Flatpak 与桌面门户（关机后可在「资源与磁盘」切换启动方式，详见[启动方式说明](docs/uml-runtime.md#systemd-与-flatpak)）。默认以 `desktop` 登录，支持免密 `sudo` 且属于 `docker` 组。
- **多开 Bash**：首次点程序坞「Bash」进入 UML 主控制台，之后每点一次新建一个独立 Bash 标签（含主控制台最多 8 个），共享磁盘但 PTY、工作目录与环境变量各自独立。仅在没有其他 Bash 标签运行时，主控制台的 `exit` 会触发关机；也可通过前台通知或设置页正常关机，设置页会实时提示待关闭的图形窗口数与关机进度。
- **Docker 与登录跳转**：点击程序坞的「Docker」启动服务后，即可运行如 `docker run --rm hello-world`（首次拉取需联网）。UML 桌面应用触发标准 HTTP(S) 链接时，会自动拉起 Debian Chromium 打开新窗口，便于完成网页登录跳转（应用自定义回调协议仍由应用自身处理）。

#### 资源配置、内存管理与多核并行

以下选项均需在 **UML 正常关机后** 进入「设置 → 资源与磁盘」调整：

- **CPU、内存与磁盘**：默认 `1 核 / 2048 MiB / 16 GiB`。CPU 可选 1 至设备逻辑核数（上限 64）；内存可选 256 MiB 至物理内存总量（请为 Android 留出余量）；磁盘以整数 GiB 配置，最大 256 GiB，按需占用空间且仅支持扩容（保存后在下次启动执行扩容，操作前请备份，详见[虚拟磁盘扩容](docs/uml-runtime.md#虚拟磁盘扩容)）。
- **物理内存后备与空闲页回收**：默认开启「优先使用共享内存」，启动时按宿主可用内存与能力选择 `memfd`（不满足时自动回退临时文件），实际模式显示在资源页。内核同时默认启用空闲物理页批量归还与并行写页预取优化，关闭桌面应用后可向 Android 归还空闲页而无需关闭 Debian。详见[内存策略](docs/uml-memory.md)。
- **自适应编译并发**：在 UML 终端内可使用 `make -j"$(uml-jobs)"`（边编译边使用桌面时加 `--interactive`），脚本会综合客体核心、宿主可用核上限与内存选择并发度。详见[性能评估与旧盘安装](docs/performance-review.md)。
- **进程内多线程并行（实验）**：默认关闭。启用需 2–8 个 vCPU 与 SECCOMP，可让同一进程内的 pthread / OpenMP 线程并行执行用户代码（建议先选 4 核试用，资源页可查看在线核数与线程池状态；仅建议用于可信程序）。详见[多核实现与边界](docs/uml-parallel.md)。

#### 端口映射

UML 关机后可在「设置 → 端口映射」增删改规则（最多 16 条，启动时生效）。例如将 Android 端 `18081` 映射到 UML `8080` 后，本机浏览器可通过 `http://127.0.0.1:18081` 访问监听 `10.0.2.15:8080` 的服务。仅支持本机 IPv4 TCP，本机其他 Android 应用也可访问，敏感服务请自行启用认证。详见[端口映射与排错](docs/uml-runtime.md#端口映射)。

#### 图形、高刷新率与硬件加速

- **原生 Wayland 与显示自适应**：新盘默认使用原生 Wayland。窗口聚焦时向 Android 请求最高 120 Hz，失焦后撤销（实际帧率取决于系统策略与应用提交速率）。高密度平板的自由窗口默认使用自适应清晰度以减少过度绘制，可在悬浮菜单切回「使用原始清晰度」。详见[自由窗口与正常关机](docs/uml-runtime.md#自由窗口和正常关机)。
- **按应用选择渲染方式**：在程序坞**长按**图形应用图标可单独指定并记住渲染路径（需完整退出应用后生效）：支持 **VirGL**、**Zink**（系统 Vulkan 或 Turnip）与 **软件渲染**，选「默认」恢复全局规则。使用 Zink 或 ANGLE Vulkan 前，须在 UML 关机后于「图形与显示」选择 Wayland 并开启「客体 Vulkan ICD」。
- **内置浏览器与 Electron**：程序坞中「Chromium」启动 Debian 原版，「Chromium GPU」优先启动重编的 ARM64 Chromium 156（ANGLE GLES 与 AHB / MediaCodec 硬解路径）。启动器可自动识别带标准资源目录的 ARM64 Electron 应用并按需启用 VirGL。
- **命令行手动启动**：先点程序坞「VirGL 加速」，再在终端执行：

```sh
uml-wayland uml-gpu --chromium-uml https://www.bing.com/
uml-wayland uml-gpu --electron /path/to/app
uml-wayland uml-gpu --zink vulkan PROGRAM   # 也可将 vulkan 替换为 turnip
```

- **实验性 VA-API 解码**：安装带 VA-API 的 FFmpeg 后可用 `uml-gpu --vaapi` 试用 H.264 Constrained Baseline（单参考帧、无重排、NV12 输出）硬件解码，详见[VA-API 解码说明](docs/uml-runtime.md#实验性-va-api-解码)。

> Vulkan 1.4、Zink、Turnip、AHardwareBuffer 直显与网页硬解均取决于设备 GPU 驱动及系统版本，未通过完整一致性认证。更多细节与限制见 [UML 运行说明](docs/uml-runtime.md)、[Chromium](docs/uml-chromium.md)、[外部内存与同步](docs/uml-external.md)、[多平面 YUV](docs/uml-yuv.md) 与 [CTS 子集](docs/uml-cts.md)。

---

### Wine（实验）

#### 快速开始与多容器管理

1. 在「设置 → 运行环境」选择「Wine → 下载并安装」，或点击「导入离线包 ZIP」选择[本地打包的离线包](#wine-离线包与设备测试)。
2. 在「Windows 应用」中选择或新建容器。新建普通容器默认选中 Wine 11.23，点击「下载并启用」（也可导入原始归档或选用内置版本）。可先用记事本确认窗口显示，再运行其他程序。
3. **运行与添加程序**：
   - 使用「导入并运行 EXE 或 MSI」通过系统选择器导入并启动安装包或程序（从顶部「文件」导入的文件位于 `D:\Downloads`）。
   - 使用「从容器路径添加 EXE」浏览 C 盘或共享 D 盘，或粘贴路径（如 `C:\Program Files\示例\app.exe`、`D:/Downloads/工具/程序.exe`），点「添加到程序坞」。添加时保留原文件位置且不立即启动，点击入口时以程序所在目录运行（文件移动后需重新添加）。
4. **关闭与删除容器**：
   - 结束容器前请先在窗口内保存工作并关闭标签，再在「Windows 应用」选中容器点「关闭容器」（文件与已导入程序保留）。
   - 删除容器前先停止容器，在「容器设置」底部点「删除容器」并核对编号确认。该操作会**永久删除**该容器的 C 盘、注册表、设置、程序坞入口与全部快照；共享 D 盘、公共组件与其他容器保留。删除最后一个容器后会自动新建一个待准备的空容器。

#### 按容器切换 Wine / Proton 运行时

各容器共用 Winlator 11.3 根文件系统、Box64 0.4.4 与下载缓存，但可在「Windows 应用 → 容器设置 → 运行时版本」独立选择运行时。可下载版本由构建清单锁定，应用会校验字节数、SHA-256 与加载器版本，也支持离线导入原始归档。

| 运行时 | 首次获取体积 | 适用范围 |
| --- | --- | --- |
| **Wine 11.23** | 约 94 MiB | 新建普通容器的默认选择 |
| **Winlator Wine 10.10** | 基础包内置 | 离线使用与旧容器回退 |
| **Proton 11.0-3** | 约 75 MiB | Kron4ek 的 Wine-Proton WoW64 构建 |
| **GE-Proton 11-20** | 约 572 MiB | 使用官方 x86_64 归档中的 Wine 运行时 |
| **Proton-CachyOS 11.0（20261204）** | 约 334 MiB | 使用官方 SLR x86_64 归档中的 Wine 运行时 |
| **Wine4Office 11.14** | 插件约 388 MiB | Office 容器的默认版本，可部署离线源 |

- **兼容性说明**：Proton 系列沿用本应用的前缀管理与图形组件，**不包含** Steam、Proton 启动脚本、游戏专用修复脚本或反作弊服务。
- **切换保护**：先保存并关闭目标容器再切换（其他容器可继续运行）。对已有容器切换运行时会自动创建快照并在副本中替换 Wine 系统模块，请额外预留约两份容器空间及解压空间；若遇兼容问题，可通过「快照」恢复原前缀与版本。

从 2.0.0 升级后，首次启动 GE-Proton 或 Proton-CachyOS 时会自动更新对应的 Wayland 驱动，已安装的运行时和容器可以继续使用。键盘触控板的细小滚动会按窗口累积到整格，屏幕双指滑动在直接触控和触控板模式下均可滚动。

#### 图形、驱动与输入设置

在「容器设置 → 图形」中调整，自动保存并于下次启动生效（底部「恢复此容器的默认设置」仅重置配置，保留应用与文件）：

| 设置项 | 可选项与说明 |
| --- | --- |
| **显示后端** | 默认 **XWayland**，可选 **原生 Wayland**；不同容器可并行使用两种后端，每个 Windows 主窗口对应一个独立标签。 |
| **窗口缩放** | 默认跟随系统，可选 `100%`–`300%`（`100%` 为 1:1 物理像素）。运行时可从悬浮菜单临时调整当前窗口，无需重启程序。 |
| **Box64 预设** | 默认、稳定、兼容、均衡、性能。预设仅作用于应用动态翻译，Wine 系统服务固定使用默认参数；闪退时请恢复默认。 |
| **Vulkan** | 可单独启用 Turnip，内置 Mesa 26.3.2 与 26.3.3，支持 XWayland 与原生 Wayland。 |
| **OpenGL** | XWayland 下提供默认、Mesa softpipe、Zink（KGSL 设备经 Turnip 加速）及实验性 Freedreno（需可读写 MSM DRM 渲染节点）。 |
| **Direct3D 渲染** | 默认 Wine 内置；兼容的 Adreno 设备可下载约 6.4 MiB 的 GPU 组件（或导入 `wine-gpu.zip`），再启用 **DXVK 2.4.1** 或 **DXVK + VKD3D-Proton 2.14.1**（增加 D3D12 支持，并自动启用 Turnip）。 |
| **DXVK 选项** | 帧率上限（30/45/60/90/120 FPS 或不限，不控制 D3D12）、显存报告上限（自动或 512–4096 MiB，仅改报告值不预分配）、性能叠层（关闭 / 帧率 / 详细统计）。 |
| **音频与手柄** | 默认开启 Windows 音频；外接手柄默认关闭，启用后向当前容器转发单个 XInput 手柄按键、摇杆与扳机（不支持振动）。 |
| **中文输入** | XWayland 默认启用 Unicode 转发，原生 Wayland 使用输入法协议，候选词均由 Android 输入法处理。 |

- **自定义驱动（「更新驱动」）**：支持 HTTPS 直链或本地导入 ARM64 Linux glibc 共享库（Turnip 为支持 KGSL/Xlib/Wayland 的 `libvulkan_freedreno.so`；Mesa Xlib 为含 softpipe/Zink/Freedreno 的 `libGL.so.1`），须由可信发布者取得对应 SHA-256。**不支持 Android Bionic 驱动 ZIP**。导入后需在版本列表中手动选用，异常时可切回内置版本。
- **已知渲染边界**：XWayland 下虚拟显示以设备屏幕长边作为两轴上限以防旋转或缩窗裁切，部分按屏幕分辨率枚举独占全屏的程序可能读到正方形分辨率，建议优先窗口模式；GPU 输出经共享内存复制；原生 Wayland 的相对指针与指针锁定仍有限制。

#### 容器选项

选中容器后，在「选项」中提供四个常用入口（界面布局参考 [Bottles](https://github.com/bottlesdevs/Bottles)，Android 端以原生 Compose 实现）：

| 入口 | 功能 |
| --- | --- |
| **`winecfg`** | 打开当前容器的 Wine 配置窗口，管理 Windows 版本、函数库覆写与驱动器映射。 |
| **依赖项** | 直达「设置 → Wine 扩展」，管理 Wine4Office 插件或当前容器的 Winetricks / Winlator 组件。 |
| **快照** | 关闭容器后创建、恢复或删除本地完整快照（含 C 盘、注册表、容器依赖、快捷方式与设置，不含共享 D 盘与运行时）。恢复前先校验并自动备份当前状态，请至少预留两份容器空间。 |
| **任务管理器** | 打开当前容器的 `taskmgr.exe` 查看进程或结束任务（操作前请保存文件）。 |

#### Wine 扩展与 Winetricks

首次安装或升级后进入 Wine 环境，应用会自动从 APK 离线部署以下共享默认组件，并在各容器首次启动时补齐缺失字体别名（保留原有映射）：

- **`cjkfonts`**：思源黑体 2.004R、GNU Unifont 13.0.06 及 65 条简繁中日韩字体别名。
- **Wine Mono 10.1.0**：.NET Framework 托管运行时。
- **Wine Gecko 2.47.4**：32/64 位 MSHTML 网页控件（WebView2 需单独运行时）。

关闭目标容器后，可在「设置 → Wine 扩展」按容器安装或移除可选组件（当前支持预设配方与 Winlator 组件，不支持任意 Winetricks 命令；安装中断后下次启动或修改扩展时自动回滚恢复）：

- **可选字体（随 APK 内置）**：Liberation、文泉驿微米黑、文泉驿正黑。
- **运行库与音视频（9 项，从 Winlator 下载或离线导入 `wine-addons.zip` / `.tzst`）**：Visual C++ 2005、Visual C++ 2010、DirectX 辅助库（D3DX / D3DCompiler）、DirectPlay（仅 32 位）、DirectSound、DirectMusic（仅 32 位）、DirectShow、Windows Media 解码器（仅 32 位）、XAudio / XACT。请确认有权使用对应第三方运行库。

#### Wine4Office 插件（实验）

1. 在「Windows 应用 → 依赖项 → 运行时插件」下载或导入官方 [Wine4Office 0.1.11 RC2](https://github.com/ttv20/wine4office/releases/tag/wine4office-v0.1.11-rc.2) x86_64 归档（约 388 MiB；建议为插件与首个专用容器预留 5 GiB）。
2. 点「新建 Office 容器」创建独立的 Wine 11.14 前缀（默认使用 XWayland 与内置 Mesa softpipe）。若旧容器已有未完成的 Click-to-Run 服务，可在其 Microsoft Office 卡片上直接新建专用容器。
3. 在新建的 Office 容器点「从安卓导入 Office ZIP」，通过系统文件选择器选中下载目录的 `Office.zip`。支持压缩包内的 `Office/setup.exe` 和 `Office/Data`，也支持根目录的 `setup.exe` 与 `Office/Data`。导入会在 D 盘 Downloads 下新建独立的 `Office-ZIP-…` 目录，保留原 ZIP 和其他安装源。解压需要额外存储空间，导入上限为 16 GiB。已导入的安装源可供其他容器复用。

   如果已有解压好的安装源，也可以把 Office 部署工具 `setup.exe` 和整个 `Office` 目录放在 `D:\Downloads` 或 `D:\Downloads\Office` 下。也支持 `setup.exe` 与 `Data` 同级，例如 `D:\Downloads\Office\Office\setup.exe` 和 `D:\Downloads\Office\Office\Data\v64.cab`。保留 `Data` 下的版本子目录、CAB 和语言文件。只有在线引导程序 `OfficeSetup.exe` 时无法进行离线安装。
4. 新容器创建后还需至少 8 GiB 可用空间。点「安装离线 Office」，核对路径、版本号和语言，选择与安装源和许可匹配的产品，点「开始安装」。目前识别简体中文和英语的 64 位安装源，产品列表不代表兼容性承诺。应用会生成临时 XML，用 `setup.exe /configure` 启动，安装期间使用 Box64 默认预设。直接双击部署工具不会传入这些配置。
5. 安装窗口可能暂时消失。请在「Windows 应用」里查看阶段和等待时间，保持容器运行。应用会核对 Word、Excel 和 PowerPoint 三个程序文件，再报告安装结果。检测到程序文件仍需要完成 Office 首次设置。安装源缺文件时可补齐后点「重新检测」。若失败后留下 Click-to-Run 服务，请在新容器中重试。

**在支持 Turnip 的 Adreno 设备上试用 Office**。从 2.0.3 起，先关闭 Office 容器，在「容器设置」选择「XWayland」，将「OpenGL」设为「默认」，将「Direct3D 渲染」设为「Wine 默认」，然后打开「Vulkan · Turnip」。这会让 Office 使用 WineD3D 的 Vulkan 渲染器，无需下载 DXVK。关闭开关即可恢复默认软件渲染。新旧 Wine4Office 容器在没有运行进程时会自动补登记已有的常用字体。

从 2.0.4 起，关闭容器后首次启动会补齐 DirectWrite 的中日韩字体回退和五个 WinRT 类的注册，保留用户已有设置，无需重装 Office。离线部署时，如果组件注册所需的 MSI 服务或无窗口控制台进程被挂起，应用会核对进程状态和容器归属，再尝试恢复。

**Office 登录窗口和文档编辑**

- 先保存文档并结束 Office 容器，覆盖安装后重新启动。已有 Microsoft 365 容器无需重新部署。使用 XWayland 时，「容器设置 → 窗口与显示 → Office 兼容桌面」默认开启。Word、Excel 和 PowerPoint 各用一个标签，同一程序的文档、首次设置和登录弹窗共用桌面。再次点击程序坞的同一 Office 入口会返回该容器已有的标签。关闭开关可恢复逐窗口显示。其他程序和原生 Wayland 保持原有显示方式。
- 想先编辑本地文件时，可在「登录后即可开始使用」页按一次 Esc。若已打开账号框，先点账号框右上角的 ×，等首次设置页重新出现后再按 Esc。如果直接返回文档，便可继续编辑。Office 是否允许编辑取决于当前许可状态。APK 不提供许可，也不会自动接受协议或登录。
- 登录时建议先单独打开一个 Office 程序。实测从文档右上角点「登录」可打开微软账号框。在首次设置页点「登录或创建帐户」后，文档区域可能短暂变黑。等约 15 秒，若退回首次设置页，可再点一次。关掉登录页后，等待文档刷新再输入。实测多个程序同时运行时，Excel 和 Word 在按 Esc 后曾短暂变黑，约 35 至 40 秒时文档已自动恢复。若切到空窗口，在悬浮菜单的「切换会话」中选择对应的 Word、Excel 或 PowerPoint 兼容桌面。
- 中文输入助手以无控制台方式运行。2.0.10 还会检查无标题窗口的所属进程，防止输入助手在多个 Office 程序并存时抢走焦点。
- 2.0.7 修复了保存到共享 D 盘时替换原文件失败的问题。Excel 的共享冲突和 PowerPoint 的保存错误可能还有其他原因，请先用文件副本验证。
- 使用 Microsoft 365 企业应用版许可时，选择 64 位 Current 通道的安装源。荣耀 MagicPad3 Pro 13.3 上的简体中文 `16.0.20729.20116` 已能部署。Word、Excel 和 PowerPoint 均实测编辑、保存并重新打开本地文档。未验证账号登录、激活和云端同步。
- LTSC 2024 专业增强版 `16.0.17932.20884` 可以部署，Word 可显示登录页和许可页，但 Excel 和 PowerPoint 仍提示修复。升级 APK 不会转换已安装的产品，也不会赋予 Microsoft 365 使用权。已有相应订阅时，可在原容器的 Office 卡片中点「新建 Office 容器」，单独导入 Current 安装包。原容器和共享 D 盘会保留。
- 2.0.6 会检查离线包中所选版本的更新通道。已识别的 LTSC 2024 和 Current 通道若与所选产品冲突，应用会在启动部署工具前提示。其他通道和无法识别的清单交由微软部署工具判断。重选安装源后须重新选择产品。

如需制作 Microsoft 365 企业应用版离线包，请从微软获得 [Office 部署工具](https://learn.microsoft.com/zh-cn/microsoft-365-apps/deploy/overview-office-deployment-tool)，将以下内容保存为 `current.xml`。在 Windows 上运行 `setup.exe /download current.xml`。下载成功后，将该 `setup.exe` 和生成的 `Office` 文件夹一起压缩为 ZIP。保留所有目录层级、语言包、目录签名文件和 ARM64X 数据文件。使用常规 ZIP 或 ZIP64 格式，不加密。导入时请保持应用在前台。若切到后台后解压进度暂停，先返回应用查看进度能否继续。此命令下载当时的 Current 版本，可能与实测版本不同。

```xml
<Configuration>
  <Add OfficeClientEdition="64" Channel="Current">
    <Product ID="O365ProPlusRetail"><Language ID="zh-cn" /></Product>
  </Add>
</Configuration>
```

插件和 APK 均不含 Microsoft Office 或许可。如果辅助窗口遮住文档，可通过悬浮按钮的「切换会话」选择对应的 Wine Desktop。详见[验证记录](docs/verification.md)。

---

## 从源码构建与测试

### 构建主机要求

构建主机需为 **Linux x86_64**（Windows 可使用 WSL2），推荐 Debian 13：

- **Rust**：通过 `rustup` 安装 Rust `1.94.0`，并添加 `aarch64-unknown-linux-gnu` 与 `aarch64-linux-android` 目标。
- **Android SDK**：安装 `platforms;android-36`、`build-tools;36.0.0`、`ndk;27.2.12479018`、`platform-tools`，将 `ANDROID_SDK_ROOT` 指向 SDK 目录。Gradle 使用 `8.12`（已有同版本时可用 `WARP_GRADLE` 指定绝对路径）。
- **UML 构建附加要求**：Android NDK `29.0.14206865`（用 `WARP_UML_NDK` 指向解压后的 Linux r29）、Meson `1.5.0+`、`qemu-user-static` 与 `binfmt-support`（确认 `qemu-aarch64` 注册带 `F` 标志）。`scripts/build-uml-image` 需在构建机内以 root 挂载 loop 镜像并运行 ARM64 chroot（Android 端无需 root）。
- **网络与缓存**：构建需联网拉取 `upstream/revisions.env` 锁定的上游提交、Gradle 与 Cargo 依赖。默认上游缓存位于 `.upstream/`，可通过 `WARP_UPSTREAM_DIR`、`WARP_BUILD_DIR`、`WARP_JOBS` 分别指定缓存目录、产物目录和编译并发数。

<details>
<summary>Debian 13 主机原生包与 ARM64 交叉编译依赖清单（点击展开）</summary>

```sh
sudo dpkg --add-architecture arm64
sudo apt-get update
sudo apt-get install git curl unzip file make build-essential pkg-config python3 \
    openjdk-21-jdk-headless g++-aarch64-linux-gnu libc6-dev-arm64-cross \
    libfontconfig-dev libfontconfig-dev:arm64 libssl-dev libssl-dev:arm64 \
    meson ninja-build autoconf automake libtool libtool-bin bison flex gperf \
    gettext libexpat1-dev libxml2-dev xsltproc xz-utils zstd patch python3-mako \
    libx11-xcb-dev:arm64 libxcb-dri2-0-dev:arm64 libxcb-xfixes0-dev:arm64 \
    libxext-dev:arm64 libxcb-randr0-dev:arm64 libdrm-dev:arm64 libexpat1-dev:arm64 zlib1g-dev:arm64 \
    patchelf libvulkan-dev libwayland-dev libwayland-bin wayland-protocols \
    libx11-dev libxext-dev libxrender-dev libxcomposite-dev libxcursor-dev libxfixes-dev libxi-dev libxrandr-dev libxxf86vm-dev \
    xvfb libx11-xcb-dev libgl-dev:arm64 libegl-dev:arm64 libgles-dev:arm64 libwayland-dev:arm64 libx11-dev:arm64 \
    libffi-dev:arm64 libwayland-egl-backend-dev:arm64 \
    gcc-mingw-w64-x86-64-posix gcc-mingw-w64-i686-posix libxkbcommon-dev libxkbregistry-dev \
    libxkbcommon-dev:arm64 libxkbregistry0:arm64 libxml2:arm64 liblzma5:arm64 libvulkan1:arm64 \
    libelf-dev:arm64 libdisplay-info-dev:arm64 libxfixes-dev:arm64 libxrandr-dev:arm64 \
    libxcb-present-dev:arm64 libxcb-dri3-dev:arm64 libxcb-shm0-dev:arm64 libxcb-sync-dev:arm64 \
    libxshmfence-dev:arm64 python3-packaging python3-ply python3-yaml glslang-tools \
    bc libelf-dev e2fsprogs util-linux qemu-user-static binfmt-support cpio gzip
```

> 若使用 `scripts/build-wine-addons`，构建主机还需提供 Debian 的 `dpkg-deb`、`zstd` 与 `/usr/share/common-licenses`。若 `upstream/uml-debs.sha256` 中的上游镜像站已轮换旧包，请从可信缓存补齐或审核后整体更新锁文件。

</details>

### 日常构建与测试

```sh
bash scripts/doctor          # 检查构建工具、Android SDK 与已连接设备
bash scripts/build-debug     # 构建原生组件、镜像模板与 Debug APK
bash scripts/test-host       # 运行主机回归测试（仅测后端可加 --backend-only）
bash scripts/test-device     # 在已授权 ADB 设备上运行测试（多设备用 ANDROID_SERIAL 指定）
```

默认输出为 `build/mobile-terminal-arm64-debug.apk` 及 `.sha256`。`scripts/build-backend` 在 Debug 与 Release 下均使用 `cargo build --release` 与 Fat LTO。

- **常用专项构建与主机回归**：
  - 仅迭代 UML 内核：`bash scripts/build-uml --core-only`
  - 重建 UML 图形 / Waypipe / 专用 Chromium：`scripts/build-uml-gpu`、`scripts/build-uml-glx`、`scripts/build-uml-turnip`、`scripts/build-uml-waypipe`、`scripts/build-uml-chromium`
  - 主机多核、Vulkan 与视频同步验证：`bash scripts/test-uml-parallel-host`、`bash scripts/test-uml-vulkan`（可选 `WARP_TEST_WAYLAND_WSI=1`、`WARP_TEST_VK_EXTERNAL=1`、`WARP_TEST_VK_VALIDATION=1`，需 Lavapipe / 校验层）、`bash scripts/test-uml-video-sync`
  - WSL 下如遇编码问题请前置 `LC_ALL=C.UTF-8`；WSLg 下 `/tmp/.X11-unix` 只读导致跳过 Xvfb 测试时，可在 root 环境单独执行：
    ```sh
    unshare --mount --propagation private bash -c 'mount -t tmpfs -o mode=1777 tmpfs /tmp/.X11-unix && python3 scripts/test-uml-present.py'
    ```
- **UML 设备测试选项**：
  - `bash scripts/test-device --uml`（临时盘验证 APT、Docker 与关机；直连 Docker Hub 受限时可选 `--docker-hello` 允许 DaoCloud 镜像，或 `--docker-via-adb` 经构建机临时 HTTPS 转发）
  - 图形与媒体分项：`--uml --gpu`、`--uml --media`、`--uml --vulkan`、`--uml --turnip`

### Wine 离线包与设备测试

`scripts/build-debug` 与 `scripts/build-release` 会调用 `scripts/build-wine` 构建 Wine 适配模块、输入桥、Mesa Xlib 与两版 ARM64 Turnip（可用 `WARP_WINE_BUILD` 指定目录）。Winlator 基础运行时、DXVK / VKD3D 与扩展归档按 `upstream/revisions.env` 校验，可本地打包供离线导入：

```sh
# 离线打包（分别生成 wine-winlator.zip、wine-gpu.zip、wine-addons.zip、Office 归档、各运行时归档及驱动目录）
bash scripts/pack-wine
bash scripts/pack-wine --gpu
bash scripts/pack-wine --addons
bash scripts/pack-wine --office
bash scripts/pack-wine --runner wine      # 还支持 proton / ge / cachy
bash scripts/pack-wine --drivers
```

常用缓存与预设变量：`WARP_WINE_CACHE`、`WARP_WINE_ADDONS`、`WARP_WINE_ZIP`、`WARP_WINE_GPU_ZIP`、`WARP_WINE_ADDONS_ZIP`、`WARP_WINE_RUNNER_ARCHIVE`、`WARP_WINE_OFFICE_ARCHIVE`、`WARP_WINE_TEST_ARCH=i686`、`WARP_WINE_TEST_PRESET`（`DEFAULT` / `STABILITY` / `CONSERVATIVE` / `INTERMEDIATE` / `PERFORMANCE`）。

<details>
<summary>Wine 设备测试命令列表（点击展开）</summary>

设备测试会覆盖安装调试包并重启进程，请先保存测试包中的工作、关闭会话并保持屏幕解锁（全部测试使用独立临时容器）：

```sh
bash scripts/test-device --wine --runner
bash scripts/test-device --wine --ge
bash scripts/test-device --wine --cachy
bash scripts/test-device --wine --library
bash scripts/test-device --wine
bash scripts/test-device --wine --wayland
bash scripts/test-device --wine --mixed
bash scripts/test-device --wine --resize
bash scripts/test-device --wine --wayland-resize
bash scripts/test-device --wine --gpu
bash scripts/test-device --wine --wayland-gpu
bash scripts/test-device --wine --gpu11
bash scripts/test-device --wine --wayland-gpu11
bash scripts/test-device --wine --addons
bash scripts/test-device --wine --options
bash scripts/test-device --wine --wayland-options
bash scripts/test-device --wine --office
```

</details>

### 与已安装版本并存的测试包

向 Gradle 传入下表参数（或对应的 `ORG_GRADLE_PROJECT_*` 环境变量）可构建独立包名的调试包，与正式版数据完全隔离：

| Gradle 参数 | 应用名 | 包名 |
| --- | --- | --- |
| `-PwarpIsolatedTest=true` | Mobile Terminal (Test) | `dev.warpterminal.mobile.beta.preview` |
| `-PwarpGpuTest=true` | Mobile Terminal (GPU) | `dev.warpterminal.mobile.beta.gpuqa` |
| `-PwarpGpu5Test=true` | Mobile Terminal (GPU 5) | `dev.warpterminal.mobile.beta.gpu5` |
| `-PwarpWaylandTest=true` | Mobile Terminal (Wayland) | `dev.warpterminal.mobile.beta.wayqa` |
| `-PwarpWaylandGpuTest=true` | Mobile Terminal (Wayland GPU) | `dev.warpterminal.mobile.beta.wgpu` |

示例：

```sh
WARP_BUILD_DIR="$PWD/build/preview" ORG_GRADLE_PROJECT_warpIsolatedTest=true bash scripts/build-debug
adb install -r build/preview/mobile-terminal-arm64-debug.apk
```

### 构建正式包（Release）

Release 启用 R8、资源压缩与 Baseline Profile。若完整离线镜像在 `compressDebugAssets` 阶段出现 `Java heap space`，可在 `~/.gradle/gradle.properties` 设置 `org.gradle.jvmargs=-Xmx6144m` 与 `org.gradle.workers.max=2`，并避免同时对同一构建目录执行清理、测试与打包。

1. 按 [Chromium 构建说明](docs/uml-chromium.md) 准备 ARM64 浏览器归档，设置 `WARP_UML_CHROMIUM_TAR` 与 `WARP_UML_CHROMIUM_SHA256`。
2. 运行 `bash scripts/build-debug` 生成原生库与离线模板。
3. 通过受保护的环境变量提供 `WARP_RELEASE_KEYSTORE`、`WARP_RELEASE_ALIAS`、`WARP_RELEASE_STORE_PASS`、`WARP_RELEASE_KEY_PASS`（勿将密钥写入仓库），再执行 `bash scripts/build-release`。

脚本会在支持 loop 挂载的 Linux 独立挂载命名空间中清理测试工具与示例页面，并在 `build/` 下输出 `mobile-terminal-arm64-release.apk` 与 `.sha256`（更新模板或上游后请将 `WARP_RELEASE_ASSETS` 指向新目录）。

---

## 文档与资料

| 文档 | 内容 |
| --- | --- |
| [GitHub Releases](https://github.com/northws/Mobile-Terminal/releases) | 各版本更新日志、修复说明、升级差异与 APK / SHA-256 下载 |
| [验收与真机记录](docs/verification.md) | 历次构建测试范围、真机实测结果与已知限制 |
| [UML 运行说明](docs/uml-runtime.md) | systemd、Flatpak、网络与 Docker、端口映射、图形驱动、磁盘扩容与旧盘升级 |
| [UML 内存策略](docs/uml-memory.md) | 共享内存后备、空闲页回收、写页预取与复测方法 |
| [UML 进程内多核并行](docs/uml-parallel.md) | 多核并行实现、宿主映射连续性、gVisor 对照与复现步骤 |
| [UML Chromium 与硬解](docs/uml-chromium.md) | ARM64 Chromium 构建、GPU Trace 分析、SharedImage 与 MSE 视频测试 |
| [UML 图形与底层专题](docs/uml-cts.md) | [CTS 子集与 OpenGL/GLES](docs/uml-cts.md) · [外部内存与同步](docs/uml-external.md) · [多平面 YUV](docs/uml-yuv.md) |
| [性能评估与测试对照](docs/performance-review.md) | [性能评审与 uml-jobs](docs/performance-review.md) · [四核固定工作量对照](docs/thetest.md) |
| [工程与协议资料](docs/project-plan.md) | [项目计划](docs/project-plan.md) · [终端协议](docs/protocol.md) |
| [上游与许可证](upstream/README.md) | 上游来源、补丁说明、许可证与 [锁定清单](upstream/revisions.env) |
