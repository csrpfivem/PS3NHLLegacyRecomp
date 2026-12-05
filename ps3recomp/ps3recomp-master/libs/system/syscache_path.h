#ifndef PS3RECOMP_SYSCACHE_PATH_H
#define PS3RECOMP_SYSCACHE_PATH_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Return nonzero when a mounted /dev_hdd1 path was translated to its host
 * cache directory. Shared by the context, library and raw syscall VFS layers. */
int ps3_syscache_translate_path(const char* guest, char* host, size_t capacity);
#ifdef __cplusplus
}
#endif
#endif
