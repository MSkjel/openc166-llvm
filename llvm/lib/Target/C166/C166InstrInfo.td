//===-- C166InstrInfo.td - C166 instructions ---------------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Instructions print in Keil A166 syntax, which openc166 assembles. Only the
// instructions the code generator selects are described here; encodings
// stay in openc166's instruction table. Generic JMP and CALL are used so
// that openc166 picks the short or long form that reaches the target.
//
//===----------------------------------------------------------------------===//

//===----------------------------------------------------------------------===//
// Nodes
//===----------------------------------------------------------------------===//

def SDT_C166Wrapper  : SDTypeProfile<1, 1, [SDTCisSameAs<0, 1>,
                                            SDTCisPtrTy<0>]>;
def SDT_C166Call     : SDTypeProfile<0, -1, [SDTCisVT<0, i16>]>;
def SDT_C166BrCC     : SDTypeProfile<0, 4, [SDTCisVT<0, i16>,
                                            SDTCisVT<1, i16>,
                                            SDTCisVT<2, i16>,
                                            SDTCisVT<3, OtherVT>]>;
def SDT_C166SelectCC : SDTypeProfile<1, 5, [SDTCisVT<0, i16>,
                                            SDTCisVT<1, i16>,
                                            SDTCisVT<2, i16>,
                                            SDTCisVT<3, i16>,
                                            SDTCisVT<4, i16>,
                                            SDTCisVT<5, i16>]>;

// A _Bool result in USR0 (PSW.6), as TASKING returns a bit: set before
// RET, read after the call.
def C166setusr0  : SDNode<"C166ISD::SETUSR0", SDTypeProfile<0, 1, [SDTCisVT<0, i16>]>,
                          [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;
def C166getusr0  : SDNode<"C166ISD::GETUSR0", SDTypeProfile<1, 0, [SDTCisVT<0, i16>]>,
                          [SDNPHasChain, SDNPInGlue, SDNPOutGlue]>;
// ... from bit n of a word (BMOV USR0, Rw.n), or its complement (BMOVN):
// (value, n).
def C166setusr0b : SDNode<"C166ISD::SETUSR0B", SDTypeProfile<0, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>]>,
                          [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;
def C166setusr0nb : SDNode<"C166ISD::SETUSR0NB", SDTypeProfile<0, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>]>,
                           [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;
// _putbit(value, word, n) (c166.h: a call of __c166_putbit): (address, n,
// value); and with value bit m of a word (address, n, word, m), or that
// bit's complement. Selected in C++ (C166DAGToDAG::selectPutBit).
def C166putbit   : SDNode<"C166ISD::PUTBIT", SDTypeProfile<0, 3, [SDTCisVT<0, i16>, SDTCisVT<1, i16>, SDTCisVT<2, i16>]>,
                          [SDNPHasChain]>;
def C166putbitb  : SDNode<"C166ISD::PUTBITB", SDTypeProfile<0, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>, SDTCisVT<2, i16>, SDTCisVT<3, i16>]>,
                          [SDNPHasChain]>;
def C166putbitnb : SDNode<"C166ISD::PUTBITNB", SDTypeProfile<0, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>, SDTCisVT<2, i16>, SDTCisVT<3, i16>]>,
                          [SDNPHasChain]>;
def C166ret      : SDNode<"C166ISD::RET", SDTNone,
                          [SDNPHasChain, SDNPOptInGlue, SDNPVariadic]>;
def C166Wrapper  : SDNode<"C166ISD::WRAPPER", SDT_C166Wrapper>;
def C166call     : SDNode<"C166ISD::CALL", SDT_C166Call,
                          [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue,
                           SDNPVariadic]>;
// A far call (CALLS SEG f, f), to a function that returns with RETS.
def C166calls    : SDNode<"C166ISD::CALLS", SDT_C166Call,
                          [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue,
                           SDNPVariadic]>;
// Compare and branch in one node: (lhs, rhs, condition, destination).
def C166brcc     : SDNode<"C166ISD::BRCC", SDT_C166BrCC, [SDNPHasChain]>;
// (true value, false value, lhs, rhs, condition).
def C166selectcc : SDNode<"C166ISD::SELECT_CC", SDT_C166SelectCC>;
// The same on the low bytes of lhs and rhs (CMPB), for bytes compared as
// words: the condition is the one for the bytes.
def C166brccb     : SDNode<"C166ISD::BRCCB", SDT_C166BrCC, [SDNPHasChain]>;
def C166selectccb : SDNode<"C166ISD::SELECT_CCB", SDT_C166SelectCC>;
// 32-bit add/subtract on word halves: (lo, hi) of a op (lo, hi) of b.
def SDT_C166Arith32 : SDTypeProfile<2, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                           SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                           SDTCisVT<4, i16>, SDTCisVT<5, i16>]>;
def C166add32 : SDNode<"C166ISD::ADD32", SDT_C166Arith32>;
// Loads and stores through _far/_huge pointers: (offset, page or segment,
// mode). Mode: bit 0 = far (EXTP) rather than huge (EXTS); bits 1-2 = 0
// word, 1 zero-extended byte, 2 sign-extended byte, 3 a byte whose high
// byte is not used (loads only).
def SDT_C166FarLd : SDTypeProfile<1, 3, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                         SDTCisVT<2, i16>, SDTCisVT<3, i16>]>;
def SDT_C166FarSt : SDTypeProfile<0, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                         SDTCisVT<2, i16>, SDTCisVT<3, i16>]>;
def C166farld : SDNode<"C166ISD::FARLD", SDT_C166FarLd,
                       [SDNPHasChain, SDNPMayLoad, SDNPMemOperand]>;
def C166farst : SDNode<"C166ISD::FARST", SDT_C166FarSt,
                       [SDNPHasChain, SDNPMayStore, SDNPMemOperand]>;
// The same for a named _far/_huge variable: (symbol, mode) and
// (value, symbol, mode), as EXTS #SEG x / EXTP #PAG x and a direct address.
def SDT_C166FarLdA : SDTypeProfile<1, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                          SDTCisVT<2, i16>]>;
def SDT_C166FarStA : SDTypeProfile<0, 3, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                          SDTCisVT<2, i16>]>;
def C166farlda : SDNode<"C166ISD::FARLDA", SDT_C166FarLdA,
                        [SDNPHasChain, SDNPMayLoad, SDNPMemOperand]>;
def C166farsta : SDNode<"C166ISD::FARSTA", SDT_C166FarStA,
                        [SDNPHasChain, SDNPMayStore, SDNPMemOperand]>;
def C166sub32 : SDNode<"C166ISD::SUB32", SDT_C166Arith32>;
// y +/- the high word of (hi:lo + 8000H), the high word of a product
// rounded: (result, lo destroyed) of (y, lo, hi). ADD lo, lo puts bit 15
// of lo into C; ADDC/SUBC y, hi adds (subtracts) it with hi.
def SDT_C166Rnd : SDTypeProfile<2, 3, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                       SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                       SDTCisVT<4, i16>]>;
def C166addrnd : SDNode<"C166ISD::ADDRND", SDT_C166Rnd>;
def C166subrnd : SDNode<"C166ISD::SUBRND", SDT_C166Rnd>;
// The same of a product a * b in MDH:MDL: (y, a, b, kind), kind bit 0 =
// subtract, bit 1 = signed (MUL).
def SDT_C166MulRnd : SDTypeProfile<1, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                          SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                          SDTCisVT<4, i16>]>;
def C166mulrnd : SDNode<"C166ISD::MULRND", SDT_C166MulRnd>;
// y +/- an unsigned compare (as 0 or 1): CMP a, b leaves a < b in C, which
// ADDC/SUBC y, #0 adds or subtracts; the opposite (a >= b, 1 - C) is
// SUBC y, #0FFFFH (y + 1 - C) or ADDC y, #0FFFFH (y - 1 + C). (y, a, b,
// kind): kind bit 0 = the opposite, bit 1 = subtract.
def SDT_C166AddCmp : SDTypeProfile<1, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                          SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                          SDTCisVT<4, i16>]>;
def C166addcmp : SDNode<"C166ISD::ADDCMP", SDT_C166AddCmp>;
// A 32 / 16-bit division whose quotient fits 16 bits (DIVL/DIVLU):
// (quotient, remainder) of (lo, hi, divisor, kind), kind bit 0 = signed.
// MULDIVL divides the product a * b where MUL/MULU leaves it: (a, b,
// divisor, kind), kind bit 1 = a signed multiply.
def SDT_C166DivL : SDTypeProfile<2, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                        SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                        SDTCisVT<4, i16>, SDTCisVT<5, i16>]>;
def C166divl : SDNode<"C166ISD::DIVL", SDT_C166DivL>;
def C166muldivl : SDNode<"C166ISD::MULDIVL", SDT_C166DivL>;
// Bits 8-23 of hi:lo, (lo >> 8) | (hi << 8): (result, hi destroyed) of
// (lo, hi). MOVB RLd, RHd / MOVB RHd, RLhi where both are byte registers.
def SDT_C166Mid8 : SDTypeProfile<2, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                        SDTCisVT<2, i16>, SDTCisVT<3, i16>]>;
def C166mid8 : SDNode<"C166ISD::MID8", SDT_C166Mid8>;
// (hi << 1) | (lo >> 15) and (hi << 15) | (lo >> 1): bits 15-30 and 1-16
// of hi:lo, one shift and the bit that crosses moved with BMOV: (hi, lo).
def SDT_C166Fun : SDTypeProfile<1, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                       SDTCisVT<2, i16>]>;
def C166fun15 : SDNode<"C166ISD::FUN15", SDT_C166Fun>;
def C166fun1 : SDNode<"C166ISD::FUN1", SDT_C166Fun>;
// Signed add/subtract with overflow: (result, overflow as 0 or 1).
def SDT_C166ArithO : SDTypeProfile<2, 2, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                          SDTCisVT<2, i16>, SDTCisVT<3, i16>]>;
def C166saddo : SDNode<"C166ISD::SADDO", SDT_C166ArithO, [SDNPCommutative]>;
def C166ssubo : SDNode<"C166ISD::SSUBO", SDT_C166ArithO>;
// The same on 32 bits: (lo, hi, overflow) of (lo, hi) of a op (lo, hi) of b.
def SDT_C166ArithO32 : SDTypeProfile<3, 4, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                            SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                            SDTCisVT<4, i16>, SDTCisVT<5, i16>,
                                            SDTCisVT<6, i16>]>;
