#ifndef NXR_POSIX_WRAPPER_FCNTL_H
#define NXR_POSIX_WRAPPER_FCNTL_H

#include "nxr_posix_fs.h"

#define O_RDONLY NXR_O_RDONLY
#define O_WRONLY NXR_O_WRONLY
#define O_RDWR   NXR_O_RDWR
#define O_CREAT  NXR_O_CREAT
#define O_TRUNC  NXR_O_TRUNC
#define O_APPEND NXR_O_APPEND
#define open     nxr_open

#endif /* NXR_POSIX_WRAPPER_FCNTL_H */
