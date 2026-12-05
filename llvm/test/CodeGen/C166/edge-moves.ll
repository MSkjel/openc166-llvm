; RUN: llc -mtriple=c166 -target-abi=tiny < %s | FileCheck %s

; After a search loop, a compare of the same operands reuses the loop's
; flags, which only works when the branch comes first in its block: a
; select's constant (MOV R4, #0) moves onto the edge that needs it, here a
; block of its own that repeats the return.

; CHECK-LABEL: _eqw:
; CHECK:      CMP R13, R5
; CHECK-NEXT: JMP cc_ULT,
; CHECK-NOT:  CMP
; CHECK:      JMP cc_NE, [[RET:\?LBB[0-9_]+]]
; CHECK-NOT:  CMP
; CHECK:      MOV R4, #0
; CHECK:      [[RET]]:
; CHECK-NEXT: RET

; Two selects on the same condition: one branch for both, which the
; loop's compare serves.
; CHECK-LABEL: _eqn:
; CHECK:      JMP cc_ULT,
; CHECK-NOT:  CMP
; CHECK:      JMP cc_EQ, [[EQ:\?LBB[0-9_]+]]
; CHECK-NOT:  CMP
; CHECK:      MOV R5, #1
; CHECK-NEXT: MOV R4, #7
; CHECK:      [[EQ]]:
; CHECK-NEXT: MOV R5, #5
; CHECK-NEXT: MOV R4, #3
; CHECK-NOT:  CMP

@g = global i16 0, align 2
define i16 @eqw(ptr noundef %p, i16 noundef %x) {
entry:
  br label %do.body
do.body:                                          ; preds = %do.body, %entry
  %p.addr.0 = phi ptr [ %p, %entry ], [ %incdec.ptr, %do.body ]
  %incdec.ptr = getelementptr inbounds i8, ptr %p.addr.0, i16 -2
  %0 = load i16, ptr %incdec.ptr, align 2
  %cmp = icmp ult i16 %x, %0
  br i1 %cmp, label %do.body, label %do.end
do.end:                                           ; preds = %do.body
  %cmp1 = icmp eq i16 %x, %0
  %1 = ptrtoint ptr %incdec.ptr to i16
  %cond = select i1 %cmp1, i16 0, i16 %1
  ret i16 %cond
}
define range(i16 3, 8) i16 @eqn(ptr nofree noundef readonly captures(none) %p, i8 noundef zeroext %x) {
entry:
  br label %do.body
do.body:                                          ; preds = %do.body, %entry
  %p.addr.0 = phi ptr [ %p, %entry ], [ %incdec.ptr, %do.body ]
  %incdec.ptr = getelementptr inbounds i8, ptr %p.addr.0, i16 -1
  %0 = load i8, ptr %incdec.ptr, align 1
  %cmp = icmp ult i8 %x, %0
  br i1 %cmp, label %do.body, label %do.end
do.end:                                           ; preds = %do.body
  %cmp5 = icmp eq i8 %x, %0
  %. = select i1 %cmp5, i16 5, i16 1
  %.9 = select i1 %cmp5, i16 3, i16 7
  store i16 %., ptr @g, align 2
  ret i16 %.9
}
