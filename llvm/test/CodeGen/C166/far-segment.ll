; RUN: llc -mtriple=c166 < %s | FileCheck %s
; RUN: llc -mtriple=c166 -target-abi=huge < %s | FileCheck --check-prefix=HUGE %s

; Accesses in one segment share an EXTS: a variable lies within one
; segment (in the huge model only a _shuge one). A constant segment is
; EXTS #seg, and the segment offset of a variable goes into the
; displacement.

target datalayout = "e-m:o-P3-p:16:16-p1:32:16-p2:32:16-p3:32:16-p4:16:16-p5:32:16:16:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

%struct.cal = type { i16, i16, i16, i16, [8 x i8], [8 x i16], [16 x i16] }

@cal = external addrspace(5) constant %struct.cal, align 2
@htab = external addrspace(2) constant [4 x i16], align 2

; CHECK-LABEL: _sum4?F PROC FAR
; CHECK:      EXTS #SEG _cal, #4
; CHECK-NEXT: MOV R4, SOF _cal
; CHECK-NEXT: MOV R5, SOF (_cal+2)
; CHECK-NEXT: ADD R5, R4
; CHECK-NEXT: MOV R10, SOF (_cal+4)
; CHECK-NEXT: ADD R10, R5
; CHECK-NEXT: EXTS #SEG (_cal+6), #1
; CHECK-NEXT: MOV R4, SOF (_cal+6)
; HUGE-LABEL: _sum4?F PROC FAR
; HUGE:      EXTS #SEG _cal, #4
define i16 @sum4() addrspace(3) {
  %a = load i16, ptr addrspace(5) @cal, align 2
  %b = load i16, ptr addrspace(5) getelementptr (i8, ptr addrspace(5) @cal, i16 2), align 2
  %s1 = add i16 %b, %a
  %c = load i16, ptr addrspace(5) getelementptr (i8, ptr addrspace(5) @cal, i16 4), align 2
  %s2 = add i16 %s1, %c
  %d = load i16, ptr addrspace(5) getelementptr (i8, ptr addrspace(5) @cal, i16 6), align 2
  %s3 = add i16 %s2, %d
  ret i16 %s3
}

; A _huge variable may cross a segment in the huge model.
; CHECK-LABEL: _hpair?F PROC FAR
; CHECK:      EXTS #SEG _htab, #2
; HUGE-LABEL: _hpair?F PROC FAR
; HUGE:      EXTS #SEG _htab, #1
; HUGE-NEXT: MOV R{{[0-9]+}}, SOF _htab
; HUGE-NEXT: EXTS #SEG (_htab+2), #1
define i16 @hpair() addrspace(3) {
  %a = load i16, ptr addrspace(2) @htab, align 2
  %b = load i16, ptr addrspace(2) getelementptr (i8, ptr addrspace(2) @htab, i16 2), align 2
  %s = add i16 %b, %a
  ret i16 %s
}

; CHECK-LABEL: _pair?F PROC FAR
; CHECK:      SHL R12, #1
; CHECK-NEXT: EXTS #SEG (_cal+32), #2
; CHECK-NEXT: MOV R5, [R12+#SOF (_cal+32)]
; CHECK-NEXT: MOV R4, [R12+#SOF (_cal+34)]
; CHECK-NEXT: ADD R4, R5
define i16 @pair(i16 %i) addrspace(3) {
  %p = getelementptr inbounds [2 x i8], ptr addrspace(5) getelementptr (i8, ptr addrspace(5) @cal, i16 32), i16 %i
  %a = load i16, ptr addrspace(5) %p, align 2
  %q = getelementptr i8, ptr addrspace(5) %p, i16 2
  %b = load i16, ptr addrspace(5) %q, align 2
  %s = add i16 %b, %a
  ret i16 %s
}

; CHECK-LABEL: _store?F PROC FAR
; CHECK:      SHL R12, #1
; CHECK-NEXT: EXTS #SEG (_cal+32), #1
; CHECK-NEXT: MOV [R12+#SOF (_cal+32)], R13
define void @store(i16 %i, i16 %v) addrspace(3) {
  %p = getelementptr inbounds [2 x i8], ptr addrspace(5) getelementptr (i8, ptr addrspace(5) @cal, i16 32), i16 %i
  store i16 %v, ptr addrspace(5) %p, align 2
  ret void
}

; CHECK-LABEL: _fixed?F PROC FAR
; CHECK:      SHL R12, #1
; CHECK-NEXT: EXTS #8H, #1
; CHECK-NEXT: MOV R4, [R12]
define i16 @fixed(i16 %i) addrspace(3) {
  %p = getelementptr inbounds [2 x i8], ptr addrspace(5) inttoptr (i32 524288 to ptr addrspace(5)), i16 %i
  %v = load volatile i16, ptr addrspace(5) %p, align 2
  ret i16 %v
}
