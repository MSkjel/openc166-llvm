; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A zero-initialised variable with a section of its own (a name without a
; leading dot): space in that A166 section, of the class of the same name,
; which the link places; the startup code clears it.

@a = internal global i16 0, section "IRAM", align 2
@b = global [4 x i16] zeroinitializer, section "IRAM", align 2
@c = global i8 0, section "XRAM", align 1
@d = global i16 0, align 2

define void @f() {
  %x = load volatile i16, ptr @a
  store i16 %x, ptr getelementptr (i8, ptr @b, i16 2)
  store i8 1, ptr @c
  store i16 2, ptr @d
  ret void
}

; CHECK:      IRAM SECTION DATA WORD PUBLIC 'IRAM'
; CHECK:      _a:
; CHECK-NEXT: DSB 2
; CHECK:      _b:
; CHECK-NEXT: DSB 8
; CHECK:      IRAM ENDS
; CHECK:      XRAM SECTION DATA WORD PUBLIC 'XRAM'
; CHECK:      _c:
; CHECK-NEXT: DSB 1
; CHECK:      C166_BSS SECTION DATA WORD PUBLIC 'CNEAR'
; CHECK:      _d:
