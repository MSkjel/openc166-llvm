// RUN: %clang --target=c166 -mabi=tiny -O2 -S -o - %s | FileCheck %s

// The TASKING C166 keywords and intrinsics. SFRs and SFR bits are used by
// the names the register file (REG167.INC, which every module includes)
// gives them, without EXTRN.

#include <reg167.h>
#include <c166.h>

// CHECK:      $MOD167
// CHECK-NEXT: $INCLUDE(REG167.INC)

_bitword flags;
_bit ready _atbit(flags, 2);
_sfrbit P2_13 _atbit(P2, 13);
const int magic[2] _at(0x6000) = {0x1234, 0x5678};
int fixedvar _at(0xFA80);
volatile int ticks;

// CHECK-LABEL: _sfrs:
// CHECK:       MOV DP2, R{{[0-9]+}}
// CHECK:       BSET P2.12
// CHECK:       BSET P2.13
// CHECK:       BFLDL P2, #0, #0
// CHECK:       BFLDH P2, #15, #5
// CHECK:       BFLDL P2, #240, #48
// CHECK:       BFLDH P2, #0, #0
// CHECK:       BSET _flags.2
// CHECK:       BCLR IEN
void sfrs(void) {
  DP2 = 0x00FF;
  _putbit(1, P2, 12);
  P2_13 = 1;
  _bfld(P2, 0x0F00, 0x0500);
  _bfld(P2, 0x00F0, 0x0F35);
  ready = 1;
  IEN = 0;
}

// Reading a bit: MOV Rn, #0 / BMOV Rn.0, bit.
// CHECK-LABEL: _readbit:
// CHECK:       MOV R4, #0
// CHECK-NEXT:  BMOV R4.0, P2.13
int readbit(void) { return P2_13; }

// An interrupt function saves what it uses (with MDC/MDH/MDL when it
// multiplies, divides or calls), returns with RETI inside PROC TASK, and
// gets a vector at 4 * number.
// CHECK-LABEL: _isr:
// CHECK-NEXT:  _isr?T PROC TASK
// CHECK:       SCXT MDC, #0010H
// CHECK-NEXT:  PUSH MDH
// CHECK-NEXT:  PUSH MDL
// CHECK:       MOV [-R0], R4
// CHECK:       MOV R4, [R0+]
// CHECK:       POP MDL
// CHECK-NEXT:  POP MDH
// CHECK-NEXT:  POP MDC
// CHECK-NEXT:  RETI
// CHECK:       _isr?T ENDP
void _interrupt(0x22) _using(push) isr(void) { ticks = ticks * 11; }

// _using(bank) switches to that register bank as TASKING does: the bank
// inherits the user stack pointer, and the instruction after SCXT CP may
// not use a GPR (the C167's CP pipeline rule). Nothing is pushed.
// CHECK-LABEL: _banked:
// CHECK-NEXT:  _banked?T PROC TASK
// CHECK:       MOV DPP3:ISR_RB, R0
// CHECK-NEXT:  SCXT CP, #DPP3:ISR_RB
// CHECK-NEXT:  NOP
// CHECK-NEXT:  MOV R4, #3
// CHECK-NOT:   [-R0]
// CHECK:       POP CP
// CHECK-NEXT:  RETI
void _interrupt(0x23) _using(ISR_RB) banked(void) { ticks = ticks + 3; }

// A bank shared by two functions is as big as the larger one needs; one
// that calls needs R0-R15.
// CHECK-LABEL: _bankcall:
// CHECK:       SCXT CP, #DPP3:CALL_RB
// CHECK-NEXT:  SCXT MDC, #0010H
// CHECK:       POP MDC
// CHECK-NEXT:  POP CP
// CHECK-NEXT:  RETI
_noinline void ext(void) { ticks = 0; }
void _interrupt(0x24) _using(CALL_RB) bankcall(void) { ext(); }
void _interrupt(0x25) _using(ISR_RB) banked2(void) { ticks = ticks << 1; }

// A function that needs no register does not switch.
// CHECK-LABEL: _nothing:
// CHECK-NEXT:  _nothing?T PROC TASK
// CHECK-NOT:   CP
// CHECK:       RETI
void _interrupt(0x26) _using(ISR_RB) nothing(void) {}

// Inline assembly saves MDC/MDH/MDL only when it changes them: MDL, MDH or
// MDC as a clobber, or a multiply, divide, call or MD register in its text.
// CHECK-LABEL: _asm_nomd:
// CHECK-NOT:   MDC
// CHECK:       RETI
void _interrupt(-1) _using(push) asm_nomd(void) {
  __asm__ volatile("NOP" ::: "memory");
  ticks = ticks + 1;
}
// CHECK-LABEL: _asm_clobber:
// CHECK:       SCXT MDC, #0010H
// CHECK:       POP MDC
// CHECK-NEXT:  RETI
void _interrupt(-1) _using(push) asm_clobber(void) {
  __asm__ volatile("NOP" ::: "MDL", "mdh");
}
// CHECK-LABEL: _asm_mdc:
// CHECK:       SCXT MDC, #0010H
void _interrupt(-1) _using(push) asm_mdc(void) {
  __asm__ volatile("BCLR MDC.4" ::: "MDC");
}
// CHECK-LABEL: _asm_text:
// CHECK:       SCXT MDC, #0010H
void _interrupt(-1) _using(push) asm_text(void) {
  __asm__ volatile("MULU R4, R4" ::: "r4");
}

// CHECK:      C166_AT_6000 SECTION DATA BYTE AT 6000H 'CNEARROM'
// CHECK:      _magic:
// CHECK-NEXT: DW 4660
// CHECK:      C166_BITWORD SECTION DATA BITADDRESSABLE PUBLIC 'CBITWORDS'
// CHECK:      _flags:
// CHECK:      C166_AT_FA80 SECTION DATA BYTE AT 0FA80H 'CNEAR'
// CHECK:      _fixedvar:
// CHECK-NEXT: DSB 2
// CHECK:      CALL_RB REGDEF R0-R15
// CHECK-NEXT: ISR_RB REGDEF R0-R4
// CHECK:      C166_VEC_34 SECTION CODE WORD AT 88H
// CHECK-NEXT: JMPS SEG _isr, SOF _isr

// Bits and SFRs are names in the register file, not externals.
// CHECK-NOT:  EXTRN
