# UML Vulkan CTS 对照测试

这组测试在同一台 Linux 主机上使用同一份 `deqp-vk`。第一轮由 Vulkan 加载器直接调用 Lavapipe，第二轮由加载器调用项目的客体 ICD，再由独立渲染器进程调用 Lavapipe。两次运行使用各自的 QPA 日志，脚本比较用例名称并分开统计 `Pass`、`Fail` 和 `NotSupported`。这能定位 ICD 的封送和能力报告问题。Android 驱动的结果要在 UML 真机中单独核对。

## 桌面 OpenGL 和 GLES

`test-uml-gl.py` 在 ARM64 客体中运行外置测试。GLES 2 使用 VirGL，桌面 GL 依次测试 Zink 加系统 Vulkan 和 Zink 加 Turnip。两个 CTS 子集都使用 128×128 pbuffer 与 `rgba8888d24s8ms0`。默认 framebuffer 配置差异曾导致颜色和深度测试误报。脚本核对 QPA 会话、用例数量和结果，Piglit 还检查进程超时与像素差异，兼容性警告单独列出。运行完整矩阵时现有失败会产生非零退出码。

- Mesa CI `registry.freedesktop.org/mesa/mesa/debian/arm64_test-gl@sha256:53c79c41b32a934d214f41ff78bbae6bf64ed34e73b90304a55722d33592d0ca`。`glcts` SHA-256 为 `d2cb1f6b8b072d0285e90b3e994b6e40725fc56a7c14bcf061a3fe996d3db29f`，`deqp-gles2` 为 `654cba175df0712a6d33bb1c0940d82806fdadc795a469dc14c0f756e173e083`。
- Debian Bookworm ARM64 `piglit` 版本 `0~git20220119-124bca3c9-1`，`libwaffle-1-0` 版本 `1.7.0-2`。将脚本列出的 `gl-*` 可执行文件和两个 CTS 程序放在同一测试目录，保留 CTS 配套数据，`libpiglitutil*.so*`、`libwaffle*.so*` 放入该目录的 `lib/`。脚本目录保留 `uml-vulkan/cts.py`。
- Vulkan 使用下表 ARM64 工具。`imageless` 对应 `dEQP-VK.imageless_framebuffer.*`，验证创建时描述附件、开始 render pass 时绑定视图的路径。可在构建机运行 `WARP_TEST_VK_CTS=/path/to/deqp-vk WARP_VK_CTS_SET=imageless bash scripts/test-uml-vulkan`。

在 Linux 构建机安装 ARM64 交叉编译器以及目标平台 GBM 和 libdrm 开发文件。在测试目录中编译后，仅把测试文件复制到隔离盘。

```sh
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror scripts/test-uml-drm.c -lgbm -o test-uml-drm
```

在平板启用原生 Wayland 和客体 Vulkan ICD，启动「VirGL 加速」。以 `desktop` 执行以下检查，`suite` 为上述测试目录，`results` 必须尚未创建。可加 `--suite gles`、`--suite gl` 或 `--suite piglit` 单独运行。

```sh
./test-uml-drm
python3 -I scripts/test-uml-desktop.py /usr/local/bin/uml-desktop
python3 -I scripts/test-uml-desktop-gpu.py
LD_LIBRARY_PATH="$PWD/suite/lib" python3 -I scripts/test-uml-gl.py suite results
python3 -I scripts/uml-vulkan/cts.py --check-qpa results/vulkan.qpa --against results/turnip.qpa
```

### OpenGL 4.x、映射与多采样

使用 Debian Mesa 22.3.6 的 `libEGL` 和 `libGL`。下面的 `cc` 命令在 ARM64 开发环境中执行，运行目录与前述 `suite` 一致。`gl4` 显式请求 4.3、4.6 Core，要求渲染器同时报告 Zink 和 Adreno。它检查计算着色器写入的全部 256 个值、曲面细分三角形内外两处颜色、绘制计数为 0 和 1 时采样的颜色。`blend-quick` 仅运行 Piglit 自带的 `--quick` 子集，`piglit` 和 `all` 仍跑原用例。

```sh
cc -O2 -Wall -Wextra -Werror scripts/test-uml-gl4.c -lEGL -lGL -o suite/test-uml-gl4
python3 -I scripts/test-uml-gl.py suite gl4-results --suite gl4
LD_LIBRARY_PATH="$PWD/suite/lib" python3 -I scripts/test-uml-gl.py suite blend-results --suite blend-quick
LD_LIBRARY_PATH="$PWD/suite/lib" python3 -I scripts/test-uml-gl.py suite ordered-results \
  --suite blend-quick --ordered-turnip --blend-timeout 300
for driver in vulkan turnip; do
  for mode in compact pages pages compact; do
    unset UML_VK_PAGE_DELTA
    if [ "$mode" = pages ]; then export UML_VK_PAGE_DELTA=1; fi
    UML_REQUIRE_ADRENO=1 UML_VK_MAP_STATS=1 uml-gpu --zink "$driver" \
      env EGL_PLATFORM=surfaceless ./suite/test-uml-gl4 readback || exit 1
  done
done
unset UML_VK_PAGE_DELTA
```

