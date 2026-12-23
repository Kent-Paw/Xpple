// SPDX-License-Identifier: GPL-3.0-or-later

// Stubs for arm64e.x1 instructions whose processor lacks FEAT_CSSC (kernel/x1_stubs.cpp).
// A trapping CSSC site is rewritten to a B into a stub that performs the instruction with
// base A64 and branches back; unlike the PACGA stub, these use at most 16 bytes of stack
// and preserve every register, the flags and SP.
#pragma once

#include <cstddef>
#include <cstdint>

namespace idroid::x1 {

// The most emit_cssc_stub writes (an immediate min/max with two scratch registers).
inline constexpr size_t kStubBytes = 64;

// Writes the stub for the trapped CSSC instruction `insn` at guest address `at`, which
// branches back to `site + 4`. Returns the size in bytes, or 0 when the instruction has
// no stub or the branch back cannot be encoded.
size_t emit_cssc_stub(uint32_t* out, uint64_t at, uint64_t site, uint32_t insn);

}  // namespace idroid::x1
