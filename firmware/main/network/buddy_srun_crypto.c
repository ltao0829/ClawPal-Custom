#include "buddy_srun_crypto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BUDDY_HOST_TEST
#include "mbedtls/sha1.h"
#endif

/* ---- Compact RFC 1321 MD5 (zero extra mbedtls config needed) ---- */
typedef struct {
    uint32_t state[4];
    uint32_t count[2];
    uint8_t buffer[64];
} md5_ctx_t;

static uint32_t rotl32(uint32_t x, uint32_t n) { return (x << n) | (x >> (32U - n)); }

static void md5_transform(uint32_t state[4], const uint8_t block[64])
{
    static const uint32_t k[64] = {
        0xd76aa478U,0xe8c7b756U,0x242070dbU,0xc1bdceeeU,0xf57c0fafU,0x4787c62aU,0xa8304613U,0xfd469501U,
        0x698098d8U,0x8b44f7afU,0xffff5bb1U,0x895cd7beU,0x6b901122U,0xfd987193U,0xa679438eU,0x49b40821U,
        0xf61e2562U,0xc040b340U,0x265e5a51U,0xe9b6c7aaU,0xd62f105dU,0x02441453U,0xd8a1e681U,0xe7d3fbc8U,
        0x21e1cde6U,0xc33707d6U,0xf4d50d87U,0x455a14edU,0xa9e3e905U,0xfcefa3f8U,0x676f02d9U,0x8d2a4c8aU,
        0xfffa3942U,0x8771f681U,0x6d9d6122U,0xfde5380cU,0xa4beea44U,0x4bdecfa9U,0xf6bb4b60U,0xbebfbc70U,
        0x289b7ec6U,0xeaa127faU,0xd4ef3085U,0x04881d05U,0xd9d4d039U,0xe6db99e5U,0x1fa27cf8U,0xc4ac5665U,
        0xf4292244U,0x432aff97U,0xab9423a7U,0xfc93a039U,0x655b59c3U,0x8f0ccc92U,0xffeff47dU,0x85845dd1U,
        0x6fa87e4fU,0xfe2ce6e0U,0xa3014314U,0x4e0811a1U,0xf7537e82U,0xbd3af235U,0x2ad7d2bbU,0xeb86d391U
    };
    static const uint8_t s[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };
    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
        m[i] = ((uint32_t)block[i * 4]) |
               ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) |
               ((uint32_t)block[i * 4 + 3] << 24);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (uint32_t i = 0; i < 64; ++i) {
        uint32_t f, g;
        if (i < 16) { f = (b & c) | ((~b) & d); g = i; }
        else if (i < 32) { f = (d & b) | ((~d) & c); g = (5U * i + 1U) & 15U; }
        else if (i < 48) { f = b ^ c ^ d; g = (3U * i + 5U) & 15U; }
        else { f = c ^ (b | (~d)); g = (7U * i) & 15U; }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + k[i] + m[g], s[i]);
        a = tmp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

static void md5_init(md5_ctx_t *ctx)
{
    ctx->count[0] = ctx->count[1] = 0;
    ctx->state[0] = 0x67452301U;
    ctx->state[1] = 0xefcdab89U;
    ctx->state[2] = 0x98badcfeU;
    ctx->state[3] = 0x10325476U;
}

static void md5_update(md5_ctx_t *ctx, const uint8_t *input, size_t len)
{
    size_t idx = (ctx->count[0] >> 3) & 63U;
    uint32_t lo = ctx->count[0] + (uint32_t)(len << 3);
    if (lo < ctx->count[0]) ctx->count[1]++;
    ctx->count[0] = lo;
    ctx->count[1] += (uint32_t)(len >> 29);

    size_t part = 64U - idx;
    size_t i = 0;
    if (len >= part) {
        memcpy(&ctx->buffer[idx], input, part);
        md5_transform(ctx->state, ctx->buffer);
        for (i = part; i + 63U < len; i += 64U) {
            md5_transform(ctx->state, input + i);
        }
        idx = 0;
    }
    memcpy(&ctx->buffer[idx], input + i, len - i);
}

