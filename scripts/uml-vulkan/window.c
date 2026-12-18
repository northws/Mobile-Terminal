/* Standard loader WSI smoke test, including acquire fence and binary semaphores. */
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>
#define WINDOW_TITLE "Vulkan Wayland FIFO"
#define WINDOW_APP "uml-vk-window"
#include "../uml-window.h"
#define CHECK(call) do { VkResult r_ = (call); if (r_) { fprintf(stderr, "%s: %d\n", #call, r_); exit(1); } } while (0)
#ifdef UML_WSI_TRIANGLE
#include "triangle.h"
/* ANGLE also requests input attachment usage for framebuffer fetch. */
#define TARGET_USAGE (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | \
                      VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | \
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT)
#else
#define TARGET_USAGE VK_IMAGE_USAGE_TRANSFER_DST_BIT
#endif
static void render(struct wl_display *display, struct wl_surface *surface, int count) {
    const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};
    VkApplicationInfo application = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .apiVersion = getenv("UML_VK_API") ? VK_API_VERSION_1_4 : VK_API_VERSION_1_1};
    VkInstanceCreateInfo ic = {.pApplicationInfo = &application, .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .enabledExtensionCount = 2, .ppEnabledExtensionNames = extensions};
    VkInstance instance;
    CHECK(vkCreateInstance(&ic, NULL, &instance));
    VkWaylandSurfaceCreateInfoKHR wc = {.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = display, .surface = surface};
    VkSurfaceKHR window;
    CHECK(vkCreateWaylandSurfaceKHR(instance, &wc, NULL, &window));
    uint32_t n = 1;
    VkPhysicalDevice gpu;
    CHECK(vkEnumeratePhysicalDevices(instance, &n, &gpu));
    REQUIRE(n == 1);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    REQUIRE(props.apiVersion >= application.apiVersion);
    printf("Wayland Vulkan GPU %s\n", props.deviceName);
    fflush(stdout);
    VkBool32 support = VK_FALSE;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, window, &support));
    REQUIRE(support && vkGetPhysicalDeviceWaylandPresentationSupportKHR(gpu, 0, display));
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, window, &caps));
    REQUIRE(caps.minImageCount <= 3 && (caps.supportedUsageFlags & TARGET_USAGE) == TARGET_USAGE);
    VkSurfaceFormatKHR formats[8];
    n = 8;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, window, &n, formats));
    REQUIRE(n >= 1);
    VkSurfaceFormatKHR format = formats[0];
    if (getenv("UML_VK_BGRA")) {
        uint32_t i = 0;
        while (i < n && formats[i].format != VK_FORMAT_B8G8R8A8_UNORM) ++i;
        REQUIRE(i < n);
        format = formats[i];
    }
    VkPresentModeKHR modes[2];
    n = 2;
    CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, window, &n, modes));
    REQUIRE(n == 2 && modes[0] == VK_PRESENT_MODE_FIFO_KHR && modes[1] == VK_PRESENT_MODE_MAILBOX_KHR);
    VkPresentModeKHR mode = modes[getenv("UML_WSI_MAILBOX") != NULL];
    n = 1;
    const char *device_ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkQueueFamilyProperties family;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, &family);
    REQUIRE(n == 1 && family.queueCount > 0);
    uint32_t queues = family.queueCount > 1 ? 2 : 1;
    float priority[] = {1, 1};
    VkDeviceQueueCreateInfo qc = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueCount = queues, .pQueuePriorities = priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = &device_ext};
    VkDevice device;
    CHECK(vkCreateDevice(gpu, &dc, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, 0, queues-1, &queue);
    printf("Wayland Vulkan queues=%u present=%u\n", queues, queues-1);
    VkSwapchainCreateInfoKHR sc = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = window, .minImageCount = 3, .imageFormat = format.format, .imageColorSpace = format.colorSpace,
        .imageExtent = {WIDTH, HEIGHT}, .imageArrayLayers = 1, .imageUsage = TARGET_USAGE,
        .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = mode, .clipped = VK_TRUE};
    const char *alpha = getenv("UML_WSI_ALPHA");
    if (alpha ? atoi(alpha) : mode == VK_PRESENT_MODE_MAILBOX_KHR)
        sc.compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    VkSwapchainKHR swap;
    CHECK(vkCreateSwapchainKHR(device, &sc, NULL, &swap));
    VkImage images[4];
    n = 4;
    CHECK(vkGetSwapchainImagesKHR(device, swap, &n, images));
    REQUIRE(n == 3);
