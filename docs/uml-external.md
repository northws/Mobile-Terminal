# UML Vulkan 跨进程图像、缓冲区与同步

使用同一个 UML 会话中两个独立的 Vulkan 1.4 进程，可以在同一物理 GPU、同一驱动之间共享 `VkImage` 和 `VkBuffer` 的存储，并传递栅栏、二进制信号量或时间线信号量。应用先查 `vkEnumerateDeviceExtensionProperties`、`vkGetPhysicalDeviceExternalBufferProperties`、`vkGetPhysicalDeviceImageFormatProperties2`、`vkGetPhysicalDeviceExternalSemaphoreProperties` 和 `vkGetPhysicalDeviceExternalFenceProperties`，再启用所需扩展。普通 Vulkan 1.1 入口不开放这些能力。

## 外部内存

- 使用 `VK_KHR_external_memory_fd` 的 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT`。创建缓冲区时指定 `VkExternalMemoryBufferCreateInfo`，分配内存时指定 `VkExportMemoryAllocateInfo`，通过 `vkGetMemoryFdKHR` 导出。应用可用 `dup` 或客体 Linux 的 `SCM_RIGHTS` 把描述符交给另一个进程。导入使用 `VkImportMemoryFdInfoKHR`，大小、内存类型索引和专用分配方式必须匹配。导入成功后 ICD 关闭传入的客体描述符，失败则由调用者继续持有。
- 宿主只为驱动同时支持导出和导入的缓冲区用途报告能力。系统 Vulkan 在支持时以 `AHardwareBuffer` BLOB 共享存储，Turnip 和主机 Lavapipe 使用各自驱动的原生 `OPAQUE_FD`。传给另一个 Android 渲染进程的仍是原始存储的引用。没有把 GPU 缓冲区内容复制到客体。应用显式 `vkMapMemory` 时仍有跨内核映射传输。
- Linux 客体和 Android 内核维护各自的文件描述符表。客体得到的 `OPAQUE_FD` 是一条专用连接，内含一次导出的随机标识。宿主 vtest 子进程持有原生对象，直到最后一个客体描述符关闭。每个导出占一个连接，成功导入的原生对象有独立生命周期。未发布的导出在宿主等待约 10 秒后失效。客体读取标识时使用 `MSG_PEEK`，应用应按不透明句柄使用这个 fd，直接读写可能使其失效。
- 只有宿主本地的 Unix socket 传递 Android fd 或 AHB。宿主双方校验 `SO_PEERCRED` 的 UID，使用 `getrandom` 生成 256 位随机标识，抽象套接字地址只包含其中一半。导入端核对完整标识、后端、设备和驱动 UUID、资源类型、大小和内存类型。标识代表访问权，不应记录或转发给无关进程。此设计仍假定受信任的 UML 客体和应用。

### 外部图像

1. 给 `VkPhysicalDeviceImageFormatInfo2` 链入 `VkPhysicalDeviceExternalImageFormatInfo`，查询 `OPAQUE_FD`。检查 `VkExternalImageFormatProperties` 的 `IMPORTABLE`、`EXPORTABLE` 和 `DEDICATED_ONLY`。目前支持独占共享、无特殊标志的 2D optimal 图像，单层、单样本、单 mip。用途限驱动支持的传输、采样、存储、颜色附件和输入附件。Android AHB 的单平面路径映射 RGBA8 UNORM、RGBA16F 和 RGB10A2 UNORM。Turnip 与 Lavapipe 根据原生 FD 能力判断格式。NV12、I420 与 P010 另见[多平面外部图像](uml-yuv.md)。
2. 两端用相同的格式、宽高和用途创建图像，指定 `VkExternalMemoryImageCreateInfo`，初始布局为 `UNDEFINED`。根据 `vkGetImageMemoryRequirements2` 的结果分配专用内存，链入 `VkMemoryDedicatedAllocateInfo.image` 和导出或导入结构，绑定偏移为 0。接收方必须匹配导出方的分配大小、类型和图像描述。失败后仍由调用者持有客体 FD。不能再导出已导入的内存。
3. 系统驱动在创建时查询原生 AHB 用途并预分配 gralloc 图像。ICD 从 AHB 获取分配大小和内存类型，避免在绑定前查询原生 AHB 图像的内存要求。生产者在分配时导入这个 AHB。消费者在成功导入共享对象后释放本地预分配的临时 AHB。两个设备最终使用同一块存储，图像交接无需传送像素。Turnip 和 Lavapipe 直接使用原生 `OPAQUE_FD`。
4. 应用负责提交图像屏障。测试将生产者的 `TRANSFER_DST_OPTIMAL` 转成 `GENERAL`，释放给 `VK_QUEUE_FAMILY_EXTERNAL`，接收方获取所有权后转到 `TRANSFER_SRC_OPTIMAL`，校验图案并反向写入。两个方向分别通过 fence 加 IPC、共享时间线或一次性的 `SYNC_FD` 建立执行依赖。直接跨进程移交同一 Vulkan 驱动的资源时保留应用的队列族和布局。测试为校验像素使用 staging buffer，这个读回步骤独立于图像交接。

## 同步

跨进程使用 GPU 存储时，两个进程都要用 `VK_QUEUE_FAMILY_EXTERNAL` 释放和获取资源所有权。可用 `VkFence` 等待一次提交完成，再用客体 IPC 通知接收方。需要 GPU 队列等待时，应用可以启用 `VK_KHR_external_semaphore_fd`。需要由另一个进程的 CPU 等待提交完成时，可以启用 `VK_KHR_external_fence_fd`。两端应选择同一驱动和设备。

### 外部栅栏

先用 `vkGetPhysicalDeviceExternalFenceProperties` 分别查询 `OPAQUE_FD` 和 `SYNC_FD`。客体只上报宿主驱动同时支持导入、导出和自身句柄兼容的类型。只有两端协商了 `UML_INTEROP_API` 且宿主返回 `UML_EXT_FENCE` 后，客体才启用新命令。创建逻辑设备时启用 `VK_KHR_external_fence_fd`。生产者给 `VkFenceCreateInfo` 链入 `VkExportFenceCreateInfo`，通过 `vkGetFenceFdKHR` 导出，消费者通过 `vkImportFenceFdKHR` 导入。

- `OPAQUE_FD` 使用引用语义。客体 fd 携带随机标识，宿主渲染进程之间传递对应的原生 fd，两个进程共享栅栏状态。禁止把不透明信号量当作栅栏导入。
- `SYNC_FD` 使用复制语义。导出时栅栏必须已发信号或已提交信号操作。接收者用 `VK_FENCE_IMPORT_TEMPORARY_BIT` 临时导入，等待后用 `vkResetFences` 恢复并重置原栅栏。应用也可以传入 `fd = -1` 表示已发信号。
- 高通系统驱动在导出 `SYNC_FD` 后可能仍将原栅栏报告为已发信号。若高通集成 GPU 只支持 `SYNC_FD`，且栅栏没有临时导入，宿主为同一个客体句柄换入同配置的未触发栅栏，避免重置仍在执行的提交。旧栅栏等到完成通知后回收，销毁设备时清理剩余对象。每个渲染进程最多保留 32 个待回收栅栏，满额时在导出前返回 `VK_ERROR_TOO_MANY_OBJECTS`。Turnip 和支持 `OPAQUE_FD` 的驱动继续使用原生导出语义。

### 原生二进制信号量

对 `vkGetPhysicalDeviceExternalSemaphoreProperties` 的每个句柄类型单独查询，省略 `VkSemaphoreTypeCreateInfo` 时默认查询二进制能力。两个 ICD 端点协商 `UML_INTEROP_API` 后，宿主检查原生扩展和驱动的导入、导出及类型兼容位。驱动只支持单向传递或不支持该类型时，客体查询结果为零。二进制模式无须启用时间线特性。

- `OPAQUE_FD` 使用引用语义。生产者以 `VkExportSemaphoreCreateInfo` 创建可导出的信号量，调用 `vkGetSemaphoreFdKHR` 获取客体描述符。消费者创建二进制信号量，调用 `vkImportSemaphoreFdKHR` 导入，可选永久或临时导入。宿主传递原生文件描述符，两个 GPU 队列可使用同一信号量负载。
- `SYNC_FD` 使用复制语义。生产者须先向队列提交信号操作，再调用 `vkGetSemaphoreFdKHR`。宿主将原生 `sync_file` 留在导出连接对应的进程，通过 `poll` 等待它完成。客体的 `sync_file` 在同步完成或发生错误时变为可读。消费者用 `VK_SEMAPHORE_IMPORT_TEMPORARY_BIT` 导入，可在 GPU 尚未完成时操作。`fd = -1` 表示已发信号。
- 导入尚未完成的 `SYNC_FD` 时，消费者的渲染进程创建一次性的随机标识。客体 ICD 把它写入对应的代理连接，宿主的导出进程通过本地 Unix socket 将原生 fd 发给导入进程。双方检查 UID、标识和驱动，导入端核对 UUID 和句柄类别。导入成功后 ICD 关闭传入的客体 fd，失败时仍由调用者持有。

### SYNC_FD 导出失败时的处理

栅栏和二进制信号量共用这条路径。客体先创建待返回的描述符，宿主渲染进程和中转进程在同一个本地 Unix socket 上完成身份校验、就绪确认、交付和最终确认。客体和宿主之间的 Vulkan 请求与应答格式保持不变。

1. 中转进程未确认就绪时，宿主返回 `VK_ERROR_TOO_MANY_OBJECTS`。此时还没有调用驱动的 `vkGetFenceFdKHR` 或 `vkGetSemaphoreFdKHR`，原信号仍然可用。驱动导出自身失败时，宿主取消交接并返回驱动错误。
2. 驱动导出成功后，原信号已转移。此时若文件描述符交付失败或最终确认丢失，宿主返回 `VK_ERROR_DEVICE_LOST` 并结束当前渲染进程。客体关闭临时描述符和主连接，不向应用返回 fd。后续 Vulkan 等待立即失败，避免无限等待已经转移的信号。
3. 同一客体 ICD 连接上的所有逻辑设备都会受到影响。应用应重启使用该连接的进程。其他客体进程的独立渲染连接保持可用。

### 客体原生 sync_file

UML 内核提供 `/dev/uml-sync`，用 `_IO('U', 0xf0)` 将已连接的 Unix 流套接字包装成内核 `sync_file`，用 `_IO('U', 0xf1)` 从单个 UML 栅栏取回该套接字。两种 ioctl 的第三个参数均为 fd 整数，返回新的 `FD_CLOEXEC` 描述符。栅栏与二进制信号量的 `SYNC_FD` 都能在客体使用 `SYNC_IOC_FILE_INFO`、`SYNC_IOC_MERGE`、`poll(POLLIN)`、`dup` 和 `SCM_RIGHTS`。

- `WRAP` 只接受已连接且接收队列没有待收文件描述符的 Unix 流套接字。成功后，内核在套接字剩余生命周期内禁止该接收端通过 `SCM_RIGHTS` 收取文件描述符，避免同步文件和底层连接相互持有。`dup`、`UNWRAP` 或重新设置 `SO_PASSRIGHTS` 都不会解除限制。应用仍可以在其他普通套接字上通过 `SCM_RIGHTS` 传递这个同步文件。
- 每次包装都会分配独立的 `dma_fence` 时间线。宿主收到 `POLLIN` 后用 `SYNC_IOC_FILE_INFO` 检查 Android 原生同步文件，只有状态为正或驱动直接返回已完成的 `-1` 时才发送完成字节。客体内核工作队列通过 `MSG_PEEK` 读取通知，成功时触发栅栏，坏字节、EOF 或套接字错误则将栅栏置为 `-EIO`。
- `SYNC_IOC_MERGE` 可合并多个独立时间线，`FILE_INFO` 和 `poll` 反映聚合状态。`UNWRAP` 只接受本驱动的单个栅栏。合并后的 `dma_fence_array` 和其他驱动的 `sync_file` 缺少一一对应的宿主 fd，无法通过此接口再导入宿主 Vulkan。
- 最后一个栅栏引用释放时，内核异步移除等待队列项并释放套接字。已经开始等待的合并栅栏可能会持有输入栅栏，直到收到完成通知或连接关闭。

### 时间线信号量

1. 通过 `VkPhysicalDeviceExternalSemaphoreInfo.pNext` 链入 `VkSemaphoreTypeCreateInfo`，明确查询 `VK_SEMAPHORE_TYPE_TIMELINE`。创建逻辑设备时启用 `timelineSemaphore` 和 `VK_KHR_external_semaphore_fd`。
2. 生产者用 `VkExportSemaphoreCreateInfo` 和 `VkSemaphoreTypeCreateInfo` 创建时间线，通过 `vkGetSemaphoreFdKHR` 传给消费者。消费者创建独立时间线，用 `vkImportSemaphoreFdKHR` 永久导入 `OPAQUE_FD`。导入目标不能有正在执行的操作。
3. 两个渲染进程各自使用驱动原生的时间线。宿主以共享页上的 64 位原子计数器同步已完成的值，Android 使用 `ASharedMemory`，Linux 测试使用禁止扩缩容的 `memfd`。每个已连接的时间线有一个宿主线程。共享页完成值增加时，进程间 `futex` 立即唤醒对端，由辅助线程调用 `vkSignalSemaphore`。即使主连接在驱动中等待，辅助线程也能处理信号。
4. `vkQueueSubmit` 和 `vkQueueSubmit2` 提交本地信号后，辅助线程按约 1 ms 的间隔查询驱动，空闲时逐步延长到 32 ms，兼顾首次导出前已提交的工作。客体 `vkWaitSemaphores` 长时间等待时也会降低 RPC 频率。转发过程有宿主 CPU 参与。
5. 每个渲染进程最多连接 16 条共享时间线。销毁信号量时唤醒辅助线程并等待它退出，最后同步一次完成值，再解除共享页映射和关闭本地 fd。驱动报错、客体进程异常退出、对端不再发信号等情形可能导致等待无法完成。调用者应设置有限超时。

## 限制

- 缓冲区只覆盖无特殊创建标志的情形，支持非专用和携带 `VkMemoryDedicatedAllocateInfo.buffer` 的分配。导出和导入不能同时请求。未支持跨驱动共享、跨设备共享、外部缓冲区设备地址组合、受保护内存、映射任意 dma-buf 或导入原生 Android fd。不要对 `OPAQUE_FD` 调用 `vkGetMemoryFdPropertiesKHR`。
- 时间线共享要求有序、单调递增的信号。尚未覆盖并发多生产者竞争、重新导入已连接的时间线、再导出已导入的时间线和临时时间线导入。
- 没有 `/dev/uml-sync` 时，旧内核可用套接字代理支持基本 Vulkan 导入，但没有 sync_file ioctl、合并和错误状态查询。设置 `UML_SYNC_REQUIRE_NATIVE=1` 可强制使用内核 `sync_file`。应用不要直接读写代理连接。Chromium、MediaCodec 和 Wayland 的图像句柄不能直接传给这条同步对象导入路径。
- 默认客体 `socat` 最多同时维护 4 条 vtest 连接。测试需要 2 条普通连接，另为每个尚未关闭的导出描述符占用 1 条。没有空闲连接时导出可能超时并返回 `VK_ERROR_TOO_MANY_OBJECTS`。运行专项测试前退出其他占用该会话 VirGL 的程序。
- 高通系统驱动的 32 个待回收栅栏槽由一个渲染进程中的逻辑设备共用。只有原逻辑设备再次导出或销毁时才会回收它已完成的栅栏。若一个设备占满后暂停导出，另一个设备可能持续收到 `VK_ERROR_TOO_MANY_OBJECTS`，直到原设备触发回收。

## 复测

构建机运行以下命令。运行验证层测试前应安装 Vulkan 1.4 加载器、Lavapipe 和 `VK_LAYER_KHRONOS_validation`。建议验证层使用 1.4.370.0 或更新版本。

```sh
WARP_TEST_VK_EXTERNAL=1 bash scripts/test-uml-vulkan
WARP_TEST_VK_EXTERNAL=1 WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan
bash scripts/build-uml-vk-triangle --external
bash scripts/build-uml-vk-triangle --fence
bash scripts/build-uml-vk-triangle --sync-file
```

通过系统文件选择器导入 `build/uml-vk-external`，在已经开启 Vulkan ICD 和 VirGL 的 UML 控制台执行。

```sh
install -m755 /host/Downloads/uml-vk-external /tmp/uml-vk-external
for drv in vulkan14 turnip14; do
    timeout 55 uml-gpu --$drv /tmp/uml-vk-external
    timeout 55 uml-gpu --$drv env UML_VK_EXTERNAL_SEMAPHORE=1 /tmp/uml-vk-external
    timeout 55 uml-gpu --$drv env UML_VK_EXTERNAL_SEMAPHORE=1 UML_VK_EXTERNAL_RETAIN=1 /tmp/uml-vk-external
