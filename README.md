# Mobile Terminal

Mobile Terminal 是一款 Android 原生终端。它在手机本地运行 Debian Bash，从 Warp 上游获取命令块边界，并使用 Termux 提供的 VT 终端渲染全屏程序。

## v2.0.0 的 Wine 环境（实验）

[下载 ARM64 正式 APK 和 SHA-256 校验文件](https://github.com/northws/Mobile-Terminal/releases/tag/v2.0.0) · [验证记录](docs/verification.md#v200-正式包)

Wine 与 tawcroot、UML 并列，首次使用无需安装 Debian。升级正式版前请先备份重要文件、关闭会话并等待 UML 正常关机，然后覆盖安装。请保留原有磁盘。正式版与独立测试包各自保存数据。

1. 选择「Wine → 下载并安装」，或用「导入离线包 ZIP」选择[本地生成的离线包](#wine-离线包和设备测试)。
2. 在「Windows 应用」中选择容器或点「新建容器」。新建普通容器默认选中 Wine 11.23，点「下载并启用」，也可导入原始归档或选用内置版本。先用记事本检查窗口显示，再用「导入并运行 EXE 或 MSI」选择可信程序。
3. 从顶部「文件」菜单导入的文件位于 `D:\Downloads`。各容器有独立的 Wine 前缀和 C 盘，共用 D 盘和显示服务。请只运行可信程序。
4. 通过「设置 → 运行环境」切换到 Debian 后，Wine 保留已打开的窗口。要结束某个容器，请先在窗口内保存工作并关闭标签，再在「Windows 应用」中选中该容器，点「关闭容器」。文件和已导入的程序会保留。

### 管理程序坞和 Wine 容器

- **添加已在容器内的 EXE**。在「Windows 应用」选择已准备好的容器，点「从容器路径添加 EXE」。浏览 C 盘或共享 D 盘，也可以粘贴 `C:\Program Files\示例\app.exe` 或 `D:/Downloads/工具/程序.exe`，然后点「添加到程序坞」。添加时保留原文件位置，不会启动程序。点入口时会检查文件并使用程序所在目录启动。移动文件后请重新添加。系统文件选择器仍可导入并运行 EXE 或 MSI。
- **移除入口**。在 Wine 程序坞点应用旁的 ×，在 tawcroot 或 UML 程序坞长按应用，确认移除。此操作不会卸载应用、删除文件或关闭窗口。Linux 环境可点「恢复已移除的应用」。Wine 各容器可单独恢复内置和 Office 入口，手动添加的 EXE 需重新选择路径。
- **删除容器**。保存文件、关闭窗口并等待容器退出，在「容器设置」底部点「删除容器」，核对编号后确认。此操作永久删除该容器的 C 盘、注册表、设置、程序坞入口和全部快照。请先将需要的文件复制到 D 盘或导出。其他容器、共享 D 盘和已下载的公共组件会保留。删除最后一个容器会自动新建一个待准备的空容器。

### 按容器切换 Wine 和驱动

在「Windows 应用 → 容器设置 → 运行时版本」选择版本。各容器共用 Winlator 11.3 根文件系统、Box64 0.4.4 和下载缓存，独立选择运行时。已创建的前缀保留原版本。升级 APK 不会自动迁移旧容器。可下载的版本由构建清单锁定，应用校验归档字节数、SHA-256 和加载器版本。

| 运行时 | 首次获取 | 适用范围 |
| --- | --- | --- |
| Wine 11.23 | 约 94 MiB | 新普通容器的默认选择 |
| Winlator Wine 10.10 | 基础包内置 | 离线使用和旧容器回退 |
| Proton 11.0-3 | 约 75 MiB | Kron4ek 的 Wine-Proton WoW64 构建 |
| GE-Proton 11-20 | 约 572 MiB | 从官方 x86_64 归档使用 Wine 运行时 |
| Proton-CachyOS 11.0，20261204 | 约 334 MiB | 从官方 SLR x86_64 归档使用 Wine 运行时 |
| Wine4Office 11.14 | 插件约 388 MiB | Office 容器的默认版本，可部署离线源 |

Proton 系列沿用应用自己的前缀管理和图形组件。没有运行 Steam、Proton 启动脚本、游戏专用修复脚本或反作弊服务。请单独验证目标程序。

从 2.0.0 升级后，首次启动 GE-Proton 或 Proton-CachyOS 时会自动更新对应的 Wayland 驱动，已安装的运行时和容器可以继续使用。键盘触控板的细小滚动会按窗口累积到整格，屏幕双指滑动在直接触控和触控板模式下均可滚动。

先保存工作并关闭目标容器。首次启用新版本时可以联网获取或点「导入离线归档并启用」。切换已有容器前会创建快照，在副本中替换 Wine 系统模块。请额外预留约两份容器空间和运行时解压空间。遇到兼容性问题可用「快照」恢复原前缀及版本。共享 D 盘和运行时文件不在快照内。其他容器可以继续运行。

在「容器设置 → 图形」选择驱动。设置自动保存，下次启动生效。

| 设置 | 可选项和适用范围 |
| --- | --- |
| 显示后端 | 默认 XWayland，也可选原生 Wayland。两个后端可在不同容器中并行，TAWC 将每个 Windows 主窗口显示为独立标签。 |
| 窗口缩放 | 默认跟随系统。也可选 100%、125%、150%、175%、200%、250%、300%。100% 表示一个 Windows 逻辑像素对应一个 Android 屏幕像素。 |
| Box64 预设 | 默认、稳定、兼容、均衡、性能。预设影响应用的动态翻译，Wine 系统服务使用默认参数。切换后出现闪退时可恢复默认。 |
| Vulkan | 可单独启用 Turnip，内置 Mesa 26.3.2 和 26.3.3，支持 XWayland 和原生 Wayland。 |
| OpenGL | XWayland 提供默认、Mesa softpipe、Zink 和实验性 Freedreno。KGSL 设备可选 Zink 通过 Turnip 加速。Freedreno 直连需要可读写的 MSM DRM 渲染节点和 Mesa 支持的 GPU。 |
| Direct3D 渲染 | 默认 Wine 内置。兼容的 Adreno 设备可下载约 6.4 MiB 的 GPU 组件，或导入 `wine-gpu.zip`，再选 DXVK 2.4.1 或 DXVK + VKD3D-Proton 2.14.1。后者增加 D3D12 支持。两者自动启用所选的 Turnip。 |
| DXVK 选项 | 选择 DXVK 或 DXVK + VKD3D 后，可设置 30、45、60、90、120 FPS 或不限，显存报告上限可选自动、512、1024、2048、4096 MiB，性能叠层可选关闭、帧率或详细统计。显存设置只改变报告值，不会预分配内存。DXVK 选项不控制 D3D12 的帧率。 |
| 音频与手柄 | 默认开启 Windows 音频。外接手柄默认关闭，启用后向当前容器转发单个 XInput 手柄的按键、摇杆和扳机，不支持振动。 |
| 中文输入 | XWayland 默认启用 Unicode 转发。原生 Wayland 使用输入法协议。候选词由 Android 输入法处理。 |

「更新驱动」支持 HTTPS 直链或导入本地文件。请从可信发布者取得 SHA-256 和 ARM64 Linux glibc 共享库。Turnip 需要支持 KGSL、Xlib 和 Wayland 的 `libvulkan_freedreno.so`，Mesa Xlib 需要带有 softpipe、Zink 和 Freedreno 的 `libGL.so.1`。Android Bionic 驱动 ZIP 无法直接使用。应用检查摘要、ELF 头和组件标识，无法据此判断来源可信或保证运行兼容。导入后在版本列表里手动选用，出现异常可切回内置版本。选择具体 OpenGL 渲染器后才显示 Mesa Xlib 版本。Office 部署固定使用内置 softpipe。

在标签页或独立窗口中调整 Android 窗口大小时，可调整大小的 Windows 主窗口会随可用区域重排。保存提示跟随主窗口。运行时可从悬浮菜单点「窗口缩放」临时修改当前窗口，选「容器默认」恢复。调整后不必重启程序。「恢复此容器的默认设置」只重置配置，保留应用与文件。

XWayland 下，Wine 用设备屏幕长边作为两个方向的虚拟显示范围，避免旋转、放大窗口或切换容器后裁掉新区域。按显示器分辨率选择独占全屏模式的应用可能读到正方形分辨率，建议优先使用窗口模式。GPU 输出经过共享内存复制。原生 Wayland 的相对鼠标移动和指针锁定仍有限制。游戏兼容性和性能取决于程序和设备，见[真机验证记录](docs/verification.md)。

### Windows 应用的选项

选中容器后，在「选项」中使用以下四个入口。界面参考 [Bottles](https://github.com/bottlesdevs/Bottles) 的容器详情页，Android 端使用原生 Compose 控件。

| 入口 | 操作 |
| --- | --- |
| `winecfg` | 直接打开所选容器的 Wine 配置窗口，可设置 Windows 版本、函数库和驱动器。显示后端、缩放和 Box64 仍在上方的「容器设置」中调整。 |
| 依赖项 | 打开「设置 → Wine 扩展」，安装 Wine4Office 插件或管理当前容器的 Winetricks 扩展。 |
| 快照 | 关闭目标容器后，命名并创建、恢复或删除本地快照。恢复和删除均需确认。 |
| 任务管理器 | 打开当前容器的 `taskmgr.exe`，查看进程或结束任务。结束前请保存文件。 |

每份快照完整复制当前容器的 C 盘、注册表、容器内的依赖项、快捷方式和设置。共享 D 盘、运行时、临时文件及其他容器不参与回滚。恢复时先在临时目录校验副本，再自动备份恢复前的容器，最后切换目录。请至少预留两份容器的可用空间。共享 D 盘上的安装程序如果已移走，恢复快捷方式后仍需重新导入。

### Wine4Office 插件（实验）

1. 打开「Windows 应用 → 依赖项 → 运行时插件」，选择「下载并安装」或「导入官方 .tar.zst 文件」。使用 [Wine4Office 0.1.11 RC2](https://github.com/ttv20/wine4office/releases/tag/wine4office-v0.1.11-rc.2) 的 x86_64 归档，约 388 MiB。建议为插件与第一个专用容器预留 5 GiB，另备 Office 安装空间。
2. 点「新建 Office 容器」，返回「Windows 应用」。新容器使用独立的 Wine 11.14 前缀，默认使用 XWayland 和 Mesa 软件渲染。如果旧容器已有 Click-to-Run 服务，但安装没有完成，可在该容器的 Microsoft Office 卡片上直接新建。旧容器与共享 D 盘的文件都会保留。
3. 在新建的 Office 容器点「从安卓导入 Office ZIP」，通过系统文件选择器选中下载目录的 `Office.zip`。支持压缩包内的 `Office/setup.exe` 和 `Office/Data`，也支持根目录的 `setup.exe` 与 `Office/Data`。导入会在 D 盘 Downloads 下新建独立的 `Office-ZIP-…` 目录，保留原 ZIP 和其他安装源。解压需要额外存储空间，导入上限为 16 GiB。已导入的安装源可供其他容器复用。

   如果已有解压好的安装源，也可以把 Office 部署工具 `setup.exe` 和整个 `Office` 目录放在 `D:\Downloads` 或 `D:\Downloads\Office` 下。也支持 `setup.exe` 与 `Data` 同级，例如 `D:\Downloads\Office\Office\setup.exe` 和 `D:\Downloads\Office\Office\Data\v64.cab`。保留 `Data` 下的版本子目录、CAB 和语言文件。只有在线引导程序 `OfficeSetup.exe` 时无法进行离线安装。
4. 新容器创建后还需至少 8 GiB 可用空间。点「安装离线 Office」，核对路径、版本号和语言，选择与安装源和许可匹配的产品，点「开始安装」。目前识别简体中文和英语的 64 位安装源，产品列表不代表兼容性承诺。应用会生成临时 XML，用 `setup.exe /configure` 启动，安装期间使用 Box64 默认预设。直接双击部署工具不会传入这些配置。
5. 安装窗口可能暂时消失。请在「Windows 应用」里查看阶段和等待时间，保持容器运行。应用会核对 Word、Excel 和 PowerPoint 三个程序文件，再报告安装结果。检测到程序文件仍需要完成 Office 首次设置。安装源缺文件时可补齐后点「重新检测」。若失败后留下 Click-to-Run 服务，请在新容器中重试。

**在支持 Turnip 的 Adreno 设备上试用 Office**。从 2.0.3 起，先关闭 Office 容器，在「容器设置」选择「XWayland」，将「OpenGL」设为「默认」，将「Direct3D 渲染」设为「Wine 默认」，然后打开「Vulkan · Turnip」。这会让 Office 使用 WineD3D 的 Vulkan 渲染器，无需下载 DXVK。关闭开关即可恢复默认软件渲染。新旧 Wine4Office 容器在没有运行进程时会自动补登记已有的常用字体。

从 2.0.4 起，关闭容器后首次启动会补齐 DirectWrite 的中日韩字体回退和五个 WinRT 类的注册，保留用户已有设置，无需重装 Office。离线部署时，如果组件注册所需的 MSI 服务或无窗口控制台进程被挂起，应用会核对进程状态和容器归属，再尝试恢复。

**2.0.10 的 Office 登录窗口和文档编辑**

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

### Wine 扩展与 Winetricks

选择 Wine 环境后，打开「设置 → Wine 扩展」，也可从「Windows 应用 → 依赖项」直达。首次安装 Wine 或升级后第一次进入 Wine，应用会从 APK 安装下列共享组件，无需联网。每个新旧容器首次启动时补齐缺失的字体别名，保留原来的映射。

| 默认组件 | 用途 |
| --- | --- |
| `cjkfonts` | 按 Winetricks 配方安装思源黑体 2.004R、GNU Unifont 13.0.06 和 65 个字体别名，覆盖简繁中文、日文、韩文。 |
| Wine Mono 10.1.0 | 为兼容 .NET Framework 的程序提供托管运行时。 |
| Wine Gecko 2.47.4 | 为使用 MSHTML 的 32 位和 64 位程序提供网页控件。WebView2 需要单独的运行时。 |

关闭目标容器后再点「安装」或「移除」。其他容器可以继续运行。三个可选字体包随 APK 提供。其余九项从 Winlator 下载，也可选择「导入离线文件」直接使用 `wine-addons.zip` 或对应的 `.tzst`，每次只装所选组件。请确认你有权使用相应的第三方运行库。

- **字体**包括 Liberation、文泉驿微米黑和文泉驿正黑。
- **运行库与图形**包括 Visual C++ 2005、Visual C++ 2010、DirectX 辅助库（D3DX 和 D3DCompiler）以及 DirectPlay。
- **音频与视频**包括 DirectSound、DirectMusic、DirectShow、Windows Media 解码器和 XAudio / XACT。DirectPlay、DirectMusic、Windows Media 解码器仅提供 32 位版本。

安装器在 Android 端执行选定的 Winetricks 配方和 Winlator 组件安装，当前不支持任意 Winetricks 命令。安装前保存同名原文件，移除时保留应用后来修改过的文件。安装中断后，下一次启动容器或修改扩展时自动恢复，可重新安装。DXVK、VKD3D 仍在「容器设置」中管理。

## v1.2.1：自由窗口渲染、高刷新率与关机反馈

[下载 ARM64 正式 APK 和 SHA-256 校验文件](https://github.com/northws/Mobile-Terminal/releases/tag/v1.2.1) · [验证记录](docs/verification.md#v121-正式包)

- 高密度平板的 UML 原生 Wayland 自由窗口默认使用自适应清晰度，减少不必要的像素绘制。需要更清晰的文字时，可在悬浮菜单选择「使用原始清晰度」。
- 窗口聚焦时请求最高 120 Hz，失焦时撤销请求。Wayland 跟随 Android 实际刷新率。120 Hz 不代表 ChatGPT 等应用持续达到 120 FPS。
- 设置页会提示还有多少个图形窗口需要关闭，并显示 UML 是否已接收关机请求。请等到界面显示「UML 已关机」再升级。

**从 v1.2.0 升级**：备份重要文件，正常关闭 UML 后覆盖安装 APK，不要卸载应用或删除磁盘。已更新到 v1.2.0 的会话工具无需重复安装。

## v1.2.0：登录跳转、多 Bash、剪贴板与触控板

[下载 ARM64 正式 APK 和 SHA-256 校验文件](https://github.com/northws/Mobile-Terminal/releases/tag/v1.2.0) · [验证记录](docs/verification.md#v120-正式包)

- **登录跳转**：UML 桌面应用通过标准 HTTP(S) 处理器打开 Debian Chromium。即使已有 Chromium 窗口，新链接也会打开新窗口。应用自己的回调协议仍由应用负责。
- **多开 Bash**：首次点击程序坞的「Bash」进入 UML 主控制台。之后每点一次新建一个独立 Bash，含主控制台共 8 个。标签共享磁盘，工作目录、环境变量和 PTY 各自独立。用会话栏切回已有控制台。
- **剪贴板**：「设置 → 外观与输入 → 与 Linux 同步文本剪贴板」默认开启。前台图形窗口支持双向纯文本同步。Bash 用 `Ctrl+Shift+V` 粘贴、`Ctrl+Shift+C` 复制可见文本，`Ctrl+C` 仍中断程序。关闭同步不会禁用手动复制粘贴。
- **触控板**：在「外观与输入」开启「触控板模式」，或从图形窗口悬浮菜单单独切换。单指移动光标，轻点左键，长按或双指轻点右键，双击后按住拖动，双指滚动。外接触控板可沿用系统指针。触控板模式把外接键盘按键优先交给图形程序。

新盘直接可用。已有 v1.1.1 盘请先备份并正常关机，覆盖安装正式版，再按[旧盘更新会话工具](docs/uml-runtime.md#旧盘更新会话工具)启用登录跳转和多 Bash。剪贴板和触控板无需更新客体工具。请勿卸载正式版或删除磁盘。独立测试包 Mobile Terminal (Test) 不与正式版共享数据。见[真机验证记录](docs/verification.md#beta-登录跳转与输入)。

## v1.1.1：修复电脑模式窗口最大化和还原时的黑边

[下载 ARM64 正式 APK 和 SHA-256 校验文件](https://github.com/northws/Mobile-Terminal/releases/tag/v1.1.1) · [验证记录](docs/verification.md)

修复窗口缩放后右侧和底部被裁切、静止页面工具栏缺失的问题。随包 Chromium 的 Wayland GLES 路径停用可能导致 VirGL 退出的 GPU 时间戳查询，保留硬件加速。菜单展开时还原窗口，菜单可能仍被截断，关闭后重新打开即可。

**旧盘升级**：先备份重要文件，正常关闭 UML 和其他会话，再覆盖安装正式包。Android 端的裁切修复直接生效。已有 UML 盘还需在程序坞选择「VirGL 加速」，按[离线升级说明](docs/uml-runtime.md#旧盘启用原生-wayland)更新 Wayland、GPU 工具和启动脚本，再重启 UML。无需删除磁盘或重装 Chromium。新建磁盘已包含这些改动。

### 复测入口

[9c208e4d 后续修复](docs/verification.md#beta-9c208e4d-审查修复)的主机回归使用 `python3 scripts/test-umnetx.py "$WARP_UPSTREAM_DIR/umnetx/umnetx.cpp"` 和 `WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan`。Android 端运行 `PerfStreamTest`，内存后备回归另见 [UmlRamTest 的构建要求](docs/uml-memory.md)。

对照 [f1bdc200 审查修复与验证范围](docs/verification.md#beta-f1bdc200-审查修复)，在 Linux 构建环境中运行 `bash scripts/test-host` 和 `WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan`。后者需要 Khronos 校验层。分别运行 `bash scripts/build-uml --core-only`、`bash scripts/build-uml-gpu` 和 `bash scripts/build-backend` 可重建对应组件。视频回收逻辑还需要重编 Chromium 和更新客体中的浏览器。Android 流式读取与桌面监听回归见 `PerfStreamTest`。

### 物理内存后备

v1.1.0 默认开启 **优先使用共享内存**。启动时，UML 根据宿主内存余量和映射能力选择 `memfd` 或临时文件。设置 → 资源与磁盘会显示实际后备。需要恢复原行为时，正常关闭 UML，关闭该开关后再启动。无需重建 Debian 盘。详见[内存策略](docs/uml-memory.md)和[四核固定工作量对照](docs/thetest.md)。

### 按宿主资源选择编译并发

在新版 UML Debian 盘里运行 `make -j"$(uml-jobs)"`。边编译边使用桌面时可用 `make -j"$(uml-jobs --interactive)"`。它综合客体可用核数、Android 启动时可读的核心上限及客体可用内存，不调整 Android 策略。手动指定 `-j8` 仍然可行，但 8 个 vCPU 不代表 8 个物理核都能调度。

荣耀平板上，8 线程反复切换内存权限的耗时中位数下降约 21%；固定并发 GCC 编译时间基本不变，Chromium 720p30 硬解仍明显丢帧。[实现与旧盘安装](docs/performance-review.md) · [实测和限制](docs/verification.md)。

### UML 空闲内存回收和写页预取

关闭桌面应用后，UML 会把成块的空闲物理页批量归还给 Android，不需要关掉整个 Debian 环境。4 KiB 并行模式还会缩小反复出现的短写入序列的预取窗口。两项随新版内核默认启用，不需要换盘或修改内存配额。回收不会删掉 Debian 文件，也不会回收仍在用的页。它主要改善释放后的占用，不保证降低应用启动峰值。

[实现和复测方法](docs/uml-memory.md) · [ChatGPT 和 Chromium 真机对照](docs/verification.md)

## v1.0.1：修复 UML 桌面应用因映射耗尽反复重启

[下载 ARM64 正式 APK 和 SHA-256 校验文件](https://github.com/northws/Mobile-Terminal/releases/tag/v1.0.1) · [升级与性能验证](docs/verification.md)

如果 ChatGPT 等桌面应用打开不久就重启并提示 OOM，即使 Android 仍有可用内存，也可能是单个进程的映射数量已到上限。新版 ARM64 UML 内核减少物理页复用时的映射碎片，并在宿主映射耗尽时按需重建。在荣耀 MagicPad3 Pro 上两次打开 ChatGPT，分别观察约 15 和 6 分钟，未再出现原有重启循环。此修复不能防止实际内存不足造成的退出。

从 v1.0.0 升级时，备份重要文件，正常关闭 UML 后覆盖安装，再启动 UML。无需换盘、增加内存、开启多核或修改 Android 系统参数。[修复原理](docs/uml-parallel.md#宿主映射与物理页连续性) · [内存回收与预取调研](docs/uml-memory.md)

## v1.0.0：UML 进程内多线程并行（实验）

主界面不再在左上角显示 Mobile Terminal，文件、更多、设置等操作仍在原处。系统应用名、通知和独立窗口标题不变。

ARM64 UML 可以让同一个进程的 pthread 和 OpenMP 线程同时执行用户代码。首次安装时，或关闭 UML 后进入「设置 → 资源与磁盘」，先选 4 核，打开「进程内多线程并行（实验）」并保存。启动后在资源页核对在线核数、运行模式和线程池状态。要求 2–8 个 vCPU 和 SECCOMP。默认关闭，已有 Debian 盘无需更换。仅建议用于可信程序。

频繁同步的任务可以先试 4 个工作线程。相对同样开启并行的 `bfbab85`，荣耀 MagicPad3 Pro（Android 17）上，256 阶段的四线程屏障测试在 4 vCPU 下由 15.63 降到 10.88 ms，8 vCPU 下由 29.60 降到 8.65 ms（只绑客体核）；8 vCPU 自由调度时由 27.53 降到 12.58 ms。这里复用同一进程的线程，测的是整轮计算和同步，不是应用整体加速比。

八线程 `gettid` 和混合系统调用的耗时分别降低 4.7% 和 3.6%。首次写页没有稳定改善，八线程权限切换慢了 6.6%。短轮询也可能增加功耗，因此不调整默认核数或开关。纯计算与频繁同步应分别测量，技术细节和历次结果见[真机验证](docs/verification.md)。

桌面交互另测[真实 Chromium 原生 Wayland 窗口](docs/uml-chromium.md#chromium-亲和性对照)，不要用纯计算结果推断浏览器响应。测试可用 `python3 scripts/test-uml-chromium-affinity.py --cpus 6 --pairs 3` 复现，要求已安装隔离预览包和配套测试 APK，运行前请关闭该预览包的会话。

本版已包含并行内核，无需另装补丁。固定 8 个 vCPU 时，本次真机上纯计算以 6 个线程最快；频繁同步以 4 个线程最快。首次写页的映射提交主要是小批次，单纯扩大批容量没有依据。详见[实测和限制](docs/verification.md)与[实现、gVisor 对照及复现](docs/uml-parallel.md)。重新构建请使用干净的 `WARP_UPSTREAM_DIR`，按锁定版本运行 `bash scripts/build-uml --core-only`，不要将新补丁叠到旧并行内核上。

## v0.4.0 端口映射与应用图标

- UML 关机后，打开「设置 → 端口映射」，把 Android 端口 `18081` 映射到 UML 端口 `8080`。启动 UML 后，本机浏览器可用 `http://127.0.0.1:18081` 访问监听 `10.0.2.15:8080` 的网页服务。仅支持本机 IPv4 TCP，其他 Android 应用也能访问。详见[示例与排错](docs/uml-runtime.md#端口映射)。
- 程序坞会在 Adwaita 和 Breeze 的更多目录查找图标。Konsole 和 KDE 系统设置在旧盘缺少图标时也能显示终端和齿轮图标。以上两项直接升级 APK 即可使用。

## 软键盘和桌面应用

UML 原生 Wayland 现在支持 Qt 5 的 `text-input-v2`。打开 Konsole，点窗口操作里的「显示软键盘」，可以切换中英文、选择拼音候选并用回车执行命令。KDE 系统设置搜索框和 GTK Mousepad 也已在荣耀平板上验证。更新 APK 即可使用合成器的输入修复，无需重装 Qt 或 Debian。

已有盘要使用 GTK 门户启动修复、程序坞入口识别、Turnip 大窗口回退和 VA-API 恢复，请[更新客体工具](docs/uml-runtime.md#旧盘启用原生-wayland)并重启 UML。Chromium 的切流重试需要[新版 ARM64 浏览器](docs/uml-chromium.md#在已有测试盘上试用)。新离线镜像已包含这些组件。完整测试条件与边界见[验证记录](docs/verification.md)。

## 桌面 GPU 兼容性

UML 原生 Wayland 图形窗口获得焦点后会向 Android 请求最高 120 Hz。系统决定活动和空闲时的实际刷新率，应用内容的帧率还取决于它提交新帧的速度。

在高密度平板的 UML 原生 Wayland 自由窗口中，应用默认使用自适应清晰度。悬浮菜单的「使用原始清晰度」可恢复当前窗口的原始缓冲区比例。最大化、分屏和 X11 沿用原有比例。详见[自由窗口和正常关机](docs/uml-runtime.md#自由窗口和正常关机)。

在 UML 原生 Wayland 下，从程序坞启动新安装的普通桌面应用会按需启动 VirGL。启动器可识别带标准资源目录的 ARM64 Electron 包。荣耀 MagicPad3 Pro 上的原版 VS Code 1.151.0 已通过窗口直显测试，Electron 45.7.0 探针通过 WebGL 1/2 像素校验。第三方应用仍受自身启动器、沙箱和运行库限制。

**在程序坞长按图形应用图标即可选择渲染方式**。短按仍然启动应用。已有应用和新安装的应用都支持单独记住选择，完整退出该应用后再打开即可生效。选择「默认」恢复原启动规则。UML 下的普通图形应用可选择 VirGL、Zink（系统 Vulkan 或 Turnip）和软件渲染。Chromium 的两个入口分别保存设置。Zink 和 ANGLE Vulkan 需要在 UML 关机后进入「设置 → 图形与显示」，选择 Wayland 并启用「客体 Vulkan ICD」。此前创建的磁盘需要[更新 Wayland 和 GPU 工具并重启 UML](docs/uml-runtime.md#旧盘启用原生-wayland)。

需要从命令行启动桌面 OpenGL 的程序可在关机时启用客体 Vulkan ICD，开机后点击「VirGL 加速」，运行 `uml-wayland uml-gpu --zink vulkan PROGRAM`，也可将 `vulkan` 换成 `turnip`。参见[应用兼容范围](docs/uml-runtime.md#第三方应用的图形驱动)和[驱动测试](docs/uml-cts.md#桌面-opengl-和-gles)。

在荣耀 MagicPad3 Pro 的 Adreno 840 上，Debian 原版 Mesa 22.3.6 通过两条 Zink 路径都创建了 OpenGL 4.6 Core 和 Compatibility 上下文。计算、曲面细分、间接绘制计数和镜像边缘采样通过了结果校验。不同 GPU 以实测为准，默认应用仍使用 VirGL。

安装了带 VA-API 的 FFmpeg 后，可用 `uml-gpu --vaapi` 单独试用 [H.264 硬件解码](docs/uml-runtime.md#实验性-va-api-解码)。当前限单参考帧、无重排的 Constrained Baseline，输出 NV12。Chromium 保留独立的 AHB 路径。构建运行 `bash scripts/build-uml-gpu`，再按原流程构建 UML 镜像和 APK。完整包和已有测试盘的结果见[验证记录](docs/verification.md)。

## 性能更新

此前的 beta 修复了视频切流、文件交换描述符泄漏、Vulkan 非一致映射、PTY 挂断空转、后端切换、快捷方式和独立播放窗口。终端按显示列编辑中文，合并普通 CRLF 事件并复用历史输出排版。荣耀 MagicPad3 Pro 上，异步和 ACK 各通过 100 次切流。两轮 10 分钟 1080p60 MP4 历史测试分别丢了 539/36,000 帧（第一轮，1.50%）和 232/36,000 帧（第二轮，0.64%）。构建和运行条件不同，不能从这两组数值推断某一项优化的收益。本轮复测了切流。[逐项验证记录](docs/verification.md)包含测试限制和调度对照。

可用 `bash scripts/build-uml-chromium` 构建带可选跟踪的客体浏览器，按[跟踪说明](docs/uml-chromium.md#gpu-trace-分析)分析 GPU 排队与 Viz 反馈。新旧端通过能力位协商 Vulkan 映射范围，旧盘需同步升级客体 ICD 和宿主 APK 才能使用新协议。

程序坞缓存应用图标，关闭 UML 后停止轮询。原生 Wayland 下的 Chromium GPU 可复用视频纹理和 Vulkan 导入对象。模式 6 直接传递 MediaCodec 原生同步文件，并按 600 帧统计 GPU 排队和导入耗时。专用 Chromium 也可为标记为低延迟的 H.264 分片视频请求 AHB 硬解。参见 [MSE 分片测试](docs/uml-chromium.md#mse-分片视频)、[视频验证方法](docs/uml-chromium.md#网页-sharedimage-实验入口)和[真机记录](docs/verification.md)。升级 APK 会保留已有磁盘。要使用全部视频优化，还需配套更新客体 Mesa、`uml-gpu` 和 Chromium。Vulkan 映射回读修复需要更新客体 `libvulkan_uml.so`。

Debug 和 Release 的 `scripts/build-backend` 都以 `cargo build --release` 和 Fat LTO 构建 ARM64 终端后端。Release 另启用 R8、资源压缩和 Baseline Profile。改动原生组件后，先用 `bash scripts/build-debug` 生成配套库和模板，再按下方步骤构建 Release。测试命令为 `WARP_TEST_WAYLAND_WSI=1 WARP_TEST_VK_EXTERNAL=1 bash scripts/test-host`，视频同步可单独用 `bash scripts/test-uml-video-sync` 验证。

## 安装与升级

首次启动选择运行环境，之后可在「设置 → 运行环境」切换。两份 Debian 和 Wine 各自保存数据。离开 Debian 前请保存工作并正常关闭会话和服务。从 Wine 切到 Debian 时，Windows 应用留在后台。切回 Wine 可继续操作已有窗口。

| 环境 | 系统要求 | 安装与使用 |
| --- | --- | --- |
| tawcroot | ARM64 Android 10 及以上 | 共享 Android 内核。首次联网安装 Debian 13，至少预留 600 MB，支持多标签、命令块和图形应用。 |
| UML | ARM64 Android 11 及以上，4 或 16 KiB 系统页 | 离线安装 Debian 12 和独立内核，安装 APK 后另留至少 3 GiB。支持 Docker、原生 Wayland、Chromium 和 Electron 运行时。 |
| Wine（实验） | ARM64，已在 Android 17 的 4 KiB 页设备上试用 | 基础包约 78 MiB，Wine 11.23 另需约 94 MiB，默认扩展解包后约 564 MiB，各容器共用。建议为首个容器预留 4 GiB。 |

从 v0.2.15、v0.3.0、v0.4.0、v1.0.0、v1.0.1 或 v1.1.0 升级请先正常关闭会话、备份重要文件，再覆盖安装。正式包 `dev.warpterminal.mobile` 关闭调试，沿用 v0.2.15 的 Android Debug 签名证书。已有 tawcroot 环境和 UML 磁盘可继续使用。旧盘要获得新版 `uml-gpu` 的 Chromium 亲和性策略，请另行[更新客体工具](docs/uml-runtime.md)。`dev.warpterminal.mobile.beta` 和 `dev.warpterminal.mobile.beta.preview` 是独立应用，正式版不会接管其数据。请在卸载测试包前导出所需文件。

### 界面和设置

Jetpack Compose Material 3 界面默认白底、天蓝色强调色。在手机设置页点右上角菜单打开分类抽屉，宽窗口常驻左侧分类。按所在环境显示设置项。

- 「外观与输入」切换主题、终端字号、快捷键、紧凑程序坞、图形应用键盘、文本剪贴板和触控板模式。默认打开图形应用时不自动弹出软键盘。
- 「资源与磁盘」在 UML 关机后可用。默认 1 核、2048 MiB、16 GiB。CPU 可选 1 到设备逻辑核心数，最高 64 核。内存可选 256 MiB 到物理内存总量，建议为 Android 留出余量。磁盘以整数 GiB 指定，最大 256 GiB，按需占用空间。保存后在下次启动扩容，不能缩小，扩容前请备份。详见[磁盘扩容](docs/uml-runtime.md#虚拟磁盘扩容)。
- 「图形与显示」管理加速、显示协议与 UML 前台常亮。「应用启动」管理 tawcroot 的 Chromium 渲染和兼容启动授权。「关于」显示应用及系统版本。

### UML 与图形应用

新装的 UML Debian 默认使用 systemd，预装 Flatpak 和桌面门户。关机后可在「资源与磁盘」切换启动方式。已有虚拟盘保持原样，详见[启动方式和旧盘升级](docs/uml-runtime.md#systemd-与-flatpak)。

新盘以 `desktop` 登录，可免密运行 `sudo` 并属于 `docker` 组，只运行可信应用。`~/Downloads` 对应 `/host/Downloads`。点程序坞的 Docker 启动服务后可执行 `docker run --rm hello-world`，首次拉取需要联网。关闭窗口后仍可回到客体。可从前台通知或设置正常关机。只有在没有其他 Bash 标签运行时，主控制台的 `exit` 才会关机。

程序坞收录带可见 `.desktop` 入口的应用及图标。新盘默认使用原生 Wayland。「Chromium」启动 Debian 版，「Chromium GPU」优先使用重编的 ARM64 Chromium 156.0.8078.149 和 ANGLE GLES。正式包不自动打开示例窗口或测试网页。手动启动 GPU 应用时先点「VirGL 加速」，再执行相应命令。

```sh
uml-wayland uml-gpu --chromium-uml https://www.bing.com/
uml-wayland uml-gpu --electron /path/to/app
```

客体 Vulkan ICD 默认关闭，仅在可信环境下启用。系统 Vulkan、Mesa Turnip、AHardwareBuffer 直显和 MediaCodec 网页硬解取决于驱动与系统版本。Vulkan 1.4 仍属实验支持，未通过完整一致性认证。早期实测和已知限制见[运行说明](docs/uml-runtime.md)、[Chromium](docs/uml-chromium.md)、[外部内存与同步](docs/uml-external.md)、[多平面 YUV](docs/uml-yuv.md)与 [CTS 子集](docs/uml-cts.md)。

## tawcroot 使用

### 程序坞与会话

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

- **运行环境** 中的 Debian 选项可补装 sudo 或联网安装 Mousepad 和中文字体。
- **图形与显示** 可开关自动硬件加速、重新检测 Wayland、X11 和 Chromium。关闭后新进程使用软件渲染。
- **Chromium** 默认依次尝试通过检测的原生 Wayland 硬件合成、XWayland 硬件合成、保留 WebGL 加速的软件合成。也可选择完全软件渲染。只有 WebGL 2 通过时提供单独选项。切换前先关闭已有浏览器窗口。用 `chrome://gpu` 查看合成状态。
- **Electron 应用** 使用 Wayland 软件渲染。Chromium 和 Electron 兼容启动均会关闭相应的应用沙箱，请只打开可信内容。首次确认时可勾选「记住此应用的选择」，程序坞和桌面快捷方式共用该偏好。可在对应设置页单独「恢复询问」。启动入口变化后会重新确认。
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
    libxshmfence-dev:arm64 python3-packaging python3-ply python3-yaml glslang-tools
```

通过 rustup 安装 Rust 1.94.0 及 `aarch64-unknown-linux-gnu`、`aarch64-linux-android` 目标。通过 Android SDK Manager 安装 `platforms;android-36`、`build-tools;36.0.0`、`ndk;27.2.12479018` 和 `platform-tools`。将 `ANDROID_SDK_ROOT` 指向 SDK。TAWC 的构建包装器使用 Gradle 8.12，已有同版本 Gradle 时可设置 `WARP_GRADLE` 为其绝对路径。

UML 额外需要 NDK `29.0.14206865`，可将 `WARP_UML_NDK` 指向解压后的 Linux r29。使用独立的 Linux x86_64 或 WSL2 构建环境。Mesa 26.3.2 需要 Meson 1.5.0 或以上。安装 `glslang-tools xz-utils python3-yaml python3-packaging bc libelf-dev e2fsprogs util-linux qemu-user-static binfmt-support cpio unzip curl gzip`，确认 `qemu-aarch64` 的 binfmt 注册带 `F`。`scripts/build-uml-image` 需要在该环境内以 root 挂载 loop 镜像并运行 ARM64 chroot，Android 端无需 root。为内核和镜像预留足够的 Linux 文件系统空间。`upstream/uml-debs.sha256` 锁定 Debian 软件包，如镜像站已经轮换版本，应从可信缓存补齐或审核后更新整个锁文件。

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

只迭代 CPU 和 UML 内核时可用 `bash scripts/build-uml --core-only`，不构建桌面和磁盘。`bash scripts/test-uml-parallel-host` 运行主机计算、映射和 Chromium 亲和性回归；ARM64 initramfs、全系统 QEMU 和 Android 同进程对照见[多核复现步骤](docs/uml-parallel.md#复现)。

`bash scripts/test-device --uml` 默认直连 Docker Hub。`bash scripts/test-device --uml --docker-hello` 在临时盘上单测锁定摘要的 ARM64 镜像，允许直连失败后从 DaoCloud 拉取。在调试镜像的 UML 控制台也可运行 `uml-docker-hello --allow-mirror`。详见[拉取范围](docs/uml-runtime.md#网络与-docker)。若设备无法访问 Docker Hub 而构建机可以，使用 `bash scripts/test-device --uml --docker-via-adb` 单独验证拉取和运行。该选项仅给本次仪器测试的临时磁盘提供 Docker Hub HTTPS 转发，保留 TLS 校验，结束后移除端口映射。测试输出包含 `umlStage`，最终应出现 `umlStage=verified` 和 `OK (1 test)`。图形操作需另外在真机上验证。

`--uml --gpu` 使用另一块临时盘，离线检查 Adreno 与客体着色器读回，和 Docker 测试分开执行。`--uml --media` 在离屏 GL 检查后运行硬件 AVC 往返测试。`--uml --vulkan` 在离屏 GL 检查后追加系统 Vulkan 固定计算和客体 ICD 提交。`--uml --turnip` 再使用私有 Turnip 驱动复测客体提交。`scripts/build-uml-gpu` 和 `scripts/build-uml-glx` 使用 TAWC 的 XCB 与 NDK r29 的 `glslc`，构建 Android 渲染器和客体 Xlib GLX、EGL、GLES 库，校验五个源码归档及七个 Debian 包。`scripts/build-uml-turnip` 另校验和交叉编译 Mesa 26.3.2。装有 `libvulkan-dev mesa-vulkan-drivers` 的 Linux 构建机可运行 `bash scripts/test-uml-vulkan`，用 Lavapipe 验证序列化、计算、离屏图形和错误输入。Mesa 默认使用 8 个编译任务，可用 `WARP_JOBS` 调整。

`scripts/build-uml-waypipe` 从校验过的 Waypipe 0.9.2 归档交叉编译 Android 和 Debian 两端，完整构建自动执行。安装 `qemu-user-static` 和 `libc6-arm64-cross` 并准备好 `wayland-guest.tar` 后，`scripts/test-host` 会测试 Wayland 消息分片、共享内存重建、局部更新和 `uml_scanout_v1` 消息转发。在有 Wayland 显示的构建机上执行 `WARP_TEST_WAYLAND_WSI=1 bash scripts/test-uml-vulkan`，用 Lavapipe 验证标准加载器、交换链和 12 帧窗口呈现。

`scripts/test-host` 在可用时启动临时 Xvfb，用模拟的 VirGL 资源测试实际 XCB 呈现、24/32 位像素、分块和回退。WSLg 的 `/tmp/.X11-unix` 可能为只读，此时会跳过该项。在专用的 root 构建环境可用私有挂载命名空间单独运行，不改动桌面显示。

```sh
unshare --mount --propagation private bash -c 'mount -t tmpfs -o mode=1777 tmpfs /tmp/.X11-unix && python3 scripts/test-uml-present.py'
```

工程需要联网获取锁定的上游提交、Gradle 依赖和 Cargo 依赖。上游缓存默认在 `.upstream/`，通过 `WARP_UPSTREAM_DIR` 可指定 Linux 文件系统上的专用缓存。构建产物目录可通过 `WARP_BUILD_DIR` 指定。

### Wine 离线包和设备测试

`scripts/build-debug` 和 `scripts/build-release` 调用 `scripts/build-wine` 构建 Wine 10.10 的显示和 Vulkan 模块、Wine 11.23 与 Proton 系列的适配模块、输入桥、Mesa Xlib 和两版 glibc ARM64 Turnip。APK 包含这些工具，Winlator 基础运行时和可选的 DXVK、VKD3D 分开安装。驱动构建目录可用 `WARP_WINE_BUILD` 指定。建议用 Debian 13 x86_64，ARM64 Vulkan 加载器需要 XCB 和 Wayland 支持。

```sh
bash scripts/pack-wine
bash scripts/pack-wine --gpu
bash scripts/pack-wine --addons
bash scripts/pack-wine --office
bash scripts/pack-wine --runner wine
bash scripts/pack-wine --runner proton
bash scripts/pack-wine --runner ge
bash scripts/pack-wine --runner cachy
bash scripts/pack-wine --drivers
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

`--runner` 在 `build/` 保留上游原始 `.tar.xz` 或 `.tar.gz`。构建 Wine 工具后，`--drivers` 在 `build/wine-drivers/` 导出两版 Turnip 和一版 Mesa Xlib、许可与 `SHA256SUMS`。`--wine --runner` 使用临时前缀测试 Wine 11.23 的取消、失败重试、驱动校验、双后端绘制、进程保护、切换与快照恢复。用 `WARP_WINE_RUNNER_ARCHIVE` 指定现成的 Wine 11.23 包。

用 `--wine --library` 验证 C、D 盘路径、程序坞移除与恢复、旧版容器编号迁移和删除中断清理。主机测试需要 UTF-8 文件系统编码，WSL 可用 `LC_ALL=C.UTF-8 bash scripts/test-host`。

前三个打包命令按[锁定清单](upstream/revisions.env)校验四个基础归档、两个 GPU 归档和九个扩展归档，分别生成 `build/wine-winlator.zip`、`build/wine-gpu.zip` 和 `build/wine-addons.zip` 并输出 SHA-256。可用 `WARP_WINE_CACHE` 指定 Winlator 缓存目录，用 `WARP_WINE_ZIP`、`WARP_WINE_GPU_ZIP` 和 `WARP_WINE_ADDONS_ZIP` 指向已有的离线包。`scripts/build-wine-addons` 在构建 APK 时另行下载并校验 WineHQ 共享包和字体资源，缓存目录可用 `WARP_WINE_ADDONS` 指定。构建主机需提供 Debian 的 `dpkg-deb`、`zstd` 和 `/usr/share/common-licenses`。

`scripts/pack-wine --office` 校验并保留官方原始文件 `build/wine4office-0.1.11-rc.2-x86_64.tar.zst`。运行 `--office` 设备测试时也可通过 `WARP_WINE_OFFICE_ARCHIVE` 指向已有文件。此用例验证校验失败、取消、重试、专用前缀隔离、Wine 版本、DirectWrite 中英文字形绘制、Direct2D 效果注册、五个 WinRT 类的激活工厂、Mono 和图形窗口。测试用例不含 Office，须另用自己的安装源验证文档。`--options` 与 `--wayland-options` 分别在两个后端验证快照恢复、依赖项和共享盘范围，并检查 `winecfg` 与任务管理器的实际画面。

设备测试会覆盖安装调试包并重启进程，请先保存工作、关闭测试包中的会话并保持屏幕解锁。前三组分别运行 XWayland、原生 Wayland 和混合容器的 `WineSessionTest`。接下来的两组 `WineResizeTest` 用 Win32 程序核对窗口外框、客户区、连续调整、缩放、重新绑定与鼠标命中，并通过 PixelCopy 核对重绘。GPU 测试用 MinGW 编译 `scripts/test-wine.c`，在两条路径上验证 D3D11 读回和窗口刷新、D3D12 队列同步、音频数据、模拟手柄和 DLL 恢复。`--addons` 同时编译 32 位和 64 位探针，检查安装中断、损坏归档、缺失修复、字体字形、VC100、Gecko DOM、Mono 编译执行和移除恢复。`--gpu11` 和 `--wayland-gpu11` 使用 Wine 11.23 与 Turnip 26.3.3，前者另检查 Zink 的 Adreno 渲染器和 OpenGL 清屏读回。所有用例均使用独立临时容器。窗口尺寸及 GPU 测试默认编译 x86_64 程序，设置 `WARP_WINE_TEST_ARCH=i686` 可测试 32 位程序。GPU 测试每次交替清屏并读回 2,048 次。Wine 10.10 测试使用均衡预设，Wine 11.23 测试使用 Box64 默认预设，可通过 `WARP_WINE_TEST_PRESET` 指定 `DEFAULT`、`STABILITY`、`CONSERVATIVE`、`INTERMEDIATE` 或 `PERFORMANCE`。

### 与已安装版本并存的测试包

给 Gradle 传入 `-PwarpIsolatedTest=true`，调试包将使用独立包名 `dev.warpterminal.mobile.beta.preview`，桌面显示为 **Mobile Terminal (Test)**。不传该参数时包名不变。两个应用各有自己的设置和 Debian 数据目录，不会共享主目录。用项目脚本从源码构建独立包时，可将产物另存到独立目录：

```sh
WARP_BUILD_DIR="$PWD/build/preview" ORG_GRADLE_PROJECT_warpIsolatedTest=true bash scripts/build-debug
adb install -r build/preview/mobile-terminal-arm64-debug.apk
```

若标准 beta 和预览包都在使用，改传 `-PwarpGpuTest=true`（或 `ORG_GRADLE_PROJECT_warpGpuTest=true`）可生成 **Mobile Terminal (GPU)**，包名为 `dev.warpterminal.mobile.beta.gpuqa`。也可用 `-PwarpGpu5Test=true` 生成独立的 **Mobile Terminal (GPU 5)**，包名为 `dev.warpterminal.mobile.beta.gpu5`。使用 `-PwarpWaylandTest=true` 生成 **Mobile Terminal (Wayland)**，包名为 `dev.warpterminal.mobile.beta.wayqa`。`-PwarpWaylandGpuTest=true` 生成 **Mobile Terminal (Wayland GPU)**，包名为 `dev.warpterminal.mobile.beta.wgpu`。各应用的数据互相独立。运行 `scripts/test-device` 前请先正常关闭对应测试包内的会话，仪器测试会重启该应用。

### 正式包构建

若完整离线镜像在 `compressDebugAssets` 报 `Java heap space`，可在本机构建用户的 `~/.gradle/gradle.properties` 把 `org.gradle.jvmargs` 的最大堆调整为 `-Xmx6144m` 并设置 `org.gradle.workers.max=2`。本轮打包在 6 GiB 堆与两个 worker 下通过。避免同时对同一 Android 构建目录执行清理、测试和打包。

按 [Chromium 构建说明](docs/uml-chromium.md) 准备 ARM64 浏览器归档并设置 `WARP_UML_CHROMIUM_TAR` 和 `WARP_UML_CHROMIUM_SHA256`，执行 `bash scripts/build-debug` 生成原生库及离线模板。通过受保护的环境变量提供 `WARP_RELEASE_KEYSTORE`、`WARP_RELEASE_ALIAS`、`WARP_RELEASE_STORE_PASS` 和 `WARP_RELEASE_KEY_PASS`，再执行 `bash scripts/build-release`。不要将密钥和密码放入仓库。

首次构建需要支持 loop 挂载的 Linux root 环境。脚本在独立挂载命名空间中加工模板副本，移除测试工具和示例页面，在 `build/` 下生成 `mobile-terminal-arm64-release.apk` 及其 `.sha256`。更新模板、工具或上游版本后将 `WARP_RELEASE_ASSETS` 指向新的目录。`WARP_TEST_UML_DISK_GIB=19 bash scripts/test-device --uml` 使用独立调试包的临时盘核对客体 ext4 容量。

## 工程资料

- [项目计划](docs/project-plan.md)
- [终端协议](docs/protocol.md)
- [上游与许可证](upstream/README.md)
- [验收记录](docs/verification.md)
