/* MiTahoe Android port: CCCrypt (AES, ECB/CBC, no padding) on mbedtls. SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MITAHOE_COMMONCRYPTOR_H
#define MITAHOE_COMMONCRYPTOR_H
#include <stddef.h>
#include <stdint.h>
typedef int32_t CCCryptorStatus;
typedef uint32_t CCOperation, CCAlgorithm, CCOptions;
enum { kCCSuccess = 0, kCCParamError = -4300, kCCBufferTooSmall = -4301, kCCAlignmentError = -4303, kCCUnimplemented = -4305 };
enum { kCCEncrypt = 0, kCCDecrypt = 1 };
enum { kCCAlgorithmAES = 0, kCCAlgorithmAES128 = 0 };
enum { kCCOptionPKCS7Padding = 1, kCCOptionECBMode = 2 };
CCCryptorStatus CCCrypt(CCOperation op, CCAlgorithm alg, CCOptions options, const void *key, size_t keyLength,
                        const void *iv, const void *dataIn, size_t dataInLength, void *dataOut, size_t dataOutAvailable,
                        size_t *dataOutMoved);
#endif