def C166saddo32 : SDNode<"C166ISD::SADDO32", SDT_C166ArithO32>;
def C166ssubo32 : SDNode<"C166ISD::SSUBO32", SDT_C166ArithO32>;
// 32-bit saturating add/subtract on word halves: (lo, hi) of a, of b,
// mode (0 unsigned add, 1 unsigned subtract, 2 signed add, 3 signed sub).
def SDT_C166Sat32 : SDTypeProfile<2, 5, [SDTCisVT<0, i16>, SDTCisVT<1, i16>,
                                         SDTCisVT<2, i16>, SDTCisVT<3, i16>,
                                         SDTCisVT<4, i16>, SDTCisVT<5, i16>,
                                         SDTCisVT<6, i16>]>;
def C166sat32 : SDNode<"C166ISD::SAT32", SDT_C166Sat32>;

def SDT_C166CallSeqStart : SDCallSeqStart<[SDTCisVT<0, i16>,
                                           SDTCisVT<1, i16>]>;
def SDT_C166CallSeqEnd   : SDCallSeqEnd<[SDTCisVT<0, i16>, SDTCisVT<1, i16>]>;
def callseq_start : SDNode<"ISD::CALLSEQ_START", SDT_C166CallSeqStart,
                           [SDNPHasChain, SDNPOutGlue]>;
def callseq_end   : SDNode<"ISD::CALLSEQ_END", SDT_C166CallSeqEnd,
                           [SDNPHasChain, SDNPOptInGlue, SDNPOutGlue]>;

//===----------------------------------------------------------------------===//
// Operands
//===----------------------------------------------------------------------===//

def imm16 : Operand<i16> {
  let PrintMethod = "printImm16";
}

def imm4 : Operand<i16>, ImmLeaf<i16, [{ return Imm >= 0 && Imm < 16; }]>;

// [Rw] or [Rw+#data16].
def memop : Operand<i16> {
  let PrintMethod = "printMemOperand";
  let MIOperandInfo = (ops GPR, i16imm);
}

// A 16-bit data address, used directly (MOV Rw, mem).
def absaddr : Operand<i16> {
  let PrintMethod = "printAbsAddr";
}

// A word register of R0..R7 used as its low byte: R5 prints as RL5.
def GPRLlo : RegisterOperand<GPRL, "printLowByte">;
// ... and as its high byte: R5 prints as RH5.
def GPRLhi : RegisterOperand<GPRL, "printHighByte">;

def brtarget   : Operand<OtherVT>;
def calltarget : Operand<i16>;

def cccode : Operand<i16> {
  let PrintMethod = "printCondCode";
}

def addr : ComplexPattern<iPTR, 2, "SelectAddr", [frameindex], []>;
// The offset word of a _far/_huge access: a register plus a constant.
def faraddr : ComplexPattern<i16, 2, "SelectFarAddr", [], []>;

// A bit used by its A166 name (IEN, P2.3): _sfrbit and _atbit()
// declarations, recognised by isBitGlobal (C166Globals.h).
def bitglobal : PatLeaf<(tglobaladdr), [{
  return isBitGlobal(cast<GlobalAddressSDNode>(N)->getGlobal());
}]>;
def bitsym : Operand<i16>;

//===----------------------------------------------------------------------===//
// Instruction classes
//===----------------------------------------------------------------------===//

class C166Inst<int size, dag outs, dag ins, string asmstr, list<dag> pattern>
    : Instruction {
  let Namespace = "C166";
  let OutOperandList = outs;
  let InOperandList = ins;
  let AsmString = asmstr;
  let Pattern = pattern;
  let Size = size;
}

class C166Pseudo<dag outs, dag ins, string asmstr, list<dag> pattern>
    : C166Inst<0, outs, ins, asmstr, pattern> {
  let isPseudo = 1;
  let isCodeGenOnly = 1;
}

//===----------------------------------------------------------------------===//
// Pseudo instructions
//===----------------------------------------------------------------------===//

let Defs = [R0], Uses = [R0] in {
def ADJCALLSTACKDOWN : C166Pseudo<(outs), (ins i16imm:$amt1, i16imm:$amt2),
                                  "; ADJCALLSTACKDOWN $amt1, $amt2",
                                  [(callseq_start timm:$amt1, timm:$amt2)]>;
def ADJCALLSTACKUP   : C166Pseudo<(outs), (ins i16imm:$amt1, i16imm:$amt2),
                                  "; ADJCALLSTACKUP $amt1, $amt2",
                                  [(callseq_end timm:$amt1, timm:$amt2)]>;
}

// The address of a stack object. eliminateFrameIndex turns it into
// MOV Rd, R0 / ADD Rd, #offset.
let Defs = [PSW] in
def FRMIDX : C166Pseudo<(outs GPR:$rd), (ins memop:$addr),
                        "; FRMIDX $rd, $addr", [(set GPR:$rd, addr:$addr)]>;

//===----------------------------------------------------------------------===//
// Moves. Every move sets the N and Z flags on the C166.
//===----------------------------------------------------------------------===//

let Defs = [PSW] in {
let isMoveReg = 1, hasSideEffects = 0 in
def MOVrr : C166Inst<2, (outs GPR:$rd), (ins GPR:$rs), "MOV\t$rd, $rs", []>;

let isReMaterializable = 1, isAsCheapAsAMove = 1, isMoveImm = 1 in
def MOVri : C166Inst<4, (outs GPR:$rd), (ins imm16:$imm), "MOV\t$rd, #$imm",
                     [(set GPR:$rd, imm:$imm)]>;

let mayLoad = 1 in {
def MOVrm  : C166Inst<4, (outs GPR:$rd), (ins memop:$addr),
                      "MOV\t$rd, $addr", [(set GPR:$rd, (load addr:$addr))]>;
def MOVBrm : C166Inst<4, (outs GPRLlo:$rd), (ins memop:$addr),
                      "MOVB\t$rd, $addr", []>;
// Direct loads can fold into a JB/JNB on one of their bits.
let canFoldAsLoad = 1 in {
def MOVra  : C166Inst<4, (outs GPR:$rd), (ins absaddr:$addr),
                      "MOV\t$rd, $addr", []>;
def MOVBra : C166Inst<4, (outs GPRLlo:$rd), (ins absaddr:$addr),
                      "MOVB\t$rd, $addr", []>;
}
}

let mayStore = 1 in {
def MOVmr  : C166Inst<4, (outs), (ins memop:$addr, GPR:$rs),
                      "MOV\t$addr, $rs", [(store GPR:$rs, addr:$addr)]>;
def MOVBmr : C166Inst<4, (outs), (ins memop:$addr, GPRLlo:$rs),
                      "MOVB\t$addr, $rs", []>;
def MOVar  : C166Inst<4, (outs), (ins absaddr:$addr, GPR:$rs),
                      "MOV\t$addr, $rs", []>;
def MOVBar : C166Inst<4, (outs), (ins absaddr:$addr, GPRLlo:$rs),
                      "MOVB\t$addr, $rs", []>;
// 0 and 0FFFFH stored from the constant registers ZEROS and ONES, with no
// register to load first.
def MOVaZ  : C166Inst<4, (outs), (ins absaddr:$addr), "MOV\t$addr, ZEROS", []>;
def MOVaO  : C166Inst<4, (outs), (ins absaddr:$addr), "MOV\t$addr, ONES", []>;
def MOVBaZ : C166Inst<4, (outs), (ins absaddr:$addr), "MOVB\t$addr, ZEROS", []>;
def MOVBaO : C166Inst<4, (outs), (ins absaddr:$addr), "MOVB\t$addr, ONES", []>;
}

def MOVBZ : C166Inst<2, (outs GPR:$rd), (ins GPRLlo:$rs), "MOVBZ\t$rd, $rs",
                     []>;
let mayLoad = 1, canFoldAsLoad = 1 in {
def MOVBZra : C166Inst<4, (outs GPR:$rd), (ins absaddr:$addr),
                       "MOVBZ\t$rd, $addr", []>;
def MOVBSra : C166Inst<4, (outs GPR:$rd), (ins absaddr:$addr),
                       "MOVBS\t$rd, $addr", []>;
}
def MOVBS : C166Inst<2, (outs GPR:$rd), (ins GPRLlo:$rs), "MOVBS\t$rd, $rs",
                     []>;

// User stack push and pop, for saving registers in the prologue/epilogue.
let Defs = [R0, PSW], Uses = [R0] in {
let mayStore = 1 in
def PUSHU : C166Inst<2, (outs), (ins GPR:$rs), "MOV\t[-R0], $rs", []>;
let mayLoad = 1 in
def POPU  : C166Inst<2, (outs GPR:$rd), (ins), "MOV\t$rd, [R0+]", []>;
}
} // Defs = [PSW]

// Loads that step the pointer on: MOV Rd, [Rs+] and MOVB Rb, [Rs+] (the
// pointer grows by the size read). Selected in C++ (post-increment loads
// are not TableGen patterns), so their lack of side effects is stated.
let mayLoad = 1, hasSideEffects = 0, Defs = [PSW],
    Constraints = "$base = $wb" in {
def MOVrpi  : C166Inst<2, (outs GPR:$rd, GPR:$wb), (ins GPR:$base),
                       "MOV\t$rd, [$base+]", []>;
def MOVBrpi : C166Inst<2, (outs GPRLlo:$rd, GPR:$wb), (ins GPR:$base),
                       "MOVB\t$rd, [$base+]", []>;
// MOVB Rb, [Rs+] then MOVBZ/MOVBS Rd, Rb, printed as two instructions.
def MOVBZrpi : C166Pseudo<(outs GPRL:$rd, GPR:$wb), (ins GPR:$base), "", []>;
def MOVBSrpi : C166Pseudo<(outs GPRL:$rd, GPR:$wb), (ins GPR:$base), "", []>;
}
// Byte loads and stores: i8 is not a legal type, so these come as
// extending loads and truncating stores of i16. The byte instructions use
// the low half of a word register in R0..R7.
def : Pat<(i16 (extloadi8 addr:$a)), (MOVBrm addr:$a)>;
def : Pat<(i16 (zextloadi8 addr:$a)), (MOVBZ (MOVBrm addr:$a))>;
def : Pat<(i16 (sextloadi8 addr:$a)), (MOVBS (MOVBrm addr:$a))>;
def : Pat<(truncstorei8 GPR:$v, addr:$a), (MOVBmr addr:$a, GPR:$v)>;

