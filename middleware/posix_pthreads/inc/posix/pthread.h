#ifndef NXR_POSIX_WRAPPER_PTHREAD_H
#define NXR_POSIX_WRAPPER_PTHREAD_H

#include "nxr_pthread.h"

#ifndef EPERM
#define EPERM     NXR_EPERM
#define ESRCH     NXR_ESRCH
#define EAGAIN    NXR_EAGAIN
#define ENOMEM    NXR_ENOMEM
#define EBUSY     NXR_EBUSY
#define EINVAL    NXR_EINVAL
#define ENOSPC    NXR_ENOSPC
#define EDEADLK   NXR_EDEADLK
#define ETIMEDOUT NXR_ETIMEDOUT
#endif

typedef nxr_pthread_t pthread_t;
typedef nxr_pthread_attr_t pthread_attr_t;
typedef nxr_pthread_mutex_t pthread_mutex_t;
typedef nxr_pthread_mutexattr_t pthread_mutexattr_t;
typedef nxr_pthread_cond_t pthread_cond_t;
typedef nxr_pthread_condattr_t pthread_condattr_t;

#define PTHREAD_CREATE_JOINABLE   NXR_PTHREAD_CREATE_JOINABLE
#define PTHREAD_CREATE_DETACHED   NXR_PTHREAD_CREATE_DETACHED
#define PTHREAD_MUTEX_NORMAL      NXR_PTHREAD_MUTEX_NORMAL
#define PTHREAD_MUTEX_RECURSIVE   NXR_PTHREAD_MUTEX_RECURSIVE
#define PTHREAD_MUTEX_ERRORCHECK  NXR_PTHREAD_MUTEX_ERRORCHECK
#define PTHREAD_MUTEX_DEFAULT     NXR_PTHREAD_MUTEX_DEFAULT
#define PTHREAD_PRIO_NONE         NXR_PTHREAD_PRIO_NONE
#define PTHREAD_PRIO_INHERIT      NXR_PTHREAD_PRIO_INHERIT
#define PTHREAD_PRIO_PROTECT      NXR_PTHREAD_PRIO_PROTECT

#define pthread_attr_init                   nxr_pthread_attr_init
#define pthread_attr_destroy                nxr_pthread_attr_destroy
#define pthread_attr_setstack               nxr_pthread_attr_setstack
#define pthread_attr_getstack               nxr_pthread_attr_getstack
#define pthread_attr_setstacksize           nxr_pthread_attr_setstacksize
#define pthread_attr_getstacksize           nxr_pthread_attr_getstacksize
#define pthread_attr_setdetachstate         nxr_pthread_attr_setdetachstate
#define pthread_attr_getdetachstate         nxr_pthread_attr_getdetachstate
#define pthread_attr_setschedparam          nxr_pthread_attr_setschedparam
#define pthread_attr_getschedparam          nxr_pthread_attr_getschedparam
#define pthread_attr_setschedpolicy         nxr_pthread_attr_setschedpolicy
#define pthread_attr_getschedpolicy         nxr_pthread_attr_getschedpolicy
#define pthread_create                      nxr_pthread_create
#define pthread_join                        nxr_pthread_join
#define pthread_detach                      nxr_pthread_detach
#define pthread_exit                        nxr_pthread_exit
#define pthread_self                        nxr_pthread_self
#define pthread_equal                       nxr_pthread_equal
#define pthread_mutexattr_init              nxr_pthread_mutexattr_init
#define pthread_mutexattr_destroy           nxr_pthread_mutexattr_destroy
#define pthread_mutexattr_settype           nxr_pthread_mutexattr_settype
#define pthread_mutexattr_gettype           nxr_pthread_mutexattr_gettype
#define pthread_mutexattr_setprotocol       nxr_pthread_mutexattr_setprotocol
#define pthread_mutexattr_getprotocol       nxr_pthread_mutexattr_getprotocol
#define pthread_mutexattr_setprioceiling    nxr_pthread_mutexattr_setprioceiling
#define pthread_mutexattr_getprioceiling    nxr_pthread_mutexattr_getprioceiling
#define pthread_mutex_init                  nxr_pthread_mutex_init
#define pthread_mutex_destroy               nxr_pthread_mutex_destroy
#define pthread_mutex_lock                  nxr_pthread_mutex_lock
#define pthread_mutex_trylock               nxr_pthread_mutex_trylock
#define pthread_mutex_timedlock             nxr_pthread_mutex_timedlock
#define pthread_mutex_unlock                nxr_pthread_mutex_unlock
#define pthread_condattr_init               nxr_pthread_condattr_init
#define pthread_condattr_destroy            nxr_pthread_condattr_destroy
#define pthread_cond_init                   nxr_pthread_cond_init
#define pthread_cond_destroy                nxr_pthread_cond_destroy
#define pthread_cond_wait                   nxr_pthread_cond_wait
#define pthread_cond_timedwait              nxr_pthread_cond_timedwait
#define pthread_cond_signal                 nxr_pthread_cond_signal
#define pthread_cond_broadcast              nxr_pthread_cond_broadcast

#endif /* NXR_POSIX_WRAPPER_PTHREAD_H */
