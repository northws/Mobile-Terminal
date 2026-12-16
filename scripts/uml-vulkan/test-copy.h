/* Standard-loader test. Exercise different input and output strides, two
 * independently packed regions, an intermediate image and untouched padding. */
static int host_copy_test(VkPhysicalDevice gpu, VkDevice d, int large) {
    DEVICE_FUNC(vkCopyMemoryToImage);
    DEVICE_FUNC(vkCopyImageToImage);
    DEVICE_FUNC(vkCopyImageToMemory);
    DEVICE_FUNC(vkTransitionImageLayout);
    VkPhysicalDeviceHostImageCopyProperties copy = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES};
    VkPhysicalDeviceProperties2 props = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext=&copy};
    vkGetPhysicalDeviceProperties2(gpu, &props);
    printf("host image layouts %u/%u\n", copy.copySrcLayoutCount, copy.copyDstLayoutCount);
    if (!copy.copySrcLayoutCount || !copy.copyDstLayoutCount || copy.copySrcLayoutCount>128 || copy.copyDstLayoutCount>128) return __LINE__;
    VkImageLayout sl[128], dl[128];
    copy.pCopySrcLayouts = sl; copy.pCopyDstLayouts = dl;
    vkGetPhysicalDeviceProperties2(gpu, &props);
    int read = 0, write = 0;
    for (uint32_t i=0; i<copy.copySrcLayoutCount; ++i) read |= sl[i]==VK_IMAGE_LAYOUT_GENERAL;
    for (uint32_t i=0; i<copy.copyDstLayoutCount; ++i) write |= dl[i]==VK_IMAGE_LAYOUT_GENERAL;
    if (!read || !write || copy.pCopySrcLayouts!=sl || copy.pCopyDstLayouts!=dl) return __LINE__;
    VkPhysicalDeviceVulkan14Properties all = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_PROPERTIES,
        .copySrcLayoutCount=1, .pCopySrcLayouts=sl, .copyDstLayoutCount=1, .pCopyDstLayouts=dl};
    props.pNext = &all;
    vkGetPhysicalDeviceProperties2(gpu, &props);
    if (all.copySrcLayoutCount != 1 || all.copyDstLayoutCount != 1 || all.pCopySrcLayouts!=sl || all.pCopyDstLayouts!=dl) return __LINE__;
    VkFormatProperties3 fp = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
    VkFormatProperties2 fmts = {.sType=VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext=&fp};
    vkGetPhysicalDeviceFormatProperties2(gpu, VK_FORMAT_R8G8B8A8_UNORM, &fmts);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT)) return __LINE__;
    const uint32_t width=large ? 3200 : 73, height=large ? 2136 : 31;
    const uint32_t in_pitch=width+6, out_pitch=width+10;
    VkImageCreateInfo ci = {.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType=VK_IMAGE_TYPE_2D,
        .extent={width,height,1}, .format=VK_FORMAT_R8G8B8A8_UNORM, .samples=VK_SAMPLE_COUNT_1_BIT, .mipLevels=1,
        .arrayLayers=1, .tiling=VK_IMAGE_TILING_OPTIMAL, .usage=VK_IMAGE_USAGE_HOST_TRANSFER_BIT};
    VkImage images[2];
    VkDeviceMemory memory[2];
    VkHostImageLayoutTransitionInfo t[2];
    for (int i=0; i<2; ++i) {
        CHECK(vkCreateImage(d, &ci, NULL, images+i));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(d,images[i],&req);
        if (!req.memoryTypeBits) return __LINE__;
        VkMemoryDedicatedAllocateInfo ded = {.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.image=images[i]};
        VkMemoryAllocateInfo ac = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext=&ded,
            .allocationSize=req.size,.memoryTypeIndex=(uint32_t)__builtin_ctz(req.memoryTypeBits)};
        CHECK(vkAllocateMemory(d,&ac,NULL,memory+i));
        CHECK(vkBindImageMemory(d,images[i],memory[i],0));
        t[i] = (VkHostImageLayoutTransitionInfo){.sType=VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO,
            .image=images[i], .oldLayout=VK_IMAGE_LAYOUT_UNDEFINED, .newLayout=VK_IMAGE_LAYOUT_GENERAL,
            .subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    }
    CHECK(vkTransitionImageLayout(d,2,t));
    uint32_t (*input)[in_pitch] = malloc(height*sizeof(*input));
    uint32_t (*output)[out_pitch] = malloc(height*sizeof(*output));
    if (!input || !output) return __LINE__;
    memset(output,0x77,height*sizeof(*output));
    for (uint32_t y=0; y<height; ++y) for (uint32_t x=0; x<in_pitch; ++x) input[y][x]=y*65537+x+0x52345600;
    VkMemoryToImageCopy upload[2];
    VkImageToMemoryCopy download[2];
    VkImageSubresourceLayers layer = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    for (int i=0; i<2; ++i) {
        int y = i ? 11 : 0;
        VkExtent3D e = {width,i ? height-11 : 11,1};
        upload[i] = (VkMemoryToImageCopy){.sType=VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY, .imageSubresource=layer,
            .imageOffset={0,y,0}, .imageExtent=e, .pHostPointer=input[y], .memoryRowLength=in_pitch};
        download[i] = (VkImageToMemoryCopy){.sType=VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY,.imageSubresource=layer,
            .imageOffset={0,y,0}, .imageExtent=e, .pHostPointer=output[y], .memoryRowLength=out_pitch};
    }
    VkCopyMemoryToImageInfo up = {.sType=VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO, .dstImage=images[0],
        .dstImageLayout=VK_IMAGE_LAYOUT_GENERAL, .regionCount=2, .pRegions=upload};
    CHECK(vkCopyMemoryToImage(d,&up));
    VkImageCopy2 region = {.sType=VK_STRUCTURE_TYPE_IMAGE_COPY_2,.srcSubresource=layer,.dstSubresource=layer,.extent=ci.extent};
    VkCopyImageToImageInfo mid = {.sType=VK_STRUCTURE_TYPE_COPY_IMAGE_TO_IMAGE_INFO, .srcImage=images[0],
        .dstImage=images[1], .srcImageLayout=VK_IMAGE_LAYOUT_GENERAL, .dstImageLayout=VK_IMAGE_LAYOUT_GENERAL,
        .regionCount=1, .pRegions=&region};
    CHECK(vkCopyImageToImage(d,&mid));
    VkCopyImageToMemoryInfo down = {.sType=VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO, .srcImage=images[1],
        .srcImageLayout=VK_IMAGE_LAYOUT_GENERAL, .regionCount=2, .pRegions=download};
    CHECK(vkCopyImageToMemory(d,&down));
    for (int i=0; i<2; ++i) { vkDestroyImage(d, images[i], NULL); vkFreeMemory(d, memory[i], NULL); }
    for (uint32_t y=0; y<height; ++y) for (uint32_t x=0; x<out_pitch; ++x)
        if (output[y][x] != (x < width ? input[y][x] : 0x77777777u)) {
            fprintf(stderr,"host copy mismatch (%u,%u) got %08x\n",x,y,output[y][x]); return __LINE__;
        }
    free(input);
    free(output);
    printf("host copy %u pixels and %u padding words passed\n",width*height,(out_pitch-width)*height);
    return 0;
}
