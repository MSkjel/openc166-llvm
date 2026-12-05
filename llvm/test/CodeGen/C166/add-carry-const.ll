; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; x + k overflowed when the sum is below k: the branch takes the ADD's
; carry, and x is not kept for a compare (compiler issue 26, as written in
; Div_Ratio_U8_Sat).

declare i16 @div(i16)

; CHECK-LABEL: _ratio:
; CHECK:      CALLS
; CHECK-NEXT: ADD R4, #128
; CHECK-NOT:  CMP
; CHECK:      JMP cc_C
define i16 @ratio(i16 %a) {
  %q = call i16 @div(i16 %a)
  %o = call { i16, i1 } @llvm.uadd.with.overflow.i16(i16 %q, i16 128)
  %s = extractvalue { i16, i1 } %o, 0
  %c = extractvalue { i16, i1 } %o, 1
  %h = lshr i16 %s, 8
  %r = select i1 %c, i16 255, i16 %h
  ret i16 %r
}

; The same written as a compare of the sum with x.
; CHECK-LABEL: _sum_below:
; CHECK:      CALLS
; CHECK-NEXT: ADD R4, #1000
; CHECK-NOT:  CMP
; CHECK:      JMP cc_NC
define i16 @sum_below(i16 %a) {
  %q = call i16 @div(i16 %a)
  %s = add i16 %q, 1000
  %c = icmp ugt i16 %q, %s
  br i1 %c, label %o, label %n
o:
  ret i16 -1
n:
  ret i16 %s
}
