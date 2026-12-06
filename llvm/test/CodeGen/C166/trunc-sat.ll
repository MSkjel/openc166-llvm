; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A 32-bit value clamped to the 16-bit range and truncated: the low word when
; the high word is its extension, else the limit from the high word's sign.

; CHECK-LABEL: _s16?F PROC
; CHECK:      MOV R4, R12
; CHECK-NEXT: MOV R5, R4
; CHECK-NEXT: ASHR R5, #15
; CHECK-NEXT: CMP R13, R5
; CHECK-NEXT: JMP cc_EQ,
; CHECK:      ASHR R13, #15
; CHECK-NEXT: XOR R13, #32767
define i16 @s16(i32 %x) {
  %a = call i32 @llvm.smax.i32(i32 %x, i32 -32768)
  %b = call i32 @llvm.smin.i32(i32 %a, i32 32767)
  %t = trunc i32 %b to i16
  ret i16 %t
}

; CHECK-LABEL: _u16?F PROC
; CHECK:      MOV R4, R12
; CHECK-NEXT: CMP R13, #0
; CHECK-NEXT: JMP cc_EQ,
; CHECK:      ASHR R13, #15
; CHECK-NEXT: CPL R13
define i16 @u16(i32 %x) {
  %a = call i32 @llvm.smin.i32(i32 %x, i32 65535)
  %b = call i32 @llvm.smax.i32(i32 %a, i32 0)
  %t = trunc i32 %b to i16
  ret i16 %t
}
