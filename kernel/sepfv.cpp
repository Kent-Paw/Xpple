// SPDX-License-Identifier: GPL-3.0-or-later

// FileVault keys of the Secure Enclave and APFS unlock records (kernel/sepfv.h).
//
// What the libraries send (integers little-endian). AppleKeyStore's requests are a DER
// SEQUENCE of OCTET STRINGs, the first the call's parameters, written last to first; its
// answers a SEQUENCE of an OCTET STRING (a blob), or for a blob's state a dictionary: a SET of
// SEQUENCEs { UTF8String key, value }, the keys "kt" type, "kid" and "id" (16 bytes each),
// "f" flags (bit 4 an owner's, bit 27 a token not yet bound), "kv" version, "sr" (8 bytes),
// and INTEGERs "sfa"/"sfao" failed attempts, "mua", "sb"/"sbo" backoff, "cap", "refc", "vgsg".
//   76 new verifier: scalars (0, address, length); { params, password, user UUID }.
//   84 an operation: scalars (operation, 0, address, length). 0x11 asks whether the
//      volume has owners: 0, or 0xe00002f0 none yet, or 0xe00002e6 a machine without
//      ownership. 3 binds an access token to a verifier, 0xb deletes a verifier.
//   78 a blob's size: scalar 1 access token or 2 verifier -> scalar.
//   74 new access token: { params, ..., user UUID }, bound when a verifier and its
//      password come with it.
//   75 verify: scalars (address, length, options: 2 the console's); { params, password,
//      verifier, access token, ACM data } -> SEQUENCE { OCTET STRING the volume key,
//      OCTET STRING u32 }. The console sends no password when it only asks.
//   77 rewrap: { params, password, verifier, user UUID, new password } -> a verifier.
//   85 a blob's state: { params, blob } -> the dictionary.
// APFS's are the container's user client structs, the volume's index first:
//   13 get: { u32 volume, UUID at 4, u16 type at 20 } -> { u64 length, the record }.
//   14 list: { u32 volume, u32 room } -> { u64 count, the UUIDs }.
//   16 add: { u32 volume, u32 operation, UUID at 8, address at 24, u64 length at 32, ... };
//      operations 1 (set), 2 (FileVault's first) and 3 make a record of type 3, an unlock
//      record; 4 and 5 one of type 4, a hint.
//   17 remove: as 13; a null UUID removes them all.
//   19 the VEK's state: { u32 volume } -> { u8 encrypted, u8 protected by users }.
//   55 count: { u32 volume } -> u64.
//
// Our blobs: "IDFV", u8 kind (1 verifier, 2 access token), u32 flags (an access token:
// bit 27 not yet bound to a user), the user's UUID, and a verifier's 16-byte salt and the
// 32 bytes PBKDF2-HMAC-SHA-512 makes of the password and salt (kIterations); then an
// HMAC-SHA-256 under the device's secret, so the guest can neither make nor alter one.
// ponytail: the secret is a file beside the root, the SEP's fuse in a real one; anyone
// with the app's files holds it. Each unlock record is a file, sep/records/V/T-UUID.
#include "sepfv.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <mutex>

#include "crypto.h"
#include "log.h"
#include "path.h"
#include "vm.h"

