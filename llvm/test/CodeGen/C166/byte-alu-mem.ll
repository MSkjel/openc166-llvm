; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A byte from a global or a fixed address added to (taken from, and-ed,
; or-ed, xor-ed with) a byte: ADDB Rb, mem, not MOVB then a word ADD.

@inc = external global i8

; CHECK-LABEL: _add:
; CHECK:       ADDB RL4, NOF _inc
; CHECK-NEXT:  RET
define i8 @add(i8 %a) {
  %b = load i8, ptr @inc
  %r = add i8 %a, %b
  ret i8 %r
}

; CHECK-LABEL: _sub:
; CHECK:       SUBB RL4, 1D0H
define i8 @sub(i8 %a) {
  %b = load volatile i8, ptr inttoptr (i16 464 to ptr)
  %r = sub i8 %a, %b
  ret i8 %r
}

; CHECK-LABEL: _or:
; CHECK:       ORB RL4, NOF _inc
define i8 @or(i8 %a) {
  %b = load i8, ptr @inc
  %r = or i8 %b, %a
  ret i8 %r
}

; The whole word wanted: no byte instruction.
; CHECK-LABEL: _wide:
; CHECK:       MOVBZ R{{[0-9]+}}, NOF _inc
; CHECK-NOT:   ADDB
define i16 @wide(i16 %a) {
  %b = load i8, ptr @inc
  %z = zext i8 %b to i16
  %r = add i16 %a, %z
  ret i16 %r
}
