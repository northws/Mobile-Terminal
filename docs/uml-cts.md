# UML Vulkan CTS 对照测试

这组测试在同一台 Linux 主机上使用同一份 `deqp-vk`。第一轮由 Vulkan 加载器直接调用 Lavapipe，第二轮由加载器调用项目的客体 ICD，再由独立渲染器进程调用 Lavapipe。两次运行使用各自的 QPA 日志，脚本比较用例名称并分开统计 `Pass`、`Fail` 和 `NotSupported`。这能定位 ICD 的封送和能力报告问题。Android 驱动的结果要在 UML 真机中单独核对。

## 工具来源

本轮使用 [Khronos VK-GL-CTS 1.4.1.1](https://github.com/KhronosGroup/VK-GL-CTS/tree/vulkan-cts-1.4.1.1) 的 Mesa CI 构建，启动时报告 `3299a07b86cf0b15f86d1a441e323e515b15f255`。镜像内 `deqp-vk/deqp-vk-version` 记录一处 Mesa CI 补丁 `Stop querying device address from unbound buffers`。本项目没有修改 CTS 用例。工具和运行数据不随 APK 分发。CTS 子集及验证层通过均不能认定 Vulkan 一致性认证通过。

| 平台 | Mesa CI 镜像及 manifest 摘要 | `deqp-vk` SHA-256 |
| --- | --- | --- |
| x86_64 | `registry.freedesktop.org/mesa/mesa/debian/x86_64_test-vk@sha256:a8390b4f51d8a750a0f3d3e376ed0ea660a9c32cc8ffa2e9c8dcef296b7b38e5` | `98a50f91795d6a431f3ea1f980923661a0363c1ec614607c300586dff371bd7b` |
| ARM64 | `registry.freedesktop.org/mesa/mesa/debian/arm64_test-vk@sha256:430ebd56e9c27b4b7e3eb6b330641aaa6a8f9967f01439f4ecb71a490fe31562` | `bc37d4f5fedf9eba52547b4f4c36e4353ef71e187d21bafcb29f99f9a94ccd1e` |

两份镜像最后一层的 SHA-256 分别为 `1301c2f6a1083377b219135a764da13f4654f575b7380b15bb7c4676f57875b5` 和 `8ebfee3c27a7777ad48ff6a4ce9365a1995c4cc7fd6a54b33114f03ba7d5cb20`。提取 `deqp-vk/external/vulkancts/modules/vulkan/` 时保留整个目录，尤其是同目录的 `vulkan/amber/compute/`。镜像中的 `deqp-vk-main` 使用不同的提交和用例数。

## 主机复现

在项目根目录准备好 `scripts/test-uml-vulkan` 使用的两套 Mesa 源码缓存、`glslc`、Wayland 客户端开发包、Vulkan 加载器和支持 1.4 的 Lavapipe。将 `WARP_TEST_VK_CTS` 指向上面的 x86_64 可执行文件。每次调用会从当前项目源码重新编译客体 ICD 和渲染器。脚本会在临时目录创建私有 Unix 套接字。`deqp-vk` 多次加载、卸载驱动，主机测试的渲染器只接受一条连接，因此仅对子进程预加载这份 ICD，保留同一条连接。

```sh
export WARP_TEST_VK_CTS=/opt/deqp-vk/external/vulkancts/modules/vulkan/deqp-vk
for suite in quick commands compute resolve api driver; do
    WARP_VK_CTS_SET=$suite bash scripts/test-uml-vulkan || exit 1
done
```

单独执行 `bash scripts/test-uml-vulkan` 前请取消 `WARP_TEST_VK_CTS`。CTS 与 `WARP_TEST_VK_VALIDATION`、`WARP_TEST_VK_EXTERNAL`、`WARP_TEST_WAYLAND_WSI` 分开运行。完整用例选择见 [`cts.py`](../scripts/uml-vulkan/cts.py)。脚本在可执行文件缺失、驱动未建立连接、CTS 退出异常、日志截断、两侧用例集合不一致或出现失败时返回非零。`NotSupported` 单列。`api` 包含 `quick`，统计总数时不要重复相加。

## 2026-12-17 主机记录

WSL2 Debian 13 x86_64，Lavapipe `llvmpipe (LLVM 19.1.7, 256 bits)`。下表每格依次为通过、不支持、失败。每组使用固定的选择表达式。大组 `api` 通过 `--deqp-runmode=txt-caselist` 生成同一选择的 6,363 条 `TEST:` 记录，再每三项分配至三个独立进程，核对三份 QPA 没有重叠且合并后与原生用例集合相等。

| 组 | 覆盖内容 | 原生 Lavapipe | UML ICD + Lavapipe |
| --- | --- | --- | --- |
| `quick` | API 版本、入口、独立属性、RGBA8 图像格式查询 | 161 / 0 / 0 | 161 / 0 / 0 |
| `api` | 版本、`api.info`、设备初始化 | 5,972 / 391 / 0 | 5,963 / 400 / 0 |
| `commands` | 命令缓冲区、对象和私有数据、基础同步、填充更新、格式标记、维护功能、空句柄和基本绘制 | 482 / 95 / 0 | 472 / 105 / 0 |
| `compute` | 基本计算、内建变量、间接分发 | 96 / 24 / 0 | 96 / 24 / 0 |
| `resolve` | 深度及模板解析属性和 32×32、4 倍采样用例 | 37 / 526 / 0 | 37 / 526 / 0 |
| `driver` | 驱动名称、标识和认证版本 | 4 / 0 / 1 | 4 / 0 / 1 |
| 去重合计 | 共 7,628 项 | 6,591 / 1,036 / 1 | 6,572 / 1,055 / 1 |

- 旧版 `3acdadf` 的单实例限制使 `quick` 中 160 项失败。修复多实例调度后仍有 5 项失败，分别涉及错误返回时没有清零图像格式属性、Vulkan 内存模型独立特性、子组旋转能力不一致，以及两个函数查询测试。现已通过 161 项。主机还交叉测试旧版和当前版的客体与宿主，双向计算与映射均通过。
- `commands` 中 `bad_inheritance_info_random` 暴露主命令缓冲区错误读取应忽略的继承信息。现在根据分配时保存的级别只读取次级命令缓冲区的继承信息。补充 `VK_EXT_private_data` 的设备入口后，40 个私有数据用例不再因扩展缺失失败。剩余 105 项不支持中，95 项原生也不支持，主要缺少专用计算队列等。UML 额外缺少嵌套命令缓冲区、内联统一块和着色器对象。
- `compute` 在加入 `VK_EXT_shader_replicated_composites` 之前为 78 / 42 / 0。新协议仅在驱动同时公布扩展和特性时启用。最后 24 个不支持项涉及队列、协作矩阵及浮点非规格化值保留。`resolve` 在两个入口中均有大量未支持项，涉及解析模式组合和图像格式。`api` 的额外 9 个不支持项涉及线条光栅化、全局队列优先级、内联统一块、主机外部内存、顶点属性除数、变换反馈、robustness2 和 Roadmap 2022。
- `driver` 唯一失败项为 `dEQP-VK.api.driver_properties.conformance_version`。Lavapipe 自报的一致性版本低于正在使用的 API 版本，绕过 UML 直接运行同样失败。保留真实驱动报告和非零测试退出码。
- `api` 大组在新增着色器特性和深度解析协议后完整复跑。随后平板上的 Turnip 暴露了一处大描述符布局查询问题。Khronos 的 [maintenance3_check.descriptor_set](https://github.com/KhronosGroup/VK-GL-CTS/blob/vulkan-cts-1.4.1.1/external/vulkancts/modules/vulkan/api/vktApiMaintenance3Check.cpp) 根据设备限制查询 8,388,608 个采样器，`pImmutableSamplers` 为空。以前封送层按 64 MiB 计算了并未传输的数组，触发 16 MiB 报文上限并断开连接。现在只有实传数组才会检查字节数。`scripts/test-uml-vulkan` 增加了相同计数的查询及随后的 `R4G4`、`RGBA8` 格式查询，主机修复前失败、修复后通过，重跑 `commands` 的统计与表中一致。未运行完整 mustpass 列表。

## 2026-12-17 ARM64 平板记录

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
