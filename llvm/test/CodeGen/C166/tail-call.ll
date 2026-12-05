; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A far call a far function ends with, CALLS f / RETS, is JMPS f: f returns
; to the caller.

declare void @g(i16) addrspace(3)
declare i16 @h(i16) addrspace(3)

; CHECK-LABEL: _last:
; CHECK:       ADD R12, #1
; CHECK-NEXT:  JMPS SEG _g, SOF _g
; CHECK-NEXT:  _last?F ENDP
define void @last(i16 %x) addrspace(3) {
  %a = add i16 %x, 1
  call addrspace(3) void @g(i16 %a)
  ret void
}

; Something after the call: a call and a return.
; CHECK-LABEL: _after:
; CHECK:       CALLS SEG _h, SOF _h
; CHECK-NEXT:  ADD R4, #1
; CHECK-NEXT:  RETS
define i16 @after(i16 %x) addrspace(3) {
  %r = call addrspace(3) i16 @h(i16 %x)
  %s = add i16 %r, 1
  ret i16 %s
}

; Saved registers to restore: no jump.
; CHECK-LABEL: _saved:
; CHECK:       CALLS SEG _g, SOF _g
; CHECK:       MOV R{{[6-9]}}, [R0+]
; CHECK:       RETS
define void @saved(i16 %x) addrspace(3) {
  call addrspace(3) void @g(i16 %x)
  call addrspace(3) void @g(i16 %x)
  ret void
}