static void md5_final(md5_ctx_t *ctx, uint8_t digest[16])
{
    uint8_t bits[8];
    for (int i = 0; i < 4; ++i) {
        bits[i] = (uint8_t)(ctx->count[0] >> (i * 8));
        bits[i + 4] = (uint8_t)(ctx->count[1] >> (i * 8));
    }
    size_t idx = (ctx->count[0] >> 3) & 63U;
    size_t pad = (idx < 56U) ? (56U - idx) : (120U - idx);
    uint8_t padding[64] = {0x80};
    md5_update(ctx, padding, pad);
    md5_update(ctx, bits, 8);
    for (int i = 0; i < 4; ++i) {
        digest[i * 4] = (uint8_t)(ctx->state[i]);
        digest[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 8);
        digest[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 16);
        digest[i * 4 + 3] = (uint8_t)(ctx->state[i] >> 24);
    }
}

static void md5_raw(const uint8_t *data, size_t len, uint8_t digest[16])
{
    md5_ctx_t ctx;
    md5_init(&ctx);
    md5_update(&ctx, data, len);
    md5_final(&ctx, digest);
}

static void to_lower_hex(const uint8_t *bytes, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15];
    }
    out[len * 2] = '\0';
}

void srun_hmac_md5_hex(const char *token, const char *password, char out_hex[33])
{
    uint8_t k_pad[64];
    memset(k_pad, 0, sizeof(k_pad));
    size_t key_len = strlen(token);
    if (key_len > 64) {
        md5_raw((const uint8_t *)token, key_len, k_pad);
    } else {
        memcpy(k_pad, token, key_len);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = k_pad[i] ^ 0x36U;
        opad[i] = k_pad[i] ^ 0x5cU;
    }

    uint8_t inner[16], outer[16];
    md5_ctx_t ctx;
    md5_init(&ctx);
    md5_update(&ctx, ipad, 64);
    md5_update(&ctx, (const uint8_t *)password, strlen(password));
    md5_final(&ctx, inner);

    md5_init(&ctx);
    md5_update(&ctx, opad, 64);
    md5_update(&ctx, inner, 16);
    md5_final(&ctx, outer);

    memset(k_pad, 0, sizeof(k_pad));
    memset(ipad, 0, sizeof(ipad));
    memset(opad, 0, sizeof(opad));
    to_lower_hex(outer, 16, out_hex);
}

