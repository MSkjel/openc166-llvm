// RUN: %clang --target=c166 -mabi=tiny -Os -S -o - %s | FileCheck %s

// Instruction choices of the C166 back end (milestone 5).

#include <reg167.h>

#define FLAG (*(volatile unsigned char *)0xE79D)
volatile int counter;
_bitword bw;

// Waiting on an SFR bit is one JB/JNB.
// CHECK-LABEL: _wait:
// CHECK:       JNB S0RIR,
// CHECK-NOT:   BMOV
void wait(void) {
  while (!S0RIR)
    ;
}

// Testing a register bit, and the sign bit, are JB/JNB too.
// CHECK-LABEL: _odd:
// CHECK:       J{{N?}}B R12.0,
int odd(int x) { return (x & 1) ? 10 : 20; }
// CHECK-LABEL: _neg:
// CHECK:       JNB R12.15,
int neg(int x) {
  if (x < 0)
    counter++;
  return 0;
}

// One bit of a bit-addressable SFR or _bitword: BSET, BCLR, BMOVN.
// CHECK-LABEL: _bits:
// CHECK:       BSET P3.10
// CHECK:       BCLR DP3.11
// CHECK:       BMOVN _bw.4, _bw.4
// CHECK-NOT:   MOV
// CHECK:       RET
void bits(void) {
  P3 |= 0x0400;
  DP3 &= ~0x0800;
  bw ^= 0x0010;
}

// Read-modify-write straight on memory, as TASKING does it.
// CHECK-LABEL: _rmw:
// CHECK:       XORB 0E79DH, RL{{[0-9]}}
// CHECK:       ADD _counter, R12
void rmw(int x) {
  FLAG ^= 8;
  counter += x;
}

// A byte from a fixed address: MOVBZ Rd, mem.
// CHECK-LABEL: _flag:
// CHECK:       MOVBZ R4, 0E79DH
unsigned flag(void) { return FLAG; }

// No CMP after an instruction that set the flags from the same register.
// CHECK-LABEL: _countdown:
// CHECK:       SUB R12, #1
// CHECK-NEXT:  JMP cc_EQ,
// CHECK:       SUB _counter, ONES
int countdown(int n) {
  while (--n)
    counter++;
  return 0;
}

// Loads that step a pointer, added from memory: ADD Rd, [Rw+] (Rw in
// R1..R3), and the counter stepped and tested by CMPD1.
// CHECK-LABEL: _sum:
// CHECK:       ADD R{{[0-9]+}}, [R{{[1-3]}}+]
// CHECK-NEXT:  CMPD1 R{{[0-9]+}}, #1
int sum(const int *p, int n) {
  int s = 0;
  while (n--)
    s += *p++;
  return s;
}
