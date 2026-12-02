/* MiTahoe Android port: CC_SHA256 on mbedtls. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COMMONDIGEST_H
#define MITAHOE_COMMONDIGEST_H
#include <stdint.h>
typedef uint32_t CC_LONG;
#define CC_SHA256_DIGEST_LENGTH 32
unsigned char *CC_SHA256(const void *data, CC_LONG len, unsigned char *md);
#endif
