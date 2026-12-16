# Warp 安卓原生终端项目计划

## beta 的 UML 验收

1. ARM64 Android 11 以上首次选择环境，重启保留选择。每个 Debian 写入不同的标记，保存并关闭窗口后切换再切回，检查会话和文件。测试镜像中断、校验失败、重试以及 APK 更新保留旧盘。
2. 确认独立内核、PID 1 和 16 GiB 稀疏 ext4。验证默认 1 核、2048 MiB，旧预设迁移、边界值及无效输入。关机后保存任意有效整数，重启核对在线核心、内存和并行绑核计算。分别记录单核、多核及 ptrace 回退。用系统选择器在 `/host` 与 Android 文档间双向传送同名、中文名及二进制文件。
3. 运行 `mobile-terminal-verify` 检查 DNS、HTTPS、APT、Docker Hub 拉取和容器实际输出。分别记录设备直连和可选 ADB 转发拉取的结果。撤掉转发并重启后，用 `docker run --rm --pull=never hello-world` 验证持久缓存。验证未请求时服务未启动、关闭最后窗口后通知可重连、通知关机以及下次启动磁盘一致性。
4. 用 Mousepad 验证输入、保存确认与窗口重绑，xeyes 验证指针。Chromium 加载网页，Electron 示例接收输入。关闭窗口后检查 umnetx 是否在半关闭连接上持续占用 CPU。单独验证 Adreno、GLES 和 Android 表面像素。模拟器与真机结果分别写入[验收记录](verification.md)。
5. 用 `bash scripts/test-device --uml --gpu` 验证客体 EGL 着色器双帧读回和宿主 Adreno 身份。分别用 Debian 原版 GLX 与 GLES 客户端验证绘制，并用支持 `WM_DELETE_WINDOW` 的版本验证窗口关闭、重新启动、退出码和渲染进程回收。区分独立宿主演示、客体 VirGL 和浏览器软件合成。
6. 同机同一驱动切换 `UML_GPU_PRESENT=guest` 和 `host`。对照 `vec0` 双向流量、窗口内容变化、提交速率和正常关闭，保留局部更新、旧服务器和显式回读的兼容路径。
7. 从两个 GPU 入口分别验收 Chromium 和 Electron 的动态 WebGL 1/2 着色器、像素值和上下文存活，检查合成状态。检查 AHB 与 XCB 帧计数，区分整帧传输、显式读回和窗口缩放回退。
8. `--uml --turnip` 分别验收系统 Vulkan 固定计算、客体 ICD 系统驱动和 Turnip 的 SPIR-V 提交。核对 Qualcomm 厂商、后端名称和计算结果，分别检查离屏三角形中心与背景像素。窗口交换链、并发同步和通用应用兼容性单独验收。
9. 新装 UML 用原生 Wayland 打开 Mousepad、Chromium 和 Electron。验证输入、关闭确认、页面交互、双窗口重绑及关机回收。核对 TAWC `xwayland_running=false`、`x11_surfaces=0` 和本包没有 X11 套接字、Xwayland 进程。检查旧盘默认兼容、手动升级以及两种模式间的切换。单独记录 `wl_shm` 同步和 GPU 呈现的结果。
10. 原生 Wayland 用同尺寸 EGL 动画分别提交 120 帧，对照 `guest` 和 `wayland` 的 `vec0` 流量。交叉检查 VirGL AHB、TAWC 导入计数、色块方向和运动。用 Chromium 与 Electron 同时运行 WebGL 1/2，检查 ANGLE 渲染器、双帧像素、合成与光栅化，反复切换和关闭窗口，监测后台内存和句柄。
11. 通过标准 Vulkan 加载器创建 `wl_surface` 对应的交换链，用系统 Vulkan 和 Turnip 分别验证三图像 FIFO、acquire fence、二进制信号量和连续 90 帧呈现。对比同驱动 `guest` 和 `wayland` 流量。核对三个槽的同步文件、直显次数、颜色、SHM 计数与回退。用标准加载器验证实例 1.1、属性链、专用分配和第二个队列（若可用）。检查 Maintenance 3 描述符布局支持、16 位存储和可变指针特性链的往返。
12. 对照 `pool alloc`、`reuse`、`fence` 和 TAWC 导入。切回控制台超过 30 秒后重绑窗口，确认直显恢复。长时间保留后台 Chromium，定期记录应用和渲染子进程的 RSS、匿名内存、线程和 fd 数，单列进程重启及异常退出。用第三方 Electron 应用重复操作与关闭，检查保存流程、退出码、Waypipe 和客体进程回收。在 Chromium GPU 后台绘制时至少运行五轮，再反复打开和关闭 Chromium，验证最后只剩 Waypipe 监听器。
13. 在已启动的 UML 设置中切换前台常亮。操作系统超时值保持原值，控制台与图形窗口切换后继续常亮。检查关机、关闭选项、切换前台后释放窗口标志。区分休眠、采样中断和持续出帧。

