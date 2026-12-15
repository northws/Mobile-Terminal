#ifndef UML_VK_H
#define UML_VK_H
#include <stdint.h>
#define UML_VK_COMPUTE 0x554d564bu
#define UML_VK_COUNT 256u
struct uml_vk_result {
   uint32_t status, vendor, api;
   char device[256];
   uint32_t items[UML_VK_COUNT];
};
_Static_assert(sizeof(struct uml_vk_result) == 1292, "Vulkan reply ABI");
void uml_vk_compute(struct uml_vk_result *result);
#endif
