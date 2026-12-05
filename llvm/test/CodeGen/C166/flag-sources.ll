; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A test against 0 needs no CMP when the instruction right before it set the
; flags from the register: the load goes down past the moves of the loop's
; values, which neither read nor change it.

; CHECK-LABEL: _word:
; CHECK:       MOV R4, R13
; CHECK:       MOV R14, R4
; CHECK-NEXT:  MOV R5, [R12+]
; CHECK-NEXT:  JMP cc_NE
define i16 @word(ptr %p, i16 %a, i16 %b) {
entry:
  br label %loop
loop:
  %x = phi i16 [%a, %entry], [%y, %loop]
  %y = phi i16 [%b, %entry], [%s, %loop]
  %q = phi ptr [%p, %entry], [%q1, %loop]
  %v = load volatile i16, ptr %q
  %s = add i16 %x, %y
  %q1 = getelementptr i16, ptr %q, i16 1
  %z = icmp eq i16 %v, 0
  br i1 %z, label %exit, label %loop
exit:
  ret i16 %s
}

; CHECK-LABEL: _byte:
; CHECK:       MOV R14, R4
; CHECK-NEXT:  MOVB RL5, [R12+]
; CHECK-NEXT:  JMP cc_NE
define i16 @byte(ptr %p, i16 %a, i16 %b) {
entry:
  br label %loop
loop:
  %x = phi i16 [%a, %entry], [%y, %loop]
  %y = phi i16 [%b, %entry], [%s, %loop]
  %q = phi ptr [%p, %entry], [%q1, %loop]
  %v = load volatile i8, ptr %q
  %s = add i16 %x, %y
  %q1 = getelementptr i8, ptr %q, i16 1
  %z = icmp eq i8 %v, 0
  br i1 %z, label %exit, label %loop
exit:
  ret i16 %s
}

; A volatile load stays before a volatile store.
; CHECK-LABEL: _ordered:
; CHECK:       MOV R5, [R12+]
; CHECK-NEXT:  MOV NOF _x, R13
; CHECK:       CMP R5, #0
; CHECK-NEXT:  JMP cc_NE
@x = external global i16
define i16 @ordered(ptr %p, i16 %a, i16 %b) {
entry:
  br label %loop
loop:
  %x = phi i16 [%a, %entry], [%y, %loop]
  %y = phi i16 [%b, %entry], [%s, %loop]
  %q = phi ptr [%p, %entry], [%q1, %loop]
  %v = load volatile i16, ptr %q
  store volatile i16 %x, ptr @x
  %s = add i16 %x, %y
  %q1 = getelementptr i16, ptr %q, i16 1
  %z = icmp eq i16 %v, 0
  br i1 %z, label %exit, label %loop
exit:
  ret i16 %s
}
