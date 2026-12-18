# UML Vulkan 多平面外部图像

客体用 `VK_KHR_external_memory_fd` 的 `OPAQUE_FD` 在两进程间交接同一张图像。导出与导入使用相同的格式、尺寸和 usage，每张图像只绑定一份专用分配。仅支持偶数宽高、单采样、单层、单 mip、最优平铺、独占所有权的二维图像。允许传输源、传输目标和采样用途。没有开放 `DISJOINT`、每平面独立 FD 或跨驱动导入。

| 测试参数 | `VkFormat` | 平面与每个纹素的字节数 |
| --- | --- | --- |
| `nv12` | `VK_FORMAT_G8_B8R8_2PLANE_420_UNORM` | Y 1，CbCr 2 |
| `i420` | `VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM` | Y 1，Cb 1，Cr 1 |
| `p010` | `VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16` | Y 2，CbCr 4，每个 16 位分量只检查高 10 位 |

## 能力和同步

`vkGetPhysicalDeviceImageFormatProperties2` 同时检查句柄类型、导入导出能力、单采样和驱动给出的 `combinedImageSamplerDescriptorCount`。客体通过 `EXT_IMAGE_CAPS` 原来未使用的宽度字段请求附加计数字段，旧客体仍接收原长度回复。新客体收到缺少该计数的旧回复时会将这三种格式标为不支持。应用应单独查询 `samplerYcbcrConversion`，转换特性与逐平面传输能力分开处理。

原生 FD 路径要求驱动能直接导入和导出。Android 的 AHardwareBuffer 路径由宿主先分配缓冲区，两端均导入。`AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420` 可以对应多种色度布局。宿主用 128 × 128 的真实分配探测 Vulkan 格式，并在应用实际创建或导入时重新核对 AHB 尺寸、层数、格式、采样用途、内存类型与分配大小。`VkAndroidHardwareBufferFormatPropertiesANDROID.format` 必须与请求精确相等。仅提供 `externalFormat` 且 `format` 为 `VK_FORMAT_UNDEFINED` 的媒体图像不能通过这个接口按平面访问。特定尺寸的真实分配仍可能不兼容。

`image-test` 由两个进程各创建独立设备，用 `SCM_RIGHTS` 传递外部句柄。写入方将整张图像从本地队列转交 `VK_QUEUE_FAMILY_EXTERNAL`，读取方获取所有权后检查每个平面并写回新图案。交接时布局保持 `GENERAL`。拷贝区域使用各自的 `PLANE_n`，色度尺寸为亮度的一半，每行额外留五个纹素检查越界。测试只映射私有暂存缓冲区。

## 复现

```sh
WARP_TEST_VK_EXTERNAL=1 bash scripts/test-uml-vulkan
bash scripts/build-uml-vk-triangle --image
```

把生成的 `uml-vk-image` 放入可执行的 ARM64 客体测试目录，分别测试两套驱动。退出码 `77` 表示当前组合不受支持。默认同步为本地栅栏加 IPC，环境变量可选用外部时间线或二进制 `SYNC_FD`，两种开关互斥。

```sh
for driver in vulkan14 turnip14; do
    for format in nv12 i420 p010; do
        uml-gpu --"$driver" ./uml-vk-image "$format" 130 74
        uml-gpu --"$driver" env UML_VK_EXTERNAL_SEMAPHORE=1 ./uml-vk-image "$format" 1920 1080
        uml-gpu --"$driver" env UML_VK_IMAGE_SYNC_FD=1 ./uml-vk-image "$format" 130 74
        uml-gpu --"$driver" env UML_VK_IMAGE_SYNC_FD=1 UML_VK_IMAGE_COPY2=1 ./uml-vk-image "$format" 1920 1080
    done
done
```

## 主机记录

2026-12-17 在 WSL Debian 13 x86_64 上，直接调用 Lavapipe 和经过 UML ICD 调用 Lavapipe 的三种 130 × 74 格式都通过，采样描述符计数依次为 2、3、2。UML 三种 1920 × 1080 还通过外部时间线值 1 → 2 的双向传输。验证层 1.4.370 启用同步验证后无错误。旧版 1.4.309 验证层在导出时间线信号量时会报 01124，RGBA 对照也会触发。未启验证层时另测三种格式故意用不匹配的 usage 导入，均拒绝后可用同一 FD 正确重试。主机的三种二进制 `SYNC_FD` 请求均返回 77。上述结果只覆盖主机 FD 路径。