#ifdef BUDDY_HOST_TEST
static void host_sha1(const uint8_t *data, size_t len, uint8_t digest[20])
{
    uint32_t h[5] = {0x67452301U,0xefcdab89U,0x98badcfeU,0x10325476U,0xc3d2e1f0U};
    size_t padded_len = ((len + 9U + 63U) / 64U) * 64U;
    uint8_t *buf = calloc(1, padded_len);
    if (!buf) { memset(digest, 0, 20); return; }
    memcpy(buf, data, len);
    buf[len] = 0x80;
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) buf[padded_len - 1 - i] = (uint8_t)(bit_len >> (i * 8));
    for (size_t off = 0; off < padded_len; off += 64U) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)buf[off + i * 4] << 24) |
                   ((uint32_t)buf[off + i * 4 + 1] << 16) |
                   ((uint32_t)buf[off + i * 4 + 2] << 8) |
                   ((uint32_t)buf[off + i * 4 + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5a827999U; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1U; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcU; }
            else { f = b ^ c ^ d; k = 0xca62c1d6U; }
            uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl32(b, 30); b = a; a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    free(buf);
    for (int i = 0; i < 5; ++i) {
        digest[i * 4] = (uint8_t)(h[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)(h[i]);
    }
}
#endif

void srun_sha1_hex(const uint8_t *data, size_t len, char out_hex[41])
{
    uint8_t digest[20];
#ifdef BUDDY_HOST_TEST
    host_sha1(data, len, digest);
#else
    mbedtls_sha1(data, len, digest);
#endif
    to_lower_hex(digest, 20, out_hex);
}

/* ---- SRun4K srun_bx1 xencode ---- */
static size_t pack_words(const uint8_t *msg, size_t len, uint32_t *out, size_t max_words, bool include_len)
{
    size_t words = (len + 3U) / 4U;
    size_t total = words + (include_len ? 1U : 0U);
    if (total > max_words) return 0;
    for (size_t i = 0; i < total; ++i) out[i] = 0;
    for (size_t i = 0; i < len; ++i) {
        out[i >> 2] |= (uint32_t)msg[i] << ((i & 3U) << 3);
    }
    if (include_len) out[words] = (uint32_t)len;
    return total;
}

bool srun_xencode(const uint8_t *msg, size_t msg_len, const char *key,
                  uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!msg || !key || !out || !out_len) return false;
    if (msg_len == 0) { *out_len = 0; return true; }

    uint32_t v[128];
    uint32_t k[32];
    size_t v_len = pack_words(msg, msg_len, v, 128, true);
    size_t k_len = pack_words((const uint8_t *)key, strlen(key), k, 32, false);
    if (v_len < 2 || k_len == 0) return false;
    if (k_len < 4) {
        for (size_t i = k_len; i < 4; ++i) k[i] = 0;
        k_len = 4;
    }

    size_t out_bytes = v_len * 4U;
    if (out_bytes > out_cap) return false;

    uint32_t n = (uint32_t)(v_len - 1U);
    uint32_t z = v[n];
    uint32_t y = v[0];
    uint32_t c = 0x9E3779B9U; /* 0x86014019 | 0x183639A0 */
    uint32_t d = 0;
    uint32_t q = 6U + 52U / (n + 1U);

    while (q-- > 0) {
        d += c;
        uint32_t e = (d >> 2) & 3U;
        for (uint32_t p = 0; p < n; ++p) {
            y = v[p + 1U];
            uint32_t m = (z >> 5) ^ (y << 2);
            m += ((y >> 3) ^ (z << 4)) ^ (d ^ y);
            m += k[(p & 3U) ^ e] ^ z;
            z = v[p] += m;
        }
        y = v[0];
        uint32_t m = (z >> 5) ^ (y << 2);
        m += ((y >> 3) ^ (z << 4)) ^ (d ^ y);
        m += k[(n & 3U) ^ e] ^ z;
        z = v[n] += m;
    }

    for (size_t i = 0; i < v_len; ++i) {
        out[i * 4] = (uint8_t)(v[i]);
        out[i * 4 + 1] = (uint8_t)(v[i] >> 8);
        out[i * 4 + 2] = (uint8_t)(v[i] >> 16);
        out[i * 4 + 3] = (uint8_t)(v[i] >> 24);
    }
    *out_len = out_bytes;
    return true;
}

bool srun_custom_base64(const uint8_t *in, size_t in_len, char *out, size_t out_cap)
{
    static const char alpha[] = "LVoJPiCN2R8G90yg+hmFHuacZ1OWMnrsSTXkYpUq/3dlbfKwv6xztjI7DeBE45QA";
    size_t needed = ((in_len + 2U) / 3U) * 4U + 1U;
    if (needed > out_cap) return false;
    size_t i = 0, o = 0;
    while (i < in_len) {
        uint32_t b0 = in[i++];
        uint32_t b1 = (i < in_len) ? in[i] : 0;
        bool has1 = (i < in_len); if (has1) ++i;
        uint32_t b2 = (i < in_len) ? in[i] : 0;
        bool has2 = (i < in_len); if (has2) ++i;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out[o++] = alpha[(triple >> 18) & 63U];
        out[o++] = alpha[(triple >> 12) & 63U];
        out[o++] = has1 ? alpha[(triple >> 6) & 63U] : '=';
        out[o++] = has2 ? alpha[triple & 63U] : '=';
    }
    out[o] = '\0';
    return true;
}

bool srun_url_encode(const char *in, char *out, size_t out_cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p; ++p) {
        unsigned char ch = *p;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            if (o + 2 > out_cap) return false;
            out[o++] = (char)ch;
        } else {
            if (o + 4 > out_cap) return false;
            out[o++] = '%';
            out[o++] = hex[ch >> 4];
            out[o++] = hex[ch & 15];
        }
    }
    out[o] = '\0';
    return true;
}

