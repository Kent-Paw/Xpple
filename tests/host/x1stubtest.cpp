// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the FEAT_CSSC stubs (kernel/x1_stubs.cpp). A host without FEAT_CSSC traps
// on SMAX/SMIN/UMAX/UMIN/ABS/CNT/CTZ; ikernel does them in software and rewrites a cache
// site to a stub (kernel/x1_stubs.h). The stub must compute the same result as the
// instruction, and leave every other register, NZCV, SP, the red zone and the stack frame
// as they were. The test runs the emitted code on the device (scripts/test-host.sh).
#include <sys/mman.h>
#include <unistd.h>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include "../../kernel/x1.h"
#include "../../kernel/x1_stubs.h"

using namespace idroid;

static int failures;

static void expect(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  }
}

static uint64_t reference(const x1::Cssc& c, uint64_t n, uint64_t m) {
  const uint64_t mask = c.wide ? ~uint64_t{0} : 0xffffffffull;
  n &= mask;
  m &= mask;
  switch (c.op) {
    case x1::CsscOp::Smax:
    case x1::CsscOp::Smin: {
      const bool max = c.op == x1::CsscOp::Smax;
      if (c.wide) {
        const int64_t a = static_cast<int64_t>(n), b = static_cast<int64_t>(m);
        return static_cast<uint64_t>(max ? (a > b ? a : b) : (a < b ? a : b));
      }
      const int32_t a = static_cast<int32_t>(n), b = static_cast<int32_t>(m);
      return static_cast<uint32_t>(max ? (a > b ? a : b) : (a < b ? a : b));
    }
    case x1::CsscOp::Umax:
    case x1::CsscOp::Umin: {
      const bool max = c.op == x1::CsscOp::Umax;
      if (c.wide) return max ? (n > m ? n : m) : (n < m ? n : m);
      const uint32_t a = static_cast<uint32_t>(n), b = static_cast<uint32_t>(m);
      return max ? (a > b ? a : b) : (a < b ? a : b);
    }
    case x1::CsscOp::Abs: {
      if (c.wide) {
        const int64_t a = static_cast<int64_t>(n);
        return a < 0 ? uint64_t{0} - static_cast<uint64_t>(a) : static_cast<uint64_t>(a);
      }
      const int32_t a = static_cast<int32_t>(n);
      return a < 0 ? uint32_t{0} - static_cast<uint32_t>(a) : static_cast<uint32_t>(a);
    }
    case x1::CsscOp::Cnt:
      return c.wide ? static_cast<uint64_t>(std::popcount(n))
                    : static_cast<uint64_t>(std::popcount(static_cast<uint32_t>(n)));
    case x1::CsscOp::Ctz:
      if (c.wide) return n ? static_cast<uint64_t>(std::countr_zero(n)) : 64;
      return static_cast<uint32_t>(n) ? static_cast<uint64_t>(std::countr_zero(static_cast<uint32_t>(n))) : 32;
  }
  return 0;
}

static uint32_t minmax_word(bool wide, bool immediate, bool min, bool uns, int imm, unsigned rd, unsigned rn,
                            unsigned rm) {
  if (immediate)
    return (wide ? 0x91c00000u : 0x11c00000u) | (min ? 0x80000u : 0u) | (uns ? 0x40000u : 0u) |
           (static_cast<uint32_t>(imm) & 0xffu) << 10 | rn << 5 | rd;
  return (wide ? 0x9ac06000u : 0x1ac06000u) | rm << 16 | (min ? 0x800u : 0u) | (uns ? 0x400u : 0u) | rn << 5 | rd;
}

static uint32_t unary_word(bool wide, uint32_t base, unsigned rd, unsigned rn) {
  return (wide ? base + 0x80000000u : base) | rn << 5 | rd;
}

static uint32_t b_insn(uint64_t from, uint64_t to) {
  return 0x14000000u | static_cast<uint32_t>((static_cast<int64_t>(to - from) / 4) & 0x03ffffffu);
}