done
```

测试在加载 Vulkan 前 `fork`，两个进程分别创建设备和上下文。生产者和消费者交替填充同一块 64 KiB GPU 存储，双方只映射各自的私有暂存区，各验证 16,384 个字。测试还检查 `FD_CLOEXEC`、`dup`、`SCM_RIGHTS`、错误大小被拒绝及导入后 fd 所有权。时间线模式在消费者开始工作后延迟 50 ms 才提交生产者 GPU 信号 1，消费者 GPU 等待 1 后写入并发出 2，生产者等待 2 后核对。保留测试让生产者把两个描述符发到客体 Unix socket 的接收队列，销毁设备并结束进程后，消费者才打开 Vulkan、接收并导入两个描述符，核对已有的 GPU 数据与时间线。驱动未提供外部内存时普通测试返回 77。

WSL Lavapipe 上独立运行 20 轮，其中 10 轮启用时间线，全部通过。用 `3acdadf` 的旧 ICD 测试新服务端，1.1 和 1.4 的映射回归均通过。Khronos 验证层 1.4.309 与 1.4.363 在时间线导出时报告 `VkExportSemaphoreCreateInfo` 的 01124 错误。核对[旧版检查逻辑](https://github.com/KhronosGroup/Vulkan-ValidationLayers/blob/v1.4.363/layers/core_checks/cc_synchronization.cpp)可见它只查询了二进制能力。[1.4.370.0 的检查逻辑](https://github.com/KhronosGroup/Vulkan-ValidationLayers/blob/vulkan-sdk-1.4.370.0/layers/core_checks/cc_synchronization.cpp)传入了时间线类型。使用签名校验后的 Arch Linux 1.4.370.0 独立运行同一外部时间线测试，两个客体进程和两个渲染进程均加载验证层，开启同步验证后没有再出现该报错。最后把外部内存、时间线、导出端退出和 Wayland 一起纳入验证层回归，全部通过。

`WARP_TEST_VK_EXTERNAL=1` 还会运行 `test-sync-failure.c`。2026-12-17 在 WSL 上连续通过 50 轮，每轮分别对栅栏和二进制信号量注入预检拒绝、驱动导出失败、交付原生 fd 后丢失确认、交付已完成标记 `-1` 后丢失确认。测试使用实际客体 ICD 和宿主渲染代码，以模拟驱动和中转进程控制故障。它检查驱动调用次数、描述符归属、原连接能否继续工作，以及不可恢复时无限等待是否立即返回设备丢失。测试保留客体主连接的副本，验证宿主会主动退出。这组故障注入只在构建机运行。

### 图像复测

构建机运行 `bash scripts/build-uml-vk-triangle --image`。把生成的 `uml-vk-image` 通过文件交换复制到客体可执行目录，分别运行以下命令，并用 `--turnip14` 重复。`UML_VK_IMAGE_RETRY` 故意错配用途，只用于本 ICD 的负向测试，运行验证层时关闭。

```sh
uml-gpu --vulkan14 env UML_VK_IMAGE_RETRY=1 ./uml-vk-image rgba 127 73
uml-gpu --vulkan14 env UML_VK_EXTERNAL_SEMAPHORE=1 ./uml-vk-image rgba 1919 1079
uml-gpu --vulkan14 env UML_VK_IMAGE_SYNC_FD=1 ./uml-vk-image rgba 1919 1079
uml-gpu --vulkan14 ./uml-vk-image bgra 129 67
```

### 二进制信号量复测

在构建机运行 `bash scripts/build-uml-vk-triangle --sync`，通过系统选择器导入 `build/uml-vk-sync` 后，在 UML 内分别运行两种模式。

```sh
install -m755 /host/Downloads/uml-vk-sync /tmp/uml-vk-sync
for drv in vulkan14 turnip14; do
    timeout 55 uml-gpu --$drv env UML_SYNC_REQUIRE_NATIVE=1 /tmp/uml-vk-sync
    timeout 55 uml-gpu --$drv env UML_VK_SYNC_OPAQUE=1 /tmp/uml-vk-sync