// Accesses to a global or a fixed address go through the DPPs directly.
// "op" is the address operand as (ins ...); !setdagop puts an instruction
// in front of it.
multiclass AbsAccess<dag a, dag op> {
  def : Pat<(i16 (load a)), !setdagop(op, MOVra)>;
  def : Pat<(store GPR:$v, a), !con(!setdagop(op, MOVar), (MOVar GPR:$v))>;
  def : Pat<(i16 (extloadi8 a)), !setdagop(op, MOVBra)>;
  def : Pat<(i16 (zextloadi8 a)), !setdagop(op, MOVBZra)>;
  def : Pat<(i16 (sextloadi8 a)), !setdagop(op, MOVBSra)>;
  def : Pat<(truncstorei8 GPR:$v, a),
            !con(!setdagop(op, MOVBar), (MOVBar GPR:$v))>;
}
multiclass AbsConstStore<dag a, dag op> {
  def : Pat<(store (i16 0), a), !setdagop(op, MOVaZ)>;
  def : Pat<(store (i16 -1), a), !setdagop(op, MOVaO)>;
  def : Pat<(truncstorei8 (i16 0), a), !setdagop(op, MOVBaZ)>;
  def : Pat<(truncstorei8 (i16 255), a), !setdagop(op, MOVBaO)>;
  def : Pat<(truncstorei8 (i16 -1), a), !setdagop(op, MOVBaO)>;
}
let AddedComplexity = 10 in {
defm : AbsAccess<(C166Wrapper tglobaladdr:$g), (ins tglobaladdr:$g)>;
defm : AbsAccess<(i16 imm:$a), (ins imm:$a)>;
}
let AddedComplexity = 15 in {
defm : AbsConstStore<(C166Wrapper tglobaladdr:$g), (ins tglobaladdr:$g)>;
defm : AbsConstStore<(i16 imm:$a), (ins imm:$a)>;
}

def : Pat<(sext_inreg GPR:$r, i8), (MOVBS GPR:$r)>;
// x & 255 as MOVBZ (2 bytes, not AND #255 in 4).
def : Pat<(and GPR:$r, 255), (MOVBZ GPR:$r)>;

// Addresses as values.
def : Pat<(C166Wrapper tglobaladdr:$g),   (MOVri tglobaladdr:$g)>;
def : Pat<(C166Wrapper texternalsym:$s),  (MOVri texternalsym:$s)>;
def : Pat<(C166Wrapper tblockaddress:$b), (MOVri tblockaddress:$b)>;
def : Pat<(C166Wrapper tjumptable:$j),    (MOVri tjumptable:$j)>;

//===----------------------------------------------------------------------===//
// Two-operand ALU instructions: Rd := Rd op Rs, Rd := Rd op #imm16.
//===----------------------------------------------------------------------===//

multiclass ALU<string mnemonic, SDNode node, bit commutable> {
  let Constraints = "$src = $rd", Defs = [PSW] in {
    // Rd := Rd op mem, for a global or a fixed address.
    let mayLoad = 1 in
    def ra : C166Inst<4, (outs GPR:$rd), (ins GPR:$src, absaddr:$addr),
                      !strconcat(mnemonic, "\t$rd, $addr"), []>;
    let isCommutable = commutable in
    def rr : C166Inst<2, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
                      !strconcat(mnemonic, "\t$rd, $rs"),
                      [(set GPR:$rd, (node GPR:$src, GPR:$rs))]>;
    def ri : C166Inst<4, (outs GPR:$rd), (ins GPR:$src, imm16:$imm),
                      !strconcat(mnemonic, "\t$rd, #$imm"),
                      [(set GPR:$rd, (node GPR:$src, imm:$imm))]>;
  }
}

defm ADD : ALU<"ADD", add, 1>;

// x + (-n) is printed as SUB x, #n.
def NegImm : SDNodeXForm<imm, [{
  return CurDAG->getTargetConstant(-N->getSExtValue(), SDLoc(N), MVT::i16);
}]>;
def negimm : ImmLeaf<i16, [{ return Imm < 0 && Imm != -32768; }], NegImm>;
defm SUB : ALU<"SUB", sub, 0>;
defm AND : ALU<"AND", and, 1>;
defm OR  : ALU<"OR",  or,  1>;
defm XOR : ALU<"XOR", xor, 1>;

let AddedComplexity = 1 in
def : Pat<(add GPR:$a, negimm:$n), (SUBri GPR:$a, (NegImm $n))>;

// A load from a global or a fixed address folded into the ALU instruction.
multiclass ALUMem<SDNode node, Instruction inst, bit commutable> {
  let AddedComplexity = 12 in {
    def : Pat<(node GPR:$a, (i16 (load (C166Wrapper tglobaladdr:$g)))),
              (inst GPR:$a, tglobaladdr:$g)>;
    def : Pat<(node GPR:$a, (i16 (load (i16 imm:$m)))), (inst GPR:$a, imm:$m)>;
    if commutable then {
      def : Pat<(node (i16 (load (C166Wrapper tglobaladdr:$g))), GPR:$a),
                (inst GPR:$a, tglobaladdr:$g)>;
      def : Pat<(node (i16 (load (i16 imm:$m))), GPR:$a), (inst GPR:$a, imm:$m)>;
    }
  }
}
defm : ALUMem<add, ADDra, 1>;
defm : ALUMem<sub, SUBra, 0>;
defm : ALUMem<and, ANDra, 1>;
defm : ALUMem<or,  ORra,  1>;
defm : ALUMem<xor, XORra, 1>;

// x op (any-extended byte from a global or a fixed address) as the byte
// instruction, ADDB Rb, mem: the loaded byte's high byte is unspecified,
// so a result whose high byte is x's is one the word operation can give.
let Constraints = "$src = $rd", Defs = [PSW], mayLoad = 1 in
foreach op = ["ADD", "SUB", "AND", "OR", "XOR"] in
def op#"Bra" : C166Inst<4, (outs GPRLlo:$rd), (ins GPRLlo:$src, absaddr:$addr),
                        op#"B\t$rd, $addr", []>;
multiclass ALUByteMem<SDNode node, Instruction inst, bit commutable> {
  let AddedComplexity = 13 in {
    def : Pat<(node GPR:$a, (i16 (extloadi8 (C166Wrapper tglobaladdr:$g)))),
              (inst GPR:$a, tglobaladdr:$g)>;
    def : Pat<(node GPR:$a, (i16 (extloadi8 (i16 imm:$m)))),
              (inst GPR:$a, imm:$m)>;
    if commutable then {
      def : Pat<(node (i16 (extloadi8 (C166Wrapper tglobaladdr:$g))), GPR:$a),
                (inst GPR:$a, tglobaladdr:$g)>;
      def : Pat<(node (i16 (extloadi8 (i16 imm:$m))), GPR:$a),
                (inst GPR:$a, imm:$m)>;
    }
  }
}
defm : ALUByteMem<add, ADDBra, 1>;
defm : ALUByteMem<sub, SUBBra, 0>;
defm : ALUByteMem<and, ANDBra, 1>;
defm : ALUByteMem<or,  ORBra,  1>;
defm : ALUByteMem<xor, XORBra, 1>;

let Constraints = "$src = $rd", Defs = [PSW] in {
def NEG : C166Inst<2, (outs GPR:$rd), (ins GPR:$src), "NEG\t$rd",
                   [(set GPR:$rd, (ineg GPR:$src))]>;
let AddedComplexity = 1 in
def CPL : C166Inst<2, (outs GPR:$rd), (ins GPR:$src), "CPL\t$rd",
                   [(set GPR:$rd, (not GPR:$src))]>;
}

// PRIOR Rd, Rs: the number of left shifts that normalize Rs (its leading
// zeros; 0 for 0), Rs unchanged.
let Defs = [PSW] in
def PRIOR : C166Inst<2, (outs GPR:$rd), (ins GPR:$rs), "PRIOR\t$rd, $rs",
                     [(set GPR:$rd, (ctlz_zero_poison GPR:$rs))]>;

// Shifts and rotates: by the low four bits of a register, or by #0..15.
multiclass Shift<string mnemonic, SDNode node> {
  let Constraints = "$src = $rd", Defs = [PSW] in {
    def rr : C166Inst<2, (outs GPR:$rd), (ins GPR:$src, GPR:$rs),
                      !strconcat(mnemonic, "\t$rd, $rs"),
                      [(set GPR:$rd, (node GPR:$src, GPR:$rs))]>;
    def ri : C166Inst<2, (outs GPR:$rd), (ins GPR:$src, imm16:$n),
                      !strconcat(mnemonic, "\t$rd, #$n"),
                      [(set GPR:$rd, (node GPR:$src, imm4:$n))]>;
  }
}

defm SHL  : Shift<"SHL",  shl>;
defm SHR  : Shift<"SHR",  srl>;
defm ASHR : Shift<"ASHR", sra>;
defm ROL  : Shift<"ROL",  rotl>;
defm ROR  : Shift<"ROR",  rotr>;

// The instructions use the low four bits of the count: a count masked to
// them needs no AND, and 16 - n (the bits crossing between the words of a
// 32-bit shift) is -n.
multiclass ShiftCount<SDNode node, C166Inst rr> {
  def : Pat<(node GPR:$x, (and GPR:$n, 15)), (rr GPR:$x, GPR:$n)>;
  def : Pat<(node GPR:$x, (and (not GPR:$n), 15)), (rr GPR:$x, (CPL GPR:$n))>;
  def : Pat<(node GPR:$x, (xor (and GPR:$n, 15), 15)), (rr GPR:$x, (CPL GPR:$n))>;
  def : Pat<(node GPR:$x, (sub 16, GPR:$n)), (rr GPR:$x, (NEG GPR:$n))>;
}
defm : ShiftCount<shl, SHLrr>;
defm : ShiftCount<srl, SHRrr>;
defm : ShiftCount<sra, ASHRrr>;

