; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A bool read (0 or 1) tested against 1 is tested against 0 instead: the
; MOVBZ that reads it has set Z, so no compare is left.

target datalayout = "e-m:o-P3-p:16:16-p1:32:16-p2:32:16-p3:32:16-p4:16:16-p5:32:16:16:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

@busy = global i8 0, align 1
@x = global i16 0, align 2

; CHECK-LABEL: _f?F PROC FAR
; CHECK:      MOVBZ R4, NOF _busy
; CHECK-NEXT: JMP cc_EQ,
define void @f() addrspace(3) {
entry:
  %b = load volatile i8, ptr @busy, align 1, !range !0
  %t = trunc nuw i8 %b to i1
  br i1 %t, label %then, label %end

then:
  store volatile i16 1, ptr @x, align 2
  br label %end

end:
  ret void
}

; CHECK-LABEL: _g?F PROC FAR
; CHECK:      MOVBZ R4, NOF _busy
; CHECK-NEXT: JMP cc_NE,
; CHECK-NOT:  CMP
define void @g() addrspace(3) {
entry:
  %b = load volatile i8, ptr @busy, align 1, !range !0
  %c = icmp ne i8 %b, 1
  br i1 %c, label %then, label %end

then:
  store volatile i16 1, ptr @x, align 2
  br label %end

end:
  ret void
}

!0 = !{i8 0, i8 2}
