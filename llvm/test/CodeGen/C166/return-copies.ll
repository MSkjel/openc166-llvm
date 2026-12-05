; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A jump to a short epilogue (two restores and the return) is a copy of it:
; no jump at run time, 4 bytes more than the JMPR. Longer ones are jumped to.

@g = external global i16
declare void @f(i16)
declare void @h()

; CHECK-LABEL: _two:
; CHECK:       JMP cc_EQ, [[BODY:\?LBB[0-9_]+]]
; CHECK-NEXT:  [[OUT:\?LBB[0-9_]+]]:
; CHECK-NEXT:  MOV R6, [R0+]
; CHECK-NEXT:  MOV R7, [R0+]
; CHECK-NEXT:  RETS
; CHECK-NEXT:  [[BODY]]:
; CHECK:       CALLS SEG _h, SOF _h
; CHECK-NEXT:  MOV R6, [R0+]
; CHECK-NEXT:  MOV R7, [R0+]
; CHECK-NEXT:  RETS
define void @two(i16 %a, i16 %b, i16 %c) {
entry:
  %v = load volatile i16, ptr @g
  %z = icmp eq i16 %v, 0
  br i1 %z, label %body, label %out, !prof !0
body:
  call void @f(i16 %a)
  call void @f(i16 %b)
  %k = icmp eq i16 %c, 2
  br i1 %k, label %more, label %out
more:
  call void @h()
  br label %out
out:
  ret void
}

; Three restores and the return: the jump stays.
; CHECK-LABEL: _four:
; CHECK:       CALLS SEG _h, SOF _h
; CHECK-NEXT:  JMP cc_UC
define void @four(i16 %a, i16 %b, i16 %c, i16 %d) {
entry:
  %v = load volatile i16, ptr @g
  %z = icmp eq i16 %v, 0
  br i1 %z, label %body, label %out, !prof !0
body:
  call void @f(i16 %a)
  call void @f(i16 %b)
  call void @f(i16 %c)
  call void @f(i16 %d)
  %k = icmp eq i16 %c, 2
  br i1 %k, label %more, label %out
more:
  call void @h()
  br label %out
out:
  ret void
}

!0 = !{!"branch_weights", i32 1, i32 100}
