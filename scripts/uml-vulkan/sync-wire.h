/* Added only after UML_INTEROP_API negotiation. No native descriptor or
 * caller-supplied native address is ever encoded on this stream. */
enum { SYNC_CAPS = 0x4800, SYNC_EXPORT, SYNC_PREPARE, SYNC_IMPORT };
#define SEM_OPAQUE VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT
#define SEM_SYNC VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT
#define SEM_HANDLES (SEM_OPAQUE | SEM_SYNC)
struct sync_caps { uint32_t handles, joint, reexport[2]; };
struct sync_import {
    uint64_t device, object;
    uint32_t handle, flags;
    struct ext_ticket ticket;
};
/* Only clients which observed UML_EXT_FENCE in QUERY_EXTENSIONS may issue
 * these RPCs. The same bit in device creation opts the host into fence fd. */
enum { FENCE_CAPS = 0x4804, FENCE_EXPORT, FENCE_EXPORT_SYNC, FENCE_IMPORT };
#define FENCE_OPAQUE VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT
#define FENCE_SYNC VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT
#define FENCE_HANDLES (FENCE_OPAQUE | FENCE_SYNC)
