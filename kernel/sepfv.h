// SPDX-License-Identifier: GPL-3.0-or-later

// The Secure Enclave's FileVault keys, as AppleKeyStore's aks_fv_* calls and the APFS
// container's unlock records reach them: what opendirectoryd needs to give a user a
// SecureToken and to change that user's password. On a Mac the SEP makes and checks the
// key encryption keys ("verifiers") and APFS keeps them in the container's keybag; here
// the kernel does both, beside the guest's root where the guest cannot reach. The machine
// is one whose volumes are not encrypted and that has no volume ownership (no LocalPolicy
// to bind owners to), as an Intel Mac with a T2 chip. Clean-room, from what the libraries
// send and expect.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace idroid::sepfv {

// AppleKeyStore's FileVault selectors: 74 new access token (VEK), 75 verify a password
// against a verifier, 76 new verifier, 77 rewrap a verifier under a new password, 78 the
// size of a blob, 84 an operation on protection (owners, binding a token), 85 a blob's
// state. The DER request comes in scalars (address, length) or as the struct input.
// Returns false when selector is not one of them; else ret is the IOReturn, out/out_len
// the struct output (out_len in: its room) and oscal the scalar output.
bool aks(uint32_t selector, const std::vector<uint64_t>& scalars, const std::string& inband,
         uint8_t* out, uint32_t* out_len, uint64_t* oscal, uint32_t scalar_out, int32_t* ret);

// The APFS container's unlock records: 13 get one, 14 list them, 16 add one, 17 remove,
// 19 the volume encryption key's state, 55 count them. Same conventions.
bool apfs(uint32_t selector, const std::string& in, uint8_t* out, uint32_t* out_len, int32_t* ret);

}  // namespace idroid::sepfv
