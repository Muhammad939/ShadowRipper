/*
 * sha256.h - small, dependency-free SHA-256 (FIPS 180-4).
 * Used to hash every file while it is copied and again after it is written,
 * so the dump can be verified bit-for-bit.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    uint32_t datalen;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[32]);

/* Writes 64 lowercase hex chars + NUL into out (needs 65 bytes). */
void sha256_hex(const uint8_t digest[32], char out[65]);