// 32-bit add and subtract: ADD + ADDC, SUB + SUBC. The carry passes
// through the flags, which every register copy changes, so each pair is one
// pseudo instruction until it is printed.
def ADDCrr : C166Inst<2, (outs), (ins GPR:$a, GPR:$b), "ADDC\t$a, $b", []>;
def SUBCrr : C166Inst<2, (outs), (ins GPR:$a, GPR:$b), "SUBC\t$a, $b", []>;
def ADDCri : C166Inst<4, (outs), (ins GPR:$a, imm16:$b), "ADDC\t$a, #$b", []>;
def SUBCri : C166Inst<4, (outs), (ins GPR:$a, imm16:$b), "SUBC\t$a, #$b", []>;
let Constraints = "$alo = $lo, $ahi = $hi", Defs = [PSW] in {
let isCommutable = 1 in
def ADD32 : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                       (ins GPR:$alo, GPR:$ahi, GPR:$blo, GPR:$bhi), "",
                       [(set GPR:$lo, GPR:$hi,
                             (C166add32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                        GPR:$bhi))]>;
def SUB32 : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                       (ins GPR:$alo, GPR:$ahi, GPR:$blo, GPR:$bhi), "",
                       [(set GPR:$lo, GPR:$hi,
                             (C166sub32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                        GPR:$bhi))]>;
let Constraints = "$y = $d, $lo = $lod" in {
def ADDRND : C166Pseudo<(outs GPR:$d, GPR:$lod),
                        (ins GPR:$y, GPR:$lo, GPR:$hi), "",
                        [(set GPR:$d, GPR:$lod,
                              (C166addrnd GPR:$y, GPR:$lo, GPR:$hi))]>;
def SUBRND : C166Pseudo<(outs GPR:$d, GPR:$lod),
                        (ins GPR:$y, GPR:$lo, GPR:$hi), "",
                        [(set GPR:$d, GPR:$lod,
                              (C166subrnd GPR:$y, GPR:$lo, GPR:$hi))]>;
}
// y +/- an unsigned compare (ADDCMP, see C166addcmp).
let Constraints = "$y = $d", Defs = [PSW] in {
def ADDCMPrr : C166Pseudo<(outs GPR:$d),
                          (ins GPR:$y, GPR:$a, GPR:$b, i16imm:$k), "",
                          [(set GPR:$d, (C166addcmp GPR:$y, GPR:$a, GPR:$b,
                                                    timm:$k))]>;
def ADDCMPri : C166Pseudo<(outs GPR:$d),
                          (ins GPR:$y, GPR:$a, imm16:$b, i16imm:$k), "",
                          [(set GPR:$d, (C166addcmp GPR:$y, GPR:$a, imm:$b,
                                                    timm:$k))]>;
}
// With a constant: ADD lo, #n; ADDC hi, #m (only ADD hi, #m when n is 0),
// as for pointer + offset with 32-bit pointers.
def ADD32ri : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                         (ins GPR:$alo, GPR:$ahi, imm16:$blo, imm16:$bhi), "",
                         [(set GPR:$lo, GPR:$hi,
                               (C166add32 GPR:$alo, GPR:$ahi, imm:$blo,
                                          imm:$bhi))]>;
def SUB32ri : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                         (ins GPR:$alo, GPR:$ahi, imm16:$blo, imm16:$bhi), "",
                         [(set GPR:$lo, GPR:$hi,
                               (C166sub32 GPR:$alo, GPR:$ahi, imm:$blo,
                                          imm:$bhi))]>;
// A register low half and a constant high half (a + (unsigned long)b):
// ADD lo, blo; ADDC hi, #n.
def ADD32rh : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                         (ins GPR:$alo, GPR:$ahi, GPR:$blo, imm16:$bhi), "",
                         [(set GPR:$lo, GPR:$hi,
                               (C166add32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                          imm:$bhi))]>;
def SUB32rh : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                         (ins GPR:$alo, GPR:$ahi, GPR:$blo, imm16:$bhi), "",
                         [(set GPR:$lo, GPR:$hi,
                               (C166sub32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                          imm:$bhi))]>;
}

// Saturating add and subtract: the operation, a jump over the limit when
// there was no carry (borrow, overflow), and the limit:
//   ADD rd, b; JMPR cc_NC, 1f; MOV rd, #0FFFFH; 1:
// Signed, the limit follows from the sign of the wrapped result:
//   ADD rd, b; JMPR cc_NV, 1f; ASHR rd, #15; XOR rd, #8000H; 1:
// Expanded when printed, so that nothing comes between the parts.
let Constraints = "$a = $rd", Defs = [PSW] in {
def UADDSAT : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (uaddsat GPR:$a, GPR:$b))]>;
def USUBSAT : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (usubsat GPR:$a, GPR:$b))]>;
def SADDSAT : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (saddsat GPR:$a, GPR:$b))]>;
def SSUBSAT : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (ssubsat GPR:$a, GPR:$b))]>;
// |a - b| and |a|: the subtraction, a jump over NEG when it did not borrow
// (unsigned) or a >= b (signed), and NEG; |a|: JNB a.15 over NEG.
def ABDU16 : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                        [(set GPR:$rd, (abdu GPR:$a, GPR:$b))]>;
def ABDS16 : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                        [(set GPR:$rd, (abds GPR:$a, GPR:$b))]>;
def ABS16 : C166Pseudo<(outs GPR:$rd), (ins GPR:$a), "",
                       [(set GPR:$rd, (abs GPR:$a))]>;
// With a constant: ADD rd, #n (no register for it).
def UADDSATri : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, imm16:$b), "",
                           [(set GPR:$rd, (uaddsat GPR:$a, imm:$b))]>;
def USUBSATri : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, imm16:$b), "",
                           [(set GPR:$rd, (usubsat GPR:$a, imm:$b))]>;
def SADDSATri : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, imm16:$b), "",
                           [(set GPR:$rd, (saddsat GPR:$a, imm:$b))]>;
def SSUBSATri : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, imm16:$b), "",
                           [(set GPR:$rd, (ssubsat GPR:$a, imm:$b))]>;
// Signed add/subtract with the overflow as 0 or 1:
//   ADD rd, b; MOV ov, #0; BMOV ov.0, V
// (MOV leaves V alone). A branch on ov right after becomes JMP cc_V.
def SADDO : C166Pseudo<(outs GPR:$rd, GPR:$ov), (ins GPR:$a, GPR:$b), "",
                       [(set GPR:$rd, GPR:$ov, (C166saddo GPR:$a, GPR:$b))]>;
def SSUBO : C166Pseudo<(outs GPR:$rd, GPR:$ov), (ins GPR:$a, GPR:$b), "",
                       [(set GPR:$rd, GPR:$ov, (C166ssubo GPR:$a, GPR:$b))]>;
}
// The same on 32 bits: ADD lo, blo; ADDC hi, bhi; MOV ov, #0; BMOV ov.0, V.
// After ADDC (SUBC), V is the overflow of the whole 32-bit operation.
let Constraints = "$alo = $lo, $ahi = $hi", Defs = [PSW] in {
def SADDO32 : C166Pseudo<(outs GPR:$lo, GPR:$hi, GPR:$ov),
                         (ins GPR:$alo, GPR:$ahi, GPR:$blo, GPR:$bhi), "",
                         [(set GPR:$lo, GPR:$hi, GPR:$ov,
                               (C166saddo32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                            GPR:$bhi))]>;
def SSUBO32 : C166Pseudo<(outs GPR:$lo, GPR:$hi, GPR:$ov),
                         (ins GPR:$alo, GPR:$ahi, GPR:$blo, GPR:$bhi), "",
                         [(set GPR:$lo, GPR:$hi, GPR:$ov,
                               (C166ssubo32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                            GPR:$bhi))]>;
}
// The same for 32 bits: ADD lo, blo; ADDC hi, bhi; JMPR cc_NC, 1f; the
// limit in both halves (signed: ASHR hi, #15; MOV lo, hi; XOR hi, #8000H).
let Constraints = "$alo = $lo, $ahi = $hi", Defs = [PSW] in
def SAT32 : C166Pseudo<(outs GPR:$lo, GPR:$hi),
                       (ins GPR:$alo, GPR:$ahi, GPR:$blo, GPR:$bhi,
                            imm16:$mode), "",
                       [(set GPR:$lo, GPR:$hi,
                             (C166sat32 GPR:$alo, GPR:$ahi, GPR:$blo,
                                        GPR:$bhi, timm:$mode))]>;

// Rd := Rd op [Rw] and Rd := Rd op [Rw+] with Rw in R1..R3, and the same
// through a _far/_huge pointer (EXTP/EXTS Rseg, #1 first; $far is 1 for
// EXTP). Made from a load and its one use by C166FoldLoads.
let Defs = [PSW], mayLoad = 1 in
foreach op = ["ADD", "SUB", "AND", "OR", "XOR"] in {
  let Constraints = "$src = $rd" in {
    def op#"rind" : C166Inst<2, (outs GPR:$rd), (ins GPR:$src, GPRI:$p),
                             op#"\t$rd, [$p]", []>;
    def op#"fi"   : C166Pseudo<(outs GPR:$rd),
                               (ins GPR:$src, GPRI:$p, GPR:$seg, imm16:$far),
                               "", []>;
  }
  let Constraints = "$src = $rd, $p = $wb" in
  def op#"rpi" : C166Inst<2, (outs GPR:$rd, GPRI:$wb), (ins GPR:$src, GPRI:$p),
                          op#"\t$rd, [$p+]", []>;
}

// Read-modify-write on memory: mem := mem op Rs, and bits of bit-addressable
// memory. Selected in C++ (C166DAGToDAGISel::tryRMW), since a load and a
// store fused into one instruction are not a TableGen pattern.
let mayLoad = 1, mayStore = 1, Defs = [PSW] in {
foreach op = ["ADD", "SUB", "AND", "OR", "XOR"] in {
  def op#"mr"  : C166Inst<4, (outs), (ins absaddr:$addr, GPR:$rs),
                          op#"\t$addr, $rs", []>;
  def op#"Bmr" : C166Inst<4, (outs), (ins absaddr:$addr, GPRLlo:$rs),
                          op#"B\t$addr, $rs", []>;
}
// mem + 1 and mem - 1 in place, from the constant register ONES (0FFFFH;
// its low byte 0FFH): SUB mem, ONES adds 1, ADD mem, ONES takes 1 away.
// Made by C166DeadExtends' increment peephole.
def SUBaO  : C166Inst<4, (outs), (ins absaddr:$addr), "SUB\t$addr, ONES", []>;
def ADDaO  : C166Inst<4, (outs), (ins absaddr:$addr), "ADD\t$addr, ONES", []>;
def SUBBaO : C166Inst<4, (outs), (ins absaddr:$addr), "SUBB\t$addr, ONES", []>;
def ADDBaO : C166Inst<4, (outs), (ins absaddr:$addr), "ADDB\t$addr, ONES", []>;
def BSETa  : C166Inst<2, (outs), (ins absaddr:$addr, imm16:$n),
                      "BSET\t$addr.$n", []>;
def BCLRa  : C166Inst<2, (outs), (ins absaddr:$addr, imm16:$n),
                      "BCLR\t$addr.$n", []>;
def BMOVNa : C166Inst<4, (outs), (ins absaddr:$addr, imm16:$n),
                      "BMOVN\t$addr.$n, $addr.$n", []>;
}

