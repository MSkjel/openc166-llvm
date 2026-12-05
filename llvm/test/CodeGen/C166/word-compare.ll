; RUN: llc -mtriple=c166 -target-abi=tiny < %s | FileCheck %s

; 32-bit compares as compares of words, |a - b|, and a difference with its
; sign from one SUB.

target datalayout = "e-m:o-p:16:16-p1:32:16-p2:32:16-p3:32:16-p4:16:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

; Bit 31 of an unsigned 16 x 16 product, which InstCombine writes as
; p <s -131070 from p's range: JNB on the high word (the constant on the
; other side).
; CHECK-LABEL: _q15:
; CHECK: MULU
; CHECK-NOT: CMP
; CHECK: JNB {{R[0-9]+}}.15,
define i16 @q15(i16 %a, i16 %b) {
  %az = zext i16 %a to i32
  %bz = zext i16 %b to i32
  %p = mul nuw i32 %bz, %az
  %c = icmp slt i32 %p, -131070
  %s = lshr i32 %p, 15
  %t = trunc i32 %s to i16
  %r = select i1 %c, i16 -1, i16 %t
  ret i16 %r
}

; (p >> 23) + 1 <u 2: the high word in -128..127.
; CHECK-LABEL: _q23:
; CHECK: ADD [[H:R[0-9]+]], #128
; CHECK: CMP [[H]], #256
; CHECK-NEXT: BMOV USR0, C
define i1 @q23(i32 %p) {
  %s = ashr i32 %p, 23
  %a = add nsw i32 %s, 1
  %c = icmp ult i32 %a, 2
  ret i1 %c
}

; Fits 16 bits signed: hi == lo >> 15.
; CHECK-LABEL: _fits:
; CHECK: ASHR [[L:R[0-9]+]], #15
; CHECK: CMP R13, [[L]]
define i1 @fits(i32 %q) {
  %a = add i32 %q, 32768
  %c = icmp ult i32 %a, 65536
  ret i1 %c
}

; Two longs: the high words (strictly), their inequality, the low words.
; CHECK-LABEL: _lt:
; CHECK: CMP R13, R15
; CHECK-NEXT: JMP cc_SGE,
; CHECK-NOT: CMP
; CHECK: JMP cc_NE,
; CHECK: CMP R12, R14
; CHECK-NEXT: JMP cc_ULT,
define i16 @lt(i32 %a, i32 %b, i16 %x) {
  %c = icmp slt i32 %a, %b
  br i1 %c, label %t, label %f
t:
  ret i16 %x
f:
  ret i16 7
}

; CHECK-LABEL: _abdu:
; CHECK: SUB R4, R13
; CHECK-NEXT: JMP cc_NC,
; CHECK-NEXT: NEG R4
define i16 @abdu(i16 %a, i16 %b) {
  %c = icmp ult i16 %a, %b
  %d1 = sub i16 %b, %a
  %d2 = sub i16 %a, %b
  %r = select i1 %c, i16 %d1, i16 %d2
  ret i16 %r
}

; CHECK-LABEL: _abs:
; CHECK: JNB R4.15,
; CHECK-NEXT: NEG R4
define i16 @abs(i16 %a) {
  %r = call i16 @llvm.abs.i16(i16 %a, i1 false)
  ret i16 %r
}

; y1 >= y0 ? y1 - y0 : y0 - y1: one SUB, its carry, NEG.
; CHECK-LABEL: _diff:
; CHECK: SUB [[D:R[0-9]+]], R12
; CHECK-NEXT: JMP cc_ULT,
; CHECK: NEG [[D]]
define i16 @diff(i16 %y0, i16 %y1, i16 %f) {
  %c = icmp uge i16 %y1, %y0
  br i1 %c, label %up, label %down
up:
  %d = sub i16 %y1, %y0
  %m = mul i16 %d, %f
  ret i16 %m
down:
  %e = sub i16 %y0, %y1
  %n = mul i16 %e, %f
  %o = add i16 %n, 1
  ret i16 %o
}

; l < 0 ? max(a, l) : min(a, l): the sign of l first, one compare a path.
; CHECK-LABEL: _lim:
; CHECK: JB R13.15,
; CHECK: CMP
; CHECK: CMP
; CHECK-NOT: CMP
define i16 @lim(i16 %a, i16 %l) {
  %c = icmp slt i16 %l, 0
  %mx = call i16 @llvm.smax.i16(i16 %a, i16 %l)
  %mn = call i16 @llvm.smin.i16(i16 %a, i16 %l)
  %r = select i1 %c, i16 %mx, i16 %mn
  ret i16 %r
}

declare i16 @llvm.abs.i16(i16, i1)
declare i16 @llvm.smax.i16(i16, i16)
declare i16 @llvm.smin.i16(i16, i16)
