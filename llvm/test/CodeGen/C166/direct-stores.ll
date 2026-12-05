; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A store through a select of near addresses (SimplifyCFG's merge of
; if (f) a = 0; else b = 0;) goes back to a direct store on each path
; (compiler issue 39).

@a = external global i8
@b = external global i8

; CHECK-LABEL: _f:
; CHECK:      JB 0FD8EH.2, [[A:\?LBB[0-9_]+]]
; CHECK:      MOVB NOF _b, ZEROS
; CHECK-NEXT: RETS
; CHECK:      [[A]]:
; CHECK-NEXT: MOVB NOF _a, ZEROS
; CHECK-NOT:  [R
define void @f() {
  %w = load volatile i16, ptr inttoptr (i16 -626 to ptr), align 2
  %m = and i16 %w, 4
  %z = icmp eq i16 %m, 0
  %p = select i1 %z, ptr @b, ptr @a
  store i8 0, ptr %p, align 1
  ret void
}

; Constant addresses, a value: MOV mem, R12 on each path.
; CHECK-LABEL: _g:
; CHECK:      MOV 0F100H, R12
; CHECK:      MOV 0F102H, R12
define void @g(i16 %x) {
  %c = icmp ugt i16 %x, 5
  %p = select i1 %c, ptr inttoptr (i16 -3840 to ptr), ptr inttoptr (i16 -3838 to ptr)
  store i16 %x, ptr %p, align 2
  ret void
}

; A pointer argument among them: left as it is.
; CHECK-LABEL: _h:
; CHECK:      MOVB [R{{[0-9]+}}],
define void @h(i1 %c, ptr %q) {
  %p = select i1 %c, ptr @a, ptr %q
  store i8 1, ptr %p, align 1
  ret void
}
