// SPDX-License-Identifier: GPL-3.0-or-later

// Straight from the standards (FIPS 180-4, FIPS 197, NIST SP 800-38D, RFC 2104, 5869,
// 8018), written for clarity over speed: the kernel hashes a code directory now and then
// and checks a password when one is typed.
#include "crypto.h"

#include <cstring>
#include <vector>

namespace idroid::crypto {
namespace {

uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64 - n)); }

// Merkle–Damgård padding shared by both hashes: blocks of B bytes, the length in the
// last L bytes (big-endian bits; only the low 64 are ever non-zero here).
template <size_t B, size_t L, typename F>
void md_pad(const uint8_t* data, size_t len, F compress) {
  size_t off = 0;
  for (; off + B <= len; off += B) compress(data + off);
  uint8_t tail[2 * B] = {};
  const size_t rem = len - off;
  if (rem) memcpy(tail, data + off, rem);
  tail[rem] = 0x80;
  const size_t total = rem < B - L ? B : 2 * B;
  const uint64_t bits = static_cast<uint64_t>(len) * 8;
  for (int i = 0; i < 8; ++i) tail[total - 1 - i] = static_cast<uint8_t>(bits >> (i * 8));
  compress(tail);
  if (total == 2 * B) compress(tail + B);
}

}  // namespace