14. 在两个驱动上核对客体 Vulkan 1.1 设备、图像格式列表、multiview、YCbCr 采样器、带偏移量的描述符更新模板、设备掩码和 `vkCmdDispatchBase`。分别记录标准加载器测试与 Vulkan CTS 覆盖范围。
15. 原生 Wayland 运行 `uml-gpu --chromium-vulkan vulkan` 和 `uml-gpu --chromium-vulkan turnip`。确认 ANGLE 报告对应的 Vulkan Adreno 驱动，WebGL 1 和 2 均能读回蓝、绿两帧。用 `chrome://gpu` 单独核实页面光栅化、窗口合成和视频加速，关窗后复测默认 GLES 入口。
16. `bash scripts/test-device --uml --media` 在独立临时盘完成硬件 H.264 往返，检查编解码器名称、帧数与像素误差。另用 FFmpeg 生成多切片码流，核对逐字节解码结果。测试截断输入与下一条连接，关机后检查私有套接字和线程释放。

17. 分别从系统驱动和 Turnip 的 1.4 入口提交计算。核对 `pNext`、同步屏障、时间线值和 1,024 项 SPIR-V 输出。拒绝未支持的设备地址请求，保留 1.1 入口回归。用独立 Dawn 验证 WGSL 计算和实际渲染像素，浏览器 WebGPU 独立验收。
18. 用 FFmpeg 生成已知帧数的 Annex B 视频，核对 MediaCodec 提交数、渲染回调数、播放耗时和客体像素字节数。中途停止后应能再次编解码。浏览器内嵌播放需要单独验证。
19. 在平板分辨率下验证 RGBA8 直接导入和 BGRA8 宿主 GPU 转换。核对两种格式的颜色、网络字节和同步日志。Chromium 的 ANGLE Vulkan 窗口合成需要在重编的浏览器上同时验证 GPU 合成、光栅化、WebGL 双版本和实际直显。

## 图形标签扩展

Android 会话服务持有 TAWC 合成器和每个 Linux 主窗口的标签状态。Bash 与应用列表共用 tawcroot 的 Wayland 和 X11 套接字绑定。Android 端只为当前图形标签绑定 `SurfaceView`。TAWC 保留窗口与弹窗，并通过原生回调通知 Android 新建、更新和移除标签。

图形程序和字体通过 Debian APT 单独安装。图形入口和终端共用 `/home/Debian`。图形示例用 Mousepad 验证 Wayland 文本输入与文件保存，用 xeyes 验证 XWayland 指针和 Bash 前后台启动。

## 首版交付

提供可侧载的 ARM64 Android 10+ APK、完整构建入口、固定上游版本、许可证和设备验收记录。用户首次联网初始化 Debian，之后离线打开两个 Bash 标签，运行命令或全屏编辑器，导入脚本并导出结果。

## 模块与数据

| 模块 | 职责 |
|---|---|
| `android/app` | Kotlin 与 Jetpack Compose 界面、安装和会话生命周期、终端输入、Android 文件选择器 |
| `backend` | GNU/Linux ARM64 程序，持有 Bash、真实 PTY 和 Warp 解析器 |
| `upstream` | Warp、TAWC 的固定提交号、来源与许可证说明 |
| `scripts` | 环境检查、依赖准备、打包和测试 |
| `docs` | 协议、阶段验收与验证记录 |

