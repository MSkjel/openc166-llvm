// c166_regparam("Rn") and c166_return("Rn"): arguments and results in other
// registers than R12-R15 and R4, for assembly interfaces (issue 41).
// RUN: %clang_cc1 -triple c166 -Os -emit-llvm -o - %s | FileCheck --check-prefix=IR %s
// RUN: %clang_cc1 -triple c166 -Os -S -o - %s | FileCheck %s
// RUN: %clang_cc1 -triple c166 -Os -fsyntax-only -verify=bad -DBAD %s

void ext(unsigned bank __attribute__((c166_regparam("R9"))));
unsigned get(void) __attribute__((c166_return("R8")));
unsigned long lget(void) __attribute__((c166_return("R6")));

// IR: declare void @ext(i16 noundef "c166-reg"="R9")
// IR: "c166-return"="R8"

// The argument in R9, which the callee may use up: saved around the call.
// CHECK-LABEL: _caller:
// CHECK:      MOV [-R0], R9
// CHECK:      MOV R9, R12
// CHECK-NEXT: CALL{{S?}}
// CHECK:      MOV R9, [R0+]
void caller(unsigned x) { ext(x + 1); }

// A register parameter takes no place in R12-R15: b is the first in R12.
// CHECK-LABEL: _call2:
// CHECK:       MOV R9, R13
// CHECK-NOT:   R12
// CHECK:       CALL
void two(unsigned a __attribute__((c166_regparam("R9"))), unsigned b);
void call2(unsigned x, unsigned y) { two(y, x); }

// A byte parameter in R8: its upper byte is not trusted.
// CHECK-LABEL: _slot:
// CHECK:       MOVBZ R4, RL{{[0-9]+}}
unsigned slot(unsigned code, unsigned char s __attribute__((c166_regparam("R8")))) {
  return code ? code : s;
}

// The result from R8; R8 is saved for this function's caller.
// CHECK-LABEL: _useget:
// CHECK:       MOV [-R0], R8
// CHECK:       MOV R4, R8
// CHECK-NOT:   R9
// CHECK:       RET
unsigned useget(void) { return get() + 1; }

// A result returned in R8: not saved and restored over it.
// CHECK-LABEL: _ret8:
// CHECK-NOT:   [-R0]
// CHECK:       MOV R8, MDL
// CHECK-NEXT:  RET
unsigned ret8(unsigned a) __attribute__((c166_return("R8")));
unsigned ret8(unsigned a) { return a * 11; }

// A long result in R6:R7.
// CHECK-LABEL: _luse:
// CHECK:       MOV R4, R6
// CHECK:       MOV R5, R7
unsigned long luse(void) { return lget() + 1; }

#ifdef BAD
void bad(unsigned x __attribute__((c166_regparam("R16")))); // bad-warning {{argument not supported: R16}}
#endif
