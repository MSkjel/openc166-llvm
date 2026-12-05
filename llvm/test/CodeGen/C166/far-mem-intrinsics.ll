; RUN: llc -mtriple=c166 < %s | FileCheck %s
; RUN: llc -mtriple=c166 -target-abi=tiny < %s | FileCheck --check-prefix=TINY %s

; memset, memcpy and memmove through _far (address space 1) or _huge
; (address space 2) pointers with near data (the small and tiny models). The
; runtime's memset/memcpy/memmove take near pointers there, so these call
; __hmemset/__hmemcpy/__hmemmove (_huge pointers, 32-bit size), near
; operands converted to far. Before, LLVM's own libcall stopped with "cannot
; lower memory intrinsic in address space 1". Near-only operations still call
; the plain functions.

target datalayout = "e-m:o-p:16:16-p1:32:16-p2:32:16-p3:32:16-p4:16:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"

declare void @llvm.memset.p1.i16(ptr addrspace(1), i8, i16, i1)
declare void @llvm.memset.p2.i16(ptr addrspace(2), i8, i16, i1)
declare void @llvm.memset.p0.i16(ptr, i8, i16, i1)
declare void @llvm.memcpy.p0.p2.i16(ptr, ptr addrspace(2), i16, i1)
declare void @llvm.memcpy.p1.p1.i16(ptr addrspace(1), ptr addrspace(1), i16, i1)
declare void @llvm.memmove.p2.p0.i16(ptr addrspace(2), ptr, i16, i1)
declare void @llvm.memcpy.p0.p0.i16(ptr, ptr, i16, i1)
declare void @llvm.memset.p2.i32(ptr addrspace(2), i8, i32, i1)

; The size goes on the stack as 32 bits (here zero-extended from 16).
; CHECK-LABEL: _set_far:
; CHECK: MOV R4, #0
; CHECK-NEXT: MOV [R0+#2], R4
; CHECK-NEXT: MOV [R0], R14
; CHECK-NEXT: MOV R14, #7
; CHECK-NEXT: CALLS SEG ___hmemset, SOF ___hmemset
; TINY-LABEL: _set_far:
; TINY: CALL ___hmemset
define void @set_far(ptr addrspace(1) %p, i16 %n) {
  call void @llvm.memset.p1.i16(ptr addrspace(1) %p, i8 7, i16 %n, i1 false)
  ret void
}

; CHECK-LABEL: _set_huge:
; CHECK: CALLS SEG ___hmemset, SOF ___hmemset
; TINY-LABEL: _set_huge:
; TINY: CALL ___hmemset
define void @set_huge(ptr addrspace(2) %p, i16 %n) {
  call void @llvm.memset.p2.i16(ptr addrspace(2) %p, i8 0, i16 %n, i1 false)
  ret void
}

; A near destination, a huge source: the destination is made far through
; the DPP its top two bits select (DPP0-3 at 0FE00H-0FE06H): 14-bit page
; offset, page number from DPPn, then page:offset as segment offset and
; segment. Address bits 15-14 * 2 index the DPPs, so data outside DPP0's
; page converts through its own DPP.
; CHECK-LABEL: _copy_from_huge:
; CHECK: AND R5, #16383
; CHECK-NEXT: SHR R12, #13
; CHECK-NEXT: AND R12, #6
; CHECK-NEXT: MOV R13, [R12+#65024]
; CHECK-NEXT: MOV R12, R13
; CHECK-NEXT: SHL R12, #14
; CHECK-NEXT: OR R12, R5
; CHECK-NEXT: SHR R13, #2
; CHECK: CALLS SEG ___hmemcpy, SOF ___hmemcpy
; TINY-LABEL: _copy_from_huge:
; TINY: CALL ___hmemcpy
define void @copy_from_huge(ptr %d, ptr addrspace(2) %s, i16 %n) {
  call void @llvm.memcpy.p0.p2.i16(ptr %d, ptr addrspace(2) %s, i16 %n, i1 false)
  ret void
}

; CHECK-LABEL: _copy_far:
; CHECK: CALLS SEG ___hmemcpy, SOF ___hmemcpy
; TINY-LABEL: _copy_far:
; TINY: CALL ___hmemcpy
define void @copy_far(ptr addrspace(1) %d, ptr addrspace(1) %s, i16 %n) {
  call void @llvm.memcpy.p1.p1.i16(ptr addrspace(1) %d, ptr addrspace(1) %s, i16 %n, i1 false)
  ret void
}

; CHECK-LABEL: _move_to_huge:
; CHECK: MOV R15, [R14+#65024]
; CHECK: CALLS SEG ___hmemmove, SOF ___hmemmove
; TINY-LABEL: _move_to_huge:
; TINY: CALL ___hmemmove
define void @move_to_huge(ptr addrspace(2) %d, ptr %s, i16 %n) {
  call void @llvm.memmove.p2.p0.i16(ptr addrspace(2) %d, ptr %s, i16 %n, i1 false)
  ret void
}

; Near only: the plain functions, as before.
; CHECK-LABEL: _set_near:
; CHECK: JMPS SEG _memset, SOF _memset
; TINY-LABEL: _set_near:
; TINY: CALL _memset
define void @set_near(ptr %p, i16 %n) {
  call void @llvm.memset.p0.i16(ptr %p, i8 1, i16 %n, i1 false)
  ret void
}

; CHECK-LABEL: _copy_near:
; CHECK: JMPS SEG _memcpy, SOF _memcpy
; TINY-LABEL: _copy_near:
; TINY: CALL _memcpy
define void @copy_near(ptr %d, ptr %s, i16 %n) {
  call void @llvm.memcpy.p0.p0.i16(ptr %d, ptr %s, i16 %n, i1 false)
  ret void
}

; A loop with a long counter becomes a memset with a 32-bit length: both
; words reach __hmemset, nothing is cut to 16 bits.
; CHECK-LABEL: _set_long:
; CHECK-DAG: MOV [R0], R14
; CHECK-DAG: MOV [R0+#2], R15
; CHECK: CALLS SEG ___hmemset, SOF ___hmemset
; TINY-LABEL: _set_long:
; TINY: CALL ___hmemset
define void @set_long(ptr addrspace(2) %p, i32 %n) {
  call void @llvm.memset.p2.i32(ptr addrspace(2) %p, i8 0, i32 %n, i1 false)
  ret void
}
