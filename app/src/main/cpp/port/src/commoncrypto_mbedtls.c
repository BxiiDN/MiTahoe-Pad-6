/* MiTahoe Android port: CommonCrypto subset on mbedtls (vendored by Henge).
   SPDX-License-Identifier: GPL-2.0-or-later */
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
#include <string.h>
#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"

CCCryptorStatus CCCrypt(CCOperation op, CCAlgorithm alg, CCOptions options, const void *key, size_t keyLength,
                        const void *iv, const void *dataIn, size_t dataInLength, void *dataOut, size_t dataOutAvailable,
                        size_t *dataOutMoved) {
    if (dataOutMoved) *dataOutMoved = 0;
    if (alg != kCCAlgorithmAES || (options & kCCOptionPKCS7Padding)) return kCCUnimplemented;
    if (keyLength != 16 && keyLength != 24 && keyLength != 32) return kCCParamError;
    if (dataInLength % 16) return kCCAlignmentError;
    if (dataOutAvailable < dataInLength) return kCCBufferTooSmall;
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int enc = op == kCCEncrypt;
    int rc = enc ? mbedtls_aes_setkey_enc(&ctx, key, (unsigned)keyLength * 8) : mbedtls_aes_setkey_dec(&ctx, key, (unsigned)keyLength * 8);
    if (rc == 0) {
        if (options & kCCOptionECBMode) {
            for (size_t off = 0; off < dataInLength && rc == 0; off += 16)
                rc = mbedtls_aes_crypt_ecb(&ctx, enc ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT,
                                           (const unsigned char *)dataIn + off, (unsigned char *)dataOut + off);
        } else {
            unsigned char ivbuf[16] = {0};
            if (iv) memcpy(ivbuf, iv, 16);
            rc = mbedtls_aes_crypt_cbc(&ctx, enc ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, dataInLength, ivbuf,
                                       dataIn, dataOut);
        }
    }
    mbedtls_aes_free(&ctx);
    if (rc != 0) return kCCParamError;
    if (dataOutMoved) *dataOutMoved = dataInLength;
    return kCCSuccess;
}

unsigned char *CC_SHA256(const void *data, CC_LONG len, unsigned char *md) {
    return mbedtls_sha256(data, len, md, 0) == 0 ? md : NULL;
}
