; RUN: llc -mtriple=c166 < %s | FileCheck %s

; ESFRs (0F000H-0F1FFH) in a short reg or bitoff operand need EXTR first:
; without it the same short address is the SFR at 0FExxH/0FFxxH. A166
; takes an SFR name in MOV x, ZEROS (ONES) as reg, and every bit as a
; bitoff; mem operands (MOV x, Rn) reach ESFRs as they are. One EXTR
; covers up to four ESFR accesses in a row; bit updates stay single
; BSET/BCLR.

@CC22IC = external addrspace(4) global i16, section ".c166.esfrba", align 2
@PT2 = external addrspace(4) global i16, section ".c166.esfr", align 2
@DP1H = external addrspace(4) global i16, section ".c166.esfrba", align 2
@CC22IE = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@CC22IR = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@CC23IE = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@CC23IR = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@CC24IE = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@CC25IE = external addrspace(4) global i8, section ".c166.esfrbit", align 1
@"\01CC22IC.6" = external addrspace(4) global i8, section ".c166.bit", align 1
@CC6IC = external addrspace(4) global i16, section ".c166.sfrba", align 2
@CC6IE = external addrspace(4) global i8, section ".c166.bit", align 1
@CC6IR = external addrspace(4) global i8, section ".c166.bit", align 1

declare void @f() addrspace(3)

; CHECK-LABEL: _zero:
; CHECK:      EXTR #1
; CHECK-NEXT: MOV CC22IC, ZEROS
define void @zero() addrspace(3) {
entry:
  store volatile i16 0, ptr addrspace(4) @CC22IC, align 2
  ret void
}

; CHECK-LABEL: _ones:
; CHECK:      EXTR #1
; CHECK-NEXT: MOV PT2, ONES
define void @ones() addrspace(3) {
entry:
  store volatile i16 -1, ptr addrspace(4) @PT2, align 2
  ret void
}

; CHECK-LABEL: _zerob:
; CHECK:      EXTR #1
; CHECK-NEXT: MOVB DP1H, ZEROS
define void @zerob() addrspace(3) {
entry:
  store volatile i8 0, ptr addrspace(4) @DP1H, align 2
  ret void
}

; The high byte is no reg: MOVB mem, ZEROS, where EXTR would move ZEROS.
; CHECK-LABEL: _zerohb:
; CHECK-NOT:  EXTR #
; CHECK:      MOVB DP1H+1, ZEROS
; CHECK-NOT:  EXTR #
; CHECK:      RETS
define void @zerohb() addrspace(3) {
entry:
  store volatile i8 0, ptr addrspace(4) getelementptr inbounds nuw (i8, ptr addrspace(4) @DP1H, i16 1), align 1
  ret void
}

; CHECK-LABEL: _set:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET CC22IC.6
define void @set() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %or = or i16 %0, 64
  store volatile i16 %or, ptr addrspace(4) @CC22IC, align 2
  ret void
}

; CHECK-LABEL: _clr:
; CHECK:      EXTR #1
; CHECK-NEXT: BCLR CC22IC.6
define void @clr() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %and = and i16 %0, -65
  store volatile i16 %and, ptr addrspace(4) @CC22IC, align 2
  ret void
}

; CHECK-LABEL: _tog:
; CHECK:      EXTR #1
; CHECK-NEXT: BMOVN CC22IC.6, CC22IC.6
define void @tog() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %xor = xor i16 %0, 64
  store volatile i16 %xor, ptr addrspace(4) @CC22IC, align 2
  ret void
}

; CHECK-LABEL: _hbit:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET DP1H.10
define void @hbit() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) getelementptr inbounds nuw (i8, ptr addrspace(4) @DP1H, i16 1), align 1
  %or = or i8 %0, 4
  store volatile i8 %or, ptr addrspace(4) getelementptr inbounds nuw (i8, ptr addrspace(4) @DP1H, i16 1), align 1
  ret void
}