static void test_decode_and_result() {
  // UMAX's immediate is an unsigned 8-bit field.  The atom-table capacity in
  // QuartzCore's _insertAtom is clamped with `umax w8, w8, #0x80'; reading the
  // immediate as -128 shrinks the table to 0xffffff80 and leaves it null.
  {
    x1::Cssc c{};
    expect(x1::decode_cssc(0x11c60108u, &c) && c.op == x1::CsscOp::Umax && c.immediate,
           "decode UMAX #0x80");
    expect(x1::cssc_immediate(c) == 0x80, "UMAX #0x80 is unsigned");
    expect((x1::cssc_result(c, 0x64e, x1::cssc_immediate(c)) & 0xffffffffu) == 0x64e,
           "UMAX #0x80 takes the larger value");
  }
  std::mt19937_64 rng(1);
  const char* names[] = {"smax", "smin", "umax", "umin", "abs", "cnt", "ctz"};
  for (int op = 0; op < 7; ++op) {
    for (bool wide : {false, true}) {
      for (unsigned rd : {0u, 5u, 16u, 17u, 30u, 31u}) {
        for (unsigned rn : {0u, 1u, 16u, 17u, 31u}) {
          for (unsigned rm : {0u, 2u, 16u, 17u, 31u}) {
            uint32_t w = 0;
            x1::Cssc want{};
            if (op < 4) {
              w = minmax_word(wide, false, op == 1 || op == 3, op == 2 || op == 3, 0, rd, rn, rm);
              want = {static_cast<x1::CsscOp>(op), wide, false, 0, rd, rn, rm};
            } else {
              const uint32_t base = op == 4 ? 0x5ac02000u : op == 5 ? 0x5ac01c00u : 0x5ac01800u;
              w = unary_word(wide, base, rd, rn);
              want = {static_cast<x1::CsscOp>(op), wide, false, 0, rd, rn, 0};
            }
            x1::Cssc got{};
            if (!x1::decode_cssc(w, &got)) {
              fprintf(stderr, "FAIL %s decode %#08x\n", names[op], w);
              ++failures;
              continue;
            }
            if (got.op != want.op || got.wide != want.wide || got.immediate != want.immediate || got.rd != want.rd ||
                got.rn != want.rn || (op < 4 && got.rm != want.rm)) {
              fprintf(stderr, "FAIL %s decode fields %#08x\n", names[op], w);
              ++failures;
            }
            for (int k = 0; k < 20; ++k) {
              const uint64_t n = rng(), m = rng();
              if (x1::cssc_result(got, n, m) != reference(got, n, m)) {
                fprintf(stderr, "FAIL %s result\n", names[op]);
                ++failures;
                break;
              }
            }
          }
        }
      }
      for (int imm : {0, 1, 5, 127, -1, -5, -128}) {
        for (unsigned rd : {0u, 16u, 31u}) {
          for (unsigned rn : {0u, 16u, 31u}) {
            for (bool min : {false, true}) {
              for (bool uns : {false, true}) {
                const uint32_t w = minmax_word(wide, true, min, uns, imm, rd, rn, 0);
                x1::Cssc got{};
                if (!x1::decode_cssc(w, &got) || !got.immediate || got.imm != imm || got.rd != rd || got.rn != rn ||
                    got.op != (min ? (uns ? x1::CsscOp::Umin : x1::CsscOp::Smin)
                                  : (uns ? x1::CsscOp::Umax : x1::CsscOp::Smax))) {
                  fprintf(stderr, "FAIL immediate decode %#08x\n", w);
                  ++failures;
                }
                for (int k = 0; k < 20; ++k) {
                  const uint64_t n = rng();
                  const uint64_t m = x1::cssc_immediate(got);
                  if (x1::cssc_result(got, n, m) != reference(got, n, m)) {
                    fprintf(stderr, "FAIL immediate %d result\n", imm);
                    ++failures;
                    break;
                  }
                }
              }
            }
          }
        }
      }
    }
  }
  printf("ok decode and result\n");
}

#if defined(__aarch64__)
// ---- the harness's instructions ----------------------------------------------------------
static uint32_t stp(uint32_t t, uint32_t t2, uint32_t n, int off) {
  return 0xa9000000u | (static_cast<uint32_t>(off / 8) & 0x7f) << 15 | t2 << 10 | n << 5 | t;
}
static uint32_t ldp(uint32_t t, uint32_t t2, uint32_t n, int off) { return stp(t, t2, n, off) | 1u << 22; }
static uint32_t str(uint32_t t, uint32_t n, uint32_t off) { return 0xf9000000u | (off / 8) << 10 | n << 5 | t; }
static uint32_t ldr(uint32_t t, uint32_t n, uint32_t off) { return str(t, n, off) | 1u << 22; }

enum : int { kSpAfter = 31, kNzcv = 32, kSpAtSite = 33, kRedZone = 40, kCanary = 56, kTable = 64 };
constexpr uint32_t kHarnessFrame = 128;

