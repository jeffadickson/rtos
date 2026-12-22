/**
 * @file ux_user.h
 * @brief NexRT USBX configuration header (standalone device stack, zero heap).
 */
#ifndef UX_USER_H
#define UX_USER_H

#ifndef UX_STANDALONE
#define UX_STANDALONE
#endif
#ifndef UX_DEVICE_SIDE_ONLY
#define UX_DEVICE_SIDE_ONLY
#endif
#define UX_SLAVE_ONLY
#define UX_DEVICE_CLASS_CDC_ACM_TRANSMIT_BUFFER_SIZE 512u
#define UX_DEVICE_CLASS_CDC_ACM_RECEIVE_BUFFER_SIZE  512u
#define UX_DEVICE_CLASS_CDC_ACM_MAX_ED               4u

#endif /* UX_USER_H */