每轮先预热一次，再用 50 次交替清屏和单像素回读验证数据。计时排除预热，ICD 的字节统计包含预热。请分开记录两项数据。宿主往返、UML 调度以及映射扫描仍会影响总用时。Vulkan CTS 的 `desktop` 组覆盖 `tessellation.winding`、二维 RGBA8 镜像采样和四组带计数的间接绘制。需要保留配套 `vulkan/draw/VertexFetch.vert` 等资源。缺少这些文件会导致 `ResourceError`，不能据此判定驱动失败。

### VA-API 和 PRIME 外部图像

主机 `scripts/test-host` 从构建缓存或 `WARP_TEST_VA_SDK` 指定的、已校验的 `libva-dev` 包提取头文件。`test-uml-va-unit.c` 测试分片响应、提前断开、错误 PPS、多个参考帧、越界偏移、普通文件和 NV12 布局。它不调用 Android 驱动。

真机测试需要 FFmpeg 5.1、libva 2.17 和 Vulkan 开发文件。可在 ARM64 开发环境编译后复制测试工具到隔离盘。实测使用 FFmpeg 5.1.7 原始源码，`ffmpeg-5.1.7.tar.xz` 的 SHA-256 为 `27d87965c5b0ab857a0092aeb9f55d975becb7126d83aefe39ae24102492180b`。编译时启用 `vaapi`、`libdrm`、`h264_vaapi`、H.264 解码器、裸流解复用和解析。生成测试向量时需要启用 x264 的 FFmpeg。测试目录使用新建目录，避免覆盖已有结果。

```sh
cc -O2 scripts/test-uml-va.c $(pkg-config --cflags --libs libavcodec libavformat libavutil libva) -o test-uml-va
cc -O2 scripts/uml-vulkan/image-test.c -lvulkan -o image-test
ffmpeg -v error -f lavfi -i testsrc2=size=320x240:rate=30 -frames:v 12 \
  -c:v libx264 -preset ultrafast -pix_fmt yuv420p -profile:v baseline \
  -x264-params keyint=6:ref=1:scenecut=0:bframes=0 test.h264
ffmpeg -v error -i test.h264 -pix_fmt nv12 -f rawvideo cpu.nv12
uml-gpu --vaapi ./test-uml-va test.h264 cpu.nv12
UML_VK_IMAGE_SYNC_FD=1 uml-gpu --vaapi uml-gpu --turnip14 \
  ./test-uml-va test.h264 cpu.nv12 ./image-test
```

暂停恢复用例将两个相同的 12 帧夹具拼接，分别在第一个 P 帧和第二段的首个 IDR 前等待。最后一组只暂停 IDR，超过 60 秒空闲期限后应能重新建立解码会话。每次都要与参考 NV12 逐字节一致。

```sh
cat test.h264 test.h264 > twice.h264
cat cpu.nv12 cpu.nv12 > twice.nv12
for sec in 14 16 30; do
    UML_VA_PAUSE=$sec uml-gpu --vaapi ./test-uml-va twice.h264 twice.nv12
done
UML_VA_PAUSE=65 UML_VA_IDR_ONLY=1 uml-gpu --vaapi ./test-uml-va twice.h264 twice.nv12
```