; _esfrbit.
; CHECK-LABEL: _sbit:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET CC22IE
; CHECK-LABEL: _cbit:
; CHECK:      EXTR #1
; CHECK-NEXT: BCLR CC22IE
; CHECK-LABEL: _mbit:
; CHECK:      EXTR #1
; CHECK-NEXT: BMOV CC22IE, R12.0
; CHECK-LABEL: _lbit:
; CHECK:      EXTR #2
; CHECK-NEXT: MOV R4, #0
; CHECK-NEXT: BMOV R4.0, CC22IR
define void @sbit() addrspace(3) {
entry:
  store volatile i8 1, ptr addrspace(4) @CC22IE, align 1
  ret void
}
define void @cbit() addrspace(3) {
entry:
  store volatile i8 0, ptr addrspace(4) @CC22IE, align 1
  ret void
}
define void @mbit(i1 zeroext %b) addrspace(3) {
entry:
  %v = zext i1 %b to i8
  store volatile i8 %v, ptr addrspace(4) @CC22IE, align 1
  ret void
}
define i16 @lbit() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) @CC22IR, align 1
  %v = zext i8 %0 to i16
  ret i16 %v
}

; _atbit() of an ESFR.
; CHECK-LABEL: _atbit:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET CC22IC.6
define void @atbit() addrspace(3) {
entry:
  store volatile i8 1, ptr addrspace(4) @"\01CC22IC.6", align 1
  ret void
}

; Jumps on ESFR bits. Test-and-clear (JBC) and test-and-set (JNBS) are a
; JB/JNB and a BSET/BCLR, each with its EXTR.
; CHECK-LABEL: _jb:
; CHECK:      EXTR #1
; CHECK-NEXT: JNB CC22IR, ?LBB{{.*}}
; CHECK-LABEL: _jnb:
; CHECK:      EXTR #1
; CHECK-NEXT: JB CC22IR, ?LBB{{.*}}
; CHECK-LABEL: _jbw:
; CHECK:      EXTR #1
; CHECK-NEXT: JNB CC22IC.7, ?LBB{{.*}}
; CHECK-LABEL: _jbc:
; CHECK:      EXTR #1
; CHECK-NEXT: JNB CC22IR, ?LBB{{.*}}
; CHECK:      EXTR #1
; CHECK-NEXT: BCLR CC22IR
; CHECK-LABEL: _jnbs:
; CHECK:      EXTR #1
; CHECK-NEXT: JB CC22IR, ?LBB{{.*}}
; CHECK:      EXTR #1
; CHECK-NEXT: BSET CC22IR
define void @jb() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) @CC22IR, align 1
  %b = trunc nuw i8 %0 to i1
  br i1 %b, label %then, label %end
then:
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}
define void @jnb() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) @CC22IR, align 1
  %b = trunc nuw i8 %0 to i1
  br i1 %b, label %end, label %then
then:
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}
define void @jbw() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %and = and i16 %0, 128
  %z = icmp eq i16 %and, 0
  br i1 %z, label %end, label %then
then:
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}
define void @jbc() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) @CC22IR, align 1
  %b = trunc nuw i8 %0 to i1
  br i1 %b, label %then, label %end
then:
  store volatile i8 0, ptr addrspace(4) @CC22IR, align 1
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}
define void @jnbs() addrspace(3) {
entry:
  %0 = load volatile i8, ptr addrspace(4) @CC22IR, align 1
  %b = trunc nuw i8 %0 to i1
  br i1 %b, label %end, label %then
then:
  store volatile i8 1, ptr addrspace(4) @CC22IR, align 1
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}

; Field updates (what BFLDL/BFLDH do) go through a register with mem
; operands: no EXTR.
; CHECK-LABEL: _bfldl:
; CHECK-NOT:  EXTR #
; CHECK:      AND R4, CC22IC
; CHECK:      MOV CC22IC, R4
; CHECK-LABEL: _bfldh:
; CHECK-NOT:  EXTR #
; CHECK:      AND R4, DP1H
; CHECK:      MOV DP1H, R4
define void @bfldl() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %and = and i16 %0, -64
  %or = or disjoint i16 %and, 42
  store volatile i16 %or, ptr addrspace(4) @CC22IC, align 2
  ret void
}
define void @bfldh() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @DP1H, align 2
  %and = and i16 %0, -3841
  %or = or disjoint i16 %and, 1280
  store volatile i16 %or, ptr addrspace(4) @DP1H, align 2
  ret void
}