namespace idroid::sepfv {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kBadArgument = static_cast<int32_t>(0xe00002c2);
constexpr int32_t kUnsupported = static_cast<int32_t>(0xe00002c7);
constexpr int32_t kNoSpace = static_cast<int32_t>(0xe00002db);
constexpr int32_t kNotPermitted = static_cast<int32_t>(0xe00002e2);
constexpr int32_t kNoOwnership = static_cast<int32_t>(0xe00002e6);
// The APFS container answers a POSIX error as 0xc000 | errno.
constexpr int32_t kNoRecord = 0xc000 | 2;  // ENOENT

constexpr uint8_t kVerifier = 1, kAccessToken = 2;
constexpr uint32_t kUnbound = 1u << 27;
constexpr uint32_t kIterations = 20000;
constexpr size_t kHead = 4 + 1 + 4 + 16;          // magic, kind, flags, UUID
constexpr size_t kVerifierSize = kHead + 16 + 32 + 32;
constexpr size_t kTokenSize = kHead + 32;

// ponytail: one lock a process; the handlers run in the caller's, and only opendirectoryd
// and its helpers call, one at a time. A lock in the shared arena if that changes.
std::mutex g_mu;

std::string dir() {
  std::string root = path::root();
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root.substr(0, root.rfind('/')) + "/sep";
}

bool read_file(const std::string& p, std::vector<uint8_t>* out) {
  const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  out->assign(4096, 0);
  size_t n = 0;
  ssize_t r;
  while (n < out->size() && (r = ::read(fd, out->data() + n, out->size() - n)) > 0) n += r;
  ::close(fd);
  out->resize(n);
  return true;
}

bool write_file(const std::string& p, const uint8_t* d, size_t n) {
  const std::string tmp = p + ".new";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  const bool ok = ::write(fd, d, n) == static_cast<ssize_t>(n) && ::fsync(fd) == 0;
  ::close(fd);
  return ok && ::rename(tmp.c_str(), p.c_str()) == 0;
}

// The device's secret, made at its first use.
bool secret(uint8_t key[32]) {
  const std::string d = dir();
  ::mkdir(d.c_str(), 0700);
  std::vector<uint8_t> s;
  if (read_file(d + "/secret", &s) && s.size() == 32) {
    memcpy(key, s.data(), 32);
    return true;
  }
  arc4random_buf(key, 32);
  return write_file(d + "/secret", key, 32);
}

void seal(std::vector<uint8_t>* blob) {
  uint8_t key[32], mac[32];
  if (!secret(key)) return;
  crypto::hmac_sha256(key, 32, blob->data(), blob->size(), mac);
  memset(key, 0, sizeof key);
  blob->insert(blob->end(), mac, mac + 32);
}

// A blob of ours, untouched: its kind, else 0.
uint8_t open_blob(const std::string& b) {
  const size_t n = b.size();
  if (n < kHead + 32 || memcmp(b.data(), "IDFV", 4)) return 0;
  const uint8_t kind = static_cast<uint8_t>(b[4]);
  if (n != (kind == kVerifier ? kVerifierSize : kind == kAccessToken ? kTokenSize : 0)) return 0;
  uint8_t key[32], mac[32];
  if (!secret(key)) return 0;
  crypto::hmac_sha256(key, 32, reinterpret_cast<const uint8_t*>(b.data()), n - 32, mac);
  memset(key, 0, sizeof key);
  return crypto::equal(mac, reinterpret_cast<const uint8_t*>(b.data()) + n - 32, 32) ? kind : 0;
}

uint32_t flags_of(const std::string& b) { uint32_t f; memcpy(&f, b.data() + 5, 4); return f; }

std::vector<uint8_t> new_blob(uint8_t kind, uint32_t flags, const uint8_t uuid[16]) {
  std::vector<uint8_t> b(kHead);
  memcpy(b.data(), "IDFV", 4);
  b[4] = kind;
  memcpy(b.data() + 5, &flags, 4);
  memcpy(b.data() + 9, uuid, 16);
  return b;
}

void password_hash(const std::string& password, const uint8_t salt[16], uint8_t out[32]) {
  crypto::pbkdf2_sha512(reinterpret_cast<const uint8_t*>(password.data()), password.size(), salt, 16,
                        kIterations, out, 32);
}

std::vector<uint8_t> new_verifier(const uint8_t uuid[16], const std::string& password) {
  std::vector<uint8_t> b = new_blob(kVerifier, 0, uuid);
  uint8_t salt[16], hash[32];
  arc4random_buf(salt, 16);
  password_hash(password, salt, hash);
  b.insert(b.end(), salt, salt + 16);
  b.insert(b.end(), hash, hash + 32);
  memset(hash, 0, sizeof hash);
  seal(&b);
  return b;
}

bool verifier_opens(const std::string& v, const std::string& password) {
  uint8_t hash[32];
  password_hash(password, reinterpret_cast<const uint8_t*>(v.data()) + kHead, hash);
  const bool ok = crypto::equal(hash, reinterpret_cast<const uint8_t*>(v.data()) + kHead + 16, 32);
  memset(hash, 0, sizeof hash);
  return ok;
}

// DER, as much as these messages use.
bool der_next(const uint8_t*& p, const uint8_t* end, uint8_t* tag, const uint8_t** body, size_t* len) {
  if (end - p < 2) return false;
  *tag = p[0];
  size_t n = p[1];
  p += 2;
  if (n & 0x80) {
    const size_t k = n & 0x7f;
    if (k == 0 || k > 4 || static_cast<size_t>(end - p) < k) return false;
    n = 0;
    for (size_t i = 0; i < k; ++i) n = (n << 8) | *p++;
  }
  if (static_cast<size_t>(end - p) < n) return false;
  *body = p;
  *len = n;
  p += n;
  return true;
}

void der_put(std::vector<uint8_t>* o, uint8_t tag, const uint8_t* d, size_t n) {
  o->push_back(tag);
  if (n < 0x80) {
    o->push_back(static_cast<uint8_t>(n));
  } else if (n < 0x100) {
    o->push_back(0x81), o->push_back(static_cast<uint8_t>(n));
  } else {
    o->push_back(0x82), o->push_back(static_cast<uint8_t>(n >> 8)), o->push_back(static_cast<uint8_t>(n));
  }
  if (n) o->insert(o->end(), d, d + n);
}

void der_int(std::vector<uint8_t>* o, uint64_t v) {
  uint8_t b[9];
  size_t n = 0;
  do b[8 - n++] = static_cast<uint8_t>(v), v >>= 8; while (v);
  if (b[9 - n] & 0x80) b[8 - n++] = 0;
  der_put(o, 0x02, b + 9 - n, n);
}

// The request's OCTET STRINGs, parameters first: the SEQUENCE at the first (address,
// length) pair of scalars that holds one, else the struct input.
bool request(const std::vector<uint64_t>& scalars, const std::string& inband, std::vector<std::string>* items) {
  const uint8_t* p = reinterpret_cast<const uint8_t*>(inband.data());
  size_t n = inband.size();
  for (size_t i = 0; i + 1 < scalars.size(); ++i)
    if (scalars[i + 1] >= 2 && scalars[i + 1] <= 0x10000 && vm::range_in_guest(scalars[i], scalars[i + 1]) &&
        *reinterpret_cast<const uint8_t*>(scalars[i]) == 0x30) {
      p = reinterpret_cast<const uint8_t*>(scalars[i]);
      n = scalars[i + 1];
      break;
    }
  uint8_t tag;
  const uint8_t* body;
  size_t len;
  if (!der_next(p, p + n, &tag, &body, &len) || tag != 0x30) return false;
  for (const uint8_t* q = body; q < body + len;) {
    const uint8_t* item;
    size_t m;
    if (!der_next(q, body + len, &tag, &item, &m)) return false;
    items->emplace_back(reinterpret_cast<const char*>(item), m);
  }
  return true;
}

void trace(uint32_t selector, const std::vector<std::string>& items) {
  if (!log_on(Log::kMissing)) return;
  std::string s;
  for (const auto& it : items) {
    char b[48];
    snprintf(b, sizeof b, " [%zu%s]", it.size(), open_blob(it) ? " blob" : "");
    s += b;
  }
  logf("sepfv: AppleKeyStore %u:%s", selector, s.c_str());
}

int32_t answer_blob(const std::vector<uint8_t>& blob, uint8_t* out, uint32_t* out_len) {
  std::vector<uint8_t> octets, o;
  der_put(&octets, 0x04, blob.data(), blob.size());
  der_put(&o, 0x30, octets.data(), octets.size());
  if (o.size() > *out_len) return kNoSpace;
  memcpy(out, o.data(), o.size());
  *out_len = static_cast<uint32_t>(o.size());
  return kOk;
}

// The verifier among items, and a password it opens (the first item that is not a blob
// and does): what binding, verifying and rewrapping are given.
const std::string* find_verifier(const std::vector<std::string>& items) {
  for (size_t i = 1; i < items.size(); ++i)
    if (open_blob(items[i]) == kVerifier) return &items[i];
  return nullptr;
}
const std::string* find_password(const std::vector<std::string>& items, const std::string& v) {
  for (size_t i = 1; i < items.size(); ++i)
    if (!open_blob(items[i]) && verifier_opens(v, items[i])) return &items[i];
  return nullptr;
}

int32_t blob_state(const std::string& b, uint8_t* out, uint32_t* out_len) {
  const uint8_t kind = open_blob(b);
  if (!kind) return kBadArgument;
  std::vector<uint8_t> set;
  auto entry = [&](const char* key, const std::vector<uint8_t>& value) {
    std::vector<uint8_t> seq;
    der_put(&seq, 0x0c, reinterpret_cast<const uint8_t*>(key), strlen(key));
    seq.insert(seq.end(), value.begin(), value.end());
    der_put(&set, 0x30, seq.data(), seq.size());
  };
  auto num = [](uint64_t v) { std::vector<uint8_t> o; der_int(&o, v); return o; };
  auto bytes = [](const uint8_t* d, size_t n) { std::vector<uint8_t> o; der_put(&o, 0x04, d, n); return o; };
  static const uint8_t kZero[8] = {};
  const uint8_t* uuid = reinterpret_cast<const uint8_t*>(b.data()) + 9;
  // An access token is type 1 (aks_fv_is_access_token_unbound wants it); a verifier 2.
  entry("kt", num(kind == kAccessToken ? 1 : 2));
  entry("kid", bytes(uuid, 16));
  entry("id", bytes(uuid, 16));
  entry("f", num(flags_of(b)));
  entry("kv", num(1));
  entry("sr", bytes(kZero, 8));
  for (const char* k : {"sfa", "sfao", "mua", "sb", "sbo", "cap", "refc", "vgsg"}) entry(k, num(0));
  std::vector<uint8_t> o;
  der_put(&o, 0x31, set.data(), set.size());
  if (o.size() > *out_len) return kNoSpace;
  memcpy(out, o.data(), o.size());
  *out_len = static_cast<uint32_t>(o.size());
  return kOk;
}

std::string records_dir(uint32_t volume) {
  const std::string d = dir();
  ::mkdir(d.c_str(), 0700);
  ::mkdir((d + "/records").c_str(), 0700);
  const std::string v = d + "/records/" + std::to_string(volume);
  ::mkdir(v.c_str(), 0700);
  return v;
}

std::string hex(const uint8_t* d, size_t n) {
  static const char k[] = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) s += k[d[i] >> 4], s += k[d[i] & 15];
  return s;
}

