#include "v8/include/v8-internal.h"
#include <sys/mman.h>
#include <cstdio>
using namespace v8::internal;
static_assert(SandboxIsEnabled());
static_assert(kSandboxSizeLog2 == 37);
static_assert(kRequiresTypedArrayAccessMasks);
int main() {
  constexpr size_t extent = kSandboxSize + kSandboxGuardRegionSize*2 + kAdditionalTrailingGuardRegionSize;
  printf("sandbox=%zu GiB guards=%zu GiB x 2 align=%zu GiB masks=%d\n",kSandboxSize>>30,kSandboxGuardRegionSize>>30,kSandboxAlignment>>30,kRequiresTypedArrayAccessMasks);
  void* mem = mmap(nullptr, extent+kSandboxAlignment, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE, -1, 0);
  if(mem==MAP_FAILED) {perror("reserve");return 1;}
  printf("VA reservation %zu GiB ok\n",(extent+kSandboxAlignment)>>30);
  return munmap(mem,extent+kSandboxAlignment);
}