done
```

`sync-test.c` 在加载 Vulkan 之前派生两个独立进程，分别创建逻辑设备。默认测试 `SYNC_FD` 的临时导入、GPU 队列等待、`poll` 完成通知和 `-1` 导入。`UML_VK_SYNC_OPAQUE=1` 模式导出尚未发出信号的二进制 `OPAQUE_FD`，由生产者在导出后提交信号，消费者等待 GPU 栅栏。驱动无法同时导出和导入时返回 77，须按跳过记录。

WSL Lavapipe 没有上报这两种原生二进制能力。主机的 `UML_SYNC_LEASE_TEST` 模式用 `eventfd` 单独检查真实跨进程传输、分段请求、未完成时不可读、重复导入和已完成标记，连续 50 轮通过。新版时间线在 Lavapipe 上通过 20 轮测试，其中 10 轮生产者提前退出，另通过一次 Khronos 验证层 1.4.370.0 检查。[荣耀 MagicPad3 Pro 真机验证](verification.md)中，高通和 Turnip 均通过 `SYNC_FD` 的独立测试和双向外部图像交接。二进制 `OPAQUE_FD` 在该平板的两个驱动上均返回 77，仍需在具备对应能力的驱动上验证。

### 外部栅栏与客体 sync_file 复测

通过文件交换导入 `uml-vk-fence` 和 `uml-sync-file`。先运行独立内核测试，再分别验证 Vulkan 栅栏的 `SYNC_FD` 和 `OPAQUE_FD`。内核测试无需 Vulkan 和 root 权限，缺少 `/dev/uml-sync` 时返回 77。

```sh
install -m755 /host/Downloads/uml-sync-file /tmp/uml-sync-file
install -m755 /host/Downloads/uml-vk-fence /tmp/uml-vk-fence
/tmp/uml-sync-file
for drv in vulkan14 turnip14; do
    timeout 55 uml-gpu --$drv env UML_SYNC_REQUIRE_NATIVE=1 /tmp/uml-vk-fence
    timeout 55 uml-gpu --$drv env UML_SYNC_REQUIRE_NATIVE=1 UML_VK_SYNC_OPAQUE=1 /tmp/uml-vk-fence