// Through _huge (EXTS Rseg, #1) and _far (EXTP Rpage, #1) pointers. One
// pseudo each, printed as the EXTS/EXTP sequence; the offset is [Rw] or
// [Rw+#data16] (16-bit, as the offset word itself is), and consecutive
// accesses with one segment share an EXTS.
let Defs = [PSW] in {
let mayLoad = 1 in {
foreach sp = ["h", "f"] in {
  def FLD#sp#w   : C166Pseudo<(outs GPR:$rd), (ins memop:$off, GPR:$seg), "", []>;
  def FLD#sp#bz  : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, GPR:$seg), "", []>;
  def FLD#sp#bs  : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, GPR:$seg), "", []>;
  // The byte alone (MOVB), for a compare of bytes (CMPB).
  def FLD#sp#ba  : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, GPR:$seg), "", []>;
}
}
let mayStore = 1 in {
foreach sp = ["h", "f"] in {
  def FST#sp#w : C166Pseudo<(outs), (ins GPR:$v, memop:$off, GPR:$seg), "", []>;
  def FST#sp#b : C166Pseudo<(outs), (ins GPRL:$v, memop:$off, GPR:$seg), "", []>;
}
}
}
// The same with a constant segment or page, #SEG x or a number: EXTS #seg,
// #1 without a register for it.
let Defs = [PSW] in {
let mayLoad = 1 in
foreach sp = ["h", "f"] in {
  def FLDI#sp#w  : C166Pseudo<(outs GPR:$rd), (ins memop:$off, absaddr:$seg), "", []>;
  def FLDI#sp#bz : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, absaddr:$seg), "", []>;
  def FLDI#sp#bs : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, absaddr:$seg), "", []>;
  def FLDI#sp#ba : C166Pseudo<(outs GPRL:$rd), (ins memop:$off, absaddr:$seg), "", []>;
}
let mayStore = 1 in
foreach sp = ["h", "f"] in {
  def FSTI#sp#w : C166Pseudo<(outs), (ins GPR:$v, memop:$off, absaddr:$seg), "", []>;
  def FSTI#sp#b : C166Pseudo<(outs), (ins GPRL:$v, memop:$off, absaddr:$seg), "", []>;
}
}
def EXTSr : C166Inst<2, (outs), (ins GPR:$seg, imm16:$n), "EXTS\t$seg, #$n", []>;
def EXTSi : C166Inst<4, (outs), (ins absaddr:$seg, imm16:$n), "EXTS\t#$seg, #$n", []>;
def EXTPi : C166Inst<4, (outs), (ins absaddr:$pag, imm16:$n), "EXTP\t#$pag, #$n", []>;
let Defs = [PSW] in {
let mayLoad = 1 in
foreach sp = ["h", "f"] in {
  def FLDA#sp#w  : C166Pseudo<(outs GPR:$rd), (ins absaddr:$sym), "", []>;
  def FLDA#sp#bz : C166Pseudo<(outs GPR:$rd), (ins absaddr:$sym), "", []>;
  def FLDA#sp#bs : C166Pseudo<(outs GPR:$rd), (ins absaddr:$sym), "", []>;
}
let mayStore = 1 in
foreach sp = ["h", "f"] in {
  def FSTA#sp#w : C166Pseudo<(outs), (ins GPR:$v, absaddr:$sym), "", []>;
  def FSTA#sp#b : C166Pseudo<(outs), (ins GPRL:$v, absaddr:$sym), "", []>;
}
}
def EXTPr : C166Inst<2, (outs), (ins GPR:$pag, imm16:$n), "EXTP\t$pag, #$n", []>;
// Before instructions that reach ESFRs by short operands (the asm printer).
def EXTR : C166Inst<2, (outs), (ins imm16:$n), "EXTR\t#$n", []>;
def MOVrind : C166Inst<2, (outs GPR:$rd), (ins GPR:$a), "MOV\t$rd, [$a]", []>;
def MOVind  : C166Inst<2, (outs), (ins GPR:$a, GPR:$v), "MOV\t[$a], $v", []>;
def MOVBrind : C166Inst<2, (outs GPRLlo:$rd), (ins GPR:$a), "MOVB\t$rd, [$a]", []>;
def MOVBind  : C166Inst<2, (outs), (ins GPR:$a, GPRLlo:$v), "MOVB\t[$a], $v", []>;

def : Pat<(C166farlda tglobaladdr:$g, (i16 0)), (FLDAhw tglobaladdr:$g)>;
def : Pat<(C166farlda tglobaladdr:$g, (i16 2)), (FLDAhbz tglobaladdr:$g)>;
def : Pat<(C166farlda tglobaladdr:$g, (i16 4)), (FLDAhbs tglobaladdr:$g)>;
def : Pat<(C166farlda tglobaladdr:$g, (i16 1)), (FLDAfw tglobaladdr:$g)>;
def : Pat<(C166farlda tglobaladdr:$g, (i16 3)), (FLDAfbz tglobaladdr:$g)>;
def : Pat<(C166farlda tglobaladdr:$g, (i16 5)), (FLDAfbs tglobaladdr:$g)>;
def : Pat<(C166farsta GPR:$v, tglobaladdr:$g, (i16 0)),
          (FSTAhw GPR:$v, tglobaladdr:$g)>;
def : Pat<(C166farsta GPR:$v, tglobaladdr:$g, (i16 2)),
          (FSTAhb GPR:$v, tglobaladdr:$g)>;
def : Pat<(C166farsta GPR:$v, tglobaladdr:$g, (i16 1)),
          (FSTAfw GPR:$v, tglobaladdr:$g)>;
def : Pat<(C166farsta GPR:$v, tglobaladdr:$g, (i16 3)),
          (FSTAfb GPR:$v, tglobaladdr:$g)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 0)), (FLDhw faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 2)), (FLDhbz faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 4)), (FLDhbs faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 1)), (FLDfw faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 3)), (FLDfbz faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 5)), (FLDfbs faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 6)), (FLDhba faraddr:$o, GPR:$s)>;
def : Pat<(C166farld faraddr:$o, GPR:$s, (i16 7)), (FLDfba faraddr:$o, GPR:$s)>;
def : Pat<(C166farst GPR:$v, faraddr:$o, GPR:$s, (i16 0)),
          (FSThw GPR:$v, faraddr:$o, GPR:$s)>;
def : Pat<(C166farst GPR:$v, faraddr:$o, GPR:$s, (i16 2)),
          (FSThb GPR:$v, faraddr:$o, GPR:$s)>;
def : Pat<(C166farst GPR:$v, faraddr:$o, GPR:$s, (i16 1)),
          (FSTfw GPR:$v, faraddr:$o, GPR:$s)>;
def : Pat<(C166farst GPR:$v, faraddr:$o, GPR:$s, (i16 3)),
          (FSTfb GPR:$v, faraddr:$o, GPR:$s)>;

// A segment or page that is a constant: SEG x or PAG x, or a number.
def farseg : PatLeaf<(tglobaladdr), [{
  unsigned F = cast<GlobalAddressSDNode>(N)->getTargetFlags();
  return F == C166::MO_SEG || F == C166::MO_PAG;
}]>;
def farsegimm : ImmLeaf<i16, [{ return Imm >= 0 && Imm < 256; }]>;
multiclass FarLdConstSeg<int mode, Instruction I> {
  def : Pat<(C166farld faraddr:$o, (C166Wrapper farseg:$s), (i16 mode)),
            (I faraddr:$o, tglobaladdr:$s)>;
  def : Pat<(C166farld faraddr:$o, farsegimm:$s, (i16 mode)),
            (I faraddr:$o, imm:$s)>;
}
multiclass FarStConstSeg<int mode, Instruction I> {
  def : Pat<(C166farst GPR:$v, faraddr:$o, (C166Wrapper farseg:$s),
                       (i16 mode)),
            (I GPR:$v, faraddr:$o, tglobaladdr:$s)>;
  def : Pat<(C166farst GPR:$v, faraddr:$o, farsegimm:$s, (i16 mode)),
            (I GPR:$v, faraddr:$o, imm:$s)>;
}
defm : FarLdConstSeg<0, FLDIhw>;
defm : FarLdConstSeg<2, FLDIhbz>;
defm : FarLdConstSeg<4, FLDIhbs>;
defm : FarLdConstSeg<6, FLDIhba>;
defm : FarLdConstSeg<1, FLDIfw>;
defm : FarLdConstSeg<3, FLDIfbz>;
defm : FarLdConstSeg<5, FLDIfbs>;
defm : FarLdConstSeg<7, FLDIfba>;
defm : FarStConstSeg<0, FSTIhw>;
defm : FarStConstSeg<2, FSTIhb>;
defm : FarStConstSeg<1, FSTIfw>;
defm : FarStConstSeg<3, FSTIfb>;

//===----------------------------------------------------------------------===//
// Multiply and divide through MDH:MDL. Each is one pseudo instruction until
// it is printed, so nothing can come between the operation and reading its
// result.
//===----------------------------------------------------------------------===//

def MULrr   : C166Inst<2, (outs), (ins GPR:$a, GPR:$b), "MUL\t$a, $b", []>;
def MULUrr  : C166Inst<2, (outs), (ins GPR:$a, GPR:$b), "MULU\t$a, $b", []>;
def DIVr    : C166Inst<2, (outs), (ins GPR:$b), "DIV\t$b", []>;
def DIVUr   : C166Inst<2, (outs), (ins GPR:$b), "DIVU\t$b", []>;
def DIVLr   : C166Inst<2, (outs), (ins GPR:$b), "DIVL\t$b", []>;
def DIVLUr  : C166Inst<2, (outs), (ins GPR:$b), "DIVLU\t$b", []>;
def MOVZtoMDL  : C166Inst<4, (outs), (ins), "MOV\tMDL, ZEROS", []>;
def MOVtoMDH   : C166Inst<4, (outs), (ins GPR:$a), "MOV\tMDH, $a", []>;
def MOVtoMDL   : C166Inst<4, (outs), (ins GPR:$a), "MOV\tMDL, $a", []>;
let Uses = [MDL] in
def MOVfromMDL : C166Inst<4, (outs GPR:$rd), (ins), "MOV\t$rd, MDL", []>;
let Uses = [MDH] in
def MOVfromMDH : C166Inst<4, (outs GPR:$rd), (ins), "MOV\t$rd, MDH", []>;
// Byte moves into either half, for MID8 (emitted by the asm printer only).
def MOVBlh : C166Inst<2, (outs GPRLlo:$rd), (ins GPRLhi:$rs), "MOVB\t$rd, $rs", []>;
def MOVBhl : C166Inst<2, (outs GPRLhi:$rd), (ins GPRLlo:$rs), "MOVB\t$rd, $rs", []>;
def MOVBha : C166Inst<4, (outs GPRLhi:$rd), (ins absaddr:$addr), "MOVB\t$rd, $addr", []>;

// Bit 15 of MDL into C (MDL as a short SFR register, added to itself as
// memory), and MDH with it into y.
def ADDMDLMDL : C166Inst<4, (outs), (ins), "ADD\tMDL, 0FE0EH", []>;
def ADDCfromMDH : C166Inst<4, (outs), (ins GPR:$a), "ADDC\t$a, MDH", []>;
def SUBCfromMDH : C166Inst<4, (outs), (ins GPR:$a), "SUBC\t$a, MDH", []>;

