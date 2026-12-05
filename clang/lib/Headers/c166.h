/*===---- c166.h - TASKING C166 intrinsic functions ------------------------===
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===-----------------------------------------------------------------------===
 *
 * The intrinsic functions of the TASKING C166/ST10 Classic compiler
 * (C compiler manual v8.9, section 3.17), for the C166 target of the
 * openc166 LLVM fork. The TASKING keywords (_sfr, _bit, _interrupt, ...)
 * need no header; the compiler predefines them.
 *
 * _getbit, _putbit, _bfld, _testset and _testclear take a bit-addressable
 * word: an _sfr, an _esfr or a _bitword variable (for _testset and
 * _testclear: an _sfrbit or _atbit() bit). Not yet: the MAC (_CoXXX)
 * intrinsics.
 *
 *===-----------------------------------------------------------------------===
 */

#ifndef __C166_H
#define __C166_H

#ifndef __c166__
#error "c166.h is for the C166 target (--target=c166)"
#endif

/* Single instructions. */
#define _nop() __asm__ volatile("NOP")
#define _srvwdt() __asm__ volatile("SRVWDT")

/* openc166: n more bytes of user stack (R0) on top of the 512 that the
   startup code has, at file scope: _ustack(1536);. Each use adds. */
#define _ustack(n)                                                             \
  static char __attribute__((section(".c166.ustack"), used))                   \
  __c166_ustack_##n[n]
#define _diswdt() __asm__ volatile("DISWDT")
#define _einit() __asm__ volatile("EINIT")
#define _idle() __asm__ volatile("IDLE")
#define _pwrdn() __asm__ volatile("PWRDN")
/* A software trap: runs the interrupt function of vector intno. */
#define _int166(intno) __asm__ volatile("TRAP #%0" ::"i"(intno) : "memory")
/* The next number (1..4) of instructions run without interrupts. */
#define _atomic(number) __asm__ volatile("ATOMIC #%0" ::"i"(number))

static __inline__ __attribute__((__always_inline__)) unsigned int
_rol(unsigned int __operand, unsigned int __count) {
  return __builtin_rotateleft16(__operand, __count);
}

static __inline__ __attribute__((__always_inline__)) unsigned int
_ror(unsigned int __operand, unsigned int __count) {
  return __builtin_rotateright16(__operand, __count);
}

/* The number of shifts that bring the highest set bit to bit 15. */
static __inline__ __attribute__((__always_inline__)) unsigned int
_prior(unsigned int __value) {
  unsigned int __r;
  __asm__("PRIOR %0, %1" : "=r"(__r) : "r"(__value));
  /* So that 16 - _prior(x) is known to be 1..16. */
  __builtin_assume(__r < 16);
  return __r;
}

/* 16 x 16 -> 32 bits, and 32 / 16 -> 16 bits with DIVL/DIVLU. */
static __inline__ __attribute__((__always_inline__)) long
_mul32(int __x, int __y) {
  return (long)__x * __y;
}

static __inline__ __attribute__((__always_inline__)) unsigned long
_mulu32(unsigned int __x, unsigned int __y) {
  return (unsigned long)__x * __y;
}

/* DIVL/DIVLU: quotient or remainder of a 32-bit x by a 16-bit y, where the
   quotient fits 16 bits (otherwise the result is undefined, as TASKING's).
   Written as plain division with that assumed, which the back end makes
   one DIVL/DIVLU: _divu32(x, y) and _modu32(x, y) together divide once,
   and a product (unsigned long)a * b is divided where MULU leaves it. */
static __inline__ __attribute__((__always_inline__)) unsigned int
_divu32(unsigned long __x, unsigned int __y) {
  unsigned long __q = __x / __y;
  __builtin_assume(__q <= 0xFFFFUL);
  return (unsigned int)__q;
}

/* The remainder as x - q * y in 16 bits: the quotient is used, so its bound
   is kept (an assumption about a value nothing else uses is dropped), and
   the back end takes it from MDH. */
static __inline__ __attribute__((__always_inline__)) unsigned int
_modu32(unsigned long __x, unsigned int __y) {
  unsigned long __q = __x / __y;
  __builtin_assume(__q <= 0xFFFFUL);
  return (unsigned int)__x - (unsigned int)__q * __y;
}

static __inline__ __attribute__((__always_inline__)) int
_div32(long __x, int __y) {
  long __q = __x / __y;
  __builtin_assume(__q >= -32768L && __q <= 32767L);
  return (int)__q;
}