#ifdef UML_WSI_TRIANGLE
    struct triangle t;
    triangle_init(&t, device, n, images, format.format, WIDTH, HEIGHT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
#endif
    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ac = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(device, &ac, &cmd));
    VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore ready, finished[4];
    CHECK(vkCreateSemaphore(device, &sem, NULL, &ready));
    for (uint32_t i = 0; i < n; ++i) CHECK(vkCreateSemaphore(device, &sem, NULL, finished+i));
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence, rendered;
    CHECK(vkCreateFence(device, &fc, NULL, &rendered));
    CHECK(vkCreateFence(device, &fc, NULL, &fence));
    int frame = 0;
    while (!closed && (count ? frame < count : frame < 120)) {
        REQUIRE(wl_display_dispatch_pending(display) >= 0);
        uint32_t i;
        CHECK(vkAcquireNextImageKHR(device, swap, 5000000000ull, ready, fence, &i));
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ull));
        CHECK(vkResetFences(device, 1, &fence));
        VkSemaphore done = finished[i];
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &begin));
#ifdef UML_WSI_TRIANGLE
        triangle_draw(&t, cmd, i);
#else
        VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = images[i], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 1, &barrier);
        VkClearColorValue color = {.float32 = {0,0,0,1}};
        if (alpha && atoi(alpha)) color.float32[3] = 0.5f;
        color.float32[(frame/4)%3] = color.float32[3];
        vkCmdClearColorImage(cmd, images[i], barrier.newLayout, &color, 1, &barrier.subresourceRange);
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, NULL, 0, NULL, 1, &barrier);
#endif
        CHECK(vkEndCommandBuffer(cmd));
#ifdef UML_WSI_TRIANGLE
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
#else
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
#endif
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
            .pWaitSemaphores = &ready, .pWaitDstStageMask = &stage, .commandBufferCount = 1,
            .pCommandBuffers = &cmd, .signalSemaphoreCount = 1, .pSignalSemaphores = &done};
        CHECK(vkQueueSubmit(queue, 1, &submit, rendered));
        VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
            .pWaitSemaphores = &done, .swapchainCount = 1, .pSwapchains = &swap, .pImageIndices = &i};
        CHECK(vkQueuePresentKHR(queue, &present));
        // Keep the binary present semaphore per image. A different queue
        // may signal acquire, so protect the shared command buffer explicitly.
        CHECK(vkWaitForFences(device, 1, &rendered, VK_TRUE, 5000000000ull));
        CHECK(vkResetFences(device, 1, &rendered));
        ++frame;
        usleep(80000);
    }
    printf("Wayland Vulkan %s images=%u frames=%d\n", mode == VK_PRESENT_MODE_FIFO_KHR ? "FIFO" : "MAILBOX", n, frame);
    CHECK(vkDeviceWaitIdle(device));
    vkDestroyFence(device, rendered, NULL);
    vkDestroyFence(device, fence, NULL);
    vkDestroySemaphore(device, ready, NULL);
    for (uint32_t i = 0; i < n; ++i) vkDestroySemaphore(device, finished[i], NULL);
    vkDestroyCommandPool(device, pool, NULL);
#ifdef UML_WSI_TRIANGLE
    triangle_finish(&t, device);
#endif
    vkDestroySwapchainKHR(device, swap, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroySurfaceKHR(instance, window, NULL);
    vkDestroyInstance(instance, NULL);
}
