; RUN: llc -mtriple=c166 < %s | FileCheck %s

; The small memory model (the default, TASKING's): functions are far, called
; with CALLS SEG f, SOF f and returning with RETS inside PROC FAR; function
; pointers are segment offset and segment. A local function whose address
; is not taken, and a _near one, are near (CALL/RET). Near data is in the
; first 64 KB, written with SOF under $SEGMENTED. (The other C166 tests
; use the tiny model, near code throughout.)

target datalayout = "e-m:o-P3-p:16:16-p1:32:16-p2:32:16-p3:32:16-i32:16-i64:16-f32:16-f64:16-a:8-n8:16-S16"
source_filename = "far-code.c"

@g = global i16 0
@table = constant [1 x ptr addrspace(3)] [ptr addrspace(3) @ext]

declare i16 @ext(i16) addrspace(3)
declare i16 @nearfn(i16) addrspace(3) section ".c166.near"

; CHECK:      $SEGMENTED
; CHECK:      ASSUME DPP3:SYSTEM

define internal i16 @helper(i16 %x) addrspace(3) {
  %r = mul i16 %x, 3
  ret i16 %r
}

; CHECK-LABEL: _caller:
; CHECK-NEXT:  _caller?F PROC FAR
; CHECK:       CALLS SEG _ext, SOF _ext
; CHECK:       CALL _nearfn
; CHECK:       CALL _helper
; CHECK:       ADD R4, NOF _g
; CHECK:       RETS
; CHECK-NEXT:  _caller?F ENDP
define i16 @caller(i16 %x) addrspace(3) {
  %a = call addrspace(3) i16 @ext(i16 %x)
  %b = call addrspace(3) i16 @nearfn(i16 %a)
  %c = call addrspace(3) i16 @helper(i16 %b)
  %g = load i16, ptr @g
  %r = add i16 %c, %g
  ret i16 %r
}

; Through a pointer: __c166_icall with the pointer in R4:R5 (as the last
; thing the function does, a jump to it).
; CHECK-LABEL: _indirect:
; CHECK:       MOV R5, R13
; CHECK:       MOV R4, R12
; CHECK:       JMPS SEG ___c166_icall, SOF ___c166_icall
; CHECK-NOT:   RETS
define i16 @indirect(ptr addrspace(3) %f, i16 %x) addrspace(3) {
  %r = call addrspace(3) i16 %f(i16 %x)
  ret i16 %r
}

; CHECK-LABEL: _address:
; CHECK:       MOV R4, #SOF _ext
; CHECK:       MOV R5, #SEG _ext
define ptr addrspace(3) @address() addrspace(3) {
  ret ptr addrspace(3) @ext
}

; CHECK:      _table:
; CHECK-NEXT: DW SOF _ext
; CHECK-NEXT: DW SEG _ext

; Each external function is declared as it is called: FAR for CALLS, NEAR
; for a _near one called with CALL; runtime helpers are called with CALLS.
; CHECK-DAG: EXTRN _ext : FAR
; CHECK-DAG: EXTRN _nearfn : NEAR
; CHECK-DAG: EXTRN ___c166_icall : FAR
