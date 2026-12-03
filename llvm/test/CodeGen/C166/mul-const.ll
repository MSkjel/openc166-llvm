; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A word multiply by (2^n +- 1) << m is shifts and an add or subtract; other
; constants use the MDU.

; CHECK-LABEL: _mul5:
; CHECK-NOT:   MUL
; CHECK:       SHL R{{[0-9]+}}, #2
; CHECK:       ADD
define i16 @mul5(i16 %a) {
  %r = mul i16 %a, 5
  ret i16 %r
}

; CHECK-LABEL: _mul6:
; CHECK-NOT:   MUL
; CHECK:       SHL
; CHECK:       ADD
define i16 @mul6(i16 %a) {
  %r = mul i16 %a, 6
  ret i16 %r
}

; CHECK-LABEL: _mulm7:
; CHECK-NOT:   MUL
; CHECK:       SHL R{{[0-9]+}}, #3
; CHECK:       SUB
define i16 @mulm7(i16 %a) {
  %r = mul i16 %a, -7
  ret i16 %r
}

; CHECK-LABEL: _mul22:
; CHECK:       MUL
define i16 @mul22(i16 %a) {
  %r = mul i16 %a, 22
  ret i16 %r
}
