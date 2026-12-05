; RUN: llc -mtriple=c166 < %s | FileCheck %s
; RUN: llc -mtriple=c166 -O0 < %s | FileCheck %s --check-prefix=O0

; Interprocedural register allocation: a call to a function compiled before
; it in the module clobbers only what that function changes. Functions keep
; saving R6..R9: a local function that left them to its callers would make
; a caller that calls it on a rare path save them on every call.

@a = external global i16
@b = external global i16
@c = external global i16
@d = external global i16

; A leaf that changes R4 alone.
; CHECK-LABEL: _leaf:
; CHECK-NOT:   [-R0]
; CHECK:       RET
define internal i16 @leaf(i16 %x) noinline norecurse {
  %m = mul i16 %x, 3
  %v = load volatile i16, ptr @a
  %r = add i16 %m, %v
  ret i16 %r
}

; %y stays in R13 across the call of leaf, which leaves it.
; CHECK-LABEL: _f:
; CHECK-NOT:   [-R0]
; CHECK:       CALL _leaf
; CHECK-NEXT:  ADD R4, R13
; CHECK-NEXT:  RETS
; O0-LABEL:    _f:
; O0:          MOV [R0{{.*}}], R13
; O0:          CALL _leaf
define i16 @f(i16 %x, i16 %y) {
  %k = call i16 @leaf(i16 %x)
  %r = add i16 %k, %y
  ret i16 %r
}

; A local function with values in R6..R9 across a call saves them.
; CHECK-LABEL: _many:
; CHECK:       MOV [-R0], R6
; CHECK:       CALLS SEG _ext
; CHECK:       MOV R6, [R0+]
; CHECK:       RET
declare void @ext()
define internal i16 @many(i16 %x) noinline norecurse {
  %p = load volatile i16, ptr @a
  call void @ext()
  %r = add i16 %p, %x
  ret i16 %r
}

define i16 @g(i16 %x) {
  %r = call i16 @many(i16 %x)
  ret i16 %r
}

; An interrupt function saves what it and leaf change, not every register a
; call may change.
; CHECK-LABEL: _isr:
; CHECK-NOT:   MOV [-R0], R1
; CHECK:       MOV [-R0], R12
; CHECK-NEXT:  MOV [-R0], R4
; CHECK-NEXT:  MOV R12, NOF _b
; CHECK-NEXT:  CALL _leaf
; CHECK:       MOV R4, [R0+]
; CHECK-NEXT:  MOV R12, [R0+]
; CHECK:       RETI
define void @isr() section ".c166.interrupt.34" {
  %v = load volatile i16, ptr @b
  %l = call i16 @leaf(i16 %v)
  store volatile i16 %l, ptr @c
  ret void
}
