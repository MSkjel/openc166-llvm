; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; _putbit of a _Bool returned in USR0: BMOV w.n, USR0, as the assembly
; (BMOV lv.0BH, PSW.06H), not through a register.

declare zeroext i1 @f()
declare void @__c166_putbit(i16, ptr, i16)

; CHECK-LABEL: _g:
; CHECK:      CALLS
; CHECK-NEXT: BMOV 0FD1AH.11, USR0
; CHECK-NEXT: RETS
define void @g() {
  %b = call zeroext i1 @f()
  %v = zext i1 %b to i16
  call void @__c166_putbit(i16 %v, ptr inttoptr (i16 -742 to ptr), i16 11)
  ret void
}

; CHECK-LABEL: _ng:
; CHECK:      CALLS
; CHECK-NEXT: BMOVN 0FD1AH.12, USR0
define void @ng() {
  %b = call zeroext i1 @f()
  %n = xor i1 %b, true
  %v = zext i1 %n to i16
  call void @__c166_putbit(i16 %v, ptr inttoptr (i16 -742 to ptr), i16 12)
  ret void
}