let Defs = [MDL, MDH, PSW] in {
// y +/- the high word of a * b + 8000H: MUL(U) a, b; ADD MDL, MDL;
// ADDC (SUBC) y, MDH.
let Constraints = "$y = $d" in
def MULRND : C166Pseudo<(outs GPR:$d),
                        (ins GPR:$y, GPR:$a, GPR:$b, imm16:$k), "",
                        [(set GPR:$d, (C166mulrnd GPR:$y, GPR:$a, GPR:$b,
                                                  timm:$k))]>;
let isCommutable = 1 in {
def MUL16   : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (mul GPR:$a, GPR:$b))]>;
def MULHS16 : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (mulhs GPR:$a, GPR:$b))]>;
def MULHU16 : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (mulhu GPR:$a, GPR:$b))]>;
// Both halves of the product from one MUL/MULU: MOV lo, MDL; MOV hi, MDH
// (either left out when nothing reads it).
def MUL32   : C166Pseudo<(outs GPR:$lo, GPR:$hi), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$lo, GPR:$hi, (smullohi GPR:$a, GPR:$b))]>;
def MULU32  : C166Pseudo<(outs GPR:$lo, GPR:$hi), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$lo, GPR:$hi, (umullohi GPR:$a, GPR:$b))]>;
}
// Bits 8-23 of hi:lo (C166ISD::MID8). MOVB RLd, RHd / MOVB RHd, RLhi with
// both in R0..R7, otherwise SHR rd, #8 / SHL hi, #8 / OR rd, hi.
let Constraints = "$rd = $lo, $hio = $hi", Defs = [PSW] in
def MID8 : C166Pseudo<(outs GPR:$rd, GPR:$hio), (ins GPR:$lo, GPR:$hi), "",
                      [(set GPR:$rd, GPR:$hio, (C166mid8 GPR:$lo, GPR:$hi))]>;
// SHL hi, #1 / BMOV hi.0, lo.15, and SHR lo, #1 / BMOV lo.15, hi.0.
let Defs = [PSW] in {
let Constraints = "$rd = $hi" in
def FUN15 : C166Pseudo<(outs GPR:$rd), (ins GPR:$hi, GPR:$lo), "",
                       [(set GPR:$rd, (C166fun15 GPR:$hi, GPR:$lo))]>;
let Constraints = "$rd = $lo" in
def FUN1 : C166Pseudo<(outs GPR:$rd), (ins GPR:$hi, GPR:$lo), "",
                      [(set GPR:$rd, (C166fun1 GPR:$hi, GPR:$lo))]>;
}
// BMOV Rd.n, Rs.m (for FUN15/FUN1, printed only).
def BMOVrbit : C166Inst<4, (outs), (ins GPR:$rd, imm16:$n, GPR:$rs, imm16:$m),
                        "BMOV\t$rd.$n, $rs.$m", []>;
def BMOVNrbit : C166Inst<4, (outs), (ins GPR:$rd, imm16:$n, GPR:$rs, imm16:$m),
                         "BMOVN\t$rd.$n, $rs.$m", []>;
// Bits 8-23 of a product, from MDH and MDL (C166MDOperands):
// MOVB RLd, 0FE0FH / MOVB RHd, 0FE0CH.
let Defs = [PSW] in
def MID8MD : C166Pseudo<(outs GPRL:$rd), (ins), "", []>;
def SDIV16  : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (sdiv GPR:$a, GPR:$b))]>;
def UDIV16  : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (udiv GPR:$a, GPR:$b))]>;
def SREM16  : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (srem GPR:$a, GPR:$b))]>;
def UREM16  : C166Pseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "",
                         [(set GPR:$rd, (urem GPR:$a, GPR:$b))]>;
// Quotient and remainder of one DIV/DIVU: MOV q, MDL; MOV r, MDH.
def SDIVREM16 : C166Pseudo<(outs GPR:$q, GPR:$r), (ins GPR:$a, GPR:$b), "",
                           [(set GPR:$q, GPR:$r, (sdivrem GPR:$a, GPR:$b))]>;
def UDIVREM16 : C166Pseudo<(outs GPR:$q, GPR:$r), (ins GPR:$a, GPR:$b), "",
                           [(set GPR:$q, GPR:$r, (udivrem GPR:$a, GPR:$b))]>;
// MOV MDL, lo (ZEROS for 0); MOV MDH, hi; DIVL(U) d; MOV q, MDL; MOV r, MDH,
// the last two left out for a result nothing reads.
def DIVL32 : C166Pseudo<(outs GPR:$q, GPR:$r),
                        (ins GPR:$lo, GPR:$hi, GPR:$d, i16imm:$k), "",
                        [(set GPR:$q, GPR:$r,
                              (C166divl GPR:$lo, GPR:$hi, GPR:$d, timm:$k))]>;
def DIVL32z : C166Pseudo<(outs GPR:$q, GPR:$r),
                         (ins GPR:$hi, GPR:$d, i16imm:$k), "", []>;
// MUL(U) a, b; DIVL(U) d: the product divided in MDH:MDL.
def MULDIVL : C166Pseudo<(outs GPR:$q, GPR:$r),
                         (ins GPR:$a, GPR:$b, GPR:$d, i16imm:$k), "",
                         [(set GPR:$q, GPR:$r,
                               (C166muldivl GPR:$a, GPR:$b, GPR:$d,
                                            timm:$k))]>;
}

// A dividend whose low word is 0 (x << 16): MOV MDL, ZEROS.
def : Pat<(C166divl 0, GPR:$hi, GPR:$d, timm:$k),
          (DIVL32z GPR:$hi, GPR:$d, timm:$k)>;

//===----------------------------------------------------------------------===//
// Control flow
//===----------------------------------------------------------------------===//

// Pieces of the compare-and-branch pseudo instructions, for printing.
def CMPrr : C166Inst<2, (outs), (ins GPR:$a, GPR:$b), "CMP\t$a, $b", []>;
def CMPri : C166Inst<4, (outs), (ins GPR:$a, imm16:$b), "CMP\t$a, #$b", []>;
def CMPra : C166Inst<4, (outs), (ins GPR:$a, absaddr:$b), "CMP\t$a, $b", []>;
def CMPBrr : C166Inst<2, (outs), (ins GPRLlo:$a, GPRLlo:$b), "CMPB\t$a, $b",
                      []>;
def CMPBri : C166Inst<4, (outs), (ins GPRLlo:$a, imm16:$b), "CMPB\t$a, #$b",
                      []>;
def CMPBra : C166Inst<4, (outs), (ins GPRLlo:$a, absaddr:$b), "CMPB\t$a, $b",
                      []>;
def CMPrind  : C166Inst<2, (outs), (ins GPR:$a, GPR:$p), "CMP\t$a, [$p]", []>;
def CMPBrind : C166Inst<2, (outs), (ins GPRLlo:$a, GPR:$p), "CMPB\t$a, [$p]",
                        []>;
// Compare, then decrement (increment) the register by 1.
def CMPD1ri : C166Inst<4, (outs), (ins GPR:$a, imm16:$b), "CMPD1\t$a, #$b", []>;
def CMPI1ri : C166Inst<4, (outs), (ins GPR:$a, imm16:$b), "CMPI1\t$a, #$b", []>;
def JMPcc : C166Inst<4, (outs), (ins cccode:$cc, brtarget:$dst),
                     "JMP\t$cc, $dst", []>;

let isBranch = 1, isTerminator = 1 in {
let isBarrier = 1 in
def JMP : C166Inst<4, (outs), (ins brtarget:$dst), "JMP\tcc_UC, $dst",
                   [(br bb:$dst)]>;

// CMP + JMP cc, printed as two instructions. Kept as one so that no
// register copy, which would change the flags, can come in between.
let Defs = [PSW] in {
def BRCCrr : C166Pseudo<(outs),
                        (ins GPR:$a, GPR:$b, cccode:$cc, brtarget:$dst), "",
                        [(C166brcc GPR:$a, GPR:$b, timm:$cc, bb:$dst)]>;
def BRCCri : C166Pseudo<(outs),
                        (ins GPR:$a, imm16:$b, cccode:$cc, brtarget:$dst), "",
                        [(C166brcc GPR:$a, imm:$b, timm:$cc, bb:$dst)]>;
}
// With a word in memory (CMP Rn, mem), and on the low bytes (CMPB).
let Defs = [PSW] in {
let mayLoad = 1 in
def BRCCra : C166Pseudo<(outs),
                        (ins GPR:$a, absaddr:$b, cccode:$cc, brtarget:$dst),
                        "", []>;
def BRCCBrr : C166Pseudo<(outs),
                         (ins GPRL:$a, GPRL:$b, cccode:$cc, brtarget:$dst), "",
                         [(C166brccb GPRL:$a, GPRL:$b, timm:$cc, bb:$dst)]>;
def BRCCBri : C166Pseudo<(outs),
                         (ins GPRL:$a, imm16:$b, cccode:$cc, brtarget:$dst), "",
                         [(C166brccb GPRL:$a, imm:$b, timm:$cc, bb:$dst)]>;
let mayLoad = 1 in
def BRCCBra : C166Pseudo<(outs),
                         (ins GPRL:$a, absaddr:$b, cccode:$cc, brtarget:$dst),
                         "", []>;
// With a word or byte at [Rw] (Rw in R1..R3), and through a _far/_huge
// pointer (EXTP/EXTS Rseg, #1 before the CMP; $far is 1 for EXTP). Made
// by C166FoldLoads.
let mayLoad = 1 in {
def BRCCrind  : C166Pseudo<(outs),
                           (ins GPR:$a, GPRI:$p, cccode:$cc, brtarget:$dst),
                           "", []>;
def BRCCBrind : C166Pseudo<(outs),
                           (ins GPRL:$a, GPRI:$p, cccode:$cc, brtarget:$dst),
                           "", []>;
def BRCCfi  : C166Pseudo<(outs),
                         (ins GPR:$a, GPRI:$p, GPR:$seg, imm16:$far,
                              cccode:$cc, brtarget:$dst), "", []>;
def BRCCBfi : C166Pseudo<(outs),
                         (ins GPRL:$a, GPRI:$p, GPR:$seg, imm16:$far,
                              cccode:$cc, brtarget:$dst), "", []>;
}
}
// BCMP r.b1, r.b2 + JMP cc_N/cc_NN: whether two bits of a register differ
// (BCMP sets N to their XOR), for (x ^ (x >> n)) & (1 << b2) (C166FlagBranches).
// Not duplicated into predecessors: at 8 bytes it costs more than the
// jump it saves.
let Defs = [PSW], isNotDuplicable = 1 in
def BCMPBR : C166Pseudo<(outs),
                        (ins GPR:$r, imm16:$b1, imm16:$b2, cccode:$cc,
                             brtarget:$dst), "", []>;
// MUL/MULU a, b + JMP cc_EQ/cc_NE on whether the 32-bit product is zero
// (MUL and MULU set Z from all of MDH:MDL). The product stays in MDH:MDL
// for the successors, which read it first thing (C166MulBranch).
let Defs = [MDL, MDH, PSW] in {
def MULBRZ  : C166Pseudo<(outs),
                         (ins GPR:$a, GPR:$b, cccode:$cc, brtarget:$dst), "",
                         []>;
def MULUBRZ : C166Pseudo<(outs),
                         (ins GPR:$a, GPR:$b, cccode:$cc, brtarget:$dst), "",
                         []>;
}

let isBarrier = 1, isIndirectBranch = 1 in
def JMPI : C166Inst<2, (outs), (ins GPR:$rs), "JMPI\tcc_UC, [$rs]",
                    [(brind GPR:$rs)]>;
}

