/*
 * crypto_native.c — macOS (dylib) reimplementation of LenoCrypto's native layer.
 *
 * Implements the exported symbols declared in LenoCrypto/lib/crypto_fast.leno.
 * Standard primitives use Apple CommonCrypto where available; the rest are
 * small self-contained implementations (RFC 8439 ChaCha20/Poly1305/ChaCha20-Poly1305,
 * TEA/XTEA/XXTEA/RC4/Vigenere, HKDF).
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonKeyDerivation.h>
#include <CommonCrypto/CommonRandom.h>

#define EXPORT __attribute__((visibility("default")))

EXPORT int cn_version(void) { return 1; }

/* ---------------- digests ---------------- */
EXPORT int cn_md5(const void* buf, int n, void* out) {
    CC_MD5(buf, (CC_LONG)n, (unsigned char*)out);
    return 16;
}
EXPORT int cn_sha1(const void* buf, int n, void* out) {
    CC_SHA1(buf, (CC_LONG)n, (unsigned char*)out);
    return 20;
}
EXPORT int cn_sha256(const void* buf, int n, void* out) {
    CC_SHA256(buf, (CC_LONG)n, (unsigned char*)out);
    return 32;
}
EXPORT int cn_sha512(const void* buf, int n, void* out) {
    CC_SHA512(buf, (CC_LONG)n, (unsigned char*)out);
    return 64;
}

/* ---------------- HMAC ---------------- */
EXPORT int cn_hmac(int alg, const void* key, int klen, const void* msg, int mlen, void* out) {
    CCHmacAlgorithm a;
    int outlen;
    switch (alg) {
        case 1: a = kCCHmacAlgSHA1; outlen = 20; break;
        case 2: a = kCCHmacAlgSHA256; outlen = 32; break;
        case 3: a = kCCHmacAlgSHA512; outlen = 64; break;
        case 4: a = kCCHmacAlgMD5; outlen = 16; break;
        default: return -1;
    }
    CCHmac(a, key, (size_t)klen, msg, (size_t)mlen, out);
    return outlen;
}

/* ---------------- random ---------------- */
EXPORT int cn_random(void* out, int n) {
    if (n <= 0) return 0;
    return CCRandomGenerateBytes(out, (size_t)n) == kCCSuccess ? n : -1;
}

/* ---------------- AES ---------------- */
static int aes_key_ok(int klen) { return klen == 16 || klen == 24 || klen == 32; }

EXPORT int cn_aes_encrypt_block(const void* key, int klen, const void* in, void* out) {
    if (!aes_key_ok(klen)) return -1;
    size_t moved = 0;
    CCCryptorStatus st = CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionECBMode,
                                 key, (size_t)klen, NULL, in, 16, out, 16, &moved);
    return st == kCCSuccess ? 16 : -1;
}
EXPORT int cn_aes_decrypt_block(const void* key, int klen, const void* in, void* out) {
    if (!aes_key_ok(klen)) return -1;
    size_t moved = 0;
    CCCryptorStatus st = CCCrypt(kCCDecrypt, kCCAlgorithmAES, kCCOptionECBMode,
                                 key, (size_t)klen, NULL, in, 16, out, 16, &moved);
    return st == kCCSuccess ? 16 : -1;
}

EXPORT int cn_aes_cbc_encrypt(const void* key, int klen, const void* iv,
                              const void* data, int n, void* out) {
    if (!aes_key_ok(klen) || n < 0) return -1;
    size_t moved = 0;
    CCCryptorStatus st = CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding,
                                 key, (size_t)klen, iv, data, (size_t)n, out, (size_t)n + 16, &moved);
    return st == kCCSuccess ? (int)moved : -1;
}
EXPORT int cn_aes_cbc_decrypt(const void* key, int klen, const void* iv,
                              const void* data, int n, void* out) {
    if (!aes_key_ok(klen) || n <= 0 || (n % 16) != 0) return -1;
    size_t moved = 0;
    CCCryptorStatus st = CCCrypt(kCCDecrypt, kCCAlgorithmAES, kCCOptionPKCS7Padding,
                                 key, (size_t)klen, iv, data, (size_t)n, out, (size_t)n, &moved);
    return st == kCCSuccess ? (int)moved : -1;
}

