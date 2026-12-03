; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A compare in a block whose one predecessor ends in a lone JMP (a switch
; lowered to compares, the last test made unconditional by an unreachable
; default): the byte-compare reuse in C166FoldLoads looked at two operands
; of that JMP and asserted.

; CHECK-LABEL: _run:
; CHECK:      MOV R4, NOF _flag
; CHECK-NEXT: JMP cc_EQ,
; CHECK:      CALLS SEG _c, SOF _c
@flag = external global i16, align 2

declare void @a() addrspace(3)
declare void @b() addrspace(3)
declare void @c() addrspace(3)

define void @run(i16 noundef %g) addrspace(3) {
entry:
  switch i16 %g, label %sw.default [
    i16 0, label %sw.bb
    i16 1, label %sw.bb1
    i16 2, label %sw.bb2
    i16 3, label %sw.bb3
  ]

sw.bb:
  tail call addrspace(3) void @a()
  br label %sw.epilog

sw.bb1:
  %0 = load i16, ptr @flag, align 2
  %tobool.not = icmp eq i16 %0, 0
  br i1 %tobool.not, label %sw.epilog, label %if.then

if.then:
  tail call addrspace(3) void @c()
  br label %sw.epilog

sw.bb2:
  tail call addrspace(3) void @b()
  br label %sw.epilog

sw.bb3:
  tail call addrspace(3) void @a()
  tail call addrspace(3) void @b()
  br label %sw.epilog

sw.default:
  unreachable

sw.epilog:
  ret void
}
