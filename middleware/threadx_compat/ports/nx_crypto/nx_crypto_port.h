/**
 * @file nx_crypto_port.h
 * @brief Standalone zero-heap port header for Eclipse NetX Crypto on NexRT.
 */
#ifndef NX_CRYPTO_PORT_H
#define NX_CRYPTO_PORT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NX_CRYPTO_STANDALONE_ENABLE
#define NX_CRYPTO_STANDALONE_ENABLE
#endif

#ifndef NX_LITTLE_ENDIAN
#define NX_LITTLE_ENDIAN                    1
#endif
#ifndef NX_CRYPTO_LITTLE_ENDIAN
#define NX_CRYPTO_LITTLE_ENDIAN             1
#endif
#ifndef NX_CRYPTO_CHANGE_ULONG_ENDIAN
#define NX_CRYPTO_CHANGE_ULONG_ENDIAN(arg)  (arg) = __builtin_bswap32((uint32_t)(arg))
#endif
#ifndef NX_CRYPTO_CHANGE_USHORT_ENDIAN
#define NX_CRYPTO_CHANGE_USHORT_ENDIAN(arg) (arg) = __builtin_bswap16((uint16_t)(arg))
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

#define NX_CRYPTO_MEMSET(a, b, c)           memset((a), (b), (size_t)(c))
#define NX_CRYPTO_MEMCPY(a, b, c)           memcpy((a), (b), (size_t)(c))
#define NX_CRYPTO_MEMMOVE(a, b, c)          memmove((a), (b), (size_t)(c))
#define NX_CRYPTO_MEMCMP(a, b, c)           memcmp((a), (b), (size_t)(c))

/* Zero-heap deterministic xorshift32 PRNG hook (seed from HW TRNG on targets). */
UINT nx_nexrt_rand(void);
void nx_nexrt_srand(UINT seed);
#define NX_CRYPTO_RAND()                    nx_nexrt_rand()
#define NX_CRYPTO_SRAND(s)                  nx_nexrt_srand((UINT)(s))
#ifndef NX_RAND
#define NX_RAND                             nx_nexrt_rand
#endif
#ifndef NX_SRAND
#define NX_SRAND                            nx_nexrt_srand
#endif

#ifdef __cplusplus
}
#endif

#endif /* NX_CRYPTO_PORT_H */
