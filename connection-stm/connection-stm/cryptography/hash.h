#ifndef QUAKEDB3_0_HASH_H
#define QUAKEDB3_0_HASH_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SHA256_BLOCK_SIZE  64
#define SHA256_DIGEST_SIZE 32
#define SHA256_HEX_SIZE    65

typedef struct {
    uint32_t state[8];
    uint64_t bit_len;
    uint8_t  buffer[SHA256_BLOCK_SIZE];
    size_t   buffer_len;
} Sha256Ctx;

static inline uint32_t sha256_rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

static inline void sha256_transform(Sha256Ctx *ctx, const uint8_t block[SHA256_BLOCK_SIZE]) {
    static const uint32_t k[64] = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
        0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
        0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
        0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
        0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
        0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
        0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
        0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
        0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };

    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24)
             | ((uint32_t)block[i * 4 + 1] << 16)
             | ((uint32_t)block[i * 4 + 2] << 8)
             | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha256_rotr32(w[i - 15], 7) ^ sha256_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha256_rotr32(w[i - 2], 17) ^ sha256_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = sha256_rotr32(e, 6) ^ sha256_rotr32(e, 11) ^ sha256_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = sha256_rotr32(a, 2) ^ sha256_rotr32(a, 13) ^ sha256_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static inline void sha256_init(Sha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667U;
    ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U;
    ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU;
    ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU;
    ctx->state[7] = 0x5be0cd19U;
    ctx->bit_len = 0;
    ctx->buffer_len = 0;
}

static inline void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ctx->buffer[ctx->buffer_len++] = data[i];
        if (ctx->buffer_len == SHA256_BLOCK_SIZE) {
            sha256_transform(ctx, ctx->buffer);
            ctx->bit_len += 512;
            ctx->buffer_len = 0;
        }
    }
}

static inline void sha256_final(Sha256Ctx *ctx, uint8_t out_digest[SHA256_DIGEST_SIZE]) {
    size_t i = ctx->buffer_len;
    ctx->bit_len += (uint64_t)ctx->buffer_len * 8ULL;

    ctx->buffer[i++] = 0x80;
    if (i > 56) {
        while (i < SHA256_BLOCK_SIZE) {
            ctx->buffer[i++] = 0x00;
        }
        sha256_transform(ctx, ctx->buffer);
        i = 0;
    }
    while (i < 56) {
        ctx->buffer[i++] = 0x00;
    }

    for (int j = 0; j < 8; j++) {
        ctx->buffer[63 - j] = (uint8_t)((ctx->bit_len >> (j * 8)) & 0xFFU);
    }
    sha256_transform(ctx, ctx->buffer);

    for (int j = 0; j < 8; j++) {
        out_digest[j * 4]     = (uint8_t)((ctx->state[j] >> 24) & 0xFFU);
        out_digest[j * 4 + 1] = (uint8_t)((ctx->state[j] >> 16) & 0xFFU);
        out_digest[j * 4 + 2] = (uint8_t)((ctx->state[j] >> 8) & 0xFFU);
        out_digest[j * 4 + 3] = (uint8_t)(ctx->state[j] & 0xFFU);
    }
}

static inline void sha256_bytes(const uint8_t *data, size_t len, uint8_t out_digest[SHA256_DIGEST_SIZE]) {
    Sha256Ctx ctx;
    sha256_init(&ctx);
    if (len > 0 && data != NULL) {
        sha256_update(&ctx, data, len);
    }
    sha256_final(&ctx, out_digest);
}

static inline void sha256_hex_buf(const char *input, char out_hex[SHA256_HEX_SIZE]) {
    static const char hex_chars[] = "0123456789abcdef";
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_bytes((const uint8_t *)input, strlen(input), digest);

    for (size_t i = 0; i < SHA256_DIGEST_SIZE; i++) {
        out_hex[i * 2]     = hex_chars[(digest[i] >> 4) & 0x0FU];
        out_hex[i * 2 + 1] = hex_chars[digest[i] & 0x0FU];
    }
    out_hex[SHA256_DIGEST_SIZE * 2] = '\0';
}

/*
 * Computes SHA-256 hash of a null-terminated C string (`input`) and returns
 * a heap-allocated 64-character lowercase hex string (caller must free()),
 * or NULL if `input` is NULL or memory allocation fails.
 */
static inline char *sha256_hash(const char *input) {
    if (input == NULL) {
        return NULL;
    }
    char *hex = (char *)malloc(SHA256_HEX_SIZE);
    if (hex == NULL) {
        return NULL;
    }
    sha256_hex_buf(input, hex);
    return hex;
}

#endif // QUAKEDB3_0_HASH_H