tawcroot 随 APK 安装至 Android 原生库目录，启动 Debian 内的后端。安装器在临时目录验证并展开 rootfs，执行 Bash 握手自检，再提交环境。失败后保留可重试的下载。用户主目录独立挂载为 `/home/Debian`，`/home/warp` 兼容路径指向同一份数据。Bash、TUI 和图形应用默认使用普通用户 `Debian`。初装包括 `sudo`，旧环境可联网补装。

每个标签运行一个后端及一个 Bash PTY。后端通过 Warp 的 Bash 事件标记命令开始、结束与提示符，经版本化标准输入输出帧与 Android 通信。Android 服务保留会话，界面重连时读取当前状态。全屏应用使用终端网格。文件输入输出使用系统文件选择器和流式复制。

## 接口与恢复

- 固定依赖的两种构建目标分别为 Android `arm64-v8a` 的 tawcroot，以及 Debian `aarch64-unknown-linux-gnu` 的 Warp 后端。APK 包含两份二进制及默认安装镜像的 SHA-256。Debian 的初次下载和 apt 安装发生在设备上。
- 安装进度报告下载、校验、解包、软件包和 Bash 自检。下载支持 HTTP Range，校验失败时清除该归档。只有校验和解包均完成才记录暂存状态，软件包安装重试可复用该目录。活动 rootfs 与用户主目录分别保存，最后通过目录重命名提交。
- 后端每次启动生成 Warp shell 会话标识。应用经过版本握手，读取 Bash 的提示符结束标记后启用输入。跨端消息定义见 [终端协议](protocol.md)。
- 命令块保留最近 100 条，每块限制为 64 KiB 文本。原始终端流交给 VT 网格处理应用模式、颜色和光标。后台服务覆盖最多八个独立标签，标签显式关闭时回收其 PTY。
- 文件选择以打开的目录描述符定位路径，选定的导出目标必须是普通文件。导入使用独占创建，同名时追加编号。取消时清理本次产生的不完整文件。

## 阶段与验收

| 阶段 | 验收 |
|---|---|
| 0．建立工程 | 锁定上游，环境检查识别工具和设备，干净构建生成 APK |
| 1．真实终端 | ARM64 手机收到 `printf '你好\n'` 与 `false` 的独立命令块和退出码，`Ctrl+C` 可中断 `sleep` |
| 2．安装恢复 | 下载中断、校验失败和解包中止均可恢复，飞行模式下仍可启动，APK 升级后主目录文件哈希一致 |
| 3．手机交互 | 两个标签各自保留 Bash 状态，中文可一次提交，`vim` 可保存，横竖屏、软键盘和应用切换后接续会话 |
| 4．文件交换 | 中文文件名与二进制文件往返时 SHA-256 一致，重名保留两份，取消后清除临时文件 |
| 5．打包交付 | 验证 APK 签名及 SHA-256，提供构建说明、实测机型和验收记录 |
| Chromium WebGL | 荣耀平板分别验证 WebGL 1 和 2 的着色器与像素读回，核对 `chrome://gpu` 的 Adreno 渲染器，在飞行模式下冷启动复验，并单独检查软件启动 |

主机优先检查真实 PTY 与 Warp 事件链路、帧分片、安装失败恢复和文件名约束。Android 真机用于验证 tawcroot、软键盘、后台生命周期及系统文件选择器。

### 标签全屏与外观验收

- 在命令块、原始网格、Vim 和图形标签分别进入全屏：隐藏系统栏和应用栏，仍可中文输入并使用对应快捷键或图形键盘。边缘滑动可临时显示系统栏；返回先收起输入法，再退出全屏。
- 输入未提交命令并回看旧输出，往返全屏后验证草稿及滚动位置。旋转设备保留当前标签的全屏状态；当前标签关闭或焦点转到新标签后恢复普通布局。图形编辑器未保存的内容不因全屏往返而消失，关闭窗口仍能选择保存或取消。
- 在同一 Bash 比较 `echo $$` 与 `stty size`：往返全屏及改变字号不改变 PID；在未到行列上限的视口中，行列数随可用尺寸、文字大小变化。Vim 在当前会话重新排版。
- 逐一检查三种主题的命令卡片、选中标签、系统栏图标与设置对话框；比对着色命令输出，确认 ANSI 色值不变。切换字号立即生效，重启仍保留；「恢复默认」还原默认薄荷及标准字号。
