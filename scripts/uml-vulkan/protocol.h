/* Both peers use the same generated Vulkan 1.0 registry and little-endian LP64 ABI.
 * The initial version/magic pair is consumed by the private vtest listener. */
#pragma once
#include <stdint.h>
#define UML_ICD_MAGIC 0x55494344u
#define UML_TURNIP_MAGIC 0x55545531u
#define UML_ICD_VERSION 1u
#define MAX_PACKET (16u << 20)
#define MAX_MAPPING (MAX_PACKET - 4096)
#define MAX_OBJECTS 65536u
enum { MAP = 1000, UNMAP, UPLOAD, DOWNLOAD };
struct mapping_request { uint64_t device, memory, offset, size; };
void uml_icd_serve(int fd, uint32_t driver);
