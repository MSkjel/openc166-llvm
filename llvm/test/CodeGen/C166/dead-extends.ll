; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A byte read or a constant, stored as a byte after the join: no MOVBZ of
; the byte, whose high byte nothing reads.

@flag = external global i16
@src = external global [4 x i8]
@dst = external global i8

; CHECK-LABEL: _pick:
; CHECK-NOT:  MOVBZ R{{[0-9]+}}, RL
; CHECK:      MOVB NOF _dst, RL
; CHECK:      RETS
define void @pick(i16 %i) {
entry:
  %f = load volatile i16, ptr @flag, align 2
  %t = icmp eq i16 %f, 0
  br i1 %t, label %load, label %join
load:
  %p = getelementptr i8, ptr @src, i16 %i
  %v = load i8, ptr %p, align 1
  %z = zext i8 %v to i16
  br label %join
join:
  %x = phi i16 [ %z, %load ], [ 3, %entry ]
  %b = trunc i16 %x to i8
  store i8 %b, ptr @dst, align 1
  ret void
}

; The extended byte as an address ([R4+#d] of the next MOVB): a word read,
; the MOVBZ stays.
@tab = external global [256 x i8]
; CHECK-LABEL: _index:
; CHECK:      MOVBZ R4, RL4
; CHECK-NEXT: MOVB RL4, [R4+#NOF _tab]
define i16 @index(i16 %i) {
  %b = and i16 %i, 255
  %p = getelementptr i8, ptr @tab, i16 %b
  %v = load i8, ptr %p, align 1
  %z = zext i8 %v to i16
  ret i16 %z
}