static bool append_json_escaped(char *out, size_t cap, size_t *pos, const char *s)
{
    size_t o = *pos;
    for (; *s; ++s) {
        if (*s == '"' || *s == '\\') {
            if (o + 3 > cap) return false;
            out[o++] = '\\';
            out[o++] = *s;
        } else {
            if (o + 2 > cap) return false;
            out[o++] = *s;
        }
    }
    out[o] = '\0';
    *pos = o;
    return true;
}

typedef struct {
    char hmd5[33];
    char pwd_param[40];
    char info_json[320];
    uint8_t enc[384];
    char b64[520];
    char info_param[532];
    char chkstr[1024];
    char chksum[41];
    char u_enc[160];
    char p_enc[80];
    char i_enc[900];
} srun_login_scratch_t;

bool srun_build_login_query(const char *username, const char *password, const char *ip,
                            const char *acid, const char *challenge,
                            char *out_query, size_t out_cap)
{
    if (!username || !password || !ip || !acid || !challenge || !out_query) return false;
    srun_login_scratch_t *sc = calloc(1, sizeof(*sc));
    if (!sc) return false;

    bool ok = false;
    srun_hmac_md5_hex(challenge, password, sc->hmd5);
    snprintf(sc->pwd_param, sizeof(sc->pwd_param), "{MD5}%s", sc->hmd5);

    /* Compact JSON without spaces matching JS JSON.stringify(). */
    size_t j = 0;
    int n = snprintf(sc->info_json, sizeof(sc->info_json), "{\"username\":\"");
    if (n <= 0) goto cleanup;
    j = (size_t)n;
    if (!append_json_escaped(sc->info_json, sizeof(sc->info_json), &j, username)) goto cleanup;
    n = snprintf(sc->info_json + j, sizeof(sc->info_json) - j, "\",\"password\":\"");
    if (n <= 0 || j + (size_t)n >= sizeof(sc->info_json)) goto cleanup;
    j += (size_t)n;
    if (!append_json_escaped(sc->info_json, sizeof(sc->info_json), &j, password)) goto cleanup;
    n = snprintf(sc->info_json + j, sizeof(sc->info_json) - j, "\",\"ip\":\"%s\",\"acid\":\"%s\",\"enc_ver\":\"srun_bx1\"}", ip, acid);
    if (n <= 0 || j + (size_t)n >= sizeof(sc->info_json)) goto cleanup;
    j += (size_t)n;

    size_t enc_len = 0;
    if (!srun_xencode((const uint8_t *)sc->info_json, j, challenge, sc->enc, sizeof(sc->enc), &enc_len)) goto cleanup;
    if (!srun_custom_base64(sc->enc, enc_len, sc->b64, sizeof(sc->b64))) goto cleanup;
    snprintf(sc->info_param, sizeof(sc->info_param), "{SRBX1}%s", sc->b64);

    int cl = snprintf(sc->chkstr, sizeof(sc->chkstr), "%s%s%s%s%s%s%s%s%s200%s1%s%s",
                      challenge, username, challenge, sc->hmd5, challenge, acid,
                      challenge, ip, challenge, challenge, challenge, sc->info_param);
    if (cl <= 0 || (size_t)cl >= sizeof(sc->chkstr)) goto cleanup;

    srun_sha1_hex((const uint8_t *)sc->chkstr, (size_t)cl, sc->chksum);

    if (!srun_url_encode(username, sc->u_enc, sizeof(sc->u_enc)) ||
        !srun_url_encode(sc->pwd_param, sc->p_enc, sizeof(sc->p_enc)) ||
        !srun_url_encode(sc->info_param, sc->i_enc, sizeof(sc->i_enc))) goto cleanup;

    int ql = snprintf(out_query, out_cap,
                      "callback=jQuery1124001&action=login&username=%s&password=%s&ac_id=%s&ip=%s&chksum=%s&info=%s&n=200&type=1&os=Windows+10&name=Windows&double_stack=0",
                      sc->u_enc, sc->p_enc, acid, ip, sc->chksum, sc->i_enc);
    ok = ql > 0 && (size_t)ql < out_cap;

cleanup:
    memset(sc, 0, sizeof(*sc));
    free(sc);
    return ok;
}
