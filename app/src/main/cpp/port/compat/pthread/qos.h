/* MiTahoe Android port: QoS classes map onto Linux nice values. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_PTHREAD_QOS_H
#define MITAHOE_PTHREAD_QOS_H
typedef enum {
    QOS_CLASS_USER_INTERACTIVE = 0x21,
    QOS_CLASS_USER_INITIATED = 0x19,
    QOS_CLASS_DEFAULT = 0x15,
    QOS_CLASS_UTILITY = 0x11,
    QOS_CLASS_BACKGROUND = 0x09,
    QOS_CLASS_UNSPECIFIED = 0x00,
} qos_class_t;
int pthread_set_qos_class_self_np(qos_class_t qos, int relpri);
#endif
