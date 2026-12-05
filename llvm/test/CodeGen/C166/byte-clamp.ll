; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; min(*p + c, 80H) stored as a byte: the select needs only the low byte of
; the sum, so its compare with 80H is a CMPB (no MOVBZ).

; CHECK-LABEL: _clamp:
; CHECK:      ADD R{{[0-9]+}}, R{{[0-9]+}}
; CHECK-NEXT: CMPB RL{{[0-9]+}}, #128
; CHECK-NOT:  MOVBZ
; CHECK:      RETS
define void @clamp(ptr %p, i8 %c) {
  %v = load i8, ptr %p, align 1
  %a = add i8 %v, %c
  %m = call i8 @llvm.umin.i8(i8 %a, i8 -128)
  store i8 %m, ptr %p, align 1
  ret void
}
