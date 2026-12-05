; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; x++ after a join whose paths read x already (GVN made the value a PHI of
; those reads): x read again at the update, so it is SUBB x, ONES in memory.

@f = global i8 0
declare void @g()

; CHECK-LABEL: _tick:
; CHECK:      CALLS
; CHECK:      SUBB NOF _f, ONES
; CHECK-NEXT: RETS
define void @tick() {
entry:
  %a = load i8, ptr @f, align 1
  %t = trunc i8 %a to i1
  br i1 %t, label %call, label %end
call:
  call void @g()
  %b = load i8, ptr @f, align 1
  br label %end
end:
  %v = phi i8 [ %a, %entry ], [ %b, %call ]
  %n = add i8 %v, 1
  store i8 %n, ptr @f, align 1
  ret void
}
