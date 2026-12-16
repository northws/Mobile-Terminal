/* VkPrivateDataSlot holds application data, which can include guest pointers.
 * It stays in the guest. Index by object and slot so both invalidations are
 * local. The normal ICD lock serializes slot access with handle allocation. */
struct local_slot { VkDevice device; struct private_value *head; };
struct private_value {
    uint64_t object, data;
    VkObjectType type;
    struct local_slot *slot;
    struct private_value *next, **prev, *other, **back;
};
static struct private_value *private_values[4096];
static struct private_value **private_bucket(uint64_t object) {
    return private_values + ((object ^ (object >> 12)) & 4095);
}
static void unlink_value(struct private_value *v) {
    *v->prev = v->next;
    if (v->next) v->next->prev = v->prev;
    *v->back = v->other;
    if (v->other) v->other->back = v->back;
    free(v);
}
static void clear_private(uint64_t object) {
    struct private_value *v = *private_bucket(object);
    while (v) {
        struct private_value *next = v->next;
        if (v->object == object) unlink_value(v);
        v = next;
    }
}
static void release_local(void *object) {
    if (!object) return;
    pthread_mutex_lock(&lock);
    clear_private((uintptr_t)object);
    pthread_mutex_unlock(&lock);
    free(object);
}
static VkResult wrap_vkCreatePrivateDataSlot(VkDevice device, const VkPrivateDataSlotCreateInfo *ci,
        const VkAllocationCallbacks *allocator, VkPrivateDataSlot *out) {
    if (ci->flags) return VK_ERROR_FEATURE_NOT_PRESENT;
    struct local_slot *slot = calloc(1, sizeof(*slot));
    if (!slot) return VK_ERROR_OUT_OF_HOST_MEMORY;
    slot->device = device;
    *out = (VkPrivateDataSlot)slot;
    return VK_SUCCESS;
}
static void wrap_vkDestroyPrivateDataSlot(VkDevice device, VkPrivateDataSlot handle,
        const VkAllocationCallbacks *allocator) {
    struct local_slot *slot = (void *)handle;
    if (!slot) return;
    pthread_mutex_lock(&lock);
    while (slot->head) unlink_value(slot->head);
    clear_private((uintptr_t)slot);
    pthread_mutex_unlock(&lock);
    free(slot);
}
static struct private_value *private_find(struct local_slot *slot, VkObjectType type, uint64_t object) {
    for (struct private_value *v = *private_bucket(object); v; v = v->next)
        if (v->object == object && v->type == type && v->slot == slot) return v;
    return NULL;
}
static VkResult wrap_vkSetPrivateData(VkDevice device, VkObjectType type, uint64_t object,
        VkPrivateDataSlot handle, uint64_t data) {
    struct local_slot *slot = (void *)handle;
    if (slot->device != device) return VK_ERROR_INITIALIZATION_FAILED;
    pthread_mutex_lock(&lock);
    struct private_value *v = private_find(slot, type, object);
    if (!data) {
        if (v) unlink_value(v);
    } else if (v) v->data = data;
    else {
        v = malloc(sizeof(*v));
        if (!v) { pthread_mutex_unlock(&lock); return VK_ERROR_OUT_OF_HOST_MEMORY; }
        struct private_value **head = private_bucket(object);
        *v = (struct private_value){.object=object, .type=type, .slot=slot, .data=data,
            .next=*head, .prev=head, .other=slot->head, .back=&slot->head};
        if (*head) (*head)->prev = &v->next;
        if (slot->head) slot->head->back = &v->other;
        *head = slot->head = v;
    }
    pthread_mutex_unlock(&lock);
    return VK_SUCCESS;
}
static void wrap_vkGetPrivateData(VkDevice device, VkObjectType type, uint64_t object,
        VkPrivateDataSlot handle, uint64_t *data) {
    struct local_slot *slot = (void *)handle;
    pthread_mutex_lock(&lock);
    struct private_value *v = private_find(slot, type, object);
    *data = v && slot->device == device ? v->data : 0;
    pthread_mutex_unlock(&lock);
}
