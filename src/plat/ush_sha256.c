#include "ush_plat_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t SHA256_K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

typedef struct sha256_ctx {
    uint32_t state[8];
    uint64_t total_bytes;
    unsigned char buf[64];
    size_t buf_len;
} sha256_ctx;

char *ush_plat_strdup(const char *s) {
    if (s == NULL) {
        return NULL;
    }
    size_t len = strlen(s);
    char *copy = malloc(len + 1U);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, s, len + 1U);
    return copy;
}

static uint32_t ror32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32U - n));
}

static void sha256_compress(uint32_t st[8], const unsigned char block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4 + 0] << 24U) | ((uint32_t)block[i * 4 + 1] << 16U) |
               ((uint32_t)block[i * 4 + 2] << 8U) | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7U) ^ ror32(w[i - 15], 18U) ^ (w[i - 15] >> 3U);
        uint32_t s1 = ror32(w[i - 2], 17U) ^ ror32(w[i - 2], 19U) ^ (w[i - 2] >> 10U);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = st[0];
    uint32_t b = st[1];
    uint32_t c = st[2];
    uint32_t d = st[3];
    uint32_t e = st[4];
    uint32_t f = st[5];
    uint32_t g = st[6];
    uint32_t h = st[7];

    for (int i = 0; i < 64; i++) {
        uint32_t sig1 = ror32(e, 6U) ^ ror32(e, 11U) ^ ror32(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + sig1 + ch + SHA256_K[i] + w[i];
        uint32_t sig0 = ror32(a, 2U) ^ ror32(a, 13U) ^ ror32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = sig0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    st[5] += f;
    st[6] += g;
    st[7] += h;
}

static void sha256_init(sha256_ctx *ctx) {
    ctx->state[0] = 0x6a09e667U;
    ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U;
    ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU;
    ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU;
    ctx->state[7] = 0x5be0cd19U;
    ctx->total_bytes = 0ULL;
    ctx->buf_len = 0U;
}

static void sha256_update(sha256_ctx *ctx, const unsigned char *data, size_t len) {
    if (len == 0U) {
        return;
    }
    ctx->total_bytes += (uint64_t)len;
    size_t pos = 0U;

    if (ctx->buf_len > 0U) {
        size_t take = 64U - ctx->buf_len;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        pos += take;
        if (ctx->buf_len == 64U) {
            sha256_compress(ctx->state, ctx->buf);
            ctx->buf_len = 0U;
        }
    }

    while (pos + 64U <= len) {
        sha256_compress(ctx->state, data + pos);
        pos += 64U;
    }

    if (pos < len) {
        ctx->buf_len = len - pos;
        memcpy(ctx->buf, data + pos, ctx->buf_len);
    }
}

static void sha256_final_hex(sha256_ctx *ctx, char out_hex[65]) {
    unsigned char tail[128];
    memset(tail, 0, sizeof tail);
    if (ctx->buf_len > 0U) {
        memcpy(tail, ctx->buf, ctx->buf_len);
    }
    tail[ctx->buf_len] = 0x80U;
    size_t blocks = (ctx->buf_len + 1U + 8U <= 64U) ? 1U : 2U;
    uint64_t bit_len = ctx->total_bytes * 8ULL;
    size_t len_off = blocks * 64U - 8U;
    for (int i = 0; i < 8; i++) {
        tail[len_off + (size_t)i] = (unsigned char)((bit_len >> (unsigned)(56 - i * 8)) & 0xFFU);
    }
    sha256_compress(ctx->state, tail);
    if (blocks == 2U) {
        sha256_compress(ctx->state, tail + 64);
    }

    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) {
            out_hex[i * 8 + j] = hex[(ctx->state[i] >> (unsigned)(28 - j * 4)) & 0xFU];
        }
    }
    out_hex[64] = '\0';
}

void ush_sha256_hex(const unsigned char *data, size_t len, char out_hex[65]) {
    if (out_hex == NULL) {
        return;
    }
    sha256_ctx ctx;
    sha256_init(&ctx);
    if (data != NULL && len > 0U) {
        sha256_update(&ctx, data, len);
    }
    sha256_final_hex(&ctx, out_hex);
}

ush_status ush_sha256_file_hex(const char *path, char out_hex[65]) {
    if (path == NULL || path[0] == '\0' || out_hex == NULL) {
        return USH_ERR_INVALID_ARG;
    }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return USH_ERR_IO;
    }
    sha256_ctx ctx;
    sha256_init(&ctx);
    unsigned char buf[4096];
    size_t rd = 0U;
    while ((rd = fread(buf, 1U, sizeof buf, fp)) > 0U) {
        sha256_update(&ctx, buf, rd);
    }
    bool io_err = ferror(fp) != 0;
    (void)fclose(fp);
    if (io_err) {
        return USH_ERR_IO;
    }
    sha256_final_hex(&ctx, out_hex);
    return USH_OK;
}