与版本 `751679c` 交叉验证时，旧客体连接新版宿主的三种格式查询均正常返回，保留旧版的零计数。新客体连接旧版宿主时均返回 `VK_ERROR_FORMAT_NOT_SUPPORTED`。两种组合及新版两端都通过 RGBA 127 × 73 双向传输。

## Turnip 真机兼容性

2026-12-17 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 API 37，Adreno 840）上，Turnip 26.3.2 的 NV12 1920 × 1080 双向传输出现首行色度丢失。亮度平面每行 1,925 字节，色度平面从暂存区每帧偏移 2,079,000 字节开始。两平面没有重叠。合并成一次读回时，亮度平面最后一行填充区与色度平面首行同时出现错误。使用本地栅栏或 `SYNC_FD` 都能复现。保留原偏移和行距，仅分开两次复制就能通过。Turnip 在 `tu_CmdCopyImageToBuffer2` 的多个区域之间共享一次未对齐写入的缓存处理，Y8 与色度的复制路径不同。

UML ICD 现在将多平面 `vkCmdCopyImageToBuffer` 和 `vkCmdCopyImageToBuffer2` 分区域发送，保留调用方的布局、偏移、行距和顺序。原测试二进制和新增的 `UML_VK_IMAGE_COPY2=1` 路径均通过。NV12、I420 在 130 × 74 与 1920 × 1080 下覆盖外部时间线和二进制 `SYNC_FD`，RGBA 回归也通过。Turnip 的 P010 以及系统 Vulkan 的三种按平面共享格式均返回 77。主机使用验证层 1.4.370 复测两个读回命令，三种 YUV 格式各两个尺寸及 RGBA、BGRA 对照共 16 项均通过。

## Android 视频转换

`scripts/uml-video-vulkan.h` 运行在 Android 渲染进程内。输入来自 MediaCodec 的 AHB，输出为与 GLES 纹理共享的 RGBA8 AHB。一次全屏三角形绘制按输入的 `(x, y, width, height)` 裁剪并完成色彩转换，无 CPU 像素回读。输出必须与裁剪区域等大。受保护内容、缺少 GPU 采样或输出用途的缓冲区不能走此接口。

