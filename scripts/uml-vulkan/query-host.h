/* Vulkan 1.1 queries use fixed allow-listed chains. Output never contains
 * native pNext links, and every dedicated allocation uses a typed object. */
static void enable_shader_features(VkDeviceCreateInfo *ci, struct shader_features *chain) {
    if (incoming.pos == incoming.len) return; /* Existing guest. */
    uint32_t bits;
    input(&bits, sizeof(bits));
    if (bits & ~63u) fail();
    chain->storage.storageBuffer16BitAccess = bits & 1;
    chain->storage.uniformAndStorageBuffer16BitAccess = (bits >> 1) & 1;
    chain->storage.storagePushConstant16 = (bits >> 2) & 1;
    chain->storage.storageInputOutput16 = (bits >> 3) & 1;
    chain->pointers.variablePointersStorageBuffer = (bits >> 4) & 1;
    chain->pointers.variablePointers = (bits >> 5) & 1;
    chain->storage.pNext = &chain->pointers;
    ci->pNext = &chain->storage;
}
static void query_11(void) {
    struct query_request q;
    input(&q, sizeof(q));
    check_end();
    if (q.type == QUERY_FEATURES) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        struct shader_features chain = shader_chain();
        chain.storage.pNext = &chain.pointers;
        VkPhysicalDeviceFeatures2 f = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &chain.storage};
        DRIVER(vkGetPhysicalDeviceFeatures2)(gpu, &f);
        chain.storage.pNext = NULL;
        output(&f.features, sizeof(f.features));
        output(&chain, sizeof(chain));
        return;
    }
    if (q.type == QUERY_MAINTENANCE_3) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        VkPhysicalDeviceMaintenance3Properties m = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &m};
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &props);
        output(&m, sizeof(m));
        return;
    }
    if (q.type == QUERY_PROPERTIES) {
        VkPhysicalDevice gpu = (VkPhysicalDevice)lookup(q.id, T_VkPhysicalDevice)->handle;
        VkPhysicalDeviceSubgroupProperties group = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceIDProperties id = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, .pNext = &group};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &id};
        DRIVER(vkGetPhysicalDeviceProperties2)(gpu, &props);
        group.pNext = id.pNext = NULL;
        limit_properties(&props.properties);
        output(&props.properties, sizeof(props.properties));
        output(&id, sizeof(id));
        output(&group, sizeof(group));
        return;
    }
    VkDevice d = (VkDevice)lookup(q.id, T_VkDevice)->handle;
    VkMemoryDedicatedRequirements dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 req = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicated};
    if (q.type == QUERY_BUFFER) {
        VkBufferMemoryRequirementsInfo2 info = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,
            .buffer = (VkBuffer)lookup(q.object, T_VkBuffer)->handle};
        DRIVER(vkGetBufferMemoryRequirements2)(d, &info, &req);
    } else if (q.type == QUERY_IMAGE) {
        VkImageMemoryRequirementsInfo2 info = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
            .image = (VkImage)lookup(q.object, T_VkImage)->handle};
        DRIVER(vkGetImageMemoryRequirements2)(d, &info, &req);
    } else fail();
    output(&req.memoryRequirements, sizeof(req.memoryRequirements));
    output(&dedicated, sizeof(dedicated));
}
static void dedicated_allocate(void) {
    struct query_request q;
    VkMemoryAllocateInfo alloc;
    input(&q, sizeof(q));
    input(&alloc, sizeof(alloc));
    check_end();
    if (alloc.sType != VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO || alloc.pNext) fail();
    VkDevice d = (VkDevice)lookup(q.id, T_VkDevice)->handle;
    VkMemoryDedicatedAllocateInfo dedicate = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    if (q.type == QUERY_BUFFER) dedicate.buffer = (VkBuffer)lookup(q.object, T_VkBuffer)->handle;
    else if (q.type == QUERY_IMAGE) dedicate.image = (VkImage)lookup(q.object, T_VkImage)->handle;
    else fail();
    alloc.pNext = &dedicate;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkResult r = DRIVER(vkAllocateMemory)(d, &alloc, NULL, &memory);
    output(&r, sizeof(r));
    if (!r) {
        output_objects(&memory, 1, T_VkDeviceMemory, false);
        record_size(memory, alloc.allocationSize);
    }
}
