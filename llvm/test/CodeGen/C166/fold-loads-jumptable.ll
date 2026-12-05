; RUN: llc -mtriple=c166 -O2 -target-abi=tiny < %s | FileCheck %s
; A block whose one predecessor ends in an indirect jump (a jump table) and
; which ends in a compare: the byte-compare reuse looks at the predecessor's
; branch only when it is a CMPB (it read a JMPI's operands and crashed).

; CHECK-LABEL: _f:
; CHECK: JMPI
define i16 @f(i16 %k, i16 %a, i16 %b) {
entry:
  switch i16 %k, label %d [ i16 0, label %c0
                            i16 1, label %c1
                            i16 2, label %c2
                            i16 3, label %c3
                            i16 4, label %c4 ]
c0:
  %t0 = icmp ult i16 %a, %b
  br i1 %t0, label %x, label %y
c1:
  ret i16 1
c2:
  ret i16 2
c3:
  ret i16 3
c4:
  ret i16 4
d:
  ret i16 5
x:
  ret i16 6
y:
  ret i16 7
}
