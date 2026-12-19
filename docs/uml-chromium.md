# UML 下的 Chromium GPU

> v0.3.0 正式包保留图形驱动、浏览器和 Electron 运行时，Chromium 默认打开空白页。「VirGL 加速」只启动渲染服务。下文的 beta 示例窗口、测试页、探针及 `mobile-terminal-verify`、`uml-docker-hello`、`uml-webgpu` 等验收工具仅适用于相应调试镜像。正式版启动方法见 [README](../README.md)。

最终 Beta17 调试 APK 的新盘同时保留 Debian Chromium 和重编的 Chromium ARM64 156.0.8078.149。原生 Wayland 下，程序坞「Chromium GPU」检测到 `/opt/chromium-uml/chrome` 后使用重编版，默认走 ANGLE GLES 和 VirGL。普通「Chromium」使用 Debian 版。覆盖安装 APK 保留旧磁盘和浏览器配置。旧盘可选择[单独安装重编版](#在已有测试盘上试用)。本文的 `uml-` 测试模式选择重编版，其他模式选择 Debian 版。

先在「设置 → 图形与显示」选择原生 Wayland。需要 Vulkan 时，在关机状态同时启用「客体 Vulkan ICD」。启动「VirGL 加速」，保留控制台。旧盘请先[更新客体工具和启动脚本](uml-runtime.md#旧盘启用原生-wayland)。这些实验入口使用进程内 GPU，保留渲染进程沙箱，限可信客体。

## GPU trace 分析

先在客体设置 `url` 指向测试页。每次运行前退出浏览器，并为每次运行单独保存日志。执行以下命令后，将 `trace.log` 复制到主机的仓库根目录。

```sh
UML_VIDEO_TRACE=1 UML_MEDIACODEC_STATS=1 uml-wayland uml-gpu --chromium-uml "$url" 2>trace.log
```

在主机运行 `python3 scripts/analyze-uml-video.py trace.log`。`UML-Frame` 记录客体收到 PTS 和 16 字节 UMV1 令牌后投递任务、GPU 开始处理和导入提交的时刻。脚本按匿名 mailbox 哈希和 PTS 匹配 `UML-Viz`，再按提交进程 PID 和 `frame_token` 匹配 `UML-Present`。耗时使用客体 `TimeTicks`，以微秒为单位，按 PTS 分开统计起播十秒和稳态的 P50、P95、P99。`no_submit` 表示未观察到 Viz 提交。时间线不包括 Android 解码器输出和物理面板显示。

默认由一个调度者合并处理队列。单独设置 `UML_VIDEO_SERIAL_IMPORT=1` 测串行调度，或设置 `UML_VIDEO_BOUNDED_IMPORT=1` 让每轮最多处理 4 个 FIFO 任务，包含回调。设置 `UML_VIDEO_ASYNC=0` 可独立测试旧版 ACK 路径。

切流测试页 `graphics/video-switch.html` 需要同源服务通过 `GET /sample` 提供 H.264 MP4，并接收 `POST /report`。页面使用两个 Blob URL，覆盖快速切流、seek、EOS 重播和 5.5 秒间隔。`scripts/test-uml-video-trace.py` 覆盖匹配歧义、重复 token、缺失提交和乱序反馈。

## Bing 对照测试

从系统选择器导入仓库的 `scripts/benchmark-uml-chromium.cjs`。用独立临时目录给 `desktop` 用户读取权限。脚本启动全新的 Chromium 用户目录，经私有 DevTools 管道获取 GPU 状态，不打开调试端口，不读取已有会话。两次测试间应等待浏览器正常退出。

```sh
bench=$(mktemp -d)
install -m 644 /host/Downloads/benchmark-uml-chromium.cjs "$bench/test.cjs"
chmod 755 "$bench"
for mode in auto off auto; do
    uml-wayland env UML_CHROMIUM_AFFINITY="$mode" /usr/local/lib/uml-webgpu/node "$bench/test.cjs" www
done
```

末尾 `www` 打开 `https://www.bing.com/`，`cn` 或省略则打开 `https://cn.bing.com/`，允许站内重定向。加载计时从 CDP 导航开始，到检测到 Bing 搜索框且 `readyState=complete`，轮询间隔 400 ms。随后等待 2.2 秒，连续做三轮约 6.2 秒的往复滚动。记录 `requestAnimationFrame` 回调间隔的中位数、P95、最大值和超过 100 ms 的次数。回调间隔并不等于面板显示帧率。比较时要核对页面高度、网络首字节时间、窗口大小和缓存状态。`off` 只取消 Chromium 的 CPU 亲和性调整，仍使用同包的网络和 GPU 实现。

脚本还记录每轮网页长任务数量、最长耗时，以及 CDP 渲染进程的 Task、Script、Layout、RecalcStyle 累计时间差，单位为毫秒。各项可能重叠，不能相加。

在电脑模式用 `UML_BENCH_SCROLL_GESTURE=1` 可改用 CDP 鼠标滚轮手势。脚本继续通过 `requestAnimationFrame` 计时。报告分别比较鼠标手势与页面脚本滚动，因为两种方法触发的网页工作不同。两者都应等待软键盘收起，配合 `UML_BENCH_MIN_VIEWPORT_HEIGHT` 拒绝缩小的视口。滚动计时期间，页面转入后台、窗口尺寸变化或设备像素比改变都会使该轮失败。

`travel` 记录每轮实际观察到的最大与最小 `scrollY` 之差，单位为 CSS 像素。首页内容只有一屏时，脚本保留加载数据，并以非零状态结束。可另用 `results` 访问 `https://cn.bing.com/search?q=Chromium`，等 6 秒后滚动。搜索结果和首页分开比较。`uml-www`、`uml-cn` 和 `uml-results` 运行相同测试，使用 `/opt/chromium-uml` 中的重编版。

## 最大化冷启动

先将 Android 主窗口最大化，再打开新的 Chromium GPU 窗口。若软键盘自动弹出，收起并确认浏览器恢复完整高度。用本页的本地测试入口排除网络影响。每轮使用独立 Chromium 配置，记录连续两组约 6.2 秒的滚动回调间隔。荣耀 MagicPad3 Pro 平板在 DPR 3 时用 680 CSS 像素作为最低高度，其他设备按实际窗口调整。

```sh
uml-wayland env UML_BENCH_MIN_VIEWPORT_HEIGHT=680 /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-maxprobe
```

同时检查 `UmlDisplay wayland` 的实际 AHB 尺寸、`fallback` 计数和 `UML-WL direct`。滚动回调时间只反映浏览器侧。新版 Chromium ARM64 的 ANGLE GLES 窗口支持 EGL 分数缩放，启动器通过归档 `uml-capabilities.txt` 中的 `wayland-egl-viewport-v1` 启用该特性。用 `UML_CHROMIUM_FRACTIONAL=0` 对照整数缩放。Debian Chromium、没有该标记的旧重编版、ANGLE Vulkan 和 Electron 沿用整数路径。

## WebGL 和 ANGLE

`webgl` 和 `uml-webgl` 分别用 Debian 版和重编版测试 WebGL 1 和 2。两个上下文均须报告 Adreno，读回预期的蓝、绿两帧，在动画开始后仍保持有效，并且浏览器须开启 GPU 合成和光栅化。第三条额外要求 ANGLE 的两个渲染器字符串都包含 Vulkan。可以将 `vulkan` 改为 `turnip` 另测。脚本将 ANGLE 的窗口创建失败和 Vulkan 内部错误计为失败。仍须核对实际窗口、Android 日志和关闭过程，避免仅凭离屏像素判定成功。ANGLE Vulkan 窗口受[客体 Vulkan WSI](uml-runtime.md#vulkan-和-turnip-的范围)尺寸限制，验收时记录实际尺寸和 `bgra=1`、`sent=1`。`chrome://gpu` 的独立 Vulkan 项可以显示禁用。

```sh
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" webgl
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgl
uml-wayland env UML_VK_DRIVER=vulkan UML_ANGLE_VK_WAYLAND=1 /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgl
```

Electron 可从程序坞点「Electron GPU」，或在控制台运行 `uml-wayland uml-gpu --electron`。内置测试页没有输入框，显示 Adreno、WebGL 1/2 验色及 GPU 合成和光栅化状态。普通 Electron 示例的输入框会自动聚焦，适合另行测试软键盘。Electron 45.7.0 的实测覆盖 ANGLE GLES 和正常关窗，未覆盖 Electron 的 Vulkan、WebGPU 和网页 MediaCodec AHB 路径。

## 浏览器 WebGPU

重编版的浏览器测试使用 Dawn Vulkan 和 ANGLE GLES。启动器启用 `UML_DAWN_STAGING=1`，通过 Skia 复制纹理。按下文自动测试或直接打开测试页。切换驱动前先正常关闭所有重编版窗口。测试页显示的渲染器属于 WebGL 2，搭配宿主日志确认 Dawn 实际使用的 Vulkan 驱动。另用 [Vulkan WSI 窗口测试](uml-runtime.md#vulkan-和-turnip-的范围)验收客体交换链。

```sh
uml-wayland env UML_VK_DRIVER=vulkan uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
uml-wayland env UML_VK_DRIVER=turnip uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
```

以下三条命令用于对照 Debian Chromium 和独立 Dawn。

```sh
uml-wayland uml-gpu --chromium-webgpu
uml-webgpu vulkan14
uml-webgpu turnip14
```

第一条在独立配置目录用 `--use-webgpu-adapter=opengles --force-webgpu-compat` 运行 `webgpu.html`，也可在命令末尾指定网址。页面要求 `navigator.gpu`、非回退适配器、1,024 个正确的 WGSL 计算结果、画布绘制和 3,790 个正确的非边缘像素。页面另列 WebGL 2 的渲染器，仅供对照。适配器为空、返回软件回退或像素不符均算失败。当前有间歇性 `TransferBuffer::Initialize` 或 `AllocateRingBuffer` 失败。后两条使用 Node 和独立 Dawn，不能代替浏览器验收。

用上文的临时目录和同一个测试脚本可自动检查是否通过。每次调用新建用户目录，关闭浏览器后删除。`webgpu` 测 Debian 版，`uml-webgpu` 测重编版。失败返回非零，不自动刷新或重试。

```sh
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" webgpu
uml-wayland env UML_VK_DRIVER=vulkan /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgpu
uml-wayland env UML_VK_DRIVER=turnip /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgpu
```

## 视频验收

在带 FFmpeg、ffprobe、libx264 和 Node 的构建机生成测试文件。第一条生成普通多切片裸流，第二条另生成含 B 帧、乱序 PTS、压缩访问单元与参考像素摘要的测试数据。第三条生成用于 Chromium 原生视频文档的 4 秒 MP4。

```sh
ffmpeg -f lavfi -i testsrc2=size=352x288:rate=24 -frames:v 24 -c:v libx264 -bf 0 -x264-params slices=4 -f h264 clip.h264
node scripts/test-uml-media-pts.cjs --generate sample.json
ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=24 -frames:v 96 -c:v libx264 -pix_fmt yuv420p -bf 2 -movflags +faststart avc720.mp4
```

将 `clip.h264`、`sample.json` 和 `scripts/test-uml-media-pts.cjs` 用系统选择器导入，在 UML 中运行。第一条播放命令关窗后再执行下一项，MediaCodec 桥一次服务一个流。

```sh
video=$(mktemp -d)
install -m 644 /host/Downloads/{clip.h264,sample.json,test-uml-media-pts.cjs} "$video/"
chmod 755 "$video"
uml-wayland uml-gpu --chromium-video 352 288 24 "$video/clip.h264"
/usr/local/lib/uml-webgpu/node "$video/test-uml-media-pts.cjs" "$video/sample.json"
```

`--chromium-video` 只接收指定的本地逐行 Annex B H.264 裸流，尺寸须与码流相符。它以 `desktop` 身份运行 `uml-media decode`，通过客体内部回环地址的随机路径向单个 Chromium 窗口提供一次数据流，使用 `VideoFrame` 和 Canvas 显示。此路径没有音频和跳转，仍有 I420 拷贝。要求看到硬件解码器名称和「播放完毕 · 24 帧」。第二条测试 UMV1 模式 4，验证每个输出帧的 PTS、EOS 排空、帧数和整个 I420 流的 SHA-256。普通网页的 `<video>` 使用下述重编版单独验证。

Android 13 以上可用同一段 720p 测试片比较两种呈现路径。在构建机转换封装，不重编码。通过系统选择器导入 `avc720.h264`，在 UML 控制台依次测试。执行后一条前先关闭前一条的窗口。

```sh
ffmpeg -i avc720.mp4 -c:v copy -bsf:v h264_mp4toannexb -an -f h264 avc720.h264
```

```sh
install -m 644 /host/Downloads/avc720.h264 /tmp/avc720.h264
uml-media play-ahb 1280 720 24 </tmp/avc720.h264
uml-wayland uml-gpu --chromium-video-ahb 1280 720 24 /tmp/avc720.h264
```

两条命令都用 Android MediaCodec 解码，第二条额外打开 Debian Chromium 控制页。Android 独立图层显示视频。检查图像、播放时长、解码器名、`submitted=96 committed=96 pixel_bytes=0` 和页面报告。合成器提交回调只证明事务已接收，实际呈现需另查 SurfaceFlinger 的 `UML-AVC` 图层。Android 可选择硬件叠加或 GPU 合成。两种入口均要求逐行、固定帧率 Annex B，暂不支持音频和跳转。关闭控制页或点击「停止播放」可中止播放。

若要单独检查网页解码，另准备 `desktop` 可读的 H.264 MP4，例如 `/tmp/clip.mp4`。脚本在客体回环地址提供含 `<video>` 的网页，暂停后跳到中点，等待跳转完成，再回到开头播放至结束。它记录总帧数、丢帧数，通过 DevTools 的 Media 事件检查解码器名字和平台状态。要求计时区间内 `playbackFrames > playbackDropped`，并报告 `MediaCodecVideoDecoder` 和 `platform true`。Debian 版作为软件对照，应返回非零。通过选择器导入上面生成的 MP4。`frames` 和 `dropped` 包含跳转期间的解码。`playbackFrames` 和 `playbackDropped` 取回到开头后、开始播放前至结束的计数差，`playbackMs` 是这段播放的实际耗时。不要把总计直接除以 96。较小的视频可能选择软件解码，352×288 样本实测使用 FFmpeg。

```sh
install -m 644 /host/Downloads/avc720.mp4 /tmp/clip.mp4
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" video /tmp/clip.mp4
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-video /tmp/clip.mp4
```

### Chromium 亲和性对照

**真机自动化。** 先安装同一代码版本用 `-PwarpIsolatedTest=true` 生成的调试 APK 和 Android 测试 APK。关闭 Mobile Terminal (Test) 的已有会话，保持平板解锁、方向不变，不要遮挡或切走测试窗口。以下命令使用 `ANDROID_SERIAL` 选择设备，可另传 `--adb-port`。每次测试在预览包内创建独立的 16 GiB 稀疏 Debian 盘，启动前台 Activity 和实际 Wayland 合成器，结束时要求 UML 退出码为 0、ext4 为 clean 且无需回放日志。仅对专用测试包运行，不会替换正式应用的盘。

```bash
python3 scripts/test-uml-chromium-affinity.py --cpus 6 --pairs 3 --output build/wayland-input.json
python3 scripts/test-uml-chromium-affinity.py --cpus 6 --pairs 3 --mode uml-affinity \
    --video /path/to/720p30.mp4 --output build/wayland-video.json
```

`--pairs 3` 的顺序为 auto、off、off、auto、auto、off。改变的是浏览器亲和性，不是 UML 并行开关。默认 3 GiB 内存和 4 个同一 Node 进程的计算线程。私有 CDP 管道核实新 profile、Wayland 启动参数和唯一浏览器 PID，再查 `/proc/<pid>/status`，不扫描其他浏览器。客体等到真实 `GraphicsView` 绑定且有焦点才开始测量；Android 核对单顶层窗口、无 X11 surface 和合成帧计数增长。每轮统计 120 次 CDP 指针输入的处理延迟及第二次页面回调的 P50/P95/P99。不是手指触屏到屏幕显示的端到端延迟。

`--video` 额外上传一段不超过 32 MiB 的本地 MP4，建议 20 秒 H.264、720p30。临时客体回环 HTTP 提供带 Range 的同源视频；点击和播放共享同一页面，后台计算持续到二者都完成。`playbackDropped/playbackFrames` 是从调用 `play()` 前到 `ended` 的 `getVideoPlaybackQuality()` 计数增量，既不是 rAF 长间隔次数，也不是面板丢帧。比较时须核对片源 SHA-256、解码器、平台标识与视口。两种测试的交互结果不能直接合并。见[真机数据与局限](verification.md)。

重编版 `uml-affinity` 视频组还要求 CDP 的解码器为 `MediaCodecVideoDecoder` 且平台标识为真。可用 `--workers 1` 与默认 4 线程对照，或用 `--first off` 反转先后顺序。本次 720p30 在叠加点击和后台计算时掉帧严重，即使降低计算线程数也未消除，不建议把该组合当作纯播放场景。

**手动复现。**

在 ARM64 真机上固定 6 或 8 个客体 vCPU、内存、屏幕方向和原生 Wayland 窗口尺寸。先从程序坞启动 Wayland 应用以开启图形连接，退出该窗口后将 [benchmark-uml-chromium.cjs](../scripts/benchmark-uml-chromium.cjs) 拷贝到客体 `/tmp/benchmark-uml-chromium.cjs`。用同一个内核和并行配置交错运行 `auto` 与 `off`，每种至少重复三轮。每次使用独立的浏览器配置，保持测试窗口在前台。随 Debian 安装的 Chromium 用 `affinity`，重编版用 `uml-affinity`。

```sh
cpus=$(cat /sys/devices/system/cpu/online)
uml-wayland taskset -c "$cpus" env UML_CHROMIUM_AFFINITY=auto UML_BENCH_BACKGROUND_WORKERS=4 \
    /usr/local/lib/uml-webgpu/node /tmp/benchmark-uml-chromium.cjs affinity
uml-wayland taskset -c "$cpus" env UML_CHROMIUM_AFFINITY=off UML_BENCH_BACKGROUND_WORKERS=4 \
    /usr/local/lib/uml-webgpu/node /tmp/benchmark-uml-chromium.cjs affinity
```

`affinity` 输出记录浏览器和测试进程的实际 CPU 集合、120 次本地指针输入到处理函数和第二次 `requestAnimationFrame` 的延迟分布、回调间隔及后台整数计算吞吐。后台工作线程属于同一个 Node 进程。将 `UML_BENCH_BACKGROUND_WORKERS` 设为 `0` 可做空闲对照。回调计时止于 Chromium 渲染进程，物理显示时间需另查合成器。用相同两种亲和性和同一段本地 MP4 运行 `uml-video /tmp/clip.mp4`，在视频测试输出里比较 `playbackDropped` 和 `playbackFrames`。

### 独立 MediaCodec 纹理测试

在具备 ARM64 交叉编译器、EGL、GLES、ffprobe 和带 libx264 的 ffmpeg 的构建机运行 `bash scripts/build-uml-video-test`。将 `build/uml-video-test`、`build/uml-video-test.annexb` 和 `build/uml-video-test.annexb.bframes` 通过系统文件选择器导入。流中每个 Annex B 访问单元前都有 4 字节大端长度。`.bframes` 在长度后另加 4 字节大端显示序号，按解码顺序发送。先在程序坞启动一次 VirGL，再在使用 `v17r8` 工具的 UML 控制台执行下列命令。

```sh
install -m755 /host/Downloads/uml-video-test /tmp/uml-video-test
uml-gpu env UML_GPU_PRESENT=wayland EGL_PLATFORM=surfaceless /tmp/uml-video-test </host/Downloads/uml-video-test.annexb
uml-gpu env UML_GPU_PRESENT=wayland EGL_PLATFORM=surfaceless UML_VIDEO_NO_READBACK=1 /tmp/uml-video-test </host/Downloads/uml-video-test.annexb
uml-gpu env UML_GPU_PRESENT=wayland EGL_PLATFORM=surfaceless /tmp/uml-video-test --bframes </host/Downloads/uml-video-test.annexb.bframes
uml-gpu env UML_GPU_PRESENT=wayland EGL_PLATFORM=surfaceless UML_VIDEO_NO_READBACK=1 /tmp/uml-video-test --bframes </host/Downloads/uml-video-test.annexb.bframes
```

每种样本先逐帧抽查一个像素，确认 96 帧红蓝交替，再关闭像素取样。带 B 帧的样本还要核对显示时间戳和 EOS 排空结果。四轮都要求拒绝重复令牌，`UmlMedia` 日志应为 `published=96 retired=96 failed=0 expired=0 pixel_bytes=0`。这里的 `pixel_bytes` 只统计解码协议的像素负载。此测试不经过浏览器。

### Android Vulkan 视频转换

`v17r8` 的渲染器在收到有效帧令牌后，只为尚无视图引用的目标 RGBA8 纹理绑定 AHB。Vulkan 用 `VkSamplerYcbcrConversion` 采样 MediaCodec 的 Android 外部格式，按实际裁剪直接写入该纹理。Android GPU 执行一次色彩转换，UML 与 Android 之间只传压缩码流、令牌和控制信息。窗口合成使用另一块 scanout AHB。显示浏览器整窗不等于将解码器的 YUV 图层直接交给硬件叠加。

检查 `UmlDisplay` 中的 `video VK pipeline`、`video vulkan frames` 和 `gpu_wait=1 fence=1 status=0`。EGL 导出前序命令的同步文件，Vulkan 提交后导出完成信号，一份交给 EGL 等待，另一份交给解码器异步释放。各在途槽分别持有图像与退休栅栏。已有视图引用或 Vulkan 导入失败时改用共享 GLES 上下文，日志为 `video texture frames`。在上述纹理测试中设置 `UML_VIDEO_PREATTACH=1` 可强制已有视图，复测 GLES 和纹理内容。Android 独立测试见 [多平面 YUV](uml-yuv.md)。

每个独立 VirGL 渲染进程在切换 EGL 上下文后检查最近一次视频写入的完成信号，并按上下文和帧去重。若信号尚未完成，向新上下文提交 EGL 服务端等待，无需等 CPU 轮询结束。`video cross-context waits` 统计成功提交给其他上下文的等待。只有驱动拒绝导入或等待时才阻塞检查 native `sync_file`。未收到有效完成确认时会终止当前解码流，避免 MediaCodec 复用尚在宿主采样的图像。Chromium 在同一流内复用已获消费者释放确认的 SharedImage，复用前检查上下文、同步令牌和尺寸。复用同一输出纹理的诊断客户端须先等待前一帧的读取完成。

纹理测试可设 `UML_VIDEO_CROSS_CONTEXT=1 UML_VIDEO_FRESH_TARGET=1`，用另一个共享 EGL 上下文在片元着色器中采样每帧，再核对渲染目标的像素。`scripts/test-uml-video-sync` 用模拟 EGL 验证同一批命令内切换、多次等待去重、上下文销毁和句柄复用及错误处理。

### 1080p60 连续播放

独立测试页 `graphics/video-queue.html` 使用同一段无音轨 H.264 视频无损重复封装 30 次，连续播放一条 600 秒 MP4。仅在开始前校验 WebGL 1 和 2 的像素，播放期间不读视频像素。用隔离测试目录生成素材，避免通过 HTTP 暴露其他文件。

```sh
mkdir -p build/video-queue
cp graphics/video-queue.html build/video-queue/
ffmpeg -f lavfi -i testsrc2=size=1920x1080:rate=60 -t 20 -pix_fmt yuv420p \
  -c:v libx264 -preset veryfast -crf 23 -g 120 -bf 0 -movflags +faststart build/video-queue/clip.mp4
ffmpeg -stream_loop 29 -i build/video-queue/clip.mp4 -c copy -movflags +faststart build/video-queue/continuous.mp4
adb reverse tcp:8875 tcp:8875
python3 -m http.server 8875 --bind 127.0.0.1 --directory build/video-queue
```

在已开启 VirGL 的 UML 控制台运行 `UML_MEDIACODEC_STATS=1 uml-wayland uml-gpu --chromium-uml http://10.0.2.3:8875/video-queue.html`。保持前台、窗口尺寸不变并关闭软键盘。页面每 10 秒显示累计计数。结束时要求 `ended`、`frames=36000`、`time=600.000`、`hidden=false`、`resized=false`。`dropped` 包括起播阶段，`waits` 只统计开始播放后的等待。另核对模式 6 和宿主日志。若测试服务器实现同源 `POST /report`，可加 `?report` 收集进度。完成后停止 HTTP 服务并运行 `adb reverse --remove tcp:8875`。

### MSE 分片视频

从上面 20 秒的 `clip.mp4` 无损重新封装分片文件。

```sh
ffmpeg -i build/video-queue/clip.mp4 -c copy -movflags +frag_keyframe+empty_moov+default_base_moof build/video-queue/ms.mp4
```

使用同一测试服务器，在网址末尾加 `?mse`。采集服务器可用 `?mse&report`。测试页只解析上述固定格式样片。它把 `ftyp` 和 `moov` 组成的初始化段提交一次，每轮按原顺序追加十个 2 秒的 `moof` 和 `mdat` 片段，共三轮。通过 `timestampOffset` 接续同一条时间线。提前缓冲约 8 秒，定期移除已播放片段，并验证连续的 `buffered` 时间范围，避免在小内存设备上重复追加整个文件触发 `QuotaExceededError`。

没有声明时长的分片 MP4 会让 Chromium 以低延迟模式初始化解码器。`UML-Decoder live=1 mode=6 batching=1` 表示已接收这种初始化请求并启用 AHB 和任务合并。此处 `live` 来自 Chromium 参数，测试素材为录制视频。按 60 秒、3,600 帧核对 `ended`、丢帧和宿主归还数。这项测试不覆盖真实直播源、网络抖动和分辨率切换。

### 网页 SharedImage 实验入口

此路径需要同时更新 Android 宿主、客体 Mesa 和包含 `chromium-uml-shared-image.patch` 的 Chromium ARM64。配套启动器在原生 Wayland 的 ANGLE GLES 路径检测到 `mediacodec-ahb-v1` 标记时，默认设置 `UML_MEDIACODEC_AHB=1`。Android 宿主另行检查版本，只有 Android 13（API 33）及以上才接受模式 6。使用带色条的 `testsrc2` 720p MP4 和最新 `scripts/benchmark-uml-chromium.cjs`，先关闭所有重编版窗口。下列命令按最终真机测试顺序执行两次默认播放，中间强制一次模式 4。

```sh
for mode in uml-default-video uml-video uml-default-video; do
    uml-wayland env UML_BENCH_MIN_VIEWPORT_HEIGHT=680 UML_BENCH_TEST_PATTERN=1 \
        /usr/local/lib/uml-webgpu/node "$bench/test.cjs" "$mode" /tmp/clip.mp4
done
```

- 各组使用同一浏览器、窗口、测试片段和 Wayland 缩放。若软键盘自动弹出，先收起。`680` 是荣耀平板最大化时的最低 CSS 视口高度，其他设备按实际高度调整。脚本记录完整尺寸，播放中视口改变或页面进入后台会使本轮失败。视频通过客体回环地址上的 `<video>` 播放。设 `UML_BENCH_TEST_PATTERN=1` 后，各组都在暂停和计时区间外用 32×18 画布确认测试画面有颜色。
- `uml-default-video` 清除从外部继承的 `UML_MEDIACODEC_AHB`，让启动器自行选择并要求模式 6 成功。`uml-video` 显式关闭此开关。若需单独验证显式启用，用 `uml-ahb-video`。脚本检查 GPU 合成、光栅化和 MediaCodec 平台解码器。模式 6 还要求最后一条流的 SharedImage 数覆盖播放区间，且日志没有回退或像素回传。从最后一次跳转结束到播放完毕，`getVideoPlaybackQuality()` 的差值给出浏览器报告的帧数和丢帧数。`requestVideoFrameCallback()` 另记录合成器提交和浏览器回调间隔。仍需对照宿主 `UmlMedia` 和直显日志。解码数、回调数、合成器提交数和面板呈现时间属于不同指标。主机可用 `node scripts/test-uml-chromium-shared-image.cjs` 回归视口、视频范围请求和模式 6 计数。
- Linux GPU 媒体服务在当前 ANGLE GL 上下文中先探测已加载的 `swrast_dri.so` 及 `uml_virgl_import_video`。普通流探测或能力握手失败时可在送入首个访问单元前重开模式 4。低延迟流不回退到模式 4。解码器正在释放时可[重试一次](protocol.md#uml-视频会话交接)，遇到正在播放的第二个视频则明确返回忙碌。流中导入失败时报告解码错误，下次初始化重新探测模式 6。
- UMV1 模式 6 的输入、空回复和 EOS 与模式 4 相同。每幅解码图像的响应为大端长度 16、大端有符号 64 位微秒 PTS 和原样 16 字节一次性令牌。收到令牌就投递导入，无需等待批次终止标记。每路解码流用同一条先进先出队列处理导入、完成回调和重置。GPU 线程每次只取出已到达的任务，执行时释放队列锁，随后到达的任务下一次再执行。`UML_VIDEO_SERIAL_IMPORT=1` 可关闭任务合并。超时由宿主回收未领取的图像。GPU 线程通过 `GpuChannelSharedImageInterface` 创建 RGBA8 SharedImage 并取得写访问。ANGLE 在当前 GL 上下文中解析 2D 纹理对应的 Mesa 名称，交给 VirGL 使用该令牌采样 Android 的硬件缓冲区。成功后通过 `VideoFrame::WrapSharedImage` 发布，GPU 调度器等待 Mojo 消费者提供的已验证 `SyncToken`，再把同一视频流的同尺寸 SharedImage 放回池中。池中最多保留 6 幅空闲图像。没有可靠释放信号的图像直接销毁。
- 该路径让解码像素不经过 CPU 跨内核回传。Android GPU 仍需把外部纹理采样到 RGBA8 纹理，复用 SharedImage 时同时保留 GL 纹理、AHB 和 EGLImage。Vulkan 按 AHB ID 分别缓存输入和输出，720p 最多 12 槽，1080p 最多 16 槽。空闲两秒后由周期任务清理。当前不支持 ANGLE Vulkan、受保护内容和 HDR。客体的 `libEGL.so`、`libGLESv2.so` 不含静态链接在 Chromium 内的完整 ANGLE 实现，需重编浏览器。
- 模式 6 使用 NDK `AImageReader_acquireNextImageAsync` 领取解码图像。Android 侧校验原生 `sync_file`，通过同 UID 的 Unix 套接字把有效的 acquire FD 与 AHB 一同交给渲染器。无生产者 Fence 时不合成信号。渲染器返回完成 FD 后由 `AImage_deleteAsync` 把依赖交给 BufferQueue。`forwarded` 记录真实转发的 acquire FD，`release_fds` 记录渲染器返回的 release FD，`retired` 记录归还动作。它们均不能证明屏幕已经显示该帧。
- 原生 Wayland 的专用 Chromium 在启用 AHB 时优先调度 SharedImage 服务。高帧率点播预缓冲至少六帧，可能增加起播等待。`UML_VIDEO_PREROLL=0` 单独关闭额外预缓冲。`UML_VIDEO_SCHEDULING=0` 取消启动器对预缓冲及 SharedImage 优先级的设置。对照时先退出原有浏览器进程。
- 运行 `UML_MEDIACODEC_STATS=1 uml-wayland uml-gpu --chromium-uml URL` 可记录投递到 GPU 线程的排队时间、SharedImage 导入耗时和复用次数。新 Mesa 在首帧协商有序单向提交，`UML_VIDEO_ASYNC=0` 可强制每帧等回包。每 600 帧记录排队、导入和两者合计的 P95（微秒）。`over_16667us` 统计合计时间超过 60 Hz 一帧预算的次数。异步模式下，导入耗时截至客体提交完成。需同时核对宿主 `video vulkan`、`published`、`retired`、`failed`、`expired` 及浏览器丢帧数。
- 荣耀 MagicPad3 Pro 13.3 的 v0.3.0 隔离包测试使用 1219×695 CSS 视口、DPR 2.625 和同一段 720p、24 fps H.264。两次默认模式 6 在计时区间均为 0/92 丢帧，两轮最后一条流各输出 96 个 SharedImage，`pixel_bytes=0`。中间强制模式 4 为 47/92 丢帧。宿主日志确认 Vulkan YCbCr 转换和 SurfaceControl 整窗呈现。显式启用模式 6 的结果来自先前的独立对照。详见[本次真机记录](verification.md)，其中未测量面板逐帧呈现。

## 交叉编译 Chromium ARM64 和 ANGLE

使用隔离的 Debian Bookworm amd64 构建根，启用 `bookworm main` 与 `bookworm-security main`，挂载 `/dev`、`/proc`，安装基础的 Bash、APT 和 CA 证书。仓库可只读挂载到 `/repo`。为 `/src` 提供空的、可执行的 Linux 文件系统，保留它和 `/var/cache/uml-chromium` 用于增量编译。`--deps` 会在构建根中添加 arm64 架构并安装大量软件包，只在专用容器或 chroot 内以 root 执行。浏览器不参与常规 APK 构建。

```sh
cd /repo
export WARP_JOBS=8
bash scripts/build-uml-chromium --deps
bash scripts/build-uml-chromium --prepare
bash scripts/build-uml-chromium --objects
bash scripts/build-uml-chromium
```

- `--prepare` 校验 Debian 的源码、预生成文件和打包补丁 SHA-256，应用 Debian `series`，然后以零模糊匹配应用项目补丁。版本与源码摘要见 [revisions.env](../upstream/revisions.env)。[Chromium 156.0.8078.149](https://github.com/chromium/chromium/tree/9f3bdf990179fe1c34dbeb23fef51d8b854c6410) 内含 [ANGLE](https://github.com/google/angle/tree/250a40ec4842c7e9cad8b3693bd34e1814aad112)。上游移出发行目录后可在 `WARP_CHROMIUM_CACHE` 放入同名、同摘要的文件。更换源码或补丁使用新的 `WARP_CHROMIUM_WORK`。
- 构建使用 Debian 的 GN 配置、Clang 22、Rust、ARM64 交叉库及 `qemu-aarch64`。`chromium-uml-cross.patch` 让 libphonenumber 也使用 Debian 的 `HOST_EXEC_WRAPPER` 调用目标架构 Brotli。`--objects` 构建 ANGLE Vulkan 后端、Ozone Wayland、WebGPU 和 Mojo 媒体对象，并生成 `/src/uml-chromium-va`。该 ARM64 探针在 UML 中检验 V8 沙箱配置和无物理提交的地址预留。ANGLE 主要静态链接，不能仅替换 `libEGL.so`、`libGLESv2.so`。
- `chromium-uml-v8-va.patch` 为该 Linux ARM64 构建选择 V8 已有的 39 位用户地址空间配置，沙箱 128 GiB，保留两侧保护区与 TypedArray 访问掩码。UML 客体的 `TASK_SIZE` 小于普通 Linux ARM64 的 1 TiB 沙箱。WebGPU 共享传输缓冲区使用 `gin::GetSharedMemoryMapperForArrayBuffers()`，部分预留时可能找不到可映射的地址。本版在新的浏览器配置目录实测通过 WebGPU 计算与画布测试，尚未覆盖所有进程布局。
- `chromium-uml-dawn.patch` 在 `UML_DAWN_STAGING=1` 下允许 GL 合成器尝试 Vulkan 适配器，在 Linux 的 ANGLE GL 路径允许不含 storage 用途的 WebGPU 交换链使用 GL 纹理，通过 Skia 拷贝交换图像。保留 Dawn 适配器检查，未声明跨内核 dma-buf 或同步 FD 共享。这条路径会复制像素。
- `chromium-uml-mediacodec.patch` 和 `uml_video_decoder.h` 在专用 ARM64 V4L2 构建中默认开启 `AcceleratedVideoDecoder`，使渲染进程可以请求硬件解码。在 `UML_MEDIACODEC=1` 下给 Linux GPU 媒体服务增加 H.264 解码器，使用独立序列连接 UMV1 模式 4 或 6。支持未加密的 Baseline、Main、High，偶数可见尺寸，最高 1920×1080。低延迟请求只接受模式 6。AHB 不可用时把选择权交还 Chromium。720p MP4 已在真机验证解码器选择、跳转、暂停继续和 EOS。错误回退仍需单独验证。`--chromium-video` 单独播放成功不能说明网页已使用硬件解码。

`--objects` 包含 ANGLE 私有导入函数、GPU 共享图像服务和 GPU 媒体服务三个目标。ARM64 对象编译只验证这些源文件与目标头文件、编译选项相容。自行构建完整浏览器时，还需链接、打包并运行上面的 `uml-default-video` 和 `uml-video` 对照。升级前请核对实际归档摘要。

### 离线装入新磁盘

完整构建输出 `/src/chromium-uml.tar` 和 `chromium-uml.tar.sha256`。在 APK 构建机上指定本地归档和从可信构建日志核对过的摘要，才会将重编版放入离线磁盘。保留 Debian Chromium，原生 Wayland 的 GPU 入口优先使用重编版。省略这两个变量时继续使用普通镜像。已安装的用户磁盘不会被替换。

```sh
export WARP_UML_CHROMIUM_TAR=/src/chromium-uml.tar
export WARP_UML_CHROMIUM_SHA256=$(cut -d' ' -f1 /src/chromium-uml.tar.sha256)
bash scripts/build-debug
```

镜像构建会核对归档摘要、ARM64 ELF、许可证、资源和 V8 快照。只有完整解包后才将临时目录重命名为 `/opt/chromium-uml`。随后在 ARM64 chroot 中检查动态库并运行 `chrome --version`。可用 `python3 scripts/test-uml-chromium-install.py` 检查安装中断、摘要不匹配、缺文件、架构不符、重试和拒绝覆盖。安装器测试使用临时样本文件，完整浏览器实测见[验收记录](verification.md)。

### 在已有测试盘上试用

APK 更新保留已有磁盘和浏览器配置。若要在旧盘启用这版浏览器，先备份原盘，按[旧盘升级说明](uml-runtime.md#旧盘启用原生-wayland)更新 `/umarm-init`、客体 Mesa 和 Vulkan ICD。再用系统选择器导入 `scripts/install-uml-chromium.py` 和可信构建的 `chromium-uml.tar`。下列 SHA-256 对应本轮 beta 的 401,807,360 字节归档及配套安装器。自行构建请独立核对后替换。

关闭所有重编版 Chromium 窗口，确认进程已退出。临时归档与新安装合计需要约 800 MiB 可用空间。以下命令先在 `/opt` 下暂存和检查新版本，再切换生效。已有 `/opt/chromium-uml` 会保留在独立备份目录。用户配置和 Debian Chromium 保持原样。从 `desktop` 控制台执行，检查命令成功后再启动浏览器。

```sh
sudo -n bash <<'ROOT'
set -eu
umask 022
stage=$(mktemp -d /opt/.browser.XXXXXXXX)
trap 'rm -rf -- "${stage:?}"' EXIT
cd "$stage"
cp /host/Downloads/{install-uml-chromium.py,chromium-uml.tar} .
echo '2a434cca397f68162080941d5b9f38bf657b778e70fbe6430d3ab10d12999184  install-uml-chromium.py' | sha256sum -c -
mkdir opt
/usr/bin/python3 -I ./install-uml-chromium.py "$stage" ./chromium-uml.tar 4ac75bc84942d98ed786abc1a9e0531ebae5c67b71c1442d9e5ad3aef414917d
candidate=$stage/opt/chromium-uml
/lib/ld-linux-aarch64.so.1 --library-path /usr/local/lib/uml-gpu:/usr/local/lib/uml-vk14 --list "$candidate/chrome"
target=/opt/chromium-uml
if test -e "$target" || test -L "$target"; then
    test -d "$target" && test ! -L "$target" || exit 1
    backup=$(mktemp -d /opt/chromium-uml-backup.XXXXXXXX)
    mv -T -- "$target" "$backup/chromium-uml"
    if ! mv -T -- "$candidate" "$target"; then
        mv -T -- "$backup/chromium-uml" "$target"
        exit 1
    fi
    printf 'Previous Chromium saved at %s\n' "$backup/chromium-uml"
else
    mv -T -- "$candidate" "$target"
fi
cat "$target/archive.sha256"
ROOT
```

如需恢复，先退出重编版浏览器，将当前 `/opt/chromium-uml` 移到另一个空闲路径，再把命令输出的备份目录中的 `chromium-uml` 移回 `/opt/chromium-uml`。

```sh
uml-wayland env UML_VK_DRIVER=vulkan uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
uml-wayland env UML_VK_DRIVER=turnip uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
```

两个命令之间正常关闭所有重编版窗口。分别检查 `chrome://gpu`、实际非回退适配器和像素。网页视频使用已知 H.264 的 MP4，核对 `chrome://media-internals` 中的解码器和实际输出。ANGLE Vulkan 合成另按 [Ozone Wayland 测试步骤](uml-runtime.md#chromium-156-的-angle-wayland-实验补丁) 执行。仅看到编译产物、可用特性或页面播放，均不能单独判定硬件路径通过。
