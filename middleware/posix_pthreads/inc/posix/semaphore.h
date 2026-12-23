#ifndef NXR_POSIX_WRAPPER_SEMAPHORE_H
#define NXR_POSIX_WRAPPER_SEMAPHORE_H

#include "nxr_pthread.h"

typedef nxr_sem_t sem_t;

#define sem_init      nxr_sem_init
#define sem_destroy   nxr_sem_destroy
#define sem_wait      nxr_sem_wait
#define sem_trywait   nxr_sem_trywait
#define sem_timedwait nxr_sem_timedwait
#define sem_post      nxr_sem_post
#define sem_getvalue  nxr_sem_getvalue

#endif /* NXR_POSIX_WRAPPER_SEMAPHORE_H */
