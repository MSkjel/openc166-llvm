; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A constant part of an array index goes into the displacement: a search step
; "if (x >= ax[i + s]) i += s" reads ax[i + s] as [Rw+#SOF (ax+2s)] and adds s
; to i only on the path that takes it. (A _shuge variable lies in one
; segment: SEG _ax is the segment of ax[i + s].)

@ax = external addrspace(5) global [16 x i16]

; CHECK-LABEL: _step:
; CHECK:       SHL R[[A:[0-9]+]], #1
; CHECK-NEXT:  EXTS #SEG _ax, #1
; CHECK-NEXT:  MOV R{{[0-9]+}}, [R[[A]]+#SOF (_ax+8)]
; CHECK-NEXT:  CMP
; CHECK-NEXT:  JMP cc_ULT
; CHECK:       OR R[[I:[0-9]+]], #4
; CHECK:       SHL R[[B:[0-9]+]], #1
; CHECK-NEXT:  EXTS #SEG _ax, #1
; CHECK-NEXT:  MOV R{{[0-9]+}}, [R[[B]]+#SOF (_ax+4)]
; CHECK-NEXT:  CMP
; CHECK-NEXT:  JMP cc_ULT
; CHECK:       OR R[[I]], #2
define i16 @step(i16 %x, i16 %i0) {
  %i = and i16 %i0, 8
  %a4 = or disjoint i16 %i, 4
  %p4 = getelementptr inbounds nuw [2 x i8], ptr addrspace(5) @ax, i16 %a4
  %v4 = load i16, ptr addrspace(5) %p4
  %c4 = icmp ult i16 %x, %v4
  %i4 = select i1 %c4, i16 %i, i16 %a4
  %a2 = or disjoint i16 %i4, 2
  %p2 = getelementptr inbounds nuw [2 x i8], ptr addrspace(5) @ax, i16 %a2
  %v2 = load i16, ptr addrspace(5) %p2
  %c2 = icmp ult i16 %x, %v2
  %i2 = select i1 %c2, i16 %i4, i16 %a2
  ret i16 %i2
}