done
```

内核测试检查 `SYNC_IOC_FILE_INFO` 的状态和时间戳、`poll`、`dup`、`SCM_RIGHTS` 跨进程传递、两个独立栅栏逆序完成的合并、拒绝解包合并数组、错误参数、错误完成字节和 EOF。压力测试分 32 批创建和释放共 1,024 个栅栏，同时检查对端连接确实关闭及客体 fd 数量恢复。Vulkan 栅栏测试检查跨进程导入、描述符所有权、`SYNC_FD` 完成后的文件状态、导出后直接复用同一个栅栏、复位后重新提交以及 `OPAQUE_FD` 导出后发信号。驱动没有双向能力时返回 77。

2026-12-17 在 WSL Lavapipe 上，新旧两版 ICD 与宿主交叉组合，外部缓冲区和时间线均通过。新版另通过 Khronos 验证层 1.4.370.0 的缓冲区和时间线回归。Lavapipe 的二进制信号量和栅栏各两种外部句柄均返回 77。`UML_SYNC_LEASE_TEST` 连续通过 50 轮，使用 `eventfd` 和模拟的 `SYNC_IOC_FILE_INFO` 分别检查正常完成、被中断后重试、驱动报告 `-EIO` 和 ioctl 失败。同时检查了 32 个待回收对象的上限、完成后回收、设备隔离和设备销毁时清理。该测试使用模拟驱动回调。

同日在[荣耀 MagicPad3 Pro](verification.md) 的 UML `7.2.0-rc4-g32e5e10b81d8-dirty` 上复测，内核独立测试通过，包括包装前有排队描述符时的拒绝、包装后经 `dup` 和 `UNWRAP` 取得的套接字仍拒绝接收描述符、普通套接字传递同步文件和合并栅栏。1,024 个压力测试连接全部释放，客体打开的 fd 数量恢复。高通系统驱动与 Turnip 都在 `UML_SYNC_REQUIRE_NATIVE=1` 下通过独立双进程的二进制信号量和外部 `VkFence` 测试。两者均报告 `sync_file status=1 fences=1`，导出后复用同一栅栏也成功。双向 `SYNC_FD` 交接的 1919 × 1079 RGBA 图像在两个驱动上均通过。两个驱动的信号量及栅栏 `OPAQUE_FD` 都返回 77，尚无支持该类型的真机结果。多平面测试的具体格式和限制见[多平面外部图像](uml-yuv.md)。