void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
  static constexpr uint32_t kK[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
  };
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  md_pad<64, 8>(data, len, [&](const uint8_t* blk) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
      w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) |
             (uint32_t(blk[i * 4 + 2]) << 8) | blk[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t t1 = hh + (rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
      const uint32_t t2 = (rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  });
  for (int i = 0; i < 32; ++i) out[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
}

void sha512(const uint8_t* data, size_t len, uint8_t out[64]) {
  static constexpr uint64_t kK[80] = {
      0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc, 0x3956c25bf348b538,
      0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118, 0xd807aa98a3030242, 0x12835b0145706fbe,
      0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2, 0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235,
      0xc19bf174cf692694, 0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
      0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5, 0x983e5152ee66dfab,
      0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4, 0xc6e00bf33da88fc2, 0xd5a79147930aa725,
      0x06ca6351e003826f, 0x142929670a0e6e70, 0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed,
      0x53380d139d95b3df, 0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
      0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30, 0xd192e819d6ef5218,
      0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8, 0x19a4c116b8d2d0c8, 0x1e376c085141ab53,
      0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8, 0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373,
      0x682e6ff3d6b2b8a3, 0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
      0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b, 0xca273eceea26619c,
      0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178, 0x06f067aa72176fba, 0x0a637dc5a2c898a6,
      0x113f9804bef90dae, 0x1b710b35131c471b, 0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc,
      0x431d67c49c100d4c, 0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817,
  };
  uint64_t h[8] = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
                   0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
  md_pad<128, 16>(data, len, [&](const uint8_t* blk) {
    uint64_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = 0;
      for (int j = 0; j < 8; ++j) w[i] = (w[i] << 8) | blk[i * 8 + j];
    }
    for (int i = 16; i < 80; ++i) {
      const uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
      const uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; ++i) {
      const uint64_t t1 = hh + (rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
      const uint64_t t2 = (rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
      hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  });
  for (int i = 0; i < 64; ++i) out[i] = static_cast<uint8_t>(h[i / 8] >> (56 - 8 * (i % 8)));
}

namespace {

// HMAC (RFC 2104) over a hash with block size B and digest size D, one-shot: the
// messages here are a few blocks long.
template <size_t B, size_t D, void (*H)(const uint8_t*, size_t, uint8_t*)>
void hmac(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len, uint8_t out[D]) {
  uint8_t k[B] = {};
  if (key_len > B) H(key, key_len, k); else if (key_len) memcpy(k, key, key_len);
  std::vector<uint8_t> buf(B + (msg_len > D ? msg_len : D));
  for (size_t i = 0; i < B; ++i) buf[i] = k[i] ^ 0x36;
  if (msg_len) memcpy(buf.data() + B, msg, msg_len);
  uint8_t inner[D];
  H(buf.data(), B + msg_len, inner);
  for (size_t i = 0; i < B; ++i) buf[i] = k[i] ^ 0x5c;
  memcpy(buf.data() + B, inner, D);
  H(buf.data(), B + D, out);
  memset(k, 0, sizeof k);
  memset(buf.data(), 0, buf.size());
}

}  // namespace

void hmac_sha256(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len, uint8_t out[32]) {
  hmac<64, 32, sha256>(key, key_len, msg, msg_len, out);
}

void pbkdf2_sha512(const uint8_t* pw, size_t pw_len, const uint8_t* salt, size_t salt_len,
                   uint32_t iterations, uint8_t* out, size_t out_len) {
  std::vector<uint8_t> s(salt_len + 4);
  if (salt_len) memcpy(s.data(), salt, salt_len);
  for (uint32_t block = 1; out_len; ++block) {
    s[salt_len] = static_cast<uint8_t>(block >> 24);
    s[salt_len + 1] = static_cast<uint8_t>(block >> 16);
    s[salt_len + 2] = static_cast<uint8_t>(block >> 8);
    s[salt_len + 3] = static_cast<uint8_t>(block);
    uint8_t u[64], t[64];
    hmac<128, 64, sha512>(pw, pw_len, s.data(), s.size(), u);
    memcpy(t, u, 64);
    for (uint32_t i = 1; i < iterations; ++i) {
      hmac<128, 64, sha512>(pw, pw_len, u, 64, u);
      for (int j = 0; j < 64; ++j) t[j] ^= u[j];
    }
    const size_t n = out_len < 64 ? out_len : 64;
    memcpy(out, t, n);
    out += n;
    out_len -= n;
  }
}

void hkdf_sha256(const uint8_t* ikm, size_t ikm_len, const uint8_t* salt, size_t salt_len,
                 const uint8_t* info, size_t info_len, uint8_t* out, size_t out_len) {
  uint8_t prk[32];
  hmac<64, 32, sha256>(salt, salt_len, ikm, ikm_len, prk);
  std::vector<uint8_t> m(32 + info_len + 1);
  uint8_t t[32];
  size_t t_len = 0;
  for (uint8_t i = 1; out_len; ++i) {
    memcpy(m.data(), t, t_len);
    if (info_len) memcpy(m.data() + t_len, info, info_len);
    m[t_len + info_len] = i;
    hmac<64, 32, sha256>(prk, 32, m.data(), t_len + info_len + 1, t);
    t_len = 32;
    const size_t n = out_len < 32 ? out_len : 32;
    memcpy(out, t, n);
    out += n;
    out_len -= n;
  }
  memset(prk, 0, sizeof prk);
}

namespace {

constexpr uint8_t kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

uint8_t xtime(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x >> 7) * 0x1b)); }

void aes256_expand(const uint8_t key[32], uint8_t rk[240]) {
  memcpy(rk, key, 32);
  uint8_t rcon = 1;
  for (int i = 8; i < 60; ++i) {
    uint8_t t[4];
    memcpy(t, rk + (i - 1) * 4, 4);
    if (i % 8 == 0) {
      const uint8_t f = t[0];
      t[0] = kSbox[t[1]] ^ rcon; t[1] = kSbox[t[2]]; t[2] = kSbox[t[3]]; t[3] = kSbox[f];
      rcon = xtime(rcon);
    } else if (i % 8 == 4) {
      for (auto& b : t) b = kSbox[b];
    }
    for (int j = 0; j < 4; ++j) rk[i * 4 + j] = rk[(i - 8) * 4 + j] ^ t[j];
  }
}

void aes256_encrypt_block(const uint8_t rk[240], const uint8_t in[16], uint8_t out[16]) {
  uint8_t s[16];
  for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[i];
  for (int round = 1; round <= 14; ++round) {
    uint8_t t[16];
    // SubBytes and ShiftRows: row r of column c comes from column c + r.
    for (int c = 0; c < 4; ++c)
      for (int r = 0; r < 4; ++r) t[c * 4 + r] = kSbox[s[((c + r) % 4) * 4 + r]];
    if (round != 14) {
      for (int c = 0; c < 4; ++c) {  // MixColumns
        uint8_t* col = t + c * 4;
        const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3], all = a0 ^ a1 ^ a2 ^ a3;
        col[0] ^= all ^ xtime(a0 ^ a1);
        col[1] ^= all ^ xtime(a1 ^ a2);
        col[2] ^= all ^ xtime(a2 ^ a3);
        col[3] ^= all ^ xtime(a3 ^ a0);
      }
    }
    for (int i = 0; i < 16; ++i) s[i] = t[i] ^ rk[round * 16 + i];
  }
  memcpy(out, s, 16);
}

