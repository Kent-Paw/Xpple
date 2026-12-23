// SPDX-License-Identifier: GPL-3.0-or-later

#include "x1_stubs.h"

#include "x1.h"

namespace idroid::x1 {
namespace {

constexpr uint32_t kSp = 31, kZr = 31;
// Save space below the 128-byte red zone, as the PACGA stub does: a leaf function may
// keep live values there, and a signal frame below SP must not overwrite them either.
constexpr uint32_t kFrame = 128 + 16;
constexpr uint32_t kGt = 12, kLt = 11, kHi = 8, kLo = 3;

// ---- the A64 instructions the stubs use (Arm ARM, C6) -----------------------------------
uint32_t sub_imm(uint32_t d, uint32_t n, uint32_t imm) { return 0xd1000000u | imm << 10 | n << 5 | d; }
uint32_t add_imm(uint32_t d, uint32_t n, uint32_t imm) { return 0x91000000u | imm << 10 | n << 5 | d; }
uint32_t str(uint32_t t, uint32_t n, uint32_t off) { return 0xf9000000u | (off / 8) << 10 | n << 5 | t; }
uint32_t ldr(uint32_t t, uint32_t n, uint32_t off) { return 0xf9400000u | (off / 8) << 10 | n << 5 | t; }
uint32_t stp(uint32_t t, uint32_t t2, uint32_t n) {
  return 0xa9000000u | t2 << 10 | n << 5 | t;
}
uint32_t ldp(uint32_t t, uint32_t t2, uint32_t n) {
  return 0xa9400000u | t2 << 10 | n << 5 | t;
}
uint32_t str_q(uint32_t t, uint32_t n) { return 0x3d800000u | n << 5 | t; }
uint32_t ldr_q(uint32_t t, uint32_t n) { return 0x3dc00000u | n << 5 | t; }
uint32_t mrs_nzcv(uint32_t t) { return 0xd53b4200u | t; }
uint32_t msr_nzcv(uint32_t t) { return 0xd51b4200u | t; }
uint32_t cmp_reg(bool wide, uint32_t n, uint32_t m) {
  return (wide ? 0xeb00001fu : 0x6b00001fu) | m << 16 | n << 5;
}
uint32_t cmp_imm(bool wide, uint32_t n, uint32_t imm12) {
  return (wide ? 0xf100001fu : 0x7100001fu) | imm12 << 10 | n << 5;
}
uint32_t cmn_imm(bool wide, uint32_t n, uint32_t imm12) {
  return (wide ? 0xb100001fu : 0x3100001fu) | imm12 << 10 | n << 5;
}
uint32_t csel(bool wide, uint32_t d, uint32_t n, uint32_t m, uint32_t cond) {
  return (wide ? 0x9a800000u : 0x1a800000u) | m << 16 | cond << 12 | n << 5 | d;
}
uint32_t movz(bool wide, uint32_t d, uint32_t imm16) {
  return (wide ? 0xd2800000u : 0x52800000u) | imm16 << 5 | d;
}
uint32_t movn(bool wide, uint32_t d, uint32_t imm16) {
  return (wide ? 0x92800000u : 0x12800000u) | imm16 << 5 | d;
}
uint32_t rbit(bool wide, uint32_t d, uint32_t n) {
  return (wide ? 0xdac00000u : 0x5ac00000u) | n << 5 | d;
}
uint32_t clz(bool wide, uint32_t d, uint32_t n) {
  return (wide ? 0xdac01000u : 0x5ac01000u) | n << 5 | d;
}
uint32_t asr_max(bool wide, uint32_t d, uint32_t n) {
  return (wide ? 0x937ffc00u : 0x131f7c00u) | n << 5 | d;
}
uint32_t add_reg(bool wide, uint32_t d, uint32_t n, uint32_t m) {
  return (wide ? 0x8b000000u : 0x0b000000u) | m << 16 | n << 5 | d;
}
uint32_t eor_reg(bool wide, uint32_t d, uint32_t n, uint32_t m) {
  return (wide ? 0xca000000u : 0x4a000000u) | m << 16 | n << 5 | d;
}
uint32_t fmov_to_v16(bool wide, uint32_t n) {
  return (wide ? 0x9e670000u : 0x1e270000u) | n << 5 | 16;
}
// cnt v16.8b, v16.8b; addv b16, v16.8b; umov wD, v16.b[0].
constexpr uint32_t kCntV16 = 0x0e205a10u;
constexpr uint32_t kAddvB16 = 0x0e31ba10u;
uint32_t umov_b0(uint32_t d) { return 0x0e013e00u | d; }
uint32_t b(uint64_t from, uint64_t to, bool* ok) {
  const int64_t delta = static_cast<int64_t>(to - from);
  if (delta & 3) {
    *ok = false;
    return 0;
  }
  const int64_t words = delta / 4;
  if (words < -(int64_t{1} << 25) || words >= (int64_t{1} << 25)) {
    *ok = false;
    return 0;
  }
  *ok = true;
  return 0x14000000u | (static_cast<uint32_t>(words) & 0x03ffffffu);
}

// One scratch register that is none of `a', `b' or `c' (31 means unused). x18 is the
// guest's thread pointer and is never touched.
uint32_t pick(uint32_t a = 31, uint32_t b = 31, uint32_t c = 31) {
  static constexpr uint32_t kOrder[] = {16, 17, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                                        19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30};
  for (uint32_t r : kOrder)
    if (r != a && r != b && r != c && r != 18) return r;
  return 16;
}

// A one-instruction materialization of `value' at the operand width, for the values a
// min/max of 0 and an 8-bit immediate can produce. Returns false when it needs more
// than a MOVZ or a MOVN.
bool mov_imm(uint32_t* out, bool wide, uint32_t d, uint64_t value) {
  if (!wide) value &= 0xffffffffu;
  if (value <= 0xffffu) {
    *out = movz(wide, d, static_cast<uint32_t>(value));
    return true;
  }
  const uint64_t inverted = wide ? ~value : (~value & 0xffffffffu);
  if (inverted <= 0xffffu) {
    *out = movn(wide, d, static_cast<uint32_t>(inverted));
    return true;
  }
  return false;
}

uint32_t condition(CsscOp op) {
  switch (op) {
    case CsscOp::Smax: return kGt;
    case CsscOp::Smin: return kLt;
    case CsscOp::Umax: return kHi;
    case CsscOp::Umin: return kLo;
    default: return kGt;
  }
}

struct Writer {
  uint32_t* w;
  size_t n = 0;
  void emit(uint32_t v) { w[n++] = v; }
  bool finish(uint64_t at, uint64_t site) {
    bool ok = false;
    const uint32_t j = b(at + n * 4, site + 4, &ok);
    if (!ok) return false;
    w[n++] = j;
    return true;
  }
};

size_t emit_minmax_register(Writer& out, const Cssc& c) {
  const uint32_t cond = condition(c.op);
  if (c.rn == kZr && c.rm == kZr) {
    out.emit(movz(c.wide, c.rd, 0));
    return out.n;
  }
  const uint32_t t = pick(c.rn, c.rm, c.rd);
  out.emit(sub_imm(kSp, kSp, kFrame));
  out.emit(str(t, kSp, 0));
  out.emit(mrs_nzcv(t));
  if (c.rn == kZr) {
    // Compare Xm with 0; csel's second choice is XZR.
    out.emit(cmp_imm(c.wide, c.rm, 0));
    out.emit(csel(c.wide, c.rd, c.rm, kZr, cond));
  } else {
    out.emit(cmp_reg(c.wide, c.rn, c.rm));
    out.emit(csel(c.wide, c.rd, c.rn, c.rm, cond));
  }
  out.emit(msr_nzcv(t));
  out.emit(ldr(t, kSp, 0));
  out.emit(add_imm(kSp, kSp, kFrame));
  return out.n;
}

size_t emit_minmax_immediate(Writer& out, const Cssc& c) {
  const uint32_t cond = condition(c.op);
  if (c.rn == kZr) {
    const uint64_t value = cssc_result(c, 0, cssc_immediate(c));
    if (!mov_imm(out.w, c.wide, c.rd, value)) return 0;
    out.n = 1;
    return out.n;
  }
  const uint32_t t = pick(c.rn, c.rd, 31);
  const uint32_t t2 = pick(c.rn, c.rd, t);
  out.emit(sub_imm(kSp, kSp, kFrame));
  out.emit(stp(t, t2, kSp));
  out.emit(mrs_nzcv(t));
  if (!mov_imm(&out.w[out.n], c.wide, t2, cssc_immediate(c))) return 0;
  out.n++;
  if (c.op == CsscOp::Umax || c.op == CsscOp::Umin) {
    out.emit(cmp_imm(c.wide, c.rn, static_cast<uint32_t>(static_cast<uint8_t>(c.imm))));
  } else if (c.imm >= 0) {
    out.emit(cmp_imm(c.wide, c.rn, static_cast<uint32_t>(c.imm)));
  } else {
    out.emit(cmn_imm(c.wide, c.rn, static_cast<uint32_t>(-static_cast<int>(c.imm))));
  }
  out.emit(csel(c.wide, c.rd, c.rn, t2, cond));
  out.emit(msr_nzcv(t));
  out.emit(ldp(t, t2, kSp));
  out.emit(add_imm(kSp, kSp, kFrame));
  return out.n;
}

size_t emit_abs(Writer& out, const Cssc& c) {
  if (c.rn == kZr) {
    out.emit(movz(c.wide, c.rd, 0));
    return out.n;
  }
  const uint32_t t = pick(c.rn, c.rd, 31);
  out.emit(sub_imm(kSp, kSp, kFrame));
  out.emit(str(t, kSp, 0));
  out.emit(asr_max(c.wide, t, c.rn));
  out.emit(add_reg(c.wide, c.rd, c.rn, t));
  out.emit(eor_reg(c.wide, c.rd, c.rd, t));
  out.emit(ldr(t, kSp, 0));
  out.emit(add_imm(kSp, kSp, kFrame));
  return out.n;
}

size_t emit_cnt(Writer& out, const Cssc& c) {
  out.emit(sub_imm(kSp, kSp, kFrame));
  out.emit(str_q(16, kSp));
  out.emit(fmov_to_v16(c.wide, c.rn));
  out.emit(kCntV16);
  out.emit(kAddvB16);
  out.emit(umov_b0(c.rd));
  out.emit(ldr_q(16, kSp));
  out.emit(add_imm(kSp, kSp, kFrame));
  return out.n;
}

}  // namespace

size_t emit_cssc_stub(uint32_t* out, uint64_t at, uint64_t site, uint32_t insn) {
  Cssc c{};
  if (!decode_cssc(insn, &c)) return 0;
  Writer w{out};
  switch (c.op) {
    case CsscOp::Smax:
    case CsscOp::Smin:
    case CsscOp::Umax:
    case CsscOp::Umin:
      if (c.immediate)
        emit_minmax_immediate(w, c);
      else
        emit_minmax_register(w, c);
      break;
    case CsscOp::Abs:
      emit_abs(w, c);
      break;
    case CsscOp::Cnt:
      emit_cnt(w, c);
      break;
    case CsscOp::Ctz:
      out[w.n++] = rbit(c.wide, c.rd, c.rn);
      out[w.n++] = clz(c.wide, c.rd, c.rd);
      break;
  }
  if (w.n == 0 || w.n * 4 + 4 > kStubBytes) return 0;
  if (!w.finish(at, site)) return 0;
  return w.n * 4;
}

}  // namespace idroid::x1
