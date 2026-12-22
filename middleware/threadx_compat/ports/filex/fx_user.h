/**
 * @file fx_user.h
 * @brief NexRT FileX configuration header (standalone + fault-tolerant, zero heap).
 */
#ifndef FX_USER_H
#define FX_USER_H

#ifndef FX_STANDALONE_ENABLE
#define FX_STANDALONE_ENABLE
#endif
#define FX_SINGLE_THREAD
#define FX_NO_TIMER
#define FX_ENABLE_FAULT_TOLERANT
#define FX_FAULT_TOLERANT
#define FX_FAULT_TOLERANT_DATA
#define FX_DISABLE_ERROR_CHECKING

#endif /* FX_USER_H */