/* AES-GCM: portable implementation (GHASH + CTR) on top of AES-ECB block */
static void ecb_block(const unsigned char* key, int klen, const unsigned char in[16], unsigned char out[16]) {
    size_t moved = 0;
    CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionECBMode, key, (size_t)klen, NULL, in, 16, out, 16, &moved);
}
static void gf_mul(unsigned char X[16], const unsigned char Y[16]) {
    unsigned char Z[16]; memset(Z, 0, 16);
    unsigned char V[16]; memcpy(V, Y, 16);
    for (int i = 0; i < 128; i++) {
        int bit = (X[i >> 3] >> (7 - (i & 7))) & 1;
        if (bit) for (int j = 0; j < 16; j++) Z[j] ^= V[j];
        int lsb = V[15] & 1;
        for (int j = 15; j > 0; j--) V[j] = (unsigned char)((V[j] >> 1) | ((V[j - 1] & 1) << 7));
        V[0] >>= 1;
        if (lsb) V[0] ^= 0xE1;
    }
    memcpy(X, Z, 16);
}
static void ghash_update(unsigned char Y[16], const unsigned char H[16], const unsigned char* data, size_t len) {
    unsigned char block[16];
    while (len > 0) {
        size_t m = len < 16 ? len : 16;
        memset(block, 0, 16); memcpy(block, data, m);
        for (int i = 0; i < 16; i++) Y[i] ^= block[i];
        gf_mul(Y, H);
        data += m; len -= m;
    }
}
static void gcm_j0(const unsigned char H[16], const unsigned char* nonce, int nlen, unsigned char J0[16]) {
    memset(J0, 0, 16);
    if (nlen == 12) { memcpy(J0, nonce, 12); J0[15] = 1; return; }
    unsigned char Y[16]; memset(Y, 0, 16);
    ghash_update(Y, H, nonce, (size_t)nlen);
    unsigned char lenblk[16]; memset(lenblk, 0, 16);
    uint64_t bits = (uint64_t)nlen * 8;
    for (int i = 0; i < 8; i++) lenblk[8 + i] = (unsigned char)((bits >> (56 - 8 * i)) & 0xff);
    for (int i = 0; i < 16; i++) Y[i] ^= lenblk[i];
    gf_mul(Y, H);
    memcpy(J0, Y, 16);
}
static void inc32(unsigned char C[16]) {
    for (int i = 15; i >= 12; i--) { if (++C[i]) break; }
}
static void gcm_ctr(const unsigned char* key, int klen, const unsigned char J0[16],
                    const unsigned char* in, unsigned char* out, int n) {
    unsigned char C[16]; memcpy(C, J0, 16);
    unsigned char S[16];
    int pos = 0;
    while (pos < n) {
        inc32(C);
        ecb_block(key, klen, C, S);
        int m = n - pos < 16 ? n - pos : 16;
        for (int i = 0; i < m; i++) out[pos + i] = in[pos + i] ^ S[i];
        pos += m;
    }
}
static void gcm_tag_calc(const unsigned char* key, int klen, const unsigned char J0[16], const unsigned char H[16],
                         const unsigned char* aad, int alen, const unsigned char* ct, int n, unsigned char tag[16]) {
    unsigned char Y[16]; memset(Y, 0, 16);
    if (alen > 0) ghash_update(Y, H, aad, (size_t)alen);
    if (n > 0) ghash_update(Y, H, ct, (size_t)n);
    unsigned char lenblk[16]; memset(lenblk, 0, 16);
    uint64_t abits = (uint64_t)alen * 8, cbits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) {
        lenblk[i] = (unsigned char)((abits >> (56 - 8 * i)) & 0xff);
        lenblk[8 + i] = (unsigned char)((cbits >> (56 - 8 * i)) & 0xff);
    }
    for (int i = 0; i < 16; i++) Y[i] ^= lenblk[i];
    gf_mul(Y, H);
    unsigned char S[16];
    ecb_block(key, klen, J0, S);
    for (int i = 0; i < 16; i++) tag[i] = Y[i] ^ S[i];
}

EXPORT int cn_aes_gcm_seal(const void* key, int klen, const void* nonce, int nlen,
                           const void* aad, int alen, const void* pt, int n, void* out) {
    if (!aes_key_ok(klen) || nlen <= 0) return -1;
    unsigned char zero[16]; memset(zero, 0, 16);
    unsigned char H[16]; ecb_block((const unsigned char*)key, klen, zero, H);
    unsigned char J0[16]; gcm_j0(H, (const unsigned char*)nonce, nlen, J0);
    gcm_ctr((const unsigned char*)key, klen, J0, (const unsigned char*)pt, (unsigned char*)out, n);
    unsigned char tag[16];
    gcm_tag_calc((const unsigned char*)key, klen, J0, H, (const unsigned char*)aad, alen,
                 (const unsigned char*)out, n, tag);
    memcpy((unsigned char*)out + n, tag, 16);
    return n + 16;
}

