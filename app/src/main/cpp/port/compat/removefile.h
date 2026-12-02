/* MiTahoe Android port: removefile(3) with REMOVEFILE_RECURSIVE. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_REMOVEFILE_H
#define MITAHOE_REMOVEFILE_H
typedef void *removefile_state_t;
typedef unsigned removefile_flags_t;
#define REMOVEFILE_RECURSIVE (1 << 0)
int removefile(const char *path, removefile_state_t state, removefile_flags_t flags);
#endif