// The UUIDs that have an unlock record (type 3) on the volume.
std::vector<std::string> record_uuids(uint32_t volume) {
  std::vector<std::string> u;
  DIR* d = ::opendir(records_dir(volume).c_str());
  if (!d) return u;
  while (dirent* e = ::readdir(d)) {
    if (strncmp(e->d_name, "3-", 2) || strlen(e->d_name) != 34) continue;
    std::string id;
    for (int i = 0; i < 16; ++i) id += static_cast<char>(strtoul(std::string(e->d_name + 2 + 2 * i, 2).c_str(), nullptr, 16));
    u.push_back(id);
  }
  ::closedir(d);
  return u;
}

}  // namespace

bool aks(uint32_t selector, const std::vector<uint64_t>& scalars, const std::string& inband,
         uint8_t* out, uint32_t* out_len, uint64_t* oscal, uint32_t scalar_out, int32_t* ret) {
  if (selector < 74 || (selector > 78 && selector != 84 && selector != 85)) return false;
  std::lock_guard<std::mutex> hold(g_mu);
  const uint32_t room = *out_len;
  *out_len = 0;
  std::vector<std::string> items;
  if (selector == 78) {  // the size of a blob: of a verifier or an access token
    if (scalar_out < 1 || scalars.empty()) { *ret = kBadArgument; return true; }
    oscal[0] = scalars[0] == 2 ? kVerifierSize : kTokenSize;
    *ret = kOk;
    return true;
  }
  if (!request(scalars, inband, &items) || items.empty()) {
    logf("sepfv: AppleKeyStore %u: no request", selector);
    *ret = kBadArgument;
    return true;
  }
  trace(selector, items);
  *out_len = room;
  switch (selector) {
    case 76: {  // { params, password, UUID } -> a verifier
      if (items.size() < 3 || items[2].size() != 16) { *ret = kBadArgument; break; }
      *ret = answer_blob(new_verifier(reinterpret_cast<const uint8_t*>(items[2].data()), items[1]), out, out_len);
      break;
    }
    case 74: {  // an access token for the 16-byte UUID; bound when a verifier opens
      const std::string* uuid = nullptr;
      for (size_t i = 1; i < items.size(); ++i)
        if (items[i].size() == 16 && !open_blob(items[i])) uuid = &items[i];
      if (!uuid) { *ret = kBadArgument; break; }
      const std::string* v = find_verifier(items);
      const bool bound = v && find_password(items, *v);
      std::vector<uint8_t> t = new_blob(kAccessToken, bound ? 0 : kUnbound,
                                        reinterpret_cast<const uint8_t*>(uuid->data()));
      seal(&t);
      *ret = answer_blob(t, out, out_len);
      break;
    }
    case 75: {  // a password against a verifier -> SEQUENCE { the volume key, u32 }
      const std::string* v = find_verifier(items);
      const std::string* t = nullptr;
      for (size_t i = 1; i < items.size(); ++i)
        if (open_blob(items[i]) == kAccessToken) t = &items[i];
      // An ask (password field empty) carries the verifier and access token but no password;
      // answer with the token's key. A supplied password still has to open the verifier.
      const bool password_given = items.size() > 1 && !items[1].empty();
      const std::string* pw = v ? find_password(items, *v) : nullptr;
      uint8_t key[32], vek[32];
      if (!t || !secret(key) || (password_given && (!v || !pw))) {
        std::string shape;
        for (const auto& it : items) {
          char b[32];
          snprintf(b, sizeof b, " %zu/%u", it.size(), open_blob(it));
          shape += b;
        }
        logf("sepfv: AppleKeyStore 75 scalars %#llx %#llx %#llx (items %zu, verifier %d, token %d, password %d):%s",
             (unsigned long long)(scalars.size() > 0 ? scalars[0] : 0),
             (unsigned long long)(scalars.size() > 1 ? scalars[1] : 0),
             (unsigned long long)(scalars.size() > 2 ? scalars[2] : 0), items.size(), v != nullptr,
             t != nullptr, pw != nullptr, shape.c_str());
        *ret = kNotPermitted;
        break;
      }
      // The volumes are not encrypted: the key is one the token names, stable, never used.
      crypto::hmac_sha256(key, 32, reinterpret_cast<const uint8_t*>(t->data()) + 9, 16, vek);
      memset(key, 0, sizeof key);
      const uint32_t zero = 0;
      std::vector<uint8_t> body, o;
      der_put(&body, 0x04, vek, 32);
      der_put(&body, 0x04, reinterpret_cast<const uint8_t*>(&zero), 4);
      der_put(&o, 0x30, body.data(), body.size());
      if (o.size() > *out_len) { *ret = kNoSpace; break; }
      memcpy(out, o.data(), o.size());
      *out_len = static_cast<uint32_t>(o.size());
      *ret = kOk;
      break;
    }
    case 77: {  // a verifier, its password and a new one -> the verifier under the new one
      const std::string* v = find_verifier(items);
      const std::string* old = v ? find_password(items, *v) : nullptr;
      // { params, password, verifier, UUID, new password }: the new one comes last.
      const std::string* now = &items.back();
      if (now == v || now == old) now = nullptr;
      if (!v || !old || !now) { *ret = kNotPermitted; *out_len = 0; break; }
      *ret = answer_blob(new_verifier(reinterpret_cast<const uint8_t*>(v->data()) + 9, *now), out, out_len);
      break;
    }
    case 85:
      *ret = items.size() >= 2 ? blob_state(items[1], out, out_len) : kBadArgument;
      break;
    case 84: {
      const uint64_t op = scalars.empty() ? 0 : scalars[0];
      if (op == 0x11) {  // owners: none on a machine without ownership
        *ret = kNoOwnership;
        *out_len = 0;
      } else if (op == 3) {  // bind an access token to a verifier its password opens
        const std::string* t = nullptr;
        for (size_t i = 1; i < items.size(); ++i)
          if (open_blob(items[i]) == kAccessToken) t = &items[i];
        const std::string* v = find_verifier(items);
        if (!t || !v || !find_password(items, *v)) { *ret = kNotPermitted; *out_len = 0; break; }
        std::vector<uint8_t> b(t->begin(), t->end() - 32);
        const uint32_t f = flags_of(*t) & ~kUnbound;
        memcpy(b.data() + 5, &f, 4);
        seal(&b);
        *ret = answer_blob(b, out, out_len);
      } else if (op == 0xb) {  // delete a verifier: it lives in its unlock record
        *ret = kOk;
        *out_len = 0;
      } else {
        logf("sepfv: AppleKeyStore 84 operation %#llx not handled", (unsigned long long)op);
        *ret = kUnsupported;
        *out_len = 0;
      }
      break;
    }
  }
  if (*ret) *out_len = 0;
  logf("sepfv: AppleKeyStore %u -> %#x (%u bytes)", selector, static_cast<uint32_t>(*ret), *out_len);
  return true;
}

