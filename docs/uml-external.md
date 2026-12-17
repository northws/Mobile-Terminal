# UML Vulkan 跨进程外部缓冲区与时间线

使用同一个 UML 会话中两个独立的 Vulkan 1.4 进程，可以在同一物理 GPU、同一驱动之间传递 `VkBuffer` 的存储和时间线信号量。应用先查 `vkEnumerateDeviceExtensionProperties`、`vkGetPhysicalDeviceExternalBufferProperties` 和 `vkGetPhysicalDeviceExternalSemaphoreProperties`，再启用所需扩展。普通 Vulkan 1.1 入口不开放这两项。

## 外部内存

- 使用 `VK_KHR_external_memory_fd` 的 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT`。创建缓冲区时指定 `VkExternalMemoryBufferCreateInfo`，分配内存时指定 `VkExportMemoryAllocateInfo`，通过 `vkGetMemoryFdKHR` 导出。应用可用 `dup` 或客体 Linux 的 `SCM_RIGHTS` 把描述符交给另一个进程。导入使用 `VkImportMemoryFdInfoKHR`，大小、内存类型索引和专用分配方式必须匹配。导入成功后 ICD 关闭传入的客体描述符，失败则由调用者继续持有。
- 宿主只为驱动同时支持导出和导入的缓冲区用途报告能力。系统 Vulkan 在支持时以 `AHardwareBuffer` BLOB 共享存储，Turnip 和主机 Lavapipe 使用各自驱动的原生 `OPAQUE_FD`。传给另一个 Android 渲染进程的仍是原始存储的引用。没有把 GPU 缓冲区内容复制到客体。应用显式 `vkMapMemory` 时仍有跨内核映射传输。
- Linux 客体和 Android 内核维护各自的文件描述符表。客体得到的 `OPAQUE_FD` 是一条专用连接，内含一次导出的随机标识。宿主 vtest 子进程持有原生对象，直到最后一个客体描述符关闭。每个导出占一个连接，成功导入的原生对象有独立生命周期。未发布的导出在宿主等待约 10 秒后失效。客体读取标识时使用 `MSG_PEEK`，应用应按不透明句柄使用这个 fd，直接读写可能使其失效。
- 只有宿主本地的 Unix socket 传递 Android fd 或 AHB。宿主双方校验 `SO_PEERCRED` 的 UID，使用 `getrandom` 生成 256 位随机标识，抽象套接字地址只包含其中一半。导入端核对完整标识、后端、设备和驱动 UUID、资源类型、大小和内存类型。标识代表访问权，不应记录或转发给无关进程。此设计仍假定受信任的 UML 客体和应用。

## 同步

两个进程用 `VK_QUEUE_FAMILY_EXTERNAL` 进行所有权释放和获取。最简单的方式是提交时带上 `VkFence`，等它完成后用客体 IPC 通知接收方。需要 GPU 提前提交等待的应用，可以使用 `VK_KHR_external_semaphore_fd` 的永久 `OPAQUE_FD` 导入。

1. 通过 `VkPhysicalDeviceExternalSemaphoreInfo.pNext` 链入 `VkSemaphoreTypeCreateInfo`，明确查询 `VK_SEMAPHORE_TYPE_TIMELINE`。不带类型时按二进制信号量查询，外部能力为零。创建逻辑设备时启用 `timelineSemaphore` 和 `VK_KHR_external_semaphore_fd`。
2. 生产者用 `VkExportSemaphoreCreateInfo` 和 `VkSemaphoreTypeCreateInfo` 创建时间线，通过 `vkGetSemaphoreFdKHR` 传给消费者。消费者创建独立时间线，用 `vkImportSemaphoreFdKHR` 永久导入。导入目标不能有正在执行的操作。
3. 两个渲染进程各自使用驱动原生的时间线。宿主以共享页上的 64 位原子计数器同步已完成的值。Android 使用 `ASharedMemory`，Linux 测试使用禁止扩缩容的 `memfd`。每个已连接的时间线有一个宿主线程，约每 1 ms 查询完成值并使用 `vkSignalSemaphore` 唤醒另一端。即使主连接在驱动中等待，辅助线程也能处理信号。主机 CPU 参与转发，不能把等待延迟当作原生 GPU 同步文件的开销。
4. 每个渲染进程最多连接 16 条共享时间线。销毁信号量时停止并等待辅助线程退出，最后同步一次完成值，再解除共享页映射和关闭本地 fd。驱动报错、客体进程异常退出、对端不再发信号等情形可能导致等待无法完成。调用者应设置有限超时。

## 限制

- 只覆盖普通无特殊创建标志的外部缓冲区，支持非专用和携带 `VkMemoryDedicatedAllocateInfo.buffer` 的分配。导出和导入不能同时请求。未支持通用外部 `VkImage`、跨驱动共享、跨设备共享、外部缓冲区设备地址组合、受保护内存、映射任意 dma-buf 或导入原生 Android fd。不要对 `OPAQUE_FD` 调用 `vkGetMemoryFdPropertiesKHR`。
- 时间线共享属于 ICD 内的桥接实现。当前支持有序单调递增信号，未覆盖并发多生产者竞争、重新导入已连接的时间线、再导出已导入对象、二进制信号量、`SYNC_FD`、临时导入和外部 `VkFence`。此路径不与 Chromium、MediaCodec 或 Wayland 的图像句柄互换。
- 默认客体 `socat` 最多同时维护 4 条 vtest 连接。测试需要 2 条普通连接，另为每个尚未关闭的导出描述符占用 1 条。没有空闲连接时导出可能超时并返回 `VK_ERROR_TOO_MANY_OBJECTS`。运行专项测试前退出其他占用该会话 VirGL 的程序。

## 复测

构建机运行以下命令。运行验证层测试前应安装 Vulkan 1.4 加载器、Lavapipe 和 `VK_LAYER_KHRONOS_validation`。建议验证层使用 1.4.370.0 或更新版本。

```sh
WARP_TEST_VK_EXTERNAL=1 bash scripts/test-uml-vulkan
WARP_TEST_VK_EXTERNAL=1 WARP_TEST_VK_VALIDATION=1 bash scripts/test-uml-vulkan
bash scripts/build-uml-vk-triangle --external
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