static __inline__ __attribute__((__always_inline__)) int
_mod32(long __x, int __y) {
  long __q = __x / __y;
  __builtin_assume(__q >= -32768L && __q <= 32767L);
  return (int)((unsigned int)__x - (unsigned int)__q * (unsigned int)__y);
}

/* Bits of a bit-addressable word, with the bit instructions (atomic). */
/* A plain C bit test, so that a branch on it becomes JB/JNB on the bit in
   memory (JNB 0FD7AH.2) and a constant word gives no inline assembly. */
#define _getbit(operand, bitoffset)                                            \
  ((_Bool)(((operand) >> (bitoffset)) & 1))

/* The back end makes a call of __c166_putbit one instruction on the bit:
   BSET/BCLR for a constant, BMOV from the bit of a word the value is
   (_putbit(_getbit(w, 3), x, 5): BMOV x.5, w.3) or from the carry of an
   unsigned compare, BMOV from bit 0 of the value otherwise. Like the
   inline BSET/BCLR it replaces, it orders the memory accesses around it
   (a call of a function nothing is known of). nomerge: two calls with
   other bits or words are not made one, whose operands would not be
   constants. */
__attribute__((nomerge)) void __c166_putbit(int __value,
                                            volatile void *__operand,
                                            unsigned int __bitoffset);
#define _putbit(value, operand, bitoffset)                                     \
  __c166_putbit((value) ? 1 : 0, (volatile void *)&(operand), (bitoffset))

/* operand = (operand & ~mask) | (value & mask), in one go per byte. BFLDx ORs
 * its data in unmasked, so the value is masked here. */
#define _bfld(operand, mask, value)                                            \
  __asm__ volatile("BFLDL %0, #%1, #%2\n\tBFLDH %0, #%3, #%4" ::"i"(           \
                       &(operand)),                                            \
                   "i"((mask)&0xFF), "i"((value) & (mask)&0xFF),               \
                   "i"(((mask) >> 8) & 0xFF),                                  \
                   "i"((((value) & (mask)) >> 8) & 0xFF)                       \
                   : "memory")

/* Test a semaphore bit and clear (set) it, in one instruction (JBC, JNBS).
 * The result is the bit's old value. */
#define _testclear(semaphore)                                                  \
  ({                                                                           \
    unsigned int __r;                                                          \
    __asm__ volatile("MOV %0, #1\n\tJBC %1, ?TC%=\n\tMOV %0, #0\n?TC%=:"        \
                     : "=&r"(__r)                                              \
                     : "i"(&(semaphore))                                       \
                     : "memory");                                              \
    (_Bool) __r;                                                               \
  })

#define _testset(semaphore)                                                    \
  ({                                                                           \
    unsigned int __r;                                                          \
    __asm__ volatile("MOV %0, #0\n\tJNBS %1, ?TS%=\n\tMOV %0, #1\n?TS%=:"       \
                     : "=&r"(__r)                                              \
                     : "i"(&(semaphore))                                       \
                     : "memory");                                              \
    (_Bool) __r;                                                               \
  })

/* _far and _huge pointers. Both hold a linear address, segment offset and
 * segment (low and high word); _pof and _pag give the page offset and page
 * number of the same address, _mkfp builds one from them. A near pointer is
 * converted through the DPP that selects its page. (TASKING keeps _far
 * pointers as page offset and page number; see docs/c-compiler.md.) */
#define _mkhp(sof, seg)                                                        \
  ((void _huge *)(((unsigned long)(unsigned int)(seg) << 16) |                 \
                  (unsigned int)(sof)))
#define _mksp(sof, seg) _mkhp(sof, seg)
#define _mkfp(pof, pag)                                                        \
  ((void _far *)(((unsigned long)((unsigned int)(pag) >> 2) << 16) |           \
                 ((((unsigned int)(pag) & 3) << 14) |                          \
                  ((unsigned int)(pof) & 0x3FFF))))
#define _sof(p) ((unsigned int)(unsigned long)(const volatile void _huge *)(p))
#define _seg(p)                                                                \
  ((unsigned int)((unsigned long)(const volatile void _huge *)(p) >> 16))
#define _pof(p) (_sof(p) & 0x3FFF)
#define _pag(p) ((_seg(p) << 2) | (_sof(p) >> 14))

#endif /* __C166_H */