bool apfs(uint32_t selector, const std::string& in, uint8_t* out, uint32_t* out_len, int32_t* ret) {
  if (selector != 13 && selector != 14 && selector != 16 && selector != 17 && selector != 19 && selector != 55)
    return false;
  std::lock_guard<std::mutex> hold(g_mu);
  const uint32_t room = *out_len;
  *out_len = 0;
  *ret = kOk;
  if (in.size() < 4) { *ret = kBadArgument; return true; }
  const uint8_t* p = reinterpret_cast<const uint8_t*>(in.data());
  uint32_t volume;
  memcpy(&volume, p, 4);
  switch (selector) {
    case 19:  // not encrypted, so not protected by users either
      if (room < 2) { *ret = kNoSpace; break; }
      out[0] = out[1] = 0;
      *out_len = 2;
      break;
    case 55: {
      if (room < 8) { *ret = kNoSpace; break; }
      const uint64_t n = record_uuids(volume).size();
      memcpy(out, &n, 8);
      *out_len = 8;
      break;
    }
    case 14: {
      const std::vector<std::string> u = record_uuids(volume);
      const uint64_t n = u.size();
      if (room < 8 + 16 * n) { *ret = kNoSpace; break; }
      memcpy(out, &n, 8);
      for (size_t i = 0; i < u.size(); ++i) memcpy(out + 8 + 16 * i, u[i].data(), 16);
      *out_len = static_cast<uint32_t>(8 + 16 * n);
      break;
    }
    case 13: {
      if (in.size() < 22 || room < 8) { *ret = kBadArgument; break; }
      uint16_t type;
      memcpy(&type, p + 20, 2);
      std::vector<uint8_t> r;
      if (!read_file(records_dir(volume) + "/" + std::to_string(type) + "-" + hex(p + 4, 16), &r)) {
        *ret = kNoRecord;
        break;
      }
      if (8 + r.size() > room) { *ret = kNoSpace; break; }
      const uint64_t n = r.size();
      memcpy(out, &n, 8);
      memcpy(out + 8, r.data(), r.size());
      *out_len = static_cast<uint32_t>(8 + n);
      break;
    }
    case 16: {
      if (in.size() < 40) { *ret = kBadArgument; break; }
      uint32_t op;
      uint64_t addr, len;
      memcpy(&op, p + 4, 4);
      const uint32_t type = op == 4 || op == 5 ? 4 : 3;
      memcpy(&addr, p + 24, 8);
      memcpy(&len, p + 32, 8);
      if (!len || len > 4096 || !vm::range_in_guest(addr, len)) { *ret = kBadArgument; break; }
      if (!write_file(records_dir(volume) + "/" + std::to_string(type) + "-" + hex(p + 8, 16),
                      reinterpret_cast<const uint8_t*>(addr), len))
        *ret = kNoSpace;
      logf("sepfv: APFS volume %u: record type %u of %zu bytes set", volume, type, (size_t)len);
      break;
    }
    case 17: {
      if (in.size() < 22) { *ret = kBadArgument; break; }
      uint16_t type;
      memcpy(&type, p + 20, 2);
      static const uint8_t kNull[16] = {};
      const std::string d = records_dir(volume);
      if (memcmp(p + 4, kNull, 16)) {
        if (::unlink((d + "/" + std::to_string(type) + "-" + hex(p + 4, 16)).c_str())) *ret = kNoRecord;
      } else {
        DIR* all = ::opendir(d.c_str());
        const std::string prefix = std::to_string(type) + "-";
        while (dirent* e = all ? ::readdir(all) : nullptr)
          if (!strncmp(e->d_name, prefix.c_str(), prefix.size())) ::unlink((d + "/" + e->d_name).c_str());
        if (all) ::closedir(all);
      }
      break;
    }
  }
  return true;
}

}  // namespace idroid::sepfv
