#ifndef LUME_COMPAT_CHACHA20POLY1305_H
#define LUME_COMPAT_CHACHA20POLY1305_H

#include <stddef.h>
#include <stdint.h>

#define CHACHA20POLY1305_KEYLEN   32
#define CHACHA20POLY1305_NONCELEN 12
#define CHACHA20POLY1305_TAGLEN   16

/* ChaCha20 stream cipher (RFC 8439 §2.4). out may alias in; len is arbitrary.
 * counter is the 32-bit block counter (AEAD uses 1 for the data stream). */
void chacha20_xor(uint8_t *out, const uint8_t *in, size_t len,
                  const uint8_t key[32], const uint8_t nonce[12],
                  uint32_t counter);

/* ChaCha20-Poly1305 AEAD seal (RFC 8439 §2.8). Writes plen bytes to ct and a
 * 16-byte tag. Returns 0 on success. */
int chacha20poly1305_seal(const uint8_t key[32], const uint8_t nonce[12],
                          const uint8_t *aad, size_t aadlen,
                          const uint8_t *plain, size_t plen,
                          uint8_t *ct, uint8_t tag[16]);

/* ChaCha20-Poly1305 AEAD open (RFC 8439 §2.8). Verifies the tag (constant-time)
 * before decrypting; on a bad tag returns -1 and leaves *plain untouched. */
int chacha20poly1305_open(const uint8_t key[32], const uint8_t nonce[12],
                          const uint8_t *aad, size_t aadlen,
                          const uint8_t *ct, size_t ctlen,
                          const uint8_t tag[16], uint8_t *plain);

#endif /* LUME_COMPAT_CHACHA20POLY1305_H */
