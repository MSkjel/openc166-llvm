; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; _putbit (c166.h: a call of __c166_putbit) as one instruction on the bit.

declare void @__c166_putbit(i16, ptr, i16)

; CHECK-LABEL: _konst:
; CHECK:      BSET 0FD4AH.1
; CHECK-NEXT: BCLR 0FD4AH.2
; CHECK-NEXT: RETS
define void @konst() {
  call void @__c166_putbit(i16 1, ptr inttoptr (i16 -694 to ptr), i16 1)
  call void @__c166_putbit(i16 0, ptr inttoptr (i16 -694 to ptr), i16 2)
  ret void
}

; A bit of a bit-addressable word: BMOV d.n, s.m (the load folded), BMOVN
; for its complement; the high byte's bits from 8.
; CHECK-LABEL: _bit:
; CHECK:      BMOV 0FD4AH.1, 0FD96H.14
; CHECK-NEXT: BMOVN 0FD4AH.9, 0FD96H.3
; CHECK-NEXT: RETS
define void @bit() {
  %w = load volatile i16, ptr inttoptr (i16 -618 to ptr), align 2
  %s = lshr i16 %w, 14
  %b = and i16 %s, 1
  call void @__c166_putbit(i16 %b, ptr inttoptr (i16 -694 to ptr), i16 1)
  %w2 = load volatile i16, ptr inttoptr (i16 -618 to ptr), align 2
  %m = and i16 %w2, 8
  %z = icmp eq i16 %m, 0
  %v = zext i1 %z to i16
  call void @__c166_putbit(i16 %v, ptr inttoptr (i16 -693 to ptr), i16 1)
  ret void
}

; Compares: C of an unsigned one, Z of an equality, after the CMP.
; CHECK-LABEL: _cmp:
; CHECK:      CMP R12, R13
; CHECK-NEXT: BMOV 0FD10H.5, C
; CHECK-NEXT: CMP R12, #100
; CHECK-NEXT: BMOVN 0FD10H.6, C
; CHECK-NEXT: CMP R12, R13
; CHECK-NEXT: BMOV 0FD10H.8, Z
; CHECK-NEXT: RETS
define void @cmp(i16 %a, i16 %b) {
  %lt = icmp ult i16 %a, %b
  %v1 = zext i1 %lt to i16
  call void @__c166_putbit(i16 %v1, ptr inttoptr (i16 -752 to ptr), i16 5)
  %ge = icmp uge i16 %a, 100
  %v2 = zext i1 %ge to i16
  call void @__c166_putbit(i16 %v2, ptr inttoptr (i16 -752 to ptr), i16 6)
  %eq = icmp eq i16 %a, %b
  %v3 = zext i1 %eq to i16
  call void @__c166_putbit(i16 %v3, ptr inttoptr (i16 -752 to ptr), i16 8)
  ret void
}

; A bit of a register, and no call left behind.
; CHECK-LABEL: _reg:
; CHECK:      BMOV 0FD10H.7, R12.2
; CHECK-NOT:  CALL
; CHECK:      RETS
define void @reg(i16 %a) {
  %s = lshr i16 %a, 2
  %b = and i16 %s, 1
  call void @__c166_putbit(i16 %b, ptr inttoptr (i16 -752 to ptr), i16 7)
  ret void
}

; A value the paths decide (an ||): BCLR where a test is true, the last
; one's value moved where it is made (Z from its AND, no CMP).
; CHECK-LABEL: _paths:
; CHECK:      JMP cc_EQ, [[RHS:\?LBB[0-9_]+]]
; CHECK:      BCLR 0FD18H.12
; CHECK:      [[RHS]]:
; CHECK-NEXT: AND R13, #99
; CHECK-NEXT: BMOV 0FD18H.12, Z
define void @paths(i16 %a, i16 %b) {
entry:
  %x = and i16 %a, 15
  %t1 = icmp ne i16 %x, 0
  br i1 %t1, label %join, label %rhs
rhs:
  %y = and i16 %b, 99
  %t2 = icmp eq i16 %y, 0
  br label %join
join:
  %ok = phi i1 [ false, %entry ], [ %t2, %rhs ]
  %v = zext i1 %ok to i16
  call void @__c166_putbit(i16 %v, ptr inttoptr (i16 -744 to ptr), i16 12)
  ret void
}
