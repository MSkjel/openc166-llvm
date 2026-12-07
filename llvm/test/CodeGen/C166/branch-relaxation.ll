; RUN: llc -mtriple=c166 < %s | FileCheck %s

; JB/JNB reach only about 256 bytes: a jump on a bit over more code than
; that becomes the opposite jump over a generic JMP.

source_filename = "branch-relaxation.c"

@S0RIR = external global i8, section ".c166.bit"

; Where the far target only returns, the return itself (no JMP to it).
; CHECK-LABEL: _far:
; CHECK:       JB S0RIR, ?LBB0_1
; CHECK-NEXT:  RET
; CHECK-NEXT:  ?LBB0_1:
define void @far(ptr %p) {
entry:
  %b = load volatile i8, ptr @S0RIR
  %t = icmp eq i8 %b, 0
  br i1 %t, label %done, label %body
body:
  call void asm sideeffect "NOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP", ""()
  br label %done
done:
  ret void
}

; Near enough: one JNB.
; CHECK-LABEL: _near:
; CHECK:       JNB S0RIR, ?LBB1_2
; CHECK-NOT:   JMP
; CHECK:       RET
define void @near(ptr %p) {
entry:
  %b = load volatile i8, ptr @S0RIR
  %t = icmp eq i8 %b, 0
  br i1 %t, label %done, label %body
body:
  store volatile i16 1, ptr %p
  br label %done
done:
  ret void
}

; A far target that does more than return: the JMP.
; CHECK-LABEL: _farwork:
; CHECK:       JB S0RIR, ?LBB2_1
; CHECK-NEXT:  JMP cc_UC, ?LBB2_2
define void @farwork(ptr %p) {
entry:
  %b = load volatile i8, ptr @S0RIR
  %t = icmp eq i8 %b, 0
  br i1 %t, label %done, label %body
body:
  call void asm sideeffect "NOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP\0ANOP", ""()
  br label %done
done:
  store volatile i16 2, ptr %p
  ret void
}

; A bit test before a jump to a return, out of range of its target (here the
; inline division counts as four instructions of the longest size): the return
; is copied after relaxation, not before (a block with a return after its bit
; test is not analyzable, which relaxing the test needs).
; CHECK-LABEL: _bitret:
; CHECK:       JNB R4.0, ?LBB3_1
; CHECK-NEXT:  RETS
define fastcc void @bitret(i16 %0, i16 %1, i1 %c0, i32 %v0, i32 %v1, i32 %v2, i1 %c1, i32 %v3) !prof !0 {
entry:
  br i1 %c0, label %test, label %work, !prof !1
test:
  %n = sub i32 0, %v0
  %c = icmp slt i32 1, %n
  %unused = select i1 false, i1 false, i1 %c
  br i1 %c, label %out, label %work
work:
  %lo = icmp sgt i32 -16384, %v1
  %m = tail call i32 @llvm.smax.i32(i32 1, i32 %v3)
  %s = select i1 %lo, i32 0, i32 %m
  %d = select i1 %c1, i16 0, i16 1
  %s8 = shl i32 %s, 8
  %s1 = add i32 %s8, 1
  %r = sub i32 %s1, %v2
  %neg = icmp slt i32 %r, 0
  %q = tail call i16 asm "MOV MDL, $1\0A\09MOV MDH, $2\0A\09DIVLU $3\0A\09MOV $0, MDL", "=r,r,r,r,~{MDL},~{MDH},~{MDC}"(i16 0, i16 0, i16 %d)
  %qz = zext i16 %q to i32
  %res = select i1 %neg, i32 0, i32 %qz
  store i32 %res, ptr null, align 2
  ret void
out:
  ret void
}

declare i32 @llvm.smax.i32(i32, i32)

!0 = !{!"function_entry_count", i64 18892}
!1 = !{!"branch_weights", i32 6211, i32 9193}
