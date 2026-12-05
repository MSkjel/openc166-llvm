; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A byte read in one block and extended in the next (the load hoisted over
; a bit test) is MOVBZ Rw, mem, not MOVB and MOVBZ; and a far byte load's
; MOVB gives the flags a test for 0 needs.

@w = external global i16
@c = external global i8
declare void @r()

; CHECK-LABEL: _hoisted:
; CHECK:      JNB R4.4
; CHECK:      MOVBZ R4, NOF _c
; CHECK-NEXT: JMP cc_EQ
define void @hoisted() {
  %w = load i16, ptr @w, align 2
  %b = and i16 %w, 4096
  %t = icmp ne i16 %b, 0
  %c = load i8, ptr @c, align 1
  %n = icmp ne i8 %c, 0
  %both = select i1 %t, i1 %n, i1 false
  br i1 %both, label %then, label %end
then:
  call void @r()
  br label %end
end:
  ret void
}

; CHECK-LABEL: _far_byte:
; CHECK:      EXTS R13, #1
; CHECK-NEXT: MOVB RL4, [R12]
; CHECK-NEXT: JMP cc_EQ
define void @far_byte(i16 %o, i16 %p) {
  %lo = zext i16 %o to i32
  %hi = zext i16 %p to i32
  %h = shl i32 %hi, 16
  %a = or i32 %h, %lo
  %fp = inttoptr i32 %a to ptr addrspace(1)
  %v = load i8, ptr addrspace(1) %fp, align 1
  %z = icmp eq i8 %v, 0
  br i1 %z, label %end, label %then
then:
  call void @r()
  br label %end
end:
  ret void
}
