/* MiTahoe Android port: Apple's libcompression buffer API on zlib. Snapshots
   written on Android are deflate streams labelled with the LZ4 constant; they
   are only ever read back by the same build. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COMPRESSION_H
#define MITAHOE_COMPRESSION_H
#include <stddef.h>
#include <stdint.h>
typedef enum { COMPRESSION_LZ4 = 0x100, COMPRESSION_ZLIB = 0x205, COMPRESSION_LZFSE = 0x801 } compression_algorithm;
size_t compression_encode_scratch_buffer_size(compression_algorithm a);
size_t compression_decode_scratch_buffer_size(compression_algorithm a);
size_t compression_encode_buffer(uint8_t *dst, size_t dst_size, const uint8_t *src, size_t src_size, void *scratch,
                                 compression_algorithm a);
size_t compression_decode_buffer(uint8_t *dst, size_t dst_size, const uint8_t *src, size_t src_size, void *scratch,
                                 compression_algorithm a);
#endif