// Jumps on a bit: JB/JNB, relative only (about +-256 bytes); the branch
// relaxation pass turns one that cannot reach into the opposite jump over a
// JMP. Bits of SFRs and _atbit() names, and bits of registers (R5.0).
let isBranch = 1, isTerminator = 1 in {
def JBb  : C166Inst<4, (outs), (ins bitsym:$bit, brtarget:$dst),
                    "JB\t$bit, $dst", []>;
// On USR0, a _Bool result just returned (C166FlagBranches).
let Uses = [USR0] in {
def JBusr0  : C166Inst<4, (outs), (ins brtarget:$dst), "JB\tUSR0, $dst", []>;
def JNBusr0 : C166Inst<4, (outs), (ins brtarget:$dst), "JNB\tUSR0, $dst", []>;
}
def JNBb : C166Inst<4, (outs), (ins bitsym:$bit, brtarget:$dst),
                    "JNB\t$bit, $dst", []>;
def BCMPrr : C166Inst<4, (outs), (ins GPR:$r, imm16:$b1, imm16:$b2),
                      "BCMP\t$r.$b1, $r.$b2", []>;
def JBr  : C166Inst<4, (outs), (ins GPR:$r, imm16:$n, brtarget:$dst),
                    "JB\t$r.$n, $dst", []>;
def JNBr : C166Inst<4, (outs), (ins GPR:$r, imm16:$n, brtarget:$dst),
                    "JNB\t$r.$n, $dst", []>;
// Bits of a bit-addressable word in memory (0FD7AH.2), from a load and a
// JB/JNB on a register that C166InstrInfo::optimizeLoadInstr folds.
let mayLoad = 1 in {
def JBa  : C166Inst<4, (outs), (ins absaddr:$addr, imm16:$n, brtarget:$dst),
                    "JB\t$addr.$n, $dst", []>;
def JNBa : C166Inst<4, (outs), (ins absaddr:$addr, imm16:$n, brtarget:$dst),
                    "JNB\t$addr.$n, $dst", []>;
}
}

def ccEQ  : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::EQ; }]>;
def ccNE  : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::NE; }]>;
def ccSLT : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::SLT; }]>;
def ccSGE : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::SGE; }]>;
def ccSGT : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::SGT; }]>;
def ccSLE : PatLeaf<(timm), [{ return N->getZExtValue() == C166CC::SLE; }]>;

// The number of the single set bit of a mask, and of the single clear bit.
def BitNum : SDNodeXForm<imm, [{
  return CurDAG->getTargetConstant(llvm::countr_zero(N->getZExtValue()),
                                   SDLoc(N), MVT::i16);
}]>;
def singlebit : ImmLeaf<i16, [{ return isPowerOf2_32(Imm & 0xFFFF); }], BitNum>;

let AddedComplexity = 30 in {
foreach ld = [zextloadi8, extloadi8] in {
  defvar b = (i16 (ld (C166Wrapper bitglobal:$g)));
  def : Pat<(C166brcc b, 0, ccNE, bb:$d), (JBb tglobaladdr:$g, bb:$d)>;
  def : Pat<(C166brcc b, 0, ccEQ, bb:$d), (JNBb tglobaladdr:$g, bb:$d)>;
  def : Pat<(C166brcc b, 1, ccEQ, bb:$d), (JBb tglobaladdr:$g, bb:$d)>;
  def : Pat<(C166brcc b, 1, ccNE, bb:$d), (JNBb tglobaladdr:$g, bb:$d)>;
  def : Pat<(C166brcc (and b, 1), 0, ccNE, bb:$d), (JBb tglobaladdr:$g, bb:$d)>;
  def : Pat<(C166brcc (and b, 1), 0, ccEQ, bb:$d), (JNBb tglobaladdr:$g, bb:$d)>;
}
def : Pat<(C166brcc (and GPR:$r, singlebit:$m), 0, ccNE, bb:$d),
          (JBr GPR:$r, (BitNum $m), bb:$d)>;
def : Pat<(C166brcc (and GPR:$r, singlebit:$m), 0, ccEQ, bb:$d),
          (JNBr GPR:$r, (BitNum $m), bb:$d)>;
// A select on a register bit: the diamond gets a JB/JNB (custom inserter).
let usesCustomInserter = 1 in {
def SELECTjb  : C166Pseudo<(outs GPR:$rd),
                           (ins GPR:$t, GPR:$f, GPR:$r, imm16:$n), "", []>;
def SELECTjnb : C166Pseudo<(outs GPR:$rd),
                           (ins GPR:$t, GPR:$f, GPR:$r, imm16:$n), "", []>;
}
def : Pat<(C166selectcc GPR:$t, GPR:$f, (and GPR:$r, singlebit:$m), 0, ccNE),
          (SELECTjb GPR:$t, GPR:$f, GPR:$r, (BitNum $m))>;
def : Pat<(C166selectcc GPR:$t, GPR:$f, (and GPR:$r, singlebit:$m), 0, ccEQ),
          (SELECTjnb GPR:$t, GPR:$f, GPR:$r, (BitNum $m))>;
def : Pat<(C166selectcc GPR:$t, GPR:$f, GPR:$r, 0, ccSLT),
          (SELECTjb GPR:$t, GPR:$f, GPR:$r, 15)>;
def : Pat<(C166selectcc GPR:$t, GPR:$f, GPR:$r, -1, ccSGT),
          (SELECTjnb GPR:$t, GPR:$f, GPR:$r, 15)>;
def : Pat<(C166selectcc GPR:$t, GPR:$f, GPR:$r, 0, ccSGE),
          (SELECTjnb GPR:$t, GPR:$f, GPR:$r, 15)>;
def : Pat<(C166selectcc GPR:$t, GPR:$f, GPR:$r, -1, ccSLE),
          (SELECTjb GPR:$t, GPR:$f, GPR:$r, 15)>;
// Sign tests are tests of bit 15.
def : Pat<(C166brcc GPR:$r, 0, ccSLT, bb:$d), (JBr GPR:$r, 15, bb:$d)>;
def : Pat<(C166brcc GPR:$r, -1, ccSLE, bb:$d), (JBr GPR:$r, 15, bb:$d)>;
def : Pat<(C166brcc GPR:$r, 0, ccSGE, bb:$d), (JNBr GPR:$r, 15, bb:$d)>;
def : Pat<(C166brcc GPR:$r, -1, ccSGT, bb:$d), (JNBr GPR:$r, 15, bb:$d)>;
}

let usesCustomInserter = 1, Defs = [PSW] in {
def SELECTrr : C166Pseudo<(outs GPR:$rd),
                          (ins GPR:$t, GPR:$f, GPR:$a, GPR:$b, cccode:$cc), "",
                          [(set GPR:$rd, (C166selectcc GPR:$t, GPR:$f, GPR:$a,
                                                       GPR:$b, timm:$cc))]>;
def SELECTri : C166Pseudo<(outs GPR:$rd),
                          (ins GPR:$t, GPR:$f, GPR:$a, imm16:$b, cccode:$cc),
                          "",
                          [(set GPR:$rd, (C166selectcc GPR:$t, GPR:$f, GPR:$a,
                                                       imm:$b, timm:$cc))]>;
}

let usesCustomInserter = 1, Defs = [PSW] in {
let mayLoad = 1 in
def SELECTra : C166Pseudo<(outs GPR:$rd),
                          (ins GPR:$t, GPR:$f, GPR:$a, absaddr:$b, cccode:$cc),
                          "", []>;
def SELECTBrr : C166Pseudo<(outs GPR:$rd),
                           (ins GPR:$t, GPR:$f, GPRL:$a, GPRL:$b, cccode:$cc),
                           "",
                           [(set GPR:$rd, (C166selectccb GPR:$t, GPR:$f,
                                               GPRL:$a, GPRL:$b, timm:$cc))]>;
def SELECTBri : C166Pseudo<(outs GPR:$rd),
                           (ins GPR:$t, GPR:$f, GPRL:$a, imm16:$b, cccode:$cc),
                           "",
                           [(set GPR:$rd, (C166selectccb GPR:$t, GPR:$f,
                                               GPRL:$a, imm:$b, timm:$cc))]>;
let mayLoad = 1 in
def SELECTBra : C166Pseudo<(outs GPR:$rd),
                           (ins GPR:$t, GPR:$f, GPRL:$a, absaddr:$b,
                                cccode:$cc), "", []>;
}

// Compares with a word or byte in memory, a global or a fixed address.
multiclass CmpMem<dag a, dag op> {
  def : Pat<(C166brcc GPR:$r, (i16 (load a)), timm:$cc, bb:$d),
            !con((BRCCra GPR:$r), !setdagop(op, BRCCra),
                 (BRCCra timm:$cc, bb:$d))>;
  def : Pat<(C166selectcc GPR:$t, GPR:$f, GPR:$r, (i16 (load a)), timm:$cc),
            !con((SELECTra GPR:$t, GPR:$f, GPR:$r), !setdagop(op, SELECTra),
                 (SELECTra timm:$cc))>;
  foreach ld = [zextloadi8, sextloadi8, extloadi8] in {
    def : Pat<(C166brccb GPRL:$r, (i16 (ld a)), timm:$cc, bb:$d),
              !con((BRCCBra GPRL:$r), !setdagop(op, BRCCBra),
                   (BRCCBra timm:$cc, bb:$d))>;
    def : Pat<(C166selectccb GPR:$t, GPR:$f, GPRL:$r, (i16 (ld a)), timm:$cc),
              !con((SELECTBra GPR:$t, GPR:$f, GPRL:$r),
                   !setdagop(op, SELECTBra), (SELECTBra timm:$cc))>;
  }
}
let AddedComplexity = 12 in {
defm : CmpMem<(C166Wrapper tglobaladdr:$g), (ins tglobaladdr:$g)>;
defm : CmpMem<(i16 imm:$m), (ins imm:$m)>;
}

// Calls. The return address goes on the system stack; arguments and locals
// are on the user stack (R0).
let isCall = 1, Uses = [R0] in {
def CALL  : C166Inst<4, (outs), (ins calltarget:$dst, variable_ops),
                     "CALL\t$dst", []>;
def CALLI : C166Inst<2, (outs), (ins GPR:$rs, variable_ops),
                     "CALLI\tcc_UC, [$rs]", [(C166call GPR:$rs)]>;
}
let isCall = 1, Uses = [R0] in
def CALLS : C166Inst<4, (outs), (ins calltarget:$dst, variable_ops),
                     "CALLS\tSEG $dst, SOF $dst", []>;
