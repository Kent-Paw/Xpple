// SPDX-License-Identifier: GPL-3.0-or-later

// The few primitives the kernel needs and a static binary cannot take from a library:
// SHA-256, and for the FileVault keys (kernel/sepfv.cpp) SHA-512, PBKDF2 and HMAC; HKDF and
// AES-256-GCM are kept for a credential manager.
#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::crypto {

void sha256(const uint8_t* data, size_t len, uint8_t out[32]);
void sha512(const uint8_t* data, size_t len, uint8_t out[64]);

// HMAC (RFC 2104) with SHA-256.
void hmac_sha256(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len, uint8_t out[32]);

// PBKDF2 (RFC 8018) with HMAC-SHA-512.
void pbkdf2_sha512(const uint8_t* pw, size_t pw_len, const uint8_t* salt, size_t salt_len,
                   uint32_t iterations, uint8_t* out, size_t out_len);

// HKDF (RFC 5869) with HMAC-SHA-256; out_len at most 255 * 32.
void hkdf_sha256(const uint8_t* ikm, size_t ikm_len, const uint8_t* salt, size_t salt_len,
                 const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len);

// AES-256-GCM (NIST SP 800-38D) without additional data: decrypts ct into pt (len bytes)
// when the 16-byte tag matches, else returns false and leaves pt zeroed.
bool aes256_gcm_decrypt(const uint8_t key[32], const uint8_t* iv, size_t iv_len,
                        const uint8_t* ct, size_t len, const uint8_t tag[16], uint8_t* pt);

// Compares without an early exit.
bool equal(const uint8_t* a, const uint8_t* b, size_t len);

}  // namespace idroid::crypto
