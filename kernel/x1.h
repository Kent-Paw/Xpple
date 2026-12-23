// SPDX-License-Identifier: GPL-3.0-or-later

// Instructions of the arm64e.x1 ABI (iOS 27 on the A20 Pro, FEAT_CPA, FEAT_CSSC and
// FEAT_PAuth_LR) that a host may not implement. The encodings are from the Arm ARM
// (DDI 0487 / DDI 0602): ADDPT and its kin are C3.1.11, the CSSC instructions are
// C6.1.x and the PACI/RETA/...SPPC instructions are the FEAT_PAuth_LR additions.
#pragma once

#include <cstdint>

namespace idroid::x1 {

enum class CsscOp : uint8_t { Smax, Smin, Umax, Umin, Abs, Cnt, Ctz };

// One CSSC instruction (FEAT_CSSC: SCALAR min/max, abs, cnt, ctz).
struct Cssc {
  CsscOp op;
  bool wide;       // 64-bit X operands; otherwise 32-bit W operands
  bool immediate;  // min/max with an 8-bit immediate (signed for S, unsigned for U)
  int8_t imm;
  unsigned rd, rn, rm;
};

// The ctz/abs/cnt source and destination, and the two min/max sources. X31 is XZR
// (not SP) everywhere in these instructions.
bool decode_cssc(uint32_t insn, Cssc* out);
inline bool is_cssc(uint32_t insn) { Cssc c; return decode_cssc(insn, &c); }

enum class CpaOp : uint8_t { Add, Sub, MAdd, MSub };

// One checked pointer arithmetic instruction (FEAT_CPA). For Add/Sub, shift is the
// LSL #0..7 of Xm and rd/rn of 31 name SP. For MAdd/MSub, ra is the addend and an
// operand of 31 names XZR.
struct Cpa {
  CpaOp op;
  unsigned rd, rn, rm, ra, shift;
};

bool decode_cpa(uint32_t insn, Cpa* out);
inline bool is_cpa(uint32_t insn) { Cpa c; return decode_cpa(insn, &c); }

// FEAT_PAuth_LR: return true for the instructions that sign/authenticate LR with SP and
// a PC-relative address or register, and for PACI/AUTI171615. `branch` is true for the
// RETA* forms, which branch to the authenticated LR; the others leave all state as it
// was once the guest's authentication keys are off.
bool is_pauth_lr(uint32_t insn, bool* branch);

// What abs, cnt, ctz and min/max produce, without the flag and register plumbing.
uint64_t cssc_result(const Cssc& c, uint64_t n, uint64_t m);
// The immediate operand of min/max: SMAX/SMIN sign-extend the 8-bit field,
// UMAX/UMIN zero-extend it to the operand width.
uint64_t cssc_immediate(const Cssc& c);

}  // namespace idroid::x1
