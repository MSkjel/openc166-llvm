; RUN: llc -mtriple=c166 < %s | FileCheck %s

; The second word (or byte) of an access through a _huge pointer is at the
; 32-bit sum: a _huge object may cross a 64 KB segment, so the offset's
; carry goes into the segment (a long at 3FFFEH has its high word at
; 40000H). _far and _shuge objects stay inside a segment: [Rw+#2].

target datalayout = "e-m:o-p:16:16-p1:32:16-p2:32:16-p3:32:16-p5:32:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

; CHECK-LABEL: _load_huge:
; CHECK: EXTS R13, #1
; CHECK-NEXT: MOV R4, [R12]
; CHECK-NEXT: ADD R12, #2
; CHECK-NEXT: ADDC R13, #0
; CHECK-NEXT: EXTS R13, #1
; CHECK-NEXT: MOV R5, [R12]
define i32 @load_huge(ptr addrspace(2) %p) {
  %v = load i32, ptr addrspace(2) %p, align 2
  ret i32 %v
}

; CHECK-LABEL: _store_huge:
; CHECK: ADD R12, #2
; CHECK-NEXT: ADDC R13, #0
; CHECK: EXTS R13, #1
define void @store_huge(ptr addrspace(2) %p, i32 %v) {
  store i32 %v, ptr addrspace(2) %p, align 2
  ret void
}

; An odd address: two bytes, the second at the 32-bit sum.
; CHECK-LABEL: _load_huge_unaligned:
; CHECK: ADD R12, #1
; CHECK-NEXT: ADDC R13, #0
define i16 @load_huge_unaligned(ptr addrspace(2) %p) {
  %v = load i16, ptr addrspace(2) %p, align 1
  ret i16 %v
}

; CHECK-LABEL: _load_far:
; CHECK: EXTS R13, #2
; CHECK-NEXT: MOV R4, [R12]
; CHECK-NEXT: MOV R5, [R12+#2]
define i32 @load_far(ptr addrspace(1) %p) {
  %v = load i32, ptr addrspace(1) %p, align 2
  ret i32 %v
}

; CHECK-LABEL: _load_shuge:
; CHECK: EXTS R13, #2
; CHECK-NEXT: MOV R4, [R12]
; CHECK-NEXT: MOV R5, [R12+#2]
define i32 @load_shuge(ptr addrspace(5) %p) {
  %v = load i32, ptr addrspace(5) %p, align 2
  ret i32 %v
}