EXPORT int cn_aes_gcm_open(const void* key, int klen, const void* nonce, int nlen,
                           const void* aad, int alen, const void* sealed, int n, void* out) {
    if (!aes_key_ok(klen) || nlen <= 0 || n < 16) return -1;
    int ctlen = n - 16;
    const unsigned char* ct = (const unsigned char*)sealed;
    const unsigned char* tag = ct + ctlen;
    unsigned char zero[16]; memset(zero, 0, 16);
    unsigned char H[16]; ecb_block((const unsigned char*)key, klen, zero, H);
    unsigned char J0[16]; gcm_j0(H, (const unsigned char*)nonce, nlen, J0);
    unsigned char calc[16];
    gcm_tag_calc((const unsigned char*)key, klen, J0, H, (const unsigned char*)aad, alen, ct, ctlen, calc);
    unsigned char diff = 0;
    for (int i = 0; i < 16; i++) diff |= (unsigned char)(calc[i] ^ tag[i]);
    if (diff) return -1;
    gcm_ctr((const unsigned char*)key, klen, J0, ct, (unsigned char*)out, ctlen);
    return ctlen;
}

EXPORT int cn_aes_gcm_tag(const void* key, int klen, const void* nonce, int nlen,
                          const void* aad, int alen, const void* ct, int n, void* out) {
    if (!aes_key_ok(klen) || nlen <= 0) return -1;
    unsigned char zero[16]; memset(zero, 0, 16);
    unsigned char H[16]; ecb_block((const unsigned char*)key, klen, zero, H);
    unsigned char J0[16]; gcm_j0(H, (const unsigned char*)nonce, nlen, J0);
    gcm_tag_calc((const unsigned char*)key, klen, J0, H, (const unsigned char*)aad, alen,
                 (const unsigned char*)ct, n, (unsigned char*)out);
    return 16;
}

/* ---------------- PBKDF2 / HKDF ---------------- */
EXPORT int cn_pbkdf2(int alg, const void* pw, int plen, const void* salt, int slen,
                     int iters, int dklen, void* out) {
    CCPseudoRandomAlgorithm a;
    switch (alg) {
        case 1: a = kCCPRFHmacAlgSHA1; break;
        case 2: a = kCCPRFHmacAlgSHA256; break;
        case 3: a = kCCPRFHmacAlgSHA512; break;
        default: return -1;
    }
    if (iters <= 0 || dklen <= 0) return -1;
    int r = CCKeyDerivationPBKDF(kCCPBKDF2, pw, (size_t)plen, salt, (size_t)slen, a, (uint)iters, out, (size_t)dklen);
    return r == kCCSuccess ? dklen : -1;
}

static void hmac_alg(int alg, const void* key, int klen, const void* msg, int mlen, unsigned char* out, int* outlen) {
    switch (alg) {
        case 1: CCHmac(kCCHmacAlgSHA1, key, klen, msg, mlen, out); *outlen = 20; break;
        case 2: CCHmac(kCCHmacAlgSHA256, key, klen, msg, mlen, out); *outlen = 32; break;
        case 3: CCHmac(kCCHmacAlgSHA512, key, klen, msg, mlen, out); *outlen = 64; break;
        default: *outlen = 0;
    }
}

EXPORT int cn_hkdf(const void* salt, int slen, const void* ikm, int ilen,
                   const void* info, int inflen, int outlen, void* out) {
    /* HKDF-SHA256 (extract + expand) */
    unsigned char zero_salt[32];
    if (slen <= 0 || !salt) { memset(zero_salt, 0, sizeof(zero_salt)); salt = zero_salt; slen = 32; }
    unsigned char prk[32];
    CCHmac(kCCHmacAlgSHA256, salt, (size_t)slen, ikm, (size_t)ilen, prk);
    unsigned char t[32];
    int tlen = 0, produced = 0, counter = 1;
    unsigned char* o = (unsigned char*)out;
    while (produced < outlen) {
        unsigned char* buf = (unsigned char*)malloc((size_t)tlen + (size_t)inflen + 1);
        if (!buf) return -1;
        if (tlen > 0) memcpy(buf, t, (size_t)tlen);
        if (inflen > 0 && info) memcpy(buf + tlen, info, (size_t)inflen);
        buf[tlen + inflen] = (unsigned char)counter;
        CCHmac(kCCHmacAlgSHA256, prk, 32, buf, (size_t)(tlen + inflen + 1), t);
        free(buf);
        tlen = 32;
        int take = outlen - produced < 32 ? outlen - produced : 32;
        memcpy(o + produced, t, (size_t)take);
        produced += take;
        counter++;
    }
    return outlen;
}

/* ---------------- ChaCha20 / Poly1305 / AEAD (RFC 8439) ---------------- */
#define ROTL32(v, n) (((v) << (n)) | ((v) >> (32 - (n))))

