/* MiTahoe Android port: copyfile(3) for the shared folder's COPY (files and directories). SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COPYFILE_H
#define MITAHOE_COPYFILE_H
typedef void *copyfile_state_t;
typedef unsigned copyfile_flags_t;
#define COPYFILE_ACL (1 << 0)
#define COPYFILE_STAT (1 << 1)
#define COPYFILE_XATTR (1 << 2)
#define COPYFILE_DATA (1 << 3)
#define COPYFILE_SECURITY (COPYFILE_STAT | COPYFILE_ACL)
#define COPYFILE_METADATA (COPYFILE_SECURITY | COPYFILE_XATTR)
#define COPYFILE_ALL (COPYFILE_METADATA | COPYFILE_DATA)
#define COPYFILE_RECURSIVE (1 << 15)
int copyfile(const char *from, const char *to, copyfile_state_t state, copyfile_flags_t flags);
#endif
