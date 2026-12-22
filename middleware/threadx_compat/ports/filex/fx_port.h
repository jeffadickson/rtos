/**
 * @file fx_port.h
 * @brief Standalone zero-heap FileX port header for NexRT (no ThreadX kernel required).
 */
#ifndef FX_PORT_H
#define FX_PORT_H

#ifdef FX_INCLUDE_USER_DEFINE_FILE
#include "fx_user.h"
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef FX_STANDALONE_ENABLE
#define FX_STANDALONE_ENABLE
#endif

#define FX_MAX_LONG_NAME_LEN                256u
#define FX_MAX_LAST_NAME_LEN                256u
#define FX_MAX_SECTOR_CACHE                 256u
#define FX_FAT_MAP_SIZE                     128u
#define FX_MAX_FAT_CACHE                    16u
#define FX_UPDATE_RATE_IN_SECONDS           10u
#define FX_UPDATE_RATE_IN_TICKS             1000u
#define FX_NO_TIMER

#ifndef NXR_TX_BASIC_TYPES_DEFINED
#define NXR_TX_BASIC_TYPES_DEFINED
typedef void                                VOID;
typedef char                                CHAR;
typedef unsigned char                       UCHAR;
typedef int                                 INT;
typedef unsigned int                        UINT;
typedef short                               SHORT;
typedef unsigned short                      USHORT;
typedef uint64_t                            ULONG64;
#define ULONG64_DEFINED
typedef uintptr_t                           ALIGN_TYPE;
#define ALIGN_TYPE_DEFINED
#if UINTPTR_MAX > 0xFFFFFFFFu
typedef int                                 LONG;
typedef unsigned int                        ULONG;
#else
typedef long                                LONG;
typedef unsigned long                       ULONG;
#endif
#endif /* NXR_TX_BASIC_TYPES_DEFINED */
#ifndef BOOL
typedef char                                BOOL;
#endif
#ifndef LONG64
typedef int64_t                             LONG64;
#endif

#define FX_MEDIA_STATISTICS_DISABLE
#define FX_SINGLE_THREAD
#define FX_SINGLE_OPEN_LEGACY
#define FX_NO_LOCAL_PATH
#define FX_DISABLE_CACHE_STATS

#define FX_INTERRUPT_SAVE_AREA
#define FX_DISABLE_INTS
#define FX_RESTORE_INTS
#ifndef TX_INTERRUPT_SAVE_AREA
#define TX_INTERRUPT_SAVE_AREA
#define TX_DISABLE
#define TX_RESTORE
#endif
#define FX_PROTECT
#define FX_UNPROTECT
#define FX_DECLARE_INT_SAVE_AREA
#define FX_CALLER_CHECKING_CODE
#define FX_CALLER_CHECKING_EXTERNS
#define FX_THREADS_ONLY_CALLER_CHECKING
#define FX_INIT_AND_THREADS_CALLER_CHECKING
#define FX_NOT_ISR_CALLER_CHECKING
#define FX_CHECK_FOR_CALLER_ERROR

#ifdef __cplusplus
extern "C" {
#endif
extern CHAR _fx_version_id[];
#ifdef __cplusplus
}
#endif

/* Standalone semaphore stubs (caller serializes via rtos::Mutex in include/rtos_filex.hpp). */
typedef UINT                                FX_SEMAPHORE;
#define FX_SEMAPHORE_CREATE(s, n, c)        (0u)
#define FX_SEMAPHORE_DELETE(s)              (0u)
#define FX_SEMAPHORE_GET(s, w)              (0u)
#define FX_SEMAPHORE_PUT(s)                 (0u)

#define FX_UCHAR_POINTER_ADD(a, b)          (((UCHAR *)(a)) + (b))
#define FX_POINTER_TO_ULONG_CONVERT(a)      ((ULONG)(ALIGN_TYPE)(a))
#define FX_ULONG_TO_POINTER_CONVERT(a)      ((VOID *)(ALIGN_TYPE)(a))
#define FX_MEMSET(a, b, c)                  memset((a), (b), (size_t)(c))
#define FX_MEMCPY(a, b, c)                  memcpy((a), (b), (size_t)(c))

/* Fault-tolerant journaling support enabled with caller-supplied static scratch buffer. */
#define FX_ENABLE_FAULT_TOLERANT
#define FX_FAULT_TOLERANT
#define FX_FAULT_TOLERANT_DATA

#define FX_MEDIA_EXTENSION
#define FX_FILE_EXTENSION

#endif /* FX_PORT_H */
