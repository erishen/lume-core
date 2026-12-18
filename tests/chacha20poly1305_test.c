/* tests/chacha20poly1305_test.c — RFC 8439 §2.8.2 向量 + 篡改/错钥/随机性.
 *
 * 独立编译运行（不经主构建）：见 Makefile chacha20poly1305-gate。钉死 RFC
 * 8439 §2.8.2 AEAD 向量（key 0x80..0x9f, nonce 07:00:00:00:40:41:42:43:44:45:46:47,
 * aad 50:51:52:53:c0..c7, plaintext = 114 字节 "Ladies and Gentlemen...")。
 * 期望 ct/tag 用 Python cryptography（vetted 实现, ChaCha20Poly1305）生成,
 * 与 RFC 文本一致（tag = 1a:e1:0b:59:4f:09:e2:6a:7e:90:2e:cb:d0:60:06:91）。
 */
#include <stdio.h>
#include <string.h>

#include "chacha20poly1305.h"

static int failures = 0;

static int hex(const char *s, uint8_t *out, size_t max) {
    size_t n = strlen(s) / 2;
    if (n > max) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
    return (int)n;
}

static void check(int cond, const char *name) {
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    if (!cond) failures++;
}

int main(void) {
    uint8_t key[32], nonce[12], aad[12];
    hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key, 32);
    hex("070000004041424344454647", nonce, 12);
    hex("50515253c0c1c2c3c4c5c6c7", aad, 12);

    const char *ptext = "Ladies and Gentlemen of the class of '99: If I could "
                        "offer you only one tip for the future, sunscreen would be it.";
    size_t plen = strlen(ptext);            /* 114 */
    uint8_t pt[128];
    memcpy(pt, ptext, plen);

    uint8_t ect[128], etag[16];
    hex("d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
        "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b369"
        "2ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc3f"
        "f4def08e4b7a9de576d26586cec64b6116", ect, 128);
    hex("1ae10b594f09e26a7e902ecbd0600691", etag, 16);

    uint8_t ct[128], tag[16], rt[128];
    chacha20poly1305_seal(key, nonce, aad, sizeof aad, pt, plen, ct, tag);
    check(memcmp(ct, ect, plen) == 0, "RFC 8439 §2.8.2 ciphertext");
    check(memcmp(tag, etag, 16) == 0, "RFC 8439 §2.8.2 tag");
    check(chacha20poly1305_open(key, nonce, aad, sizeof aad, ect, plen, etag, rt) == 0
          && memcmp(rt, pt, plen) == 0, "AEAD open round-trip");
    check(chacha20poly1305_open(key, nonce, aad, sizeof aad, ct, plen, tag, rt) == 0
          && memcmp(rt, pt, plen) == 0, "AEAD open self round-trip");

    /* 篡改一位 → 拒 */
    uint8_t bad[128];
    memcpy(bad, ct, plen); bad[0] ^= 1;
    check(chacha20poly1305_open(key, nonce, aad, sizeof aad, bad, plen, tag, rt) == -1,
          "tampered ciphertext rejected");
    uint8_t btag[16]; memcpy(btag, tag, 16); btag[0] ^= 1;
    check(chacha20poly1305_open(key, nonce, aad, sizeof aad, ct, plen, btag, rt) == -1,
          "tampered tag rejected");

    /* 错钥 / 错 AAD → 拒 */
    uint8_t wk[32]; memcpy(wk, key, 32); wk[0] ^= 1;
    check(chacha20poly1305_open(wk, nonce, aad, sizeof aad, ct, plen, tag, rt) == -1,
          "wrong key rejected");
    uint8_t baad[12]; memcpy(baad, aad, 12); baad[0] ^= 1;
    check(chacha20poly1305_open(key, nonce, baad, sizeof baad, ct, plen, tag, rt) == -1,
          "wrong aad rejected");

    /* 同明文 + 新 nonce → 不同 ct/tag（nonce 不复用） */
    uint8_t n2[12]; memcpy(n2, nonce, 12); n2[0] ^= 1;
    uint8_t ct2[128], tag2[16];
    chacha20poly1305_seal(key, n2, aad, sizeof aad, pt, plen, ct2, tag2);
    check(memcmp(ct2, ct, plen) != 0 && memcmp(tag2, tag, 16) != 0,
          "fresh nonce → distinct ct/tag");

    /* 空明文 / 空 AAD 边界（AEAD 空输入必须可开） */
    uint8_t zct[1], ztag[16], zrt[1];
    chacha20poly1305_seal(key, nonce, NULL, 0, NULL, 0, zct, ztag);
    check(chacha20poly1305_open(key, nonce, NULL, 0, zct, 0, ztag, zrt) == 0,
          "empty plaintext/AAD round-trip");

    if (failures) { printf("FAIL chacha20poly1305 (%d)\n", failures); return 1; }
    printf("ok   chacha20poly1305 RFC 8439 vectors + tamper + nonce\n");
    return 0;
}