static void load_or_store(uint32_t* w, size_t& n, bool store, uint32_t first) {
  for (uint32_t r = first; r <= 30; ++r) {
    if (r == 18) continue;
    if (r + 1 <= 30 && r + 1 != 18) {
      w[n++] = store ? stp(r, r + 1, 0, 8 * r) : ldp(r, r + 1, 0, 8 * r);
      ++r;
    } else {
      w[n++] = store ? str(r, 0, 8 * r) : ldr(r, 0, 8 * r);
    }
  }
}

static size_t emit_harness(uint32_t* w, size_t& n, uint32_t site_insn) {
  w[n++] = 0xd10003ffu | kHarnessFrame << 10;  // sub sp, sp, #kHarnessFrame
  for (uint32_t r = 19; r <= 29; r += 2) w[n++] = stp(r, r + 1, 31, 8 * (r - 19));
  w[n++] = str(0, 31, 96);
  w[n++] = 0x910003e1u;  // mov x1, sp
  w[n++] = str(1, 0, 8 * kSpAtSite);
  w[n++] = ldr(1, 0, 8 * kCanary);
  for (int off = -16; off >= -128; off -= 16) w[n++] = stp(1, 1, 31, off);
  w[n++] = ldr(1, 0, 8 * kNzcv);
  w[n++] = 0xd51b4201u;  // msr nzcv, x1
  load_or_store(w, n, false, 1);
  w[n++] = ldr(0, 0, 0);
  const size_t site = n;
  w[n++] = site_insn;
  w[n++] = stp(0, 1, 31, 112);
  w[n++] = ldr(0, 31, 96);
  load_or_store(w, n, true, 2);
  w[n++] = ldp(2, 3, 31, 112);
  w[n++] = stp(2, 3, 0, 0);
  w[n++] = 0x910003e2u;  // mov x2, sp
  w[n++] = str(2, 0, 8 * kSpAfter);
  w[n++] = 0xd53b4202u;  // mrs x2, nzcv
  w[n++] = str(2, 0, 8 * kNzcv);
  for (int i = 0; i < 8; ++i) {
    w[n++] = ldp(2, 3, 31, -16 * (i + 1));
    w[n++] = stp(2, 3, 0, 8 * (kRedZone + 2 * i));
  }
  for (uint32_t r = 19; r <= 29; r += 2) w[n++] = ldp(r, r + 1, 31, 8 * (r - 19));
  w[n++] = 0x910003ffu | kHarnessFrame << 10;  // add sp, sp, #kHarnessFrame
  w[n++] = 0xd65f03c0u;                          // ret
  return site;
}

constexpr size_t kCodeBytes = 0x4000, kStubAt = 0x1000, kHarnessAt = 0x2000;
static uint8_t* g_code;

static bool writable(bool on) {
  if (mprotect(g_code, kCodeBytes, on ? PROT_READ | PROT_WRITE : PROT_READ | PROT_EXEC) != 0) {
    perror("mprotect");
    return false;
  }
  if (!on) __builtin___clear_cache(reinterpret_cast<char*>(g_code), reinterpret_cast<char*>(g_code + kCodeBytes));
  return true;
}