// GF(2^128) multiply in GCM's bit order (SP 800-38D, algorithm 1).
void gf_mult(const uint8_t x[16], const uint8_t y[16], uint8_t out[16]) {
  uint8_t z[16] = {}, v[16];
  memcpy(v, y, 16);
  for (int i = 0; i < 128; ++i) {
    if (x[i / 8] & (0x80 >> (i % 8)))
      for (int j = 0; j < 16; ++j) z[j] ^= v[j];
    const bool lsb = v[15] & 1;
    for (int j = 15; j > 0; --j) v[j] = static_cast<uint8_t>((v[j] >> 1) | (v[j - 1] << 7));
    v[0] >>= 1;
    if (lsb) v[0] ^= 0xe1;
  }
  memcpy(out, z, 16);
}

// GHASH over data zero-padded to whole blocks, folded into y.
void ghash(const uint8_t h[16], const uint8_t* data, size_t len, uint8_t y[16]) {
  for (size_t off = 0; off < len; off += 16) {
    const size_t n = len - off < 16 ? len - off : 16;
    for (size_t j = 0; j < n; ++j) y[j] ^= data[off + j];
    gf_mult(y, h, y);
  }
}

void ghash_lengths(const uint8_t h[16], uint64_t a_bits, uint64_t c_bits, uint8_t y[16]) {
  uint8_t l[16];
  for (int i = 0; i < 8; ++i) {
    l[i] = static_cast<uint8_t>(a_bits >> (56 - 8 * i));
    l[8 + i] = static_cast<uint8_t>(c_bits >> (56 - 8 * i));
  }
  ghash(h, l, 16, y);
}

}  // namespace

bool equal(const uint8_t* a, const uint8_t* b, size_t len) {
  uint8_t d = 0;
  for (size_t i = 0; i < len; ++i) d |= a[i] ^ b[i];
  return d == 0;
}

bool aes256_gcm_decrypt(const uint8_t key[32], const uint8_t* iv, size_t iv_len,
                        const uint8_t* ct, size_t len, const uint8_t tag[16], uint8_t* pt) {
  uint8_t rk[240], h[16] = {}, j0[16] = {};
  aes256_expand(key, rk);
  aes256_encrypt_block(rk, h, h);
  if (iv_len == 12) {
    memcpy(j0, iv, 12);
    j0[15] = 1;
  } else {
    ghash(h, iv, iv_len, j0);
    ghash_lengths(h, 0, static_cast<uint64_t>(iv_len) * 8, j0);
  }
  uint8_t s[16] = {}, want[16];
  ghash(h, ct, len, s);
  ghash_lengths(h, 0, static_cast<uint64_t>(len) * 8, s);
  aes256_encrypt_block(rk, j0, want);
  for (int i = 0; i < 16; ++i) want[i] ^= s[i];
  const bool ok = equal(want, tag, 16);
  memset(pt, 0, len);
  if (ok) {
    uint8_t ctr[16], ks[16];
    memcpy(ctr, j0, 16);
    for (size_t off = 0; off < len; off += 16) {
      for (int i = 15; i >= 12 && ++ctr[i] == 0; --i) {}  // inc32
      aes256_encrypt_block(rk, ctr, ks);
      for (size_t j = 0; j < 16 && off + j < len; ++j) pt[off + j] = ct[off + j] ^ ks[j];
    }
  }
  memset(rk, 0, sizeof rk);
  return ok;
}

}  // namespace idroid::crypto