static void chacha20_block_core(const unsigned char key[32], const unsigned char nonce[12],
                                uint32_t counter, unsigned char out[64]) {
    uint32_t st[16], x[16];
    const uint32_t c0 = 0x61707865, c1 = 0x3320646e, c2 = 0x79622d32, c3 = 0x6b206574;
    st[0] = c0; st[1] = c1; st[2] = c2; st[3] = c3;
    for (int i = 0; i < 8; i++)
        st[4 + i] = (uint32_t)key[i * 4] | ((uint32_t)key[i * 4 + 1] << 8) |
                    ((uint32_t)key[i * 4 + 2] << 16) | ((uint32_t)key[i * 4 + 3] << 24);
    st[12] = counter;
    for (int i = 0; i < 3; i++)
        st[13 + i] = (uint32_t)nonce[i * 4] | ((uint32_t)nonce[i * 4 + 1] << 8) |
                     ((uint32_t)nonce[i * 4 + 2] << 16) | ((uint32_t)nonce[i * 4 + 3] << 24);
    memcpy(x, st, sizeof(x));
#define QR(a, b, c, d)                                          \
    a += b; d ^= a; d = ROTL32(d, 16);                          \
    c += d; b ^= c; b = ROTL32(b, 12);                          \
    a += b; d ^= a; d = ROTL32(d, 8);                           \
    c += d; b ^= c; b = ROTL32(b, 7);
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]);
        QR(x[1], x[5], x[9], x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8], x[13]);
        QR(x[3], x[4], x[9], x[14]);
    }
#undef QR
    for (int i = 0; i < 16; i++) {
        uint32_t v = x[i] + st[i];
        out[i * 4] = (unsigned char)(v & 0xff);
        out[i * 4 + 1] = (unsigned char)((v >> 8) & 0xff);
        out[i * 4 + 2] = (unsigned char)((v >> 16) & 0xff);
        out[i * 4 + 3] = (unsigned char)((v >> 24) & 0xff);
    }
}

EXPORT int cn_chacha20_block(const void* key, const void* nonce, int counter, void* out) {
    chacha20_block_core((const unsigned char*)key, (const unsigned char*)nonce, (uint32_t)counter,
                        (unsigned char*)out);
    return 64;
}

EXPORT int cn_chacha20(const void* key, const void* nonce, int counter, const void* data, int n, void* out) {
    const unsigned char* k = (const unsigned char*)key;
    const unsigned char* nn = (const unsigned char*)nonce;
    const unsigned char* in = (const unsigned char*)data;
    unsigned char* o = (unsigned char*)out;
    uint32_t ctr = (uint32_t)counter;
    unsigned char block[64];
    int pos = 0;
    while (pos < n) {
        chacha20_block_core(k, nn, ctr++, block);
        int m = n - pos < 64 ? n - pos : 64;
        for (int i = 0; i < m; i++) o[pos + i] = in[pos + i] ^ block[i];
        pos += m;
    }
    return n;
}

