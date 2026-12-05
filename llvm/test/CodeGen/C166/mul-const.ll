; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A multiply by (2^n +- 1) << m is shifts and an add or subtract, of words
; or of longs (ADD/ADDC, SUB/SUBC); other constants use the MDU.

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

; A word widened and multiplied by 3, as ((uint32_t)us * 3 + 8) >> 4.
; CHECK-LABEL: _ticks:
; CHECK-NOT:   MUL
; CHECK:       MOV R5, R12
; CHECK-NEXT:  SHR R5, #15
; CHECK-NEXT:  MOV R4, R12
; CHECK-NEXT:  SHL R4, #1
; CHECK-NEXT:  ADD R4, R12
; CHECK-NEXT:  ADDC R5, #0
define i16 @ticks(i16 %us) {
  %w = zext i16 %us to i32
  %m = mul nuw nsw i32 %w, 3
  %a = add nuw nsw i32 %m, 8
  %s = lshr i32 %a, 4
  %r = trunc i32 %s to i16
  ret i16 %r
}

; CHECK-LABEL: _long15:
; CHECK-NOT:   MUL
; CHECK:       SHL R4, #4
; CHECK-NEXT:  SUB R4, R12
; CHECK-NEXT:  SUBC R5, R13
define i32 @long15(i32 %a) {
  %r = mul i32 %a, 15
  ret i32 %r
}

; CHECK-LABEL: _long22:
; CHECK:       MUL
define i32 @long22(i32 %a) {
  %r = mul i32 %a, 22
  ret i32 %r
}
