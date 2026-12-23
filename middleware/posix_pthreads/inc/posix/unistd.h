#ifndef NXR_POSIX_WRAPPER_UNISTD_H
#define NXR_POSIX_WRAPPER_UNISTD_H

#include "nxr_pthread.h"
#include "nxr_posix_fs.h"

#define SEEK_SET NXR_SEEK_SET
#define SEEK_CUR NXR_SEEK_CUR
#define SEEK_END NXR_SEEK_END

#define close   nxr_close
#define read    nxr_read
#define write   nxr_write
#define lseek   nxr_lseek
#define unlink  nxr_unlink
#define fsync   nxr_fsync
#define usleep  nxr_usleep

#endif /* NXR_POSIX_WRAPPER_UNISTD_H */
