; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A constant used before and after a call is loaded again after it, not
; kept in a callee-saved register (compiler issue 36).

declare void @w(i16, i16)
declare i16 @s(i16, i16)
@r = global i16 0

; CHECK-LABEL: _save:
; CHECK-NOT:  [-R0]
; CHECK:      MOV R12, #420
; CHECK-NEXT: MOV R13, #1
; CHECK-NEXT: CALLS
; CHECK-NEXT: MOV R12, #420
; CHECK-NEXT: MOV R13, #2
; CHECK-NEXT: CALLS
; CHECK-NOT:  [R0+]
; CHECK:      JMPS
define void @save() {
  call void @w(i16 420, i16 1)
  %v = call i16 @s(i16 420, i16 2)
  store i16 %v, ptr @r
  call void @w(i16 422, i16 2)
  ret void
}

; In another block after a call: an immediate operand there.
; CHECK-LABEL: _join:
; CHECK-NOT:  [-R0]
; CHECK:      CALLS
; CHECK:      ADD R4, #1000
; CHECK-NOT:  [R0+]
; CHECK:      RETS
define i16 @join(i16 %a) {
  %c = call i16 @s(i16 1000, i16 %a)
  %t = icmp eq i16 %c, 0
  br i1 %t, label %x, label %y
x:
  %v = add i16 %c, 1000
  ret i16 %v
y:
  ret i16 0
}