// A far call a far function ends with, CALLS f / RETS, is emitted as
// JMPS f: f returns to this function's caller (C166AsmPrinter).
let isCodeGenOnly = 1 in
def JMPS : C166Inst<4, (outs), (ins calltarget:$dst),
                    "JMPS\tSEG $dst, SOF $dst", []>;
def : Pat<(C166call tglobaladdr:$dst), (CALL tglobaladdr:$dst)>;
def : Pat<(C166call texternalsym:$dst), (CALL texternalsym:$dst)>;
def : Pat<(C166calls tglobaladdr:$dst), (CALLS tglobaladdr:$dst)>;
def : Pat<(C166calls texternalsym:$dst), (CALLS texternalsym:$dst)>;

let isReturn = 1, isTerminator = 1, isBarrier = 1, hasSideEffects = 0 in {
def RET  : C166Inst<2, (outs), (ins), "RET", [(C166ret)]>;
// Interrupt functions return with RETI (the epilogue puts it in place of
// RET).
def RETI : C166Inst<2, (outs), (ins), "RETI", []>;
// Far functions return with RETS (the epilogue puts it in place of RET).
def RETS : C166Inst<2, (outs), (ins), "RETS", []>;
}

// The multiply/divide unit in an interrupt frame: MDC is cleared (and an
// interrupted MUL/DIV restarted on RETI, as MDRIU says), then MDH and MDL
// are saved on the system stack.
let hasSideEffects = 1, Defs = [PSW] in {
def SAVEMD    : C166Inst<8, (outs), (ins),
                         "SCXT\tMDC, #0010H\n\tPUSH\tMDH\n\tPUSH\tMDL", []>;
def RESTOREMD : C166Inst<6, (outs), (ins),
                         "POP\tMDL\n\tPOP\tMDH\n\tPOP\tMDC", []>;
}

// _using(bank): the interrupt frame switches to the function's register
// bank, as TASKING does: MOV DPP3:bank, R0 (the new bank inherits the user
// stack pointer) and SCXT CP, #DPP3:bank, then POP CP before RETI. The
// asm printer writes them with the bank's name.
let hasSideEffects = 1 in {
let Uses = [R0], Defs = [PSW] in
def BANKIN  : C166Pseudo<(outs), (ins), "", []>;
def BANKOUT : C166Pseudo<(outs), (ins), "", []>;
}

//===----------------------------------------------------------------------===//
// Bits: SFR bits and _atbit() bits, used by their A166 names (IEN, P2.3).
// They come from _sfrbit/_atbit declarations, which are _Bool variables the
// back end recognises (C166ISelDAGToDAG.cpp, isBitGlobal).
//===----------------------------------------------------------------------===//


let Defs = [PSW] in {
let mayLoad = 1 in
def BITLD : C166Pseudo<(outs GPR:$rd), (ins bitsym:$bit), "", []>;
let mayStore = 1 in {
def BSET  : C166Inst<2, (outs), (ins bitsym:$bit), "BSET\t$bit", []>;
def BCLR  : C166Inst<2, (outs), (ins bitsym:$bit), "BCLR\t$bit", []>;
def BMOVbr : C166Inst<4, (outs), (ins bitsym:$bit, GPR:$rs),
                      "BMOV\t$bit, $rs.0", []>;
}
def BMOVrb : C166Inst<4, (outs), (ins GPR:$rd, bitsym:$bit),
                      "BMOV\t$rd.0, $bit", []>;
}

let hasSideEffects = 1 in {
let Defs = [USR0] in
def SETUSR0 : C166Inst<4, (outs), (ins GPR:$rs), "BMOV\tUSR0, $rs.0",
                       [(C166setusr0 GPR:$rs)]>;
// A constant result on its path (compiler issue 35).
let Defs = [USR0] in {
def BSETusr0 : C166Inst<2, (outs), (ins), "BSET\tUSR0", [(C166setusr0 (i16 1))]>;
def BCLRusr0 : C166Inst<2, (outs), (ins), "BCLR\tUSR0", [(C166setusr0 (i16 0))]>;
}
let Defs = [USR0] in {
def SETUSR0b : C166Inst<4, (outs), (ins GPR:$rs, imm16:$n), "BMOV\tUSR0, $rs.$n",
                        [(C166setusr0b GPR:$rs, timm:$n)]>;
def SETUSR0Nb : C166Inst<4, (outs), (ins GPR:$rs, imm16:$n), "BMOVN\tUSR0, $rs.$n",
                         [(C166setusr0nb GPR:$rs, timm:$n)]>;
// A bit of a bit-addressable word in memory, folded from a load by
// C166InstrInfo::optimizeLoadInstr.
let mayLoad = 1 in {
def SETUSR0a : C166Inst<4, (outs), (ins absaddr:$addr, imm16:$n),
                        "BMOV\tUSR0, $addr.$n", []>;
def SETUSR0Na : C166Inst<4, (outs), (ins absaddr:$addr, imm16:$n),
                         "BMOVN\tUSR0, $addr.$n", []>;
}
}
let Uses = [USR0], Defs = [PSW] in
def GETUSR0 : C166Inst<6, (outs GPR:$rd), (ins),
                       "MOV\t$rd, #0\n\tBMOV\t$rd.0, USR0",
                       [(set GPR:$rd, (C166getusr0))]>;
}

let AddedComplexity = 20 in {
foreach ld = [zextloadi8, extloadi8] in
def : Pat<(i16 (ld (C166Wrapper bitglobal:$g))), (BITLD tglobaladdr:$g)>;
def : Pat<(truncstorei8 (i16 0), (C166Wrapper bitglobal:$g)),
          (BCLR tglobaladdr:$g)>;
def : Pat<(truncstorei8 (i16 1), (C166Wrapper bitglobal:$g)),
          (BSET tglobaladdr:$g)>;
def : Pat<(truncstorei8 GPR:$v, (C166Wrapper bitglobal:$g)),
          (BMOVbr tglobaladdr:$g, GPR:$v)>;
}

// Bit n of x as 0 or 1: MOV rd, #0 / BMOV rd.0, x.n (rd is not x).
let Defs = [PSW], Constraints = "@earlyclobber $rd" in
def BITX : C166Pseudo<(outs GPR:$rd), (ins GPR:$x, imm16:$n), "", []>;
let AddedComplexity = 5 in
def : Pat<(and (srl GPR:$x, imm4:$n), 1), (BITX GPR:$x, imm:$n)>;
let Defs = [PSW], Constraints = "@earlyclobber $rd" in
def BITXN : C166Pseudo<(outs GPR:$rd), (ins GPR:$x, imm16:$n), "", []>;
// A select of 1 and 0 on a bit is the bit (BMOVN for its complement).
let AddedComplexity = 30 in {
def : Pat<(C166selectcc (i16 1), (i16 0), (and GPR:$r, singlebit:$m), 0, ccNE),
          (BITX GPR:$r, (BitNum $m))>;
def : Pat<(C166selectcc (i16 0), (i16 1), (and GPR:$r, singlebit:$m), 0, ccEQ),
          (BITX GPR:$r, (BitNum $m))>;
def : Pat<(C166selectcc (i16 1), (i16 0), (and GPR:$r, singlebit:$m), 0, ccEQ),
          (BITXN GPR:$r, (BitNum $m))>;
def : Pat<(C166selectcc (i16 0), (i16 1), (and GPR:$r, singlebit:$m), 0, ccNE),
          (BITXN GPR:$r, (BitNum $m))>;
}
let AddedComplexity = 6 in
def : Pat<(and (srl (not GPR:$x), imm4:$n), 1), (BITXN GPR:$x, imm:$n)>;

// _putbit with a value that is not a constant: a bit of a word in memory
// (BMOV d.n, s.m, folded from a load by C166InstrInfo::optimizeLoadInstr),
// of a register (BMOV d.n, Rw.m), a whole 0/1 register (Rw.0), or the carry
// of an unsigned compare (CMP a, b / BMOV d.n, C). As the inline BSET/BCLR
// they replace, they order all memory accesses around them.
let mayLoad = 1, mayStore = 1, hasSideEffects = 1, Defs = [PSW] in {
def PUTBITr  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n, GPR:$rs),
                        "BMOV\t$d.$n, $rs.0", []>;
def PUTBITb  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n, GPR:$rs, imm16:$m),
                        "BMOV\t$d.$n, $rs.$m", []>;
def PUTBITNb : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n, GPR:$rs, imm16:$m),
                        "BMOVN\t$d.$n, $rs.$m", []>;
def PUTBITa  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n, absaddr:$s, imm16:$m),
                        "BMOV\t$d.$n, $s.$m", []>;
def PUTBITNa : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n, absaddr:$s, imm16:$m),
                        "BMOVN\t$d.$n, $s.$m", []>;
def BMOVaC   : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOV\t$d.$n, C", []>;
def BMOVNaC  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOVN\t$d.$n, C", []>;
def BMOVaZ   : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOV\t$d.$n, Z", []>;
// From a _Bool just returned in USR0 (C166FlagBranches).
let Uses = [USR0] in {
def BMOVaU   : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOV\t$d.$n, USR0", []>;
def BMOVNaU  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOVN\t$d.$n, USR0", []>;
}
def BMOVNaZ  : C166Inst<4, (outs), (ins absaddr:$d, imm16:$n), "BMOVN\t$d.$n, Z", []>;
def PUTBITCMPrr : C166Pseudo<(outs), (ins absaddr:$d, imm16:$n, GPR:$a, GPR:$b, i16imm:$k), "", []>;
def PUTBITCMPri : C166Pseudo<(outs), (ins absaddr:$d, imm16:$n, GPR:$a, imm16:$b, i16imm:$k), "", []>;
}

// A _Bool result that is an unsigned compare: CMP a, b / BMOV USR0, C
// (BMOVN for the opposite; bit 0 of y +/- C is C for y = 0).
let hasSideEffects = 1, Defs = [USR0, PSW] in {
def SETUSR0CMPrr : C166Pseudo<(outs), (ins GPR:$a, GPR:$b, i16imm:$k), "", []>;
def SETUSR0CMPri : C166Pseudo<(outs), (ins GPR:$a, imm16:$b, i16imm:$k), "", []>;
}
def : Pat<(C166setusr0 (C166addcmp (i16 0), GPR:$a, GPR:$b, timm:$k)),
          (SETUSR0CMPrr GPR:$a, GPR:$b, timm:$k)>;
def : Pat<(C166setusr0 (C166addcmp (i16 0), GPR:$a, imm:$b, timm:$k)),
          (SETUSR0CMPri GPR:$a, imm:$b, timm:$k)>;
