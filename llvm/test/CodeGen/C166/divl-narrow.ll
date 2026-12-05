; RUN: llc -mtriple=c166 -target-abi=tiny < %s | FileCheck %s

; Issue 43: DIVL/DIVLU for any divisor known to fit 16 bits (a byte
; extended, not only a word), and for a constant divisor whose quotient
; bound InstCombine has moved onto the dividend (q = x / 3 with
; -32768 <= q <= 32767 becomes -98307 < x < 98304). x - q * 3, which
; InstCombine writes x + q * -3, is the remainder from MDH.

target datalayout = "e-m:o-p:16:16-p1:32:16-p2:32:16-p3:32:16-p4:16:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

; _divu32(x, n) with an unsigned char n.
; CHECK-LABEL: _byte_div:
; CHECK: DIVLU
; CHECK-NOT: CALL
; CHECK: RET
define i16 @byte_div(i32 %x, i8 %n) {
  %nz = zext i8 %n to i32
  %q = udiv i32 %x, %nz
  %c = icmp ult i32 %q, 65536
  call void @llvm.assume(i1 %c)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; _div32(x, n) with a signed char n.
; CHECK-LABEL: _sbyte_div:
; CHECK: DIVL
; CHECK-NOT: CALL
; CHECK: RET
define i16 @sbyte_div(i32 %x, i8 %n) {
  %ns = sext i8 %n to i32
  %q = sdiv i32 %x, %ns
  %c1 = icmp sgt i32 %q, -32769
  call void @llvm.assume(i1 %c1)
  %c2 = icmp slt i32 %q, 32768
  call void @llvm.assume(i1 %c2)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; A masked divisor (known to fit without an extension).
; CHECK-LABEL: _masked_div:
; CHECK: DIVLU
; CHECK-NOT: CALL
; CHECK: RET
define i16 @masked_div(i32 %x, i32 %d) {
  %m = and i32 %d, 1023
  %q = udiv i32 %x, %m
  %c = icmp ult i32 %q, 65536
  call void @llvm.assume(i1 %c)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; _div32(_mul32(a, b), 3) as InstCombine leaves it: MUL, then DIVL.
; CHECK-LABEL: _by3:
; CHECK: MOV [[D:R[0-9]+]], #3
; CHECK: MUL
; CHECK-NEXT: DIVL [[D]]
; CHECK-NEXT: MOV R4, MDL
; CHECK-NOT: CALL
; CHECK: RET
define i16 @by3(i16 %a, i16 %b) {
  %as = sext i16 %a to i32
  %bs = sext i16 %b to i32
  %p = mul nsw i32 %bs, %as
  %q = sdiv i32 %p, 3
  %c1 = icmp sgt i32 %p, -98307
  call void @llvm.assume(i1 %c1)
  %c2 = icmp slt i32 %p, 98304
  call void @llvm.assume(i1 %c2)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; _divu32(_mulu32(a, b), 3).
; CHECK-LABEL: _ubyc:
; CHECK: MULU
; CHECK-NEXT: DIVLU
; CHECK-NEXT: MOV R4, MDL
; CHECK-NOT: CALL
; CHECK: RET
define i16 @ubyc(i16 %a, i16 %b) {
  %az = zext i16 %a to i32
  %bz = zext i16 %b to i32
  %p = mul nuw i32 %bz, %az
  %q = udiv i32 %p, 3
  %c = icmp ult i32 %p, 196608
  call void @llvm.assume(i1 %c)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; _modu32(_mulu32(a, b), 3): x + q * -3 is the remainder.
; CHECK-LABEL: _rem3:
; CHECK: MULU
; CHECK-NEXT: DIVLU
; CHECK-NEXT: MOV R4, MDH
; CHECK-NOT: MUL
; CHECK-NOT: CALL
; CHECK: RET
define i16 @rem3(i16 %a, i16 %b) {
  %az = zext i16 %a to i32
  %bz = zext i16 %b to i32
  %p = mul nuw i32 %bz, %az
  %q = udiv i32 %p, 3
  %c = icmp ult i32 %p, 196608
  call void @llvm.assume(i1 %c)
  %p16 = trunc i32 %p to i16
  %q16 = trunc i32 %q to i16
  %qn = mul i16 %q16, -3
  %r = add i16 %qn, %p16
  ret i16 %r
}

; The remainder plus something else: z + MDH.
; CHECK-LABEL: _rem3_plus:
; CHECK: DIVLU
; CHECK-NEXT: MOV R4, MDH
; CHECK-NEXT: ADD R4,
; CHECK-NOT: MUL
; CHECK: RET
define i16 @rem3_plus(i16 %a, i16 %b, i16 %z) {
  %az = zext i16 %a to i32
  %bz = zext i16 %b to i32
  %p = mul nuw i32 %bz, %az
  %q = udiv i32 %p, 3
  %c = icmp ult i32 %p, 196608
  call void @llvm.assume(i1 %c)
  %p16 = trunc i32 %p to i16
  %q16 = trunc i32 %q to i16
  %qn = mul i16 %q16, -3
  %s = add i16 %p16, %z
  %r = add i16 %s, %qn
  ret i16 %r
}

; A dividend bound one too wide (x / 3 may be 65536): no DIVLU.
; CHECK-LABEL: _too_wide:
; CHECK-NOT: DIVLU
; CHECK: RET
define i16 @too_wide(i32 %x) {
  %q = udiv i32 %x, 3
  %c = icmp ult i32 %x, 196609
  call void @llvm.assume(i1 %c)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

; A divisor that may not fit 16 bits: the library.
; CHECK-LABEL: _wide_divisor:
; CHECK-NOT: DIVLU
; CHECK: __udivsi3
define i16 @wide_divisor(i32 %x, i32 %d) {
  %m = and i32 %d, 131071
  %q = udiv i32 %x, %m
  %c = icmp ult i32 %q, 65536
  call void @llvm.assume(i1 %c)
  %q16 = trunc i32 %q to i16
  ret i16 %q16
}

declare void @llvm.assume(i1)
