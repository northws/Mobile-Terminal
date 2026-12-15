/* Bookworm's glibc 2.36 predates the C23 strtol/scanf symbol redirects. */
#include <features.h>
#ifdef __GLIBC_USE_C23_STRTOL
#undef __GLIBC_USE_C23_STRTOL
#define __GLIBC_USE_C23_STRTOL 0
#endif