static void poly1305_core(const unsigned char key[32], const unsigned char* msg, size_t len, unsigned char tag[16]) {
    /* 26-bit limb implementation (poly1305-donna style) */
    const uint32_t r0 = (uint32_t)((key[0] | ((uint32_t)key[1] << 8)) ) & 0x3ffffff;
    const uint32_t r1 = ((uint32_t)(key[3] | ((uint32_t)key[4] << 8) | ((uint32_t)key[5] << 16)) >> 2) & 0x3ffff03;
    const uint32_t r2 = ((uint32_t)(key[6] | ((uint32_t)key[7] << 8) | ((uint32_t)key[8] << 16)) >> 4) & 0x3ffc0ff;
    const uint32_t r3 = ((uint32_t)(key[9] | ((uint32_t)key[10] << 8) | ((uint32_t)key[11] << 16)) >> 6) & 0x3f03fff;
    const uint32_t r4 = ((uint32_t)(key[12] | ((uint32_t)key[13] << 8) | ((uint32_t)key[14] << 16)) >> 8) & 0x00fffff;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;
    const uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    size_t i = 0;
    while (i < len) {
        unsigned char block[16];
        memset(block, 0, sizeof(block));
        size_t m = len - i < 16 ? len - i : 16;
        memcpy(block, msg + i, m);
        unsigned char top = (m == 16) ? 1 : (unsigned char)(1 << (m * 8));
        /* careful: when m<16, we need to put the 0x01 byte right after the m bytes */
        uint32_t b0, b1, b2, b3, b4;
        if (m == 16) {
            b0 = (uint32_t)(block[0] | (block[1] << 8) | (block[2] << 16)) & 0x3ffffff;
            b1 = ((uint32_t)(block[3] | (block[4] << 8) | (block[5] << 16)) >> 2) & 0x3ffffff;
            b2 = ((uint32_t)(block[6] | (block[7] << 8) | (block[8] << 16)) >> 4) & 0x3ffffff;
            b3 = ((uint32_t)(block[9] | (block[10] << 8) | (block[11] << 16)) >> 6) & 0x3ffffff;
            b4 = ((uint32_t)(block[12] | (block[13] << 8) | (block[14] << 16) | ((uint32_t)block[15] << 24)) >> 8) | (1u << 24);
        } else {
            unsigned char tmp[17];
            memset(tmp, 0, sizeof(tmp));
            memcpy(tmp, msg + i, m);
            tmp[m] = 1;
            b0 = (uint32_t)(tmp[0] | (tmp[1] << 8) | (tmp[2] << 16)) & 0x3ffffff;
            b1 = ((uint32_t)(tmp[3] | (tmp[4] << 8) | (tmp[5] << 16)) >> 2) & 0x3ffffff;
            b2 = ((uint32_t)(tmp[6] | (tmp[7] << 8) | (tmp[8] << 16)) >> 4) & 0x3ffffff;
            b3 = ((uint32_t)(tmp[9] | (tmp[10] << 8) | (tmp[11] << 16)) >> 6) & 0x3ffffff;
            b4 = ((uint32_t)(tmp[12] | (tmp[13] << 8) | (tmp[14] << 16) | ((uint32_t)tmp[15] << 24)) >> 8);
        }
        (void)top;
        h0 += b0; h1 += b1; h2 += b2; h3 += b3; h4 += b4;
        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
        uint32_t c;
        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff;
        d1 += c; c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff;
        d2 += c; c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff;
        d3 += c; c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff;
        d4 += c; c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff;
        h1 += c;
        i += m;
    }
    uint32_t c;
    c = h1 >> 26; h1 &= 0x3ffffff;
    h2 += c; c = h2 >> 26; h2 &= 0x3ffffff;
    h3 += c; c = h3 >> 26; h3 &= 0x3ffffff;
    h4 += c; c = h4 >> 26; h4 &= 0x3ffffff;
    h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff;
    h1 += c;
    /* compute h + -p */
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    /* select h if h < p, or h + -p if h >= p */
    uint32_t mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0;
    h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3;
    h4 = (h4 & mask) | g4;
    /* h = h % (2^128) */
    h0 = (h0 | (h1 << 26)) & 0xffffffff;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffff;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffff;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffff;
    /* mac = (h + pad) % (2^128) */
    uint64_t f;
    f = (uint64_t)h0 + key[16]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + key[17] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + key[18] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + key[19] + (f >> 32); h3 = (uint32_t)f;
    tag[0] = (unsigned char)(h0 & 0xff); tag[1] = (unsigned char)((h0 >> 8) & 0xff);
    tag[2] = (unsigned char)((h0 >> 16) & 0xff); tag[3] = (unsigned char)((h0 >> 24) & 0xff);
    tag[4] = (unsigned char)(h1 & 0xff); tag[5] = (unsigned char)((h1 >> 8) & 0xff);
    tag[6] = (unsigned char)((h1 >> 16) & 0xff); tag[7] = (unsigned char)((h1 >> 24) & 0xff);
    tag[8] = (unsigned char)(h2 & 0xff); tag[9] = (unsigned char)((h2 >> 8) & 0xff);
    tag[10] = (unsigned char)((h2 >> 16) & 0xff); tag[11] = (unsigned char)((h2 >> 24) & 0xff);
    tag[12] = (unsigned char)(h3 & 0xff); tag[13] = (unsigned char)((h3 >> 8) & 0xff);
    tag[14] = (unsigned char)((h3 >> 16) & 0xff); tag[15] = (unsigned char)((h3 >> 24) & 0xff);
}

EXPORT int cn_poly1305(const void* key, const void* msg, int n, void* out) {
    poly1305_core((const unsigned char*)key, (const unsigned char*)msg, (size_t)(n < 0 ? 0 : n), (unsigned char*)out);
    return 16;
}

