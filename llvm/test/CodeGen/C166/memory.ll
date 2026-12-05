; RUN: llc -mtriple=c166 -target-abi=tiny < %s | FileCheck %s

; Loads and stores: [Rw], [Rw+#d16], direct addresses for globals, and
; bytes through the low half of R0..R7.

source_filename = "memory.c"

@g = global i16 0
@b = global [4 x i8] zeroinitializer
@counter = internal global i16 0

; CHECK-LABEL: _load_store:
; CHECK:       MOV R4, [R12]
; CHECK-NEXT:  MOV [R12+#2], R13
define i16 @load_store(ptr %p, i16 %v) {
  %old = load i16, ptr %p
  %q = getelementptr i16, ptr %p, i16 1
  store i16 %v, ptr %q
  ret i16 %old
}

; Read-modify-write straight on the global (+ 1: SUB _g, ONES).
; CHECK-LABEL: _global:
; CHECK:       SUB _g, ONES
; CHECK-NEXT:  RET
define void @global() {
  %v = load i16, ptr @g
  %w = add i16 %v, 1
  store i16 %w, ptr @g
  ret void
}

; CHECK-LABEL: _zext_byte:
; CHECK:       MOVB RL4, [R12+#1]
; CHECK-NEXT:  MOVBZ R4, RL4
define i16 @zext_byte(ptr %p) {
  %q = getelementptr i8, ptr %p, i16 1
  %v = load i8, ptr %q
  %w = zext i8 %v to i16
  ret i16 %w
}

; CHECK-LABEL: _sext_byte:
; CHECK:       MOVB RL4, [R12]
; CHECK-NEXT:  MOVBS R4, RL4
define i16 @sext_byte(ptr %p) {
  %v = load i8, ptr %p
  %w = sext i8 %v to i16
  ret i16 %w
}

; CHECK-LABEL: _store_byte:
; CHECK:       MOVB _b+2, RL{{[1-7]}}
define void @store_byte(i16 %v) {
  %t = trunc i16 %v to i8
  store i8 %t, ptr getelementptr inbounds (i8, ptr @b, i16 2)
  ret void
}

; Zero-initialised variables only get space in C166_BSS (A166 has no
; .comm); the startup code clears them.
; CHECK-LABEL: _static:
; CHECK:       MOV R4, _counter
define i16 @static() {
  %v = load i16, ptr @counter
  ret i16 %v
}

; CHECK:     C166_BSS SECTION DATA WORD PUBLIC 'CNEAR'
; CHECK:     _counter:
; CHECK-NEXT: DSB 2
; CHECK-NOT: .comm
; CHECK-NOT: .local