默认用例固定检查 12 帧和 320×240。它交替导出分层和组合的 NV12 描述符，核验 DMA-BUF 与软件参考。传入 `image-test` 后，每帧在子进程中复制到带行填充的 Vulkan 暂存区，写入外部 NV12 图像，交给第二个 Vulkan 进程校验。反向传输使用不同图案并核对行尾填充。两次传输分别使用同步文件，未将 Linux DMA-BUF 数字用作 Android 句柄。只在实际支持该格式的驱动上运行第二步。720p 多切片另用 `1280x720`、30 帧和 `keyint=15:ref=1:scenecut=0:bframes=0:slices=4` 生成视频，用[运行时命令](uml-runtime.md#实验性-va-api-解码)输出 NV12，与同一输入的软件输出比较。

本轮结果与剩余用例见[验证记录](verification.md)。这些是指定版本的子集，不能用于宣称 OpenGL、GLES 或 Vulkan 完整一致性认证。

## 工具来源

本轮使用 [Khronos VK-GL-CTS 1.4.1.1](https://github.com/KhronosGroup/VK-GL-CTS/tree/vulkan-cts-1.4.1.1) 的 Mesa CI 构建，启动时报告 `3299a07b86cf0b15f86d1a441e323e515b15f255`。镜像内 `deqp-vk/deqp-vk-version` 记录一处 Mesa CI 补丁 `Stop querying device address from unbound buffers`。本项目没有修改 CTS 用例。工具和运行数据不随 APK 分发。CTS 子集及验证层通过均不能认定 Vulkan 一致性认证通过。

| 平台 | Mesa CI 镜像及 manifest 摘要 | `deqp-vk` SHA-256 |
| --- | --- | --- |
| x86_64 | `registry.freedesktop.org/mesa/mesa/debian/x86_64_test-vk@sha256:a8390b4f51d8a750a0f3d3e376ed0ea660a9c32cc8ffa2e9c8dcef296b7b38e5` | `98a50f91795d6a431f3ea1f980923661a0363c1ec614607c300586dff371bd7b` |
| ARM64 | `registry.freedesktop.org/mesa/mesa/debian/arm64_test-vk@sha256:430ebd56e9c27b4b7e3eb6b330641aaa6a8f9967f01439f4ecb71a490fe31562` | `bc37d4f5fedf9eba52547b4f4c36e4353ef71e187d21bafcb29f99f9a94ccd1e` |

两份镜像最后一层的 SHA-256 分别为 `1301c2f6a1083377b219135a764da13f4654f575b7380b15bb7c4676f57875b5` 和 `8ebfee3c27a7777ad48ff6a4ce9365a1995c4cc7fd6a54b33114f03ba7d5cb20`。提取 `deqp-vk/external/vulkancts/modules/vulkan/` 时保留整个目录，尤其是同目录的 `vulkan/amber/compute/` 和 `vulkan/amber/binding_model/dynamic_offset/`。镜像中的 `deqp-vk-main` 使用不同的提交和用例数。

## 主机复现

在项目根目录准备好 `scripts/test-uml-vulkan` 使用的两套 Mesa 源码缓存、`glslc`、Wayland 客户端开发包、Vulkan 加载器和支持 1.4 的 Lavapipe。将 `WARP_TEST_VK_CTS` 指向上面的 x86_64 可执行文件。每次调用会从当前项目源码重新编译客体 ICD 和渲染器。脚本会在临时目录创建私有 Unix 套接字。`deqp-vk` 多次加载、卸载驱动，主机测试的渲染器只接受一条连接，因此仅对子进程预加载这份 ICD，保留同一条连接。

```sh
export WARP_TEST_VK_CTS=/opt/deqp-vk/external/vulkancts/modules/vulkan/deqp-vk
for suite in quick commands compute resolve descriptor secondary sync order api driver; do
    WARP_VK_CTS_SET=$suite bash scripts/test-uml-vulkan || exit 1
done
```

单独执行 `bash scripts/test-uml-vulkan` 前请取消 `WARP_TEST_VK_CTS`。CTS 与 `WARP_TEST_VK_VALIDATION`、`WARP_TEST_VK_EXTERNAL`、`WARP_TEST_WAYLAND_WSI` 分开运行。完整用例选择见 [`cts.py`](../scripts/uml-vulkan/cts.py)。脚本在可执行文件缺失、驱动未建立连接、CTS 退出异常、日志截断、两侧用例集合不一致或出现失败时返回非零。`NotSupported` 单列。`api` 包含 `quick`，统计总数时不要重复相加。

## 2026-12-17 主机记录

WSL2 Debian 13 x86_64，Lavapipe `llvmpipe (LLVM 19.1.7, 256 bits)`。下表每格依次为通过、不支持、失败。每组使用固定的选择表达式。大组 `api` 通过 `--deqp-runmode=txt-caselist` 生成同一选择的 6,363 条 `TEST:` 记录，再每三项分配至三个独立进程，核对三份 QPA 没有重叠且合并后与原生用例集合相等。

| 组 | 覆盖内容 | 原生 Lavapipe | UML ICD + Lavapipe |
| --- | --- | --- | --- |
| `quick` | API 版本、入口、独立属性、RGBA8 图像格式查询 | 161 / 0 / 0 | 161 / 0 / 0 |
| `api` | 版本、`api.info`、设备初始化 | 5,972 / 391 / 0 | 5,964 / 399 / 0 |
| `commands` | 命令缓冲区、对象和私有数据、基础同步、格式标记、维护、空句柄和基本绘制 | 482 / 95 / 0 | 481 / 96 / 0 |
| `compute` | 基本计算、内建变量、间接分发 | 96 / 24 / 0 | 96 / 24 / 0 |
| `resolve` | 深度及模板解析属性和 32×32、4 倍采样用例 | 37 / 526 / 0 | 37 / 526 / 0 |
| `driver` | 驱动名称、标识和认证版本 | 4 / 0 / 1 | 4 / 0 / 1 |
| `secondary` | 动态渲染中的次级命令、未用附件和 D32 深度解析 | 1,058 / 15 / 0 | 1,058 / 15 / 0 |
| `descriptor` | 内联统一块、更新、复制、动态偏移、描述符组合和阶段 | 380 / 0 / 0 | 319 / 61 / 0 |
| `order` | 同步 1 和同步 2 中 16 KiB 缓冲区信号顺序 | 102 / 68 / 0 | 102 / 68 / 0 |
| `sync` | 同步 1/2 的 smoke、等待及基础子组 | 242 / 13 / 0 | 242 / 13 / 0 |
| 去重合计 | 共 9,506 项，`api` 已包含全部 161 项 `quick` | 8,373 / 1,132 / 1 | 8,303 / 1,202 / 1 |

- 旧版 `3acdadf` 的单实例限制使 `quick` 中 160 项失败。修复多实例调度后仍有 5 项失败，分别涉及错误返回时没有清零图像格式属性、Vulkan 内存模型独立特性、子组旋转能力不一致，以及两个函数查询测试。现已通过 161 项。主机还交叉测试旧版和当前版的客体与宿主，双向计算与映射均通过。
- `commands` 中 `bad_inheritance_info_random` 暴露主命令缓冲区错误读取应忽略的继承信息。现在根据分配时保存的级别只读取次级命令缓冲区的继承信息。补充 `VK_EXT_private_data` 的设备入口后，40 个私有数据用例不再因扩展缺失失败。本轮新增 5 个嵌套命令缓冲区、4 个内联统一块用例通过。剩余 96 项中，95 项原生也不支持，另 1 项为着色器对象功能。
- `compute` 在加入 `VK_EXT_shader_replicated_composites` 之前为 78 / 42 / 0。新协议仅在驱动同时公布扩展和特性时启用。最后 24 个不支持项涉及队列、协作矩阵及浮点非规格化值保留。`resolve` 在两个入口中均有大量未支持项，涉及解析模式组合和图像格式。`api` 的额外 8 个不支持项涉及线条光栅化、全局队列优先级及其查询、主机外部内存、顶点属性除数、变换反馈、robustness2 和 Roadmap 2022。
- `driver` 唯一失败项为 `dEQP-VK.api.driver_properties.conformance_version`。Lavapipe 自报的一致性版本低于正在使用的 API 版本，绕过 UML 直接运行同样失败。保留真实驱动报告和非零测试退出码。
- 单独用 Vulkan 验证层 1.4.370 运行 `WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan` 通过，该次未开启 CTS。另用验证层 1.4.309 运行 CTS 1.4.1.1 的 18 个嵌套命令和内联统一块用例，两侧均通过全部 18 项。两侧的两个 `maintenance3_check` 可变计数用例都会触发验证消息 08004。用例将内联统一块 `descriptorCount` 设为 1,000,000 字节，超过查询到的 `maxInlineUniformBlockSize` 4,096 字节。这里保留 CTS 与验证层各自的结果。
- `descriptor` 的 61 项不支持中，60 项需要 `VK_KHR_acceleration_structure`，1 项需要 `VK_EXT_descriptor_buffer`。9 个内联统一块用例全部通过。两侧 `secondary` 的 15 个不支持项中，9 项超出附件数量限制，6 项涉及解析模式组合。`order` 的 68 项均缺少支持指定读取操作的队列。`sync` 的 13 项不支持用例与原生一致。
- `secondary`、`descriptor`、`order` 和 `sync` 各自比较了完整原生与客体用例名集合。新增特性均用双端 `interop_api` 握手保护，旧服务端及旧 ICD 收到的能力位、消息格式保持原样。将旧客体 ICD 配新服务端和新客体 ICD 配旧服务端分别运行 `commands`，均维持旧基线 472 / 105 / 0。
- `api` 大组在新增着色器特性和深度解析协议后完整复跑。随后平板上的 Turnip 暴露了一处大描述符布局查询问题。Khronos 的 [maintenance3_check.descriptor_set](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/modules/vulkan/api/vktApiMaintenance3Check.cpp) 根据设备限制查询 8,388,608 个采样器，`pImmutableSamplers` 为空。以前封送层按 64 MiB 计算了并未传输的数组，触发 16 MiB 报文上限并断开连接。现在只有实传数组才会检查字节数。`scripts/test-uml-vulkan` 增加了相同计数的查询及随后的 `R4G4`、`RGBA8` 格式查询，主机修复前失败、修复后通过，重跑 `commands` 的统计与表中一致。未运行完整 mustpass 列表。

## Adreno 840 上的 Turnip 像素偏差

在荣耀 MagicPad3 Pro 13.3 的 UML 环境中，Turnip 26.3.2 间歇性出现 `dEQP-VK.binding_model.descriptor_update.random.uniform_buffer` 像素偏差。[Khronos 用例](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/modules/vulkan/binding_model/vktBindingDescriptorUpdateTests.cpp#L1132-L1324) 连续提交 1,000 轮绘制，每轮等待完成，载入和保存同一张 64 × 64 的 RGBA16F 颜色附件，最后一次性复制到主机可见缓冲区。按用例的固定随机种子重放后，预期 RGB 为 `(-418, -639, -221)`。三份失败日志的 PNG 都只有第 0–7 和 16–23 行符合预期，其余 3,072 个像素在每张图内呈相同的偏色，不同轮次偏差不同。

旧版全量映射、关闭 UBWC 和线性图像下都出现了相同现象。分别增加颜色附件屏障和全命令屏障也未解决问题。诊断用 ICD 将该用例的命令缓冲区设为允许同时使用，使 Turnip 绕过自动调优并选择 SYSMEM，连续 6 次通过。这些试验缩小了问题范围，尚未确认具体丢失累积颜色的硬件步骤。

[`turnip-uml.patch`](../upstream/turnip-uml.patch) 在 Turnip 选择渲染模式时，仅对 Adreno 840 的单子通道、单采样、无深度和模板附件、含 `VK_FORMAT_R16G16B16A16_SFLOAT` 且同时要求 `LOAD` 和 `STORE` 的颜色附件优先选用 SYSMEM。保留原有强制使用 GMEM 的条件，正式 ICD 不改应用的命令缓冲区使用标志。可通过 `--deqp-case=dEQP-VK.binding_model.descriptor_update.random.uniform_buffer` 多次复测，再回归 `descriptor` 组。

## 2026-12-17 ARM64 平板记录 · v17r8

### Turnip 的 RGBA8 清除

荣耀 MagicPad3 Pro 13.3（YLP-W00，Android 17 / API 37，Adreno 840）上，使用含 R32F 修复的 Turnip 26.3.2 运行 `descriptor`，380 项中 312 通过、67 不支持、1 失败。`dEQP-VK.binding_model.descriptor_update.samplerless.storage_img_sampler_destroyed_set_1` 的 64 × 64 个像素均为透明黑，预期为不透明绿。该用例单跑 6 次全部通过。用 `--deqp-case=dEQP-VK.binding_model.descriptor_update.samplerless.*` 重复整组，采样图像、存储图像和输入附件三种类型都曾失败。失败时传入的 sampler 可能为已销毁句柄，也可能为零。切换到 `UML_VK_LEGACY_MAP=1` 后仍能复现。

[CTS 用例](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/modules/vulkan/binding_model/vktBindingDescriptorUpdateTests.cpp#L424-L726) 用 `vkCmdClearColorImage` 把 RGBA8 源图清成绿色，再在片段着色器读取。临时诊断 ICD 在同一次提交中额外回读源图、复制一份颜色附件，并向同一缓冲区末尾写入独立校验值。10 轮共 180 次中有 2 次失败。两次都是 1 × 1 存储图像的源像素和两份颜色附件的首像素同时为零，尾部校验值均正确。对照组改为 `vkCmdFillBuffer` 后用 `vkCmdCopyBufferToImage` 初始化源图，交替执行 10 轮，180 次通过。诊断改动仅用于定位，未纳入客体 ICD 和正式测试结果。

[`turnip-uml.patch`](../upstream/turnip-uml.patch) 将 Adreno 840（芯片 ID `0x44050a31`、`0x44050a21`）原有的单采样 2D `R32_SFLOAT` 修复扩展到 `R8G8B8A8_UNORM`。Turnip 在显式图像清除时选用 CP 2D，在同类 GMEM 存储中也会跳过 `STORE_AND_CLEAR` 合并。其他图像格式、采样数、维度和芯片继续使用原路径。尚未测量该选择对大图频繁清除的性能影响，也未确认硬件内部丢失颜色的具体步骤。

在同一台 Adreno 840 平板和同一 Turnip 库复测低频 BGRA8 透明黑，客体 ICD 使用更新构建。14 个原版 BGRA8 清除与渲染通道用例全部通过，原版动态偏移图形与计算用例各重复八次也全部通过。对 Amber 加入清除后和每次绘制后的像素断言，BGRA8 和 RGBA8 各通过八次。完整描述符组按原顺序跑三轮，每轮 313 通过、67 不支持、0 失败。暂未复现透明黑，保留现有补丁。Amber 在通用队列的第 0 个队列中通过 `vkCmdClearAttachments` 清除，后续若复现，须继续区分渲染通道内清除与后续 `LOAD` 或 `STORE`。

### v17r8 实测范围和结果

两份隔离包使用相同的 ARM64 `deqp-vk` 1.4.1.1 和客体 ICD，ICD 的 SHA-256 为 `5820657b2d051eb3096ee8ef3a0e51a555712bed0b4146629072f79e8813ceef`。修复前的 APK 为 `ecff64364318a60a4694506f8804d2fe263b44ac695ede234cacb586829f06ce`，复测 APK 为 `b59f9a89e1ac25acf294c085f74a5d336716019c8b462923a5d457ba598e8471`。复测 APK 内 `libvulkan_freedreno.so` 的 SHA-256 为 `c6687d24f24397d5e6c7c7811e7c635376d15c8c0d0aed6f4fea4ce283b602d0`。

八组共同测试使用 `quick`、`compute`、`resolve`、`descriptor`、`secondary`、`order`、`commands` 和 `sync`。`sync` 省略 `synchronization.internally_synchronized_objects.*` 两项流水线缓存压力测试。核对 QPA 后，三次执行的用例名完全一致，Turnip 前后唯一变化是 `storage_img_sampler_destroyed_set_1` 从失败变为通过。

| 3,297 项共同用例，取各组首轮 | 通过 | 不支持 | 失败 |
| --- | ---: | ---: | ---: |
| 高通系统驱动，修复前的包 | 1,605 | 1,692 | 0 |
| Turnip，修复前的包 | 2,497 | 799 | 1 |
| Turnip，复测包 | 2,498 | 799 | 0 |

另用 `python3 scripts/uml-vulkan/cts.py --print-cases clear` 选择 110 项 RGBA8 和 55 项 R32F 的 2D 清除测试，包含线性和最优布局、多层图像及多个子资源范围。复测包的 Turnip 通过全部 165 项。主机使用上述 x86_64 `WARP_TEST_VK_CTS` 和 `WARP_VK_CTS_SET=clear bash scripts/test-uml-vulkan`，原生 Lavapipe 与经 UML ICD 转发各通过 165 项。

复测包额外执行了两轮完整 `descriptor`，按通过、不支持、失败计，结果依次为 313 / 67 / 0、312 / 67 / 1。连同首轮及独立执行的 18 轮，`samplerless` 的 18 项合计执行 378 次，全部通过。额外执行未计入覆盖总数。

第三轮 `descriptor` 的失败为 `dynamic_offset.shader_reuse_differing_layout_graphics`。该 [Amber 用例](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/data/vulkan/amber/binding_model/dynamic_offset/shader_reuse_differing_layout_graphics.amber#L77-L106) 将 256 × 256 的 `B8G8R8A8_UNORM` 颜色缓冲区清为不透明黑，再绘制两个矩形。第 104 行检查从 `(128, 0)` 开始的未绘制区域时，有 16,384 个像素不符，首个像素为透明黑。随后单独重跑该项 18 次均通过。该格式不在本次补丁范围内，尚未确认间歇性失败的原因。

## 2026-12-17 ARM64 平板记录 · v17r7

荣耀 MagicPad3 Pro 13.3（YLP-W00），Android 17 / API 37，Adreno 840，6 核、4096 MiB UML。每格依次为通过、不支持、失败。使用相同的 ARM64 CTS 1.4.1.1，比对两边八组的全部用例名。与 v17r6 相比新增 `descriptor`、`secondary`、`sync` 和 `order`，`driver` 的不同版本对照保留在 v17r6 记录中，本表未重复运行。

| 组 | 高通系统驱动 512.842.53 | Turnip 26.3.2（含 RGBA16F 修复） |
| --- | --- | --- |
| `quick` | 161 / 0 / 0 | 161 / 0 / 0 |
| `commands` | 547 / 30 / 0 | 487 / 90 / 0 |
| `compute` | 99 / 21 / 0 | 97 / 23 / 0 |
| `resolve` | 61 / 502 / 0 | 37 / 526 / 0 |
| `descriptor` | 318 / 62 / 0 | 312 / 67 / 1 |
| `secondary` | 2 / 1,071 / 0 | 1,058 / 15 / 0 |
| `sync` | 249 / 6 / 0 | 245 / 10 / 0 |
| `order` | 170 / 0 / 0 | 102 / 68 / 0 |
| 每驱动共 3,299 项 | 1,607 / 1,692 / 0 | 2,499 / 799 / 1 |

- 系统驱动使用 SHA-256 为 `994aa5f6e99c7b97188a77c37b6c59b8308a2c302809ac5ab79e000afd1499cd` 的隔离包，Turnip 使用 `76074f7eb51ac0eb3e5d720bd31eefcbeda78f8d55c591f6a05374b8bf193243`。后者替换了 Turnip 库。两次的客体 ICD、宿主渲染器和系统驱动一致。两边 `commands` 的 4 个内联统一块用例均通过。Turnip 的 5 个嵌套命令缓冲区用例通过，高通均报告不支持。高通 `secondary` 中 1,066 项缺少动态渲染未用附件能力，另 5 项涉及解析。
- Turnip 的 `sync` 初测在 800 秒时限内没有跑完。正式统计将 253 项与 `internally_synchronized_objects.pipeline_cache_compute`、`pipeline_cache_graphics` 分开执行，后两项给 2,100 秒时限，两项均通过。复核每份 QPA 的会话结束标记、结果与用例名，合并两份日志，确认 255 个用例与系统驱动逐项相同。
- RGBA16F 修复后的 `descriptor_update.random.uniform_buffer` 独跑 12 次均通过。表内 `descriptor` 的失败发生在 `descriptor_copy.graphics_uab.combined_image_sampler_5`。另跑 4 次 `graphics_uab.*`，每次均为 74 / 1 / 0。与流水线缓存压力测试并行再跑完整描述符组，三轮依次为 313 / 67 / 0、312 / 67 / 1、312 / 67 / 1。两次失败分别为 `graphics.storage_image_array1` 和 `graphics_uab.combined_image_sampler_array0`。三份失败图的 4,096 个像素均为 RGBA `(255, 0, 255, 0)`，对应[描述符复制测试](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/modules/vulkan/binding_model/vktBindingDescriptorCopyTests.cpp)中着色器的校验失败分支。
- 停止并行压力后再跑三轮 `descriptor`，依次为 312 / 67 / 1、310 / 67 / 3、313 / 67 / 0。涉及 `graphics.combined_image_sampler_6`、`descriptor_update.samplerless.input_attachment_sampler_one_set_1`、`compute.combined_image_sampler_4`、`graphics.input_attachment_4`。单独执行仍有波动，复测结果未覆盖原始失败或累加进表。

### Turnip 清除路径复测

多次出错的图像复制用例使用 `vkCmdClearColorImage` 初始化 `R32_SFLOAT` 图像，再交给计算着色器或片段着色器读取。最终 [Turnip 补丁](../upstream/turnip-uml.patch)修改 `use_generic_clear_for_image_clear`，仅在 Adreno 840 的两个芯片 ID（`0x44050a31` 和 `0x44050a21`）上，对单采样 2D `R32_SFLOAT` 图像选用 CP 2D 清除。其他格式保留驱动的默认选择。没有改写应用提交的屏障或替换 CTS 的输出。

使用[最终隔离包](verification.md)重复 `descriptor` 七轮。每轮均为 313 通过、67 不支持、0 失败。对照每份 QPA，七轮各有相同的 380 个用例。将修复前失败的 7 个用例按原名取出，单独重复 12 轮，84 次均通过。`samplerless.input_attachment_sampler_one_set_1` 的输入是 RGBA8，未走这项 R32F 修复。其间歇性错误的具体原因仍未确认。上述复测期间没有同时跑流水线缓存压力测试。未把重复执行计为新增覆盖。

最终隔离包共复跑 **3,297 项，2,498 通过、799 不支持、0 失败**。除 `descriptor` 取首轮完整日志外，`quick`、`commands`、`compute`、`resolve`、`order`、`secondary` 和 `sync` 也使用本次独立日志。`sync` 复跑 253 项，243 通过、10 不支持。计算和图形流水线缓存两项压力测试仅在上表的驱动上运行，未计入最终包复测。按名称对比共同的 3,297 项，唯一变化为 `descriptor_copy.graphics_uab.combined_image_sampler_5` 从失败变为通过。

## 2026-12-17 ARM64 平板记录 · v17r6

荣耀 MagicPad3 Pro 13.3，Android 17，Adreno 840。UML 客体加载 `v17r6` 工具。使用上表 ARM64 版 Vulkan CTS 1.4.1.1。每格依次为通过、不支持、失败。两套驱动分开统计。

| 组 | 高通系统驱动 512.842.53 | Turnip 26.3.2 |
| --- | --- | --- |
| `quick` | 161 / 0 / 0 | 161 / 0 / 0 |
| `commands` | 543 / 34 / 0 | 478 / 99 / 0 |
| `compute` | 99 / 21 / 0 | 97 / 23 / 0 |
| `resolve` | 61 / 502 / 0 | 37 / 526 / 0 |
| `driver` | 5 / 0 / 0 | 4 / 0 / 1 |
| 每驱动共 1,426 项 | 869 / 557 / 0 | 777 / 648 / 1 |

初测高通在 270 秒时限内没有完成 `commands`，Turnip 在大描述符查询失败后进入格式查询时崩溃。单跑两套驱动的 `format_feature_flags2` 各 184 项全过。修复空数组的长度检查后，将 `api.command_buffers.*` 的 124 项与其余 453 项分开运行。对照每份 QPA 的开始、结束、用例名称和状态，组内没有重复或缺项。两套驱动的 `descriptor_set` 和 `trim_command_pool_secondary` 都通过，未再发生该崩溃或超时。高通的采样器查询数量达到 16,777,216。

### 版本检查复测

直接通过客体 `VkPhysicalDeviceDriverProperties` 查询到高通 `1.4.1.0`，Turnip `1.4.6.1`。1.4.1.1 的 `dEQP-VK.api.driver_properties.conformance_version` 对 Turnip 返回 `Wrong driver conformance version (not known)`。另用 Mesa CI ARM64 的 Vulkan CTS 1.4.7.1 运行 `api.driver_properties.*`、`api.maintenance3_check.descriptor_set` 和 `api.version_check.*`，Turnip 9 项全过，高通通过 8 项，唯一失败是同一版本检查，错误信息相同。两次记录都保留，未修改版本号，未将复测累加到表中。

复测使用镜像 `registry.freedesktop.org/mesa/mesa/debian/arm64_test-vk@sha256:c9d994b80a40dfa43918c354af7a113ff885a029588035491d25c2e29b467361` 的 `deqp-vk`，SHA-256 为 `3a583cbacf70164c40097052e60489744bf4dc8640108ac7d6e752eaf7ccf1c5`，dEQP 报告提交 `792061d3fa41294b14cd499ab80dfed3a4ae43c1`。构建包含 Mesa CI 对深度屏障、打包格式填充位和 reconvergence 测试用时的三处补丁。新版工具要求 GLIBC 2.38，测试时单独用 Debian ARM64 glibc 2.41 加载器和运行库，保留客体系统 glibc 2.36。

## ARM64 真机复现

在 UML 内启用客体 Vulkan ICD 并确认已使用新版客体工具。把 ARM64 版及相邻的运行数据放在可执行的测试目录，在该目录内分别使用 `--vulkan14`、`--turnip14`。日志第一段的 `deviceName` 应对应所选驱动。下面运行 `quick` 组。在主机项目根目录执行 `python3 scripts/uml-vulkan/cts.py --print-cases commands` 即可取得 `commands` 组的 `cases` 值，其他组可替换末尾的组名。前述 x86_64 测试数据不可替代平板结果。

```sh
cases='dEQP-VK.api.version_check.*,dEQP-VK.api.info.get_physical_device_properties2.*,dEQP-VK.api.info.image_format_properties2.2d.optimal.r8g8b8a8_unorm'
for driver in vulkan14 turnip14; do
    uml-gpu --"$driver" env LD_PRELOAD=/usr/local/lib/uml-gpu/libvulkan_uml.so \
        ./deqp-vk --deqp-case="$cases" --deqp-log-filename="$driver.qpa" || exit 1
done
```

把同一轮中分开运行的 QPA 日志复制到构建机。以下示例分别从两个目录读取同一组用例，要求每个目录内的文件没有重复用例。重试产生的日志要单独保存。脚本检查两侧用例名集合一致，打印逐文件和合计状态。用例失败、日志截断、用例重复或两侧集合不一致时返回非零。两边都漏跑相同的用例时，仍需对照原始用例列表。

```sh
python3 scripts/uml-vulkan/cts.py --check-qpa system/*.qpa --against turnip/*.qpa
```

## 映射回读与描述符阶段

`python3 scripts/uml-vulkan/cts.py --print-cases stages` 单独选择 `dEQP-VK.binding_model.stages.*` 三项。它们已在 `descriptor` 中，不能在同一次 `--check-qpa` 中重复计数。

CTS 1.4.1.1 的这三项从标为 `TRANSFER_DST` 的映射缓冲区读取颜色值。系统驱动使用非一致内存时，代理在等待完成后仍可能保留旧值。针对只有一次绑定、无额外创建标志和 `pNext`、用途仅为 `VK_BUFFER_USAGE_TRANSFER_DST_BIT` 的普通缓冲区，客体在同步下载时也更新这类读回副本。设备地址分配与再次绑定的内存继续要求显式同步。非一致内存不会隐式上传。应用仍应遵循 Vulkan 的 flush 和 invalidate 要求。

真机测试用 `commands`、`descriptor`、`sync` 和 `order` 四组分开生成日志。Turnip 的 `sync` 含耗时较长的管线缓存并发用例，单组 600 秒可能超时。延长外层进程时限后重跑完整分组。保留中断日志，不将其拼接进最终 QPA。