static void aead_tag(const unsigned char key[32], const unsigned char nonce[12],
                     const unsigned char* aad, int alen, const unsigned char* ct, int n,
                     unsigned char out[16]) {
    unsigned char block[64];
    chacha20_block_core(key, nonce, 0, block);
    /* poly1305 key = first 32 bytes of block0 */
    size_t total = (size_t)alen + (size_t)n + 32;
    unsigned char* buf = (unsigned char*)malloc(total);
    size_t p = 0;
    if (alen > 0 && aad) { memcpy(buf + p, aad, (size_t)alen); p += (size_t)alen; }
    while (p % 16 != 0) buf[p++] = 0;
    if (n > 0) { memcpy(buf + p, ct, (size_t)n); p += (size_t)n; }
    while (p % 16 != 0) buf[p++] = 0;
    uint64_t alen64 = (uint64_t)alen, n64 = (uint64_t)n;
    for (int i = 0; i < 8; i++) buf[p++] = (unsigned char)((alen64 >> (8 * i)) & 0xff);
    for (int i = 0; i < 8; i++) buf[p++] = (unsigned char)((n64 >> (8 * i)) & 0xff);
    poly1305_core(block, buf, p, out);
    free(buf);
}

EXPORT int cn_aead_seal(const void* key, const void* nonce, const void* aad, int alen,
                        const void* pt, int n, void* out) {
    cn_chacha20(key, nonce, 1, pt, n, out);
    unsigned char tag[16];
    aead_tag((const unsigned char*)key, (const unsigned char*)nonce, (const unsigned char*)aad, alen,
             (const unsigned char*)out, n, tag);
    memcpy((unsigned char*)out + n, tag, 16);
    return n + 16;
}

EXPORT int cn_aead_open(const void* key, const void* nonce, const void* aad, int alen,
                        const void* sealed, int n, void* out) {
    if (n < 16) return -1;
    int ctlen = n - 16;
    const unsigned char* ct = (const unsigned char*)sealed;
    const unsigned char* tag = ct + ctlen;
    unsigned char calc[16];
    aead_tag((const unsigned char*)key, (const unsigned char*)nonce, (const unsigned char*)aad, alen, ct, ctlen, calc);
    unsigned char diff = 0;
    for (int i = 0; i < 16; i++) diff |= (unsigned char)(calc[i] ^ tag[i]);
    if (diff) return -1;
    cn_chacha20(key, nonce, 1, ct, ctlen, out);
    return ctlen;
}

/* ---------------- TEA / XTEA / XXTEA ---------------- */
static uint32_t rd32le(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr32le(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xff); p[1] = (unsigned char)((v >> 8) & 0xff);
    p[2] = (unsigned char)((v >> 16) & 0xff); p[3] = (unsigned char)((v >> 24) & 0xff);
}

static void tea_block(int enc, const uint32_t k[4], uint32_t* v0, uint32_t* v1) {
    if (enc) {
        uint32_t sum = 0; const uint32_t delta = 0x9E3779B9;
        for (int i = 0; i < 32; i++) {
            sum += delta;
            *v0 += ((*v1 << 4) + k[0]) ^ (*v1 + sum) ^ ((*v1 >> 5) + k[1]);
            *v1 += ((*v0 << 4) + k[2]) ^ (*v0 + sum) ^ ((*v0 >> 5) + k[3]);
        }
    } else {
        uint32_t sum = 0xC6EF3720; const uint32_t delta = 0x9E3779B9;
        for (int i = 0; i < 32; i++) {
            *v1 -= ((*v0 << 4) + k[2]) ^ (*v0 + sum) ^ ((*v0 >> 5) + k[3]);
            *v0 -= ((*v1 << 4) + k[0]) ^ (*v1 + sum) ^ ((*v1 >> 5) + k[1]);
            sum -= delta;
        }
    }
}

EXPORT int cn_tea_block(int enc, const void* key, const void* in8, void* out) {
    const unsigned char* kp = (const unsigned char*)key;
    uint32_t k[4] = { rd32le(kp), rd32le(kp + 4), rd32le(kp + 8), rd32le(kp + 12) };
    uint32_t v0 = rd32le((const unsigned char*)in8), v1 = rd32le((const unsigned char*)in8 + 4);
    tea_block(enc, k, &v0, &v1);
    wr32le((unsigned char*)out, v0); wr32le((unsigned char*)out + 4, v1);
    return 8;
}

EXPORT int cn_tea_encrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int blocks = (n + 7) / 8; if (blocks == 0) blocks = 1;
    const unsigned char* d = (const unsigned char*)data;
    unsigned char* o = (unsigned char*)out;
    for (int i = 0; i < blocks; i++) {
        unsigned char tmp[8] = {0};
        int m = n - i * 8; if (m > 8) m = 8; if (m > 0) memcpy(tmp, d + i * 8, (size_t)m);
        cn_tea_block(1, key, tmp, o + i * 8);
    }
    return blocks * 8;
}
EXPORT int cn_tea_decrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int blocks = (n + 7) / 8;
    const unsigned char* d = (const unsigned char*)data;
    unsigned char* o = (unsigned char*)out;
    for (int i = 0; i < blocks; i++) {
        unsigned char tmp[8] = {0};
        int m = n - i * 8; if (m > 8) m = 8; if (m > 0) memcpy(tmp, d + i * 8, (size_t)m);
        cn_tea_block(0, key, tmp, o + i * 8);
    }
    return blocks * 8;
}

