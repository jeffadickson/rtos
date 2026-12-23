#ifndef NXR_POSIX_WRAPPER_SCHED_H
#define NXR_POSIX_WRAPPER_SCHED_H

#include "nxr_pthread.h"

typedef nxr_sched_param_t sched_param;

#define SCHED_FIFO   NXR_SCHED_FIFO
#define SCHED_RR     NXR_SCHED_RR
#define sched_yield  nxr_sched_yield

#endif /* NXR_POSIX_WRAPPER_SCHED_H */
