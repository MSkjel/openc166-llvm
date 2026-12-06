; RUN: not --crash llc -mtriple=c166 < %s 2>&1 | FileCheck %s

; An initial value would never reach a variable's own section: an error.

@a = global i16 5, section "IRAM", align 2

; CHECK: C166: a in section IRAM: only zero-initialised variables (cleared at startup) can have a section of their own