若输入只提供 `externalFormat`，转换器把 `VkExternalFormatANDROID` 传给图像和 `VkSamplerYcbcrConversion`，按驱动推荐的颜色模型、范围和色度位置采样。若输入或输出有确定的 `VkFormat`，转换器按 `vkGetPhysicalDeviceFormatProperties` 获取其最优平铺能力。根据 [Khronos AHB 格式属性说明](https://docs.vulkan.org/spec/latest/chapters/memory.html#VkAndroidHardwareBufferFormatPropertiesANDROID)，AHB 的 `formatFeatures` 只描述使用外部格式时的能力。外部格式可以做视频采样时，按平面导入同一类 AHB 仍可能不受支持。

每个渲染进程复用一个 Vulkan 1.1 设备。转换器按格式和色彩参数复用不可变采样器、描述符和图形管线。按分辨率使用 12 或 16 个槽位，每个槽位保留一条命令缓冲区和一组同步对象。每次提交从 `VK_QUEUE_FAMILY_FOREIGN_EXT` 取得两张图像的所有权，等待 GLES 的 `SYNC_FD`，存在解码器 acquire FD 时先合并两者，绘制后还回所有权并导出新的 `SYNC_FD`。调用方可复制该 FD 用于 EGL 等待和解码器释放。复用槽位、切换格式或退出时按提交栅栏回收帧资源。提交后导出失败会先等待提交完成，以便 GLES 安全回退。

### 独立真机测试

使用 Linux x86_64 的 Android NDK r29 和已连接的 ARM64 设备。在仓库根目录设置 `ANDROID_NDK_HOME` 后执行以下命令。若使用 Windows 的 ADB 从 WSL 推送，先把编译结果复制到 Windows 可读的目录，再通过 `wslpath -w` 转换文件名。

```sh
set -eu
tmp=$(mktemp -d)
ndk=$ANDROID_NDK_HOME
for stage in vert frag; do
    "$ndk/shader-tools/linux-x86_64/glslc" --target-env=vulkan1.1 -O -mfmt=c \
        "scripts/uml-video.$stage" -o "$tmp/uml-video.$stage.inc"
done
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang" \
    -std=gnu11 -O2 -Wall -Wextra -Werror -fPIE -I"$tmp" \
    -Wl,--no-undefined,-z,max-page-size=16384 scripts/test-uml-video-vulkan.c \
    -lvulkan -landroid -o "$tmp/video-test"
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android33-clang" \
    -std=gnu11 -O2 -Wall -Wextra -Werror -fPIE -I"$tmp" \
    -Wl,--no-undefined,-z,max-page-size=16384 scripts/test-uml-video-fence.c \
    -lvulkan -landroid -lmediandk -lEGL -lGLESv2 -ldl -o "$tmp/video-fence"
remote=$(adb shell mktemp -d /data/local/tmp/uml-video.XXXXXXXX | tr -d '\r')
test -n "$remote"
trap 'adb shell "rm -f $remote/test $remote/fence && rmdir $remote"; rm -f "$tmp/video-test" "$tmp/video-fence" "$tmp/uml-video.vert.inc" "$tmp/uml-video.frag.inc"; rmdir "$tmp"' EXIT
adb push "$tmp/video-test" "$remote/test"
adb push "$tmp/video-fence" "$remote/fence"
adb shell chmod 700 "$remote/test" "$remote/fence"
for format in rgba yuv p010; do
    adb shell "$remote/test" "$format"
done
adb shell "$remote/fence"
```

第二个程序 `test-uml-video-fence.c` 需要 Android 13 或更新系统。它以 EGL 交替绘制红蓝两色，在真实 AImageReader 上调用应用的 `acquireFrame`、`exchange` 和 `retireFrame`。独立接收线程从 Unix 套接字取得裁剪信息、AHB 和可选的 acquire FD，核对发送端和接收端每帧的 FD 是否一致。第一帧之后用 `SYNC_IOC_MERGE` 合并上一帧的 Vulkan release FD 与当前输入的 acquire FD。`video_vk_blit` 导入同步依赖并返回新的 release FD。测试在归还 AImage 后等待该 FD 的副本，逐帧校验全部像素，另检查普通套接字不能作为同步文件发送。若 EGL 从未提供 acquire FD，程序返回 77。此测试不经过 Chromium 或 MediaCodec，不能据此推断特定解码器会产生非空 FD。

第一个程序 `test-uml-video-vulkan.c` 使用 CPU 写入的合成图案，亮度随坐标变化，Cb 与 Cr 分别取 105 和 162。每种格式链式提交 120 帧，交替从 128 × 80 输入的 `(4, 1)` 和 `(13, 7)` 位置裁剪出 74 × 62 区域。测试还检查无效裁剪是否关闭传入的 FD，在 GPU 提交后注入一次导出错误，再重建转换器。日志中的一次 `export-release-fd VkResult=-10` 是预期的故障注入。测试读回链式提交的最后一帧、导出失败帧和重启帧，RGBA 对照的 RGB 通道容差为 1，YUV 转换容差为 4，Alpha 必须为 255。退出码 `77` 表示 gralloc 不支持测试所需的 CPU 与 GPU 联合用途，或测试没有对应的参考色彩模型。

2026-12-17 在荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 API 37，Adreno 840）上，RGBA8、YUV_420_888、P010 三组全部通过，共校验 41,292 个像素。RGBA8 使用 `VK_FORMAT_R8G8B8A8_UNORM`，两种 YUV 均使用 `VK_FORMAT_UNDEFINED` 加非零 `externalFormat`、BT.601 和窄范围。独立测试程序 SHA-256 为 `c5a48269585897ac4b18c6dc0bc1510842d12bacdb1634cc52ce5c493eb4eaab`。该测试覆盖宿主 Vulkan 转换和同步，Chromium、真实 MediaCodec 解码器与 EGL 等待仍需集成验证。
