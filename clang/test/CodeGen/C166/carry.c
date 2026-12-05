// RUN: %clang --target=c166 -Os -S -o - %s | FileCheck %s

// Carry, borrow and overflow tests jump on C or V after the ADD or SUB,
// with no 0/1 value and no CMP; saturating arithmetic is the operation, a
// jump and the limit.

// CHECK-LABEL: _sat:
// CHECK:       MOV R4, R12
// CHECK-NEXT:  ADD R4, R13
// CHECK-NEXT:  JMP cc_NC, [[L:.*]]
// CHECK-NEXT:  MOV R4, #65535
// CHECK-NEXT:  [[L]]:
// CHECK-NEXT:  RETS
unsigned sat(unsigned a, unsigned b) { unsigned s = a + b; if (s < a) return 0xFFFF; return s; }

// CHECK-LABEL: _ssub:
// CHECK:       SUB R4, R13
// CHECK-NEXT:  JMP cc_NC,
// CHECK-NEXT:  MOV R4, #0
unsigned ssub(unsigned a, unsigned b) { return a > b ? a - b : 0; }

// A zero-extended word added to a long: ADDC with a constant.
// CHECK-LABEL: _add32:
// CHECK:       ADD R4, R14
// CHECK-NEXT:  ADDC R5, #0
// CHECK-NEXT:  RETS
// CHECK-LABEL: _sub32:
// CHECK:       SUB R4, R14
// CHECK-NEXT:  SUBC R5, #0
unsigned long add32(unsigned long a, unsigned b) { return a + b; }
unsigned long sub32(unsigned long a, unsigned b) { return a - b; }

// 32 bits.
// CHECK-LABEL: _sat32:
// CHECK:       ADD R4, R14
// CHECK-NEXT:  ADDC R5, R15
// CHECK-NEXT:  JMP cc_NC,
// CHECK-NEXT:  MOV R4, #65535
// CHECK-NEXT:  MOV R5, #65535
// CHECK-LABEL: _usub32:
// CHECK:       SUB R4, R14
// CHECK-NEXT:  SUBC R5, R15
// CHECK-NEXT:  JMP cc_NC,
unsigned long sat32(unsigned long a, unsigned long b) { unsigned long s = a + b; return s < a ? 0xFFFFFFFFUL : s; }
unsigned long usub32(unsigned long a, unsigned long b) { return a > b ? a - b : 0; }

// 8 bits: the sum of two bytes is compared with the limit.
// CHECK-LABEL: _sat8:
// CHECK:       ADD R4, R13
// CHECK-NEXT:  CMP R4, #255
// CHECK-NOT:   MOV R{{[0-9]+}}, #1
unsigned char sat8(unsigned char a, unsigned char b) { unsigned char s = a + b; return s < a ? 255 : s; }

// Signed: JMP cc_V, and saturation from the sign of the wrapped result.
// CHECK-LABEL: _sadd:
// CHECK:       ADD R4, R13
// CHECK-NOT:   BMOV
// CHECK:       JMP cc_NV,
// CHECK-LABEL: _ssat:
// CHECK:       ADD R4, R13
// CHECK-NEXT:  JMP cc_NV,
// CHECK:       ASHR R4, #15
// CHECK-NEXT:  XOR R4, #32768
int sadd(int a, int b) { int r; if (__builtin_add_overflow(a, b, &r)) return 99; return r; }
int ssat(int a, int b) { int r; if (__builtin_add_overflow(a, b, &r)) return r < 0 ? 32767 : -32768; return r; }

// The overflow as a value: V into a bit.
// CHECK-LABEL: _bovf:
// CHECK:       ADD R12, R13
// CHECK-NEXT:  MOV R4, #0
// CHECK-NEXT:  BMOV R4.0, V
int bovf(int a, int b, int *p) { return __builtin_add_overflow(a, b, p); }

// Unsigned overflow builtins, with a MOV or a store between the operation
// and the jump.
// CHECK-LABEL: _uo:
// CHECK:       SUB R4, R13
// CHECK-NEXT:  JMP cc_NC,
// CHECK:       MOV R4, #7
// CHECK-LABEL: _uaddbr:
// CHECK:       ADD R13, R12
// CHECK-NEXT:  MOV [R14], R13
// CHECK-NEXT:  MOV R4, #1
// CHECK-NEXT:  JMP cc_C,
unsigned uo(unsigned a, unsigned b) { unsigned r; if (__builtin_sub_overflow(a, b, &r)) return 7; return r; }
int uaddbr(unsigned a, unsigned b, unsigned *p) { if (__builtin_add_overflow(a, b, p)) return 1; return 2; }

// A register copy between the ADD and the branch.
// CHECK-LABEL: _cp:
// CHECK:       ADD R12, R4
// CHECK-NEXT:  JMP cc_C,
unsigned cp(unsigned a, unsigned b) { unsigned s = a + b; unsigned t = b; if (s < a) return t; return s; }
