; RUN: llc -mtriple=c166 < %s | FileCheck %s

; MULU sets V when the product does not fit 16 bits: a test of its high
; word against 0 is JMP cc_V/cc_NV, and the high word is not read when
; nothing else needs it. The sum of an add with overflow used in another
; block goes there alone (its carry is not made a 0/1).

; CHECK-LABEL: _sat16:
; CHECK:      MULU R12, R13
; CHECK-NEXT: MOV R4, MDL
; CHECK-NOT:  MDH
; CHECK-NOT:  CMP
; CHECK:      JMP cc_NV,
; CHECK:      MOV R4, #65535

; CHECK-LABEL: _muladd:
; CHECK:      MULU R13, R14
; CHECK-NOT:  MDH
; CHECK-NOT:  CMP
; CHECK:      JMP cc_NV,
; CHECK:      MULU R12, R14
; CHECK:      ADD
; CHECK-NOT:  #1
; CHECK:      JMP cc_C,
; CHECK-NOT:  CMP
; CHECK:      RETS
define noundef i16 @sat16(i16 noundef %a, i16 noundef %b) addrspace(3) {
entry:
  %umul = tail call addrspace(3) { i16, i1 } @llvm.umul.with.overflow.i16(i16 %a, i16 %b)
  %umul.value = extractvalue { i16, i1 } %umul, 0
  %cmp = extractvalue { i16, i1 } %umul, 1
  %cond = select i1 %cmp, i16 -1, i16 %umul.value
  ret i16 %cond
}
define i32 @muladd(i32 noundef %x, i16 noundef %c) addrspace(3) {
entry:
  %shr = lshr i32 %x, 16
  %conv2 = zext i16 %c to i32
  %mul = mul nuw i32 %shr, %conv2
  %tobool.not = icmp ult i32 %mul, 65536
  br i1 %tobool.not, label %if.end, label %cleanup
if.end:                                           ; preds = %entry
  %conv5 = and i32 %x, 65535
  %mul7 = mul nuw i32 %conv5, %conv2
  %conv8 = trunc nuw i32 %mul to i16
  %shr9 = lshr i32 %mul7, 16
  %conv10 = trunc nuw i32 %shr9 to i16
  %0 = tail call addrspace(3) { i16, i1 } @llvm.uadd.with.overflow.i16(i16 %conv8, i16 %conv10)
  %1 = extractvalue { i16, i1 } %0, 1
  br i1 %1, label %cleanup, label %if.end12
if.end12:                                         ; preds = %if.end
  %2 = extractvalue { i16, i1 } %0, 0
  %conv13 = zext i16 %2 to i32
  %shl = shl nuw i32 %conv13, 16
  %conv15 = and i32 %mul7, 65535
  %or = or disjoint i32 %shl, %conv15
  br label %cleanup
cleanup:                                          ; preds = %if.end, %entry, %if.end12
  %retval.0 = phi i32 [ %or, %if.end12 ], [ -1, %entry ], [ -1, %if.end ]
  ret i32 %retval.0
}
declare { i16, i1 } @llvm.uadd.with.overflow.i16(i16, i16) addrspace(3)
declare { i16, i1 } @llvm.umul.with.overflow.i16(i16, i16) addrspace(3)