static bool run_case(const x1::Cssc& c, uint32_t insn, std::mt19937_64& rng) {
  if (!writable(true)) return false;
  auto* harness = reinterpret_cast<uint32_t*>(g_code + kHarnessAt);
  size_t n = 0;
  const size_t site_index = emit_harness(harness, n, 0xd503201fu);
  const uint64_t site = reinterpret_cast<uint64_t>(harness + site_index);
  const uint64_t stub_at = reinterpret_cast<uint64_t>(g_code + kStubAt);
  uint32_t stub[x1::kStubBytes / 4];
  const size_t size = x1::emit_cssc_stub(stub, stub_at, site, insn);
  if (!size || size > x1::kStubBytes) {
    fprintf(stderr, "FAIL stub %#08x: size %zu\n", insn, size);
    ++failures;
    return false;
  }
  memcpy(g_code + kStubAt, stub, size);
  harness[site_index] = b_insn(site, stub_at);
  if (!writable(false)) return false;

  uint64_t in[kTable], out[kTable];
  for (auto& v : in) v = rng();
  in[kNzcv] = (rng() & 0xf) << 28;
  memcpy(out, in, sizeof in);
  reinterpret_cast<void (*)(uint64_t*)>(g_code + kHarnessAt)(out);

  const uint64_t sp = out[kSpAtSite];
  bool ok = true;
  char what[128];
  const auto check = [&](bool good, const char* fmt, unsigned a) {
    if (good) return;
    snprintf(what, sizeof what, fmt, a);
    fprintf(stderr, "FAIL %#08x: %s\n", insn, what);
    ++failures;
    ok = false;
  };
  const uint64_t mask = c.wide ? ~uint64_t{0} : 0xffffffffull;
  const auto reg = [&](uint32_t r) -> uint64_t {
    if (c.op == x1::CsscOp::Smax || c.op == x1::CsscOp::Smin || c.op == x1::CsscOp::Umax ||
        c.op == x1::CsscOp::Umin)
      return r == 31 ? 0 : in[r] & mask;
    return r == 31 ? 0 : in[r] & mask;
  };
  const uint64_t nv = reg(c.rn);
  uint64_t mv = 0;
  if (c.immediate)
    mv = x1::cssc_immediate(c);
  else if (c.op == x1::CsscOp::Smax || c.op == x1::CsscOp::Smin || c.op == x1::CsscOp::Umax ||
           c.op == x1::CsscOp::Umin)
    mv = reg(c.rm);
  const uint64_t want = reference(c, nv, mv) & mask;
  for (unsigned r = 0; r <= 30; ++r) {
    if (r == 18) continue;
    if (r == c.rd) continue;
    check(out[r] == in[r], "x%u changed", r);
  }
  if (c.rd != 31) check((out[c.rd] & mask) == want, "x%u is not the result", c.rd);
  check(out[kNzcv] == in[kNzcv], "NZCV changed (%u)", 0);
  check(out[kSpAfter] == sp, "SP changed (%u)", 0);
  for (int i = 0; i < 16; ++i) check(out[kRedZone + i] == in[kCanary], "red zone word %u changed", i);
  return ok;
}

static void stubs() {
  std::mt19937_64 rng(2);
  int cases = 0, bad = 0;
  const uint32_t regs[] = {0, 1, 2, 5, 7, 8, 15, 16, 17, 19, 29, 30, 31};
  for (bool wide : {false, true}) {
    for (int op = 0; op < 4; ++op) {
      for (uint32_t rd : regs) {
        if (rd == 18) continue;
        for (uint32_t rn : regs) {
          if (rn == 18) continue;
          for (uint32_t rm : regs) {
            if (rm == 18) continue;
            const uint32_t insn = minmax_word(wide, false, op == 1 || op == 3, op == 2 || op == 3, 0, rd, rn, rm);
            x1::Cssc c{};
            x1::decode_cssc(insn, &c);
            bad += !run_case(c, insn, rng), ++cases;
          }
        }
      }
    }
    for (int imm : {0, 1, 5, 127, -1, -5, -128}) {
      for (bool min : {false, true}) {
        for (bool uns : {false, true}) {
          for (uint32_t rd : regs) {
            if (rd == 18) continue;
            for (uint32_t rn : regs) {
              if (rn == 18) continue;
              const uint32_t insn = minmax_word(wide, true, min, uns, imm, rd, rn, 0);
              x1::Cssc c{};
              x1::decode_cssc(insn, &c);
              bad += !run_case(c, insn, rng), ++cases;
            }
          }
        }
      }
    }
    for (int op = 4; op < 7; ++op) {
      const uint32_t base = op == 4 ? 0x5ac02000u : op == 5 ? 0x5ac01c00u : 0x5ac01800u;
      for (uint32_t rd : regs) {
        if (rd == 18) continue;
        for (uint32_t rn : regs) {
          if (rn == 18) continue;
          const uint32_t insn = unary_word(wide, base, rd, rn);
          x1::Cssc c{};
          x1::decode_cssc(insn, &c);
          bad += !run_case(c, insn, rng), ++cases;
        }
      }
    }
  }
  expect(bad == 0, "stubs");
  printf("ok %d stubs\n", cases);
}
#endif

int main() {
  test_decode_and_result();
#if defined(__aarch64__)
  g_code = static_cast<uint8_t*>(mmap(nullptr, kCodeBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  if (g_code == MAP_FAILED) {
    perror("mmap");
    return 1;
  }
  if (!writable(false)) return 1;
  stubs();
#else
  printf("skip: the stubs run on arm64 only\n");
#endif
  if (failures) {
    fprintf(stderr, "x1stubtest: %d failures\n", failures);
    return 1;
  }
  printf("x1stubtest: all passed\n");
  return 0;
}
