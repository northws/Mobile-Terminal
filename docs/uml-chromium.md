# UML 下的 Chromium GPU

Beta13 离线镜像使用 Debian 的 Chromium 156。程序坞「Chromium GPU」走 ANGLE GLES、VirGL 和原生 Wayland。单独的 Chromium ARM64 源码构建用于验证 Dawn Vulkan、ANGLE Vulkan 窗口和网页 H.264 硬解。完整可执行文件仍在构建，APK 未包含它。

先在「设置 → 硬件加速」选择原生 Wayland。需要 Vulkan 时，在关机状态同时启用「客体 Vulkan ICD」。启动「VirGL 加速」，关闭示例窗口，保留控制台。旧盘请先[更新客体工具和启动脚本](uml-runtime.md#旧盘启用原生-wayland)。这些实验入口使用进程内 GPU，保留渲染进程沙箱，限可信客体。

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

`travel` 记录每轮实际观察到的最大与最小 `scrollY` 之差，单位为 CSS 像素。首页内容只有一屏时，脚本保留加载数据，并以非零状态结束。可另用 `results` 访问 `https://cn.bing.com/search?q=Chromium`，等 6 秒后滚动。搜索结果和首页分开比较。`uml-www`、`uml-cn` 和 `uml-results` 运行相同测试，使用 `/opt/chromium-uml` 中的重编版。

## WebGL 和 ANGLE

`webgl` 和 `uml-webgl` 分别用随包版和重编版测试 WebGL 1 和 2。两个上下文均须报告 Adreno，读回预期的蓝、绿两帧，在动画开始后仍保持有效，并且浏览器须开启 GPU 合成和光栅化。第三条额外要求 ANGLE 的两个渲染器字符串都包含 Vulkan。可以将 `vulkan` 改为 `turnip` 另测。

```sh
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" webgl
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgl
uml-wayland env UML_VK_DRIVER=vulkan UML_ANGLE_VK_WAYLAND=1 /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgl
```

## 浏览器 WebGPU

```sh
uml-wayland uml-gpu --chromium-webgpu
uml-webgpu vulkan14
uml-webgpu turnip14
```

第一条在独立配置目录用 `--use-webgpu-adapter=opengles --force-webgpu-compat` 运行 `webgpu.html`，也可在命令末尾指定网址。页面要求 `navigator.gpu`、非回退适配器、1,024 个正确的 WGSL 计算结果、画布绘制和 3,790 个正确的非边缘像素。页面另列 WebGL 2 的渲染器，仅供对照。适配器为空、返回软件回退或像素不符均算失败。当前有间歇性 `TransferBuffer::Initialize` 或 `AllocateRingBuffer` 失败。后两条使用 Node 和独立 Dawn，不能代替浏览器验收。

用上文的临时目录和同一个测试脚本可自动检查是否通过。每次调用新建用户目录，关闭浏览器后删除。`webgpu` 逐次测随包浏览器，`uml-webgpu` 测可选重编版。失败返回非零，不自动刷新或重试。

```sh
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" webgpu
uml-wayland env UML_VK_DRIVER=vulkan /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgpu
uml-wayland env UML_VK_DRIVER=turnip /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-webgpu
```

## 视频验收

在带 FFmpeg、ffprobe、libx264 和 Node 的构建机生成测试文件。第一条生成普通多切片裸流，第二条另生成含 B 帧、乱序 PTS、压缩访问单元与参考像素摘要的测试数据。

```sh
ffmpeg -f lavfi -i testsrc2=size=352x288:rate=24 -frames:v 24 -c:v libx264 -bf 0 -x264-params slices=4 -f h264 clip.h264
node scripts/test-uml-media-pts.cjs --generate sample.json
```

将 `clip.h264`、`sample.json` 和 `scripts/test-uml-media-pts.cjs` 用系统选择器导入，在 UML 中运行。第一条播放命令关窗后再执行下一项，MediaCodec 桥一次服务一个流。

```sh
video=$(mktemp -d)
install -m 644 /host/Downloads/{clip.h264,sample.json,test-uml-media-pts.cjs} "$video/"
chmod 755 "$video"
uml-wayland uml-gpu --chromium-video 352 288 24 "$video/clip.h264"
runuser -u desktop -- /usr/local/lib/uml-webgpu/node "$video/test-uml-media-pts.cjs" "$video/sample.json"
```

`--chromium-video` 只接收指定的本地逐行 Annex B H.264 裸流，尺寸须与码流相符。它以 `desktop` 身份运行 `uml-media decode`，通过客体内部回环地址的随机路径向单个 Chromium 窗口提供一次数据流，使用 `VideoFrame` 和 Canvas 显示。此路径没有音频和跳转，仍有 I420 拷贝。要求看到硬件解码器名称和「播放完毕 · 24 帧」。第二条测试 UMV1 模式 4，验证每个输出帧的 PTS、EOS 排空、帧数和整个 I420 流的 SHA-256。普通网页的 `<video>` 需要下述可选浏览器单独验证。

若要单独检查网页解码，另准备 `desktop` 可读的 H.264 MP4，例如 `/tmp/clip.mp4`。脚本使用 Chromium 的原生视频文档，暂停后跳到中点，等待跳转完成，再回到开头播放至结束。它记录总帧数、丢帧数，通过 DevTools 的 Media 事件检查解码器名字和平台状态。只有总帧数大于丢帧数且报告 `MediaCodecVideoDecoder` 和 `platform true` 才返回成功。随包浏览器作为软件对照，应返回非零。下列第二条需要先安装重编版。

```sh
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" video /tmp/clip.mp4
uml-wayland /usr/local/lib/uml-webgpu/node "$bench/test.cjs" uml-video /tmp/clip.mp4
```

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
- `chromium-uml-v8-va.patch` 为该 Linux ARM64 构建选择 V8 已有的 39 位用户地址空间配置，沙箱 128 GiB，保留两侧保护区与 TypedArray 访问掩码。UML 客体的 `TASK_SIZE` 小于普通 Linux ARM64 的 1 TiB 沙箱。WebGPU 共享传输缓冲区使用 `gin::GetSharedMemoryMapperForArrayBuffers()`，部分预留时可能找不到可映射的地址。完整浏览器仍需在多个新渲染进程中验证这一假设。
- `chromium-uml-dawn.patch` 在 `UML_DAWN_STAGING=1` 下允许 GL 合成器尝试 Vulkan 适配器，用已有的 Skia 拷贝路径交换纹理。保留 Dawn 适配器检查，未声明跨内核 dma-buf 或同步 FD 共享。这条路径会复制像素。
- `chromium-uml-mediacodec.patch` 和 `uml_video_decoder.h` 在专用 ARM64 V4L2 构建中默认开启 `AcceleratedVideoDecoder`，使渲染进程可以请求硬件解码。在 `UML_MEDIACODEC=1` 下给 Linux GPU 媒体服务增加 H.264 解码器，使用独立序列连接 UMV1 模式 4。范围为未加密、非低延迟的 Baseline、Main、High，偶数可见尺寸，最高 1920×1080。需要实测 `<video>` 的解码器选择、跳转、暂停继续、EOS 和失败回退。`--chromium-video` 单独播放成功不能说明网页已使用硬件解码。

### 离线装入新磁盘

完整构建输出 `/src/chromium-uml.tar` 和 `chromium-uml.tar.sha256`。在 APK 构建机上指定本地归档和从可信构建日志核对过的摘要，才会将重编版放入离线磁盘。保留 Debian Chromium 和程序坞原入口。省略这两个变量时继续使用普通镜像。已安装的用户磁盘不会被替换。

```sh
export WARP_UML_CHROMIUM_TAR=/src/chromium-uml.tar
export WARP_UML_CHROMIUM_SHA256=$(cut -d' ' -f1 /src/chromium-uml.tar.sha256)
bash scripts/build-debug
```

镜像构建会核对归档摘要、ARM64 ELF、许可证、资源和 V8 快照。只有完整解包后才将临时目录重命名为 `/opt/chromium-uml`。随后在 ARM64 chroot 中检查动态库并运行 `chrome --version`。可用 `python3 scripts/test-uml-chromium-install.py` 检查安装中断、摘要不匹配、缺文件、架构不符、重试和拒绝覆盖。安装器测试使用临时样本文件，完整浏览器仍需在真机验证。

### 在已有测试盘上试用

只使用自己构建、已核对摘要的归档，在隔离客体中安装到新的 `/opt/chromium-uml`，不覆盖系统 Chromium。以下命令要求目标目录尚不存在。归档和目录均由 root 管理，保留沙箱。

```sh
(
    set -eu
    mkdir -m 755 /opt/chromium-uml
    cd /opt/chromium-uml
    tar --no-same-owner -xf /host/Downloads/chromium-uml.tar
    chown root:root chrome-sandbox
    chmod 4755 chrome-sandbox
    /lib/ld-linux-aarch64.so.1 --list ./chrome
)
uml-wayland env UML_VK_DRIVER=vulkan uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
uml-wayland env UML_VK_DRIVER=turnip uml-gpu --chromium-uml file:///usr/local/lib/uml-gpu/webgpu.html
```

两个命令之间正常关闭所有重编版窗口。分别检查 `chrome://gpu`、实际非回退适配器和像素。网页视频使用已知 H.264 的 MP4，核对 `chrome://media-internals` 中的解码器和实际输出。ANGLE Vulkan 合成另按 [Ozone Wayland 测试步骤](uml-runtime.md#chromium-156-的-angle-wayland-实验补丁) 执行。仅看到编译产物、可用特性或页面播放，均不能单独判定硬件路径通过。
