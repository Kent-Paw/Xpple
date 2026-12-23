// SPDX-License-Identifier: GPL-3.0-or-later

#include "x1.h"

#include <bit>

namespace idroid::x1 {

bool decode_cssc(uint32_t w, Cssc* c) {
  // SMAX/SMIN/UMAX/UMIN <Xd|Wd>, <Xn|Wn>, <Xm|Wm>.
  if ((w & 0xffe0f000u) == 0x1ac06000u || (w & 0xffe0f000u) == 0x9ac06000u) {
    c->wide = (w >> 31) != 0;
    c->immediate = false;
    c->imm = 0;
    // bit 11: min; bit 10: unsigned.
    const unsigned opc = (w >> 10) & 3u;
    c->op = opc == 0 ? CsscOp::Smax : opc == 1 ? CsscOp::Umax : opc == 2 ? CsscOp::Smin : CsscOp::Umin;
    c->rd = w & 31u;
    c->rn = (w >> 5) & 31u;
    c->rm = (w >> 16) & 31u;
    return true;
  }
  // SMAX/SMIN/UMAX/UMIN <Xd|Wd>, <Xn|Wn>, #<imm8>. The S forms sign-extend the
  // immediate; the U forms zero-extend it (Arm ARM C6.1.x).
  if ((w & 0xfff00000u) == 0x11c00000u || (w & 0xfff00000u) == 0x91c00000u) {
    c->wide = (w >> 31) != 0;
    c->immediate = true;
    const unsigned opc = (w >> 18) & 3u;
    c->op = opc == 0 ? CsscOp::Smax : opc == 1 ? CsscOp::Umax : opc == 2 ? CsscOp::Smin : CsscOp::Umin;
    c->imm = static_cast<int8_t>((w >> 10) & 0xffu);
    c->rd = w & 31u;
    c->rn = (w >> 5) & 31u;
    c->rm = 0;
    return true;
  }
  const uint32_t unary = w & 0xfffffc00u;
  if (unary == 0x5ac02000u || unary == 0xdac02000u) {
    c->op = CsscOp::Abs;
  } else if (unary == 0x5ac01c00u || unary == 0xdac01c00u) {
    c->op = CsscOp::Cnt;
  } else if (unary == 0x5ac01800u || unary == 0xdac01800u) {
    c->op = CsscOp::Ctz;
  } else {
    return false;
  }
  c->wide = (w >> 31) != 0;
  c->immediate = false;
  c->imm = 0;
  c->rd = w & 31u;
  c->rn = (w >> 5) & 31u;
  c->rm = 0;
  return true;
}

bool decode_cpa(uint32_t w, Cpa* c) {
  if ((w & 0xffe0e000u) == 0x9a002000u || (w & 0xffe0e000u) == 0xda002000u) {
    c->op = (w & 0x40000000u) ? CpaOp::Sub : CpaOp::Add;
    c->shift = (w >> 10) & 7u;
    c->rd = w & 31u;
    c->rn = (w >> 5) & 31u;
    c->rm = (w >> 16) & 31u;
    c->ra = 0;
    return true;
  }
  if ((w & 0xffe08000u) == 0x9b600000u || (w & 0xffe08000u) == 0x9b608000u) {
    c->op = (w & 0x8000u) ? CpaOp::MSub : CpaOp::MAdd;
    c->rd = w & 31u;
    c->rn = (w >> 5) & 31u;
    c->rm = (w >> 16) & 31u;
    c->ra = (w >> 10) & 31u;
    c->shift = 0;
    return true;
  }
  return false;
}

bool is_pauth_lr(uint32_t w, bool* branch) {
  *branch = false;
  switch (w) {
    case 0xdac1a3feu:  // PACIASPPC
    case 0xdac1a7feu:  // PACIBSPPC
    case 0xdac183feu:  // PACNBIASPPC
    case 0xdac187feu:  // PACNBIBSPPC
    case 0xdac18bfeu:  // PACIA171615
    case 0xdac18ffeu:  // PACIB171615
    case 0xdac1bbfeu:  // AUTIA171615
    case 0xdac1bffeu:  // AUTIB171615
      return true;
    default:
      break;
  }
  if ((w & 0xffe0001fu) == 0xf380001fu || (w & 0xffe0001fu) == 0xf3a0001fu)  // AUTIA/BSPPC
    return true;
  if ((w & 0xfffffc1fu) == 0xdac1901eu || (w & 0xfffffc1fu) == 0xdac1941eu)  // AUTIA/BSPPCR
    return true;
  if ((w & 0xffe0001fu) == 0x5500001fu || (w & 0xffe0001fu) == 0x5520001fu) {  // RETAASPPC/RETABSPPC
    *branch = true;
    return true;
  }
  if ((w & 0xffffffe0u) == 0xd65f0be0u || (w & 0xffffffe0u) == 0xd65f0fe0u) {  // RETAASPPCR/RETABSPPCR
    *branch = true;
    return true;
  }
  return false;
}

uint64_t cssc_result(const Cssc& c, uint64_t n, uint64_t m) {
  const uint64_t mask = c.wide ? ~uint64_t{0} : 0xffffffffull;
  const auto signed_value = [&](uint64_t v) -> int64_t {
    v &= mask;
    if (c.wide) return static_cast<int64_t>(v);
    return static_cast<int32_t>(v);
  };
  const auto unsigned_value = [&](uint64_t v) -> uint64_t { return v & mask; };
  const auto result = [&](uint64_t v) -> uint64_t { return v & mask; };
  switch (c.op) {
    case CsscOp::Smax: {
      const int64_t a = signed_value(n), b = signed_value(m);
      return result(static_cast<uint64_t>(a > b ? a : b));
    }
    case CsscOp::Smin: {
      const int64_t a = signed_value(n), b = signed_value(m);
      return result(static_cast<uint64_t>(a < b ? a : b));
    }
    case CsscOp::Umax: {
      const uint64_t a = unsigned_value(n), b = unsigned_value(m);
      return result(a > b ? a : b);
    }
    case CsscOp::Umin: {
      const uint64_t a = unsigned_value(n), b = unsigned_value(m);
      return result(a < b ? a : b);
    }
    case CsscOp::Abs: {
      const int64_t a = signed_value(n);
      return result(a < 0 ? uint64_t{0} - static_cast<uint64_t>(a) : static_cast<uint64_t>(a));
    }
    case CsscOp::Cnt:
      return std::popcount(unsigned_value(n));
    case CsscOp::Ctz: {
      const uint64_t v = unsigned_value(n);
      if (c.wide) return v ? std::countr_zero(v) : 64;
      const uint32_t w = static_cast<uint32_t>(v);
      return w ? std::countr_zero(w) : 32;
    }
  }
  return 0;
}

uint64_t cssc_immediate(const Cssc& c) {
  if (c.op == CsscOp::Umax || c.op == CsscOp::Umin) {
    const uint64_t v = static_cast<uint8_t>(c.imm);
    return c.wide ? v : (v & 0xffffffffull);
  }
  if (c.wide) return static_cast<uint64_t>(static_cast<int64_t>(c.imm));
  return static_cast<uint32_t>(static_cast<int32_t>(c.imm));
}

}  // namespace idroid::x1
