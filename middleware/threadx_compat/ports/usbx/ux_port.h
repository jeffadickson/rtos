/**
 * @file ux_port.h
 * @brief Standalone zero-heap USBX port header for NexRT (no ThreadX kernel required).
 */
#ifndef UX_PORT_H
#define UX_PORT_H

#ifdef UX_INCLUDE_USER_DEFINE_FILE
#include "ux_user.h"
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef UX_STANDALONE
#define UX_STANDALONE
#endif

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

#define UX_LITTLE_ENDIAN                    1
#define UX_PERIODIC_RATE                    1000u
#define UX_THREAD_EXTENSION
#define UX_SEMAPHORE_EXTENSION
#define UX_MUTEX_EXTENSION
#define UX_EVENT_FLAGS_EXTENSION
#define UX_TIMER_EXTENSION

#define UX_INT_SAVE_AREA                    ALIGN_TYPE _ux_saved_flags = 0u;
#define UX_INTERRUPT_SAVE_AREA              ALIGN_TYPE _ux_saved_flags = 0u;
#define UX_DISABLE                          (void)_ux_saved_flags;
#define UX_RESTORE                          (void)_ux_saved_flags;
#define UX_DISABLE_INTS                     UX_DISABLE
#define UX_RESTORE_INTS                     UX_RESTORE

#ifndef UX_MAX_SLAVE_CLASS_DRIVER
#define UX_MAX_SLAVE_CLASS_DRIVER           4u
#endif
#ifndef UX_MAX_SLAVE_INTERFACES
#define UX_MAX_SLAVE_INTERFACES             8u
#endif
#ifndef UX_MAX_SLAVE_LUN
#define UX_MAX_SLAVE_LUN                    2u
#endif
#ifndef UX_MAX_CLASS_DRIVER
#define UX_MAX_CLASS_DRIVER                 4u
#endif
#ifndef UX_MAX_HCD
#define UX_MAX_HCD                          2u
#endif
#ifndef UX_MAX_DEVICES
#define UX_MAX_DEVICES                      4u
#endif
#ifndef UX_MAX_ED
#define UX_MAX_ED                           32u
#endif
#ifndef UX_MAX_TD
#define UX_MAX_TD                           32u
#endif
#ifndef UX_MAX_ISO_TD
#define UX_MAX_ISO_TD                       8u
#endif
#ifndef UX_SLAVE_REQUEST_CONTROL_MAX_LENGTH
#define UX_SLAVE_REQUEST_CONTROL_MAX_LENGTH 256u
#endif
#ifndef UX_SLAVE_REQUEST_DATA_MAX_LENGTH
#define UX_SLAVE_REQUEST_DATA_MAX_LENGTH    512u
#endif

#define UX_MEMSET(a, b, c)                  memset((a), (b), (size_t)(c))
#define UX_MEMCPY(a, b, c)                  memcpy((a), (b), (size_t)(c))

#define UX_ASSERT_FAIL                      for (;;) {}

#endif /* UX_PORT_H */