static void xtea_block(int enc, const uint32_t k[4], uint32_t* v0, uint32_t* v1) {
    const uint32_t delta = 0x9E3779B9;
    if (enc) {
        uint32_t sum = 0;
        for (int i = 0; i < 32; i++) {
            *v0 += (((*v1 << 4) ^ (*v1 >> 5)) + *v1) ^ (sum + k[sum & 3]);
            sum += delta;
            *v1 += (((*v0 << 4) ^ (*v0 >> 5)) + *v0) ^ (sum + k[(sum >> 11) & 3]);
        }
    } else {
        uint32_t sum = 0xC6EF3720;
        for (int i = 0; i < 32; i++) {
            *v1 -= (((*v0 << 4) ^ (*v0 >> 5)) + *v0) ^ (sum + k[(sum >> 11) & 3]);
            sum -= delta;
            *v0 -= (((*v1 << 4) ^ (*v1 >> 5)) + *v1) ^ (sum + k[sum & 3]);
        }
    }
}

EXPORT int cn_xtea_block(int enc, const void* key, const void* in8, void* out) {
    const unsigned char* kp = (const unsigned char*)key;
    uint32_t k[4] = { rd32le(kp), rd32le(kp + 4), rd32le(kp + 8), rd32le(kp + 12) };
    uint32_t v0 = rd32le((const unsigned char*)in8), v1 = rd32le((const unsigned char*)in8 + 4);
    xtea_block(enc, k, &v0, &v1);
    wr32le((unsigned char*)out, v0); wr32le((unsigned char*)out + 4, v1);
    return 8;
}

EXPORT int cn_xtea_encrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int blocks = (n + 7) / 8; if (blocks == 0) blocks = 1;
    for (int i = 0; i < blocks; i++) {
        unsigned char tmp[8] = {0};
        int m = n - i * 8; if (m > 8) m = 8; if (m > 0) memcpy(tmp, (const unsigned char*)data + i * 8, (size_t)m);
        cn_xtea_block(1, key, tmp, (unsigned char*)out + i * 8);
    }
    return blocks * 8;
}
EXPORT int cn_xtea_decrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int blocks = (n + 7) / 8;
    for (int i = 0; i < blocks; i++) {
        unsigned char tmp[8] = {0};
        int m = n - i * 8; if (m > 8) m = 8; if (m > 0) memcpy(tmp, (const unsigned char*)data + i * 8, (size_t)m);
        cn_xtea_block(0, key, tmp, (unsigned char*)out + i * 8);
    }
    return blocks * 8;
}

static uint32_t mx(uint32_t sum, uint32_t y, uint32_t z, int p, int e, const uint32_t* k) {
    return (((z >> 5) ^ (y << 2)) + ((y >> 3) ^ (z << 4))) ^ ((sum ^ y) + (k[(p & 3) ^ e] ^ z));
}

static void xxtea_crypt(uint32_t* v, int n, const uint32_t k[4], int enc) {
    const uint32_t delta = 0x9E3779B9;
    if (n <= 1) return;
    uint32_t z, y = v[0], sum, e;
    int p, q = 6 + 52 / n;
    if (enc) {
        sum = 0;
        while (q-- > 0) {
            sum += delta;
            e = (sum >> 2) & 3;
            for (p = 0; p < n - 1; p++) {
                z = v[p + 1];
                y = v[p] += mx(sum, y, z, p, e, k);
            }
            z = v[0];
            y = v[n - 1] += mx(sum, y, z, n - 1, e, k);
        }
    } else {
        sum = delta * (uint32_t)q;
        while (sum != 0) {
            e = (sum >> 2) & 3;
            for (p = n - 1; p > 0; p--) {
                z = v[p - 1];
                y = v[p] -= mx(sum, y, z, p, e, k);
            }
            z = v[n - 1];
            y = v[0] -= mx(sum, y, z, 0, e, k);
            sum -= delta;
        }
    }
}