; One EXTR covers up to four accesses in a row.
; CHECK-LABEL: _run:
; CHECK:      EXTR #4
; CHECK-NEXT: MOV CC22IC, ZEROS
; CHECK-NEXT: BSET CC22IC.6
; CHECK-NEXT: BSET CC22IE
; CHECK-NEXT: BCLR CC23IE
; CHECK-NEXT: EXTR #2
; CHECK-NEXT: BSET CC24IE
; CHECK-NEXT: BSET CC25IE
; CHECK-NEXT: RETS
define void @run() addrspace(3) {
entry:
  store volatile i16 0, ptr addrspace(4) @CC22IC, align 2
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %or = or i16 %0, 64
  store volatile i16 %or, ptr addrspace(4) @CC22IC, align 2
  store volatile i8 1, ptr addrspace(4) @CC22IE, align 1
  store volatile i8 0, ptr addrspace(4) @CC23IE, align 1
  store volatile i8 1, ptr addrspace(4) @CC24IE, align 1
  store volatile i8 1, ptr addrspace(4) @CC25IE, align 1
  ret void
}

; A normal SFR ends the run; a jump may be its last instruction.
; CHECK-LABEL: _mixed:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET CC22IE
; CHECK-NEXT: BSET CC6IE
; CHECK-NEXT: EXTR #2
; CHECK-NEXT: BSET CC23IE
; CHECK-NEXT: JNB CC23IR, ?LBB{{.*}}
define void @mixed() addrspace(3) {
entry:
  store volatile i8 1, ptr addrspace(4) @CC22IE, align 1
  store volatile i8 1, ptr addrspace(4) @CC6IE, align 1
  store volatile i8 1, ptr addrspace(4) @CC23IE, align 1
  %0 = load volatile i8, ptr addrspace(4) @CC23IR, align 1
  %b = trunc nuw i8 %0 to i1
  br i1 %b, label %then, label %end
then:
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}

; A fixed address: the bit is a bitoff, the MOV's address is mem.
; CHECK-LABEL: _num:
; CHECK:      EXTR #1
; CHECK-NEXT: BSET 0F16CH.6
; CHECK-NEXT: MOV 0F16CH, ZEROS
define void @num() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) inttoptr (i16 -3732 to ptr addrspace(4)), align 2
  %or = or i16 %0, 64
  store volatile i16 %or, ptr addrspace(4) inttoptr (i16 -3732 to ptr addrspace(4)), align 2
  store volatile i16 0, ptr addrspace(4) inttoptr (i16 -3732 to ptr addrspace(4)), align 2
  ret void
}

; BMOV USR0, CC22IC.6 would need EXTR for one bitoff and not the other:
; the word is read into a register.
; CHECK-LABEL: _usr0:
; CHECK-NOT:  EXTR #
; CHECK:      MOV R4, CC22IC
; CHECK-NEXT: BMOV USR0, R4.6
define zeroext i1 @usr0() addrspace(3) {
entry:
  %0 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  %and = and i16 %0, 64
  %c = icmp ne i16 %and, 0
  ret i1 %c
}

; mem operands.
; CHECK-LABEL: _mem:
; CHECK-NOT:  EXTR #
; CHECK:      MOV CC22IC, R12
; CHECK-NEXT: ADD PT2, R12
; CHECK-NEXT: MOV R4, CC22IC
define i16 @mem(i16 %x) addrspace(3) {
entry:
  store volatile i16 %x, ptr addrspace(4) @CC22IC, align 2
  %0 = load volatile i16, ptr addrspace(4) @PT2, align 2
  %add = add i16 %0, %x
  store volatile i16 %add, ptr addrspace(4) @PT2, align 2
  %1 = load volatile i16, ptr addrspace(4) @CC22IC, align 2
  ret i16 %1
}

; Normal SFRs: no EXTR.
; CHECK-LABEL: _sfr:
; CHECK-NOT:  EXTR #
; CHECK:      MOV CC6IC, ZEROS
; CHECK-NEXT: MOV CC6IC, ONES
; CHECK-NEXT: BSET CC6IC.6
; CHECK-NEXT: BSET CC6IE
; CHECK-NEXT: JNB CC6IR, ?LBB{{.*}}
; CHECK-NOT:  EXTR #
define void @sfr() addrspace(3) {
entry:
  store volatile i16 0, ptr addrspace(4) @CC6IC, align 2
  store volatile i16 -1, ptr addrspace(4) @CC6IC, align 2
  %0 = load volatile i16, ptr addrspace(4) @CC6IC, align 2
  %or = or i16 %0, 64
  store volatile i16 %or, ptr addrspace(4) @CC6IC, align 2
  store volatile i8 1, ptr addrspace(4) @CC6IE, align 1
  %1 = load volatile i8, ptr addrspace(4) @CC6IR, align 1
  %b = trunc nuw i8 %1 to i1
  br i1 %b, label %then, label %end
then:
  tail call addrspace(3) void @f()
  br label %end
end:
  ret void
}
