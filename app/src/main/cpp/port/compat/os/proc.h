/* MiTahoe Android port: os_proc_available_memory() from /proc/meminfo (MemAvailable). SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_OS_PROC_H
#define MITAHOE_OS_PROC_H
#include <stddef.h>
size_t os_proc_available_memory(void);
#endif