EXPORT int cn_xxtea_encrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int words = (n + 3) / 4;
    unsigned char* o = (unsigned char*)out;
    uint32_t* v = (uint32_t*)malloc((size_t)(words > 0 ? words : 1) * 4);
    if (!v) return -1;
    memset(v, 0, (size_t)(words > 0 ? words : 1) * 4);
    if (n > 0) memcpy(v, data, (size_t)n);
    const unsigned char* kp = (const unsigned char*)key;
    uint32_t k[4] = { rd32le(kp), rd32le(kp + 4), rd32le(kp + 8), rd32le(kp + 12) };
    xxtea_crypt(v, words, k, 1);
    for (int i = 0; i < words; i++) wr32le(o + i * 4, v[i]);
    free(v);
    return words * 4;
}
EXPORT int cn_xxtea_decrypt(const void* key, const void* data, int n, void* out) {
    if (n < 0) return -1;
    int words = (n + 3) / 4;
    const unsigned char* d = (const unsigned char*)data;
    uint32_t* v = (uint32_t*)malloc((size_t)(words > 0 ? words : 1) * 4);
    if (!v) return -1;
    memset(v, 0, (size_t)(words > 0 ? words : 1) * 4);
    for (int i = 0; i < words; i++) {
        unsigned char tmp[4] = {0};
        int m = n - i * 4; if (m > 4) m = 4; if (m > 0) memcpy(tmp, d + i * 4, (size_t)m);
        v[i] = rd32le(tmp);
    }
    const unsigned char* kp = (const unsigned char*)key;
    uint32_t k[4] = { rd32le(kp), rd32le(kp + 4), rd32le(kp + 8), rd32le(kp + 12) };
    xxtea_crypt(v, words, k, 0);
    for (int i = 0; i < words; i++) wr32le((unsigned char*)out + i * 4, v[i]);
    free(v);
    return words * 4;
}

/* ---------------- RC4 ---------------- */
EXPORT int cn_rc4(const void* key, int klen, const void* data, int n, void* out) {
    if (klen <= 0 || n < 0) return -1;
    unsigned char S[256];
    for (int i = 0; i < 256; i++) S[i] = (unsigned char)i;
    int j = 0;
    const unsigned char* k = (const unsigned char*)key;
    for (int i = 0; i < 256; i++) {
        j = (j + S[i] + k[i % klen]) & 255;
        unsigned char t = S[i]; S[i] = S[j]; S[j] = t;
    }
    int i = 0; j = 0;
    const unsigned char* d = (const unsigned char*)data;
    unsigned char* o = (unsigned char*)out;
    for (int x = 0; x < n; x++) {
        i = (i + 1) & 255;
        j = (j + S[i]) & 255;
        unsigned char t = S[i]; S[i] = S[j]; S[j] = t;
        o[x] = d[x] ^ S[(S[i] + S[j]) & 255];
    }
    return n;
}

/* ---------------- Vigenere ---------------- */
EXPORT int cn_vigenere(const void* key, int klen, const void* text, int n, void* out, int dir) {
    if (klen <= 0 || n < 0) return -1;
    const unsigned char* k = (const unsigned char*)key;
    const unsigned char* t = (const unsigned char*)text;
    unsigned char* o = (unsigned char*)out;
    for (int i = 0; i < n; i++) {
        int shift = k[i % klen] % 26;
        unsigned char ch = t[i];
        if (ch >= 'a' && ch <= 'z') {
            int v = ch - 'a';
            v = dir ? (v + 26 - shift) % 26 : (v + shift) % 26;
            o[i] = (unsigned char)('a' + v);
        } else if (ch >= 'A' && ch <= 'Z') {
            int v = ch - 'A';
            v = dir ? (v + 26 - shift) % 26 : (v + shift) % 26;
            o[i] = (unsigned char)('A' + v);
        } else {
            o[i] = ch;
        }
    }
    return n;
}

/* ---------------- RC5 / Speck (best-effort; unused by LenoMusic) ---------------- */
EXPORT int cn_rc5_encrypt(const void* key, const void* data, int n, void* out) { (void)key;(void)data;(void)n;(void)out; return -1; }
EXPORT int cn_rc5_decrypt(const void* key, const void* data, int n, void* out) { (void)key;(void)data;(void)n;(void)out; return -1; }
EXPORT int cn_rc5_block(int enc, const void* key, const void* in8, void* out) { (void)enc;(void)key;(void)in8;(void)out; return -1; }
EXPORT int cn_rc5_schedule(const void* key, void* out) { (void)key;(void)out; return -1; }
EXPORT int cn_speck_encrypt(const void* key, const void* data, int n, void* out) { (void)key;(void)data;(void)n;(void)out; return -1; }
EXPORT int cn_speck_decrypt(const void* key, const void* data, int n, void* out) { (void)key;(void)data;(void)n;(void)out; return -1; }
EXPORT int cn_speck_schedule(const void* key, void* out) { (void)key;(void)out; return -1; }
EXPORT int cn_speck_block(int enc, const void* rk, const void* in8, void* out) { (void)enc;(void)rk;(void)in8;(void)out; return -1; }
