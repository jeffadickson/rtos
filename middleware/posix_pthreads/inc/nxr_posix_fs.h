/**
 * @file nxr_posix_fs.h
 * @brief Zero-heap POSIX file descriptor wrapper over Eclipse FileX (static FX_FILE table).
 */
#ifndef NXR_POSIX_FS_H
#define NXR_POSIX_FS_H

#include <stddef.h>
#include <stdint.h>
#include "fx_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NXR_POSIX_MAX_FDS
#define NXR_POSIX_MAX_FDS 8
#endif

#define NXR_O_RDONLY  0x0000
#define NXR_O_WRONLY  0x0001
#define NXR_O_RDWR    0x0002
#define NXR_O_CREAT   0x0040
#define NXR_O_TRUNC   0x0200
#define NXR_O_APPEND  0x0400

#define NXR_SEEK_SET  0
#define NXR_SEEK_CUR  1
#define NXR_SEEK_END  2

typedef struct {
    uint64_t st_size;
    uint32_t st_mode;
} nxr_stat_t;

#define NXR_S_IFREG 0100000u
#define NXR_S_IFDIR 0040000u

int nxr_posix_fs_mount(FX_MEDIA* media);
void nxr_posix_fs_unmount(void);
int nxr_open(const char* path, int flags, ...);
int nxr_close(int fd);
int64_t nxr_read(int fd, void* buf, size_t count);
int64_t nxr_write(int fd, const void* buf, size_t count);
int64_t nxr_lseek(int fd, int64_t offset, int whence);
int nxr_unlink(const char* path);
int nxr_mkdir(const char* path);
int nxr_stat(const char* path, nxr_stat_t* st);
int nxr_fsync(int fd);

#ifdef __cplusplus
}
#endif

#endif /* NXR_POSIX_FS_H */
