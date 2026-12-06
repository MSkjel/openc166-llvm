//===-- C166ISelLowering.cpp - C166 DAG lowering --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166ISelLowering.h"
#include "C166.h"
#include "C166Globals.h"
#include "C166MachineFunctionInfo.h"
#include "C166SelectionDAGInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "llvm/CodeGen/CallingConvLower.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/KnownBits.h"
#include <cstring>

using namespace llvm;

#define DEBUG_TYPE "c166-lower"

namespace {
/// A far address: segment offset, segment.
using Addr = std::pair<SDValue, SDValue>;
} // namespace

#define GET_CALLING_CONV_IMPL
#include "C166GenCallingConv.inc"

//===----------------------------------------------------------------------===//
// Calling convention
//===----------------------------------------------------------------------===//

static const MCPhysReg ArgRegs[] = {C166::R12, C166::R13, C166::R14,
                                    C166::R15};

namespace {
/// The state of CC_C166, with the registers c166_regparam names for the
/// argument parts, by ValNo (0: none; compiler issue 41). Such a part takes
/// no place in R12-R15 or on the stack.
class C166CCState : public CCState {
public:
  using CCState::CCState;
  SmallVector<MCPhysReg, 8> AttrRegs;
};
} // namespace

/// Assigns one 16-bit argument part, by the rules of TASKING C166 Classic
/// (C compiler manual v8.9, section 3.6):
/// - the first words go in R12, R13, R14, R15;
/// - an argument that does not fit in the registers left (a long when only
///   R15 is free), a float/double and a struct passed by value go on the
///   user stack, and so does every argument after them.
static bool CC_C166(unsigned ValNo, MVT ValVT, MVT LocVT,
                    CCValAssign::LocInfo LocInfo, ISD::ArgFlagsTy ArgFlags,
                    Type *OrigTy, CCState &State) {
  if (LocVT == MVT::i8) {
    LocVT = MVT::i16;
    if (ArgFlags.isSExt())
      LocInfo = CCValAssign::SExt;
    else if (ArgFlags.isZExt())
      LocInfo = CCValAssign::ZExt;
    else
      LocInfo = CCValAssign::AExt;
  }
  // c166_regparam: in its register, whose upper byte an assembly caller
  // promises nothing about.
  const auto &CS = static_cast<const C166CCState &>(State);
  if (ValNo < CS.AttrRegs.size() && CS.AttrRegs[ValNo]) {
    if (LocInfo != CCValAssign::Full)
      LocInfo = CCValAssign::AExt;
    State.addLoc(
        CCValAssign::getReg(ValNo, ValVT, CS.AttrRegs[ValNo], LocVT, LocInfo));
    return false;
  }
  // A struct passed by value: a copy on the user stack, in words, and
  // everything after it on the stack too.
  if (ArgFlags.isByVal()) {
    for (MCPhysReg R : ArgRegs)
      State.AllocateReg(R);
    int64_t Offset =
        State.AllocateStack(alignTo(ArgFlags.getByValSize(), 2), Align(2));
    State.addLoc(CCValAssign::getMem(ValNo, ValVT, Offset, LocVT, LocInfo));
    return false;
  }

  // A result returned through memory (a struct, a double) goes in
  // TASKING's return block: the caller reserves it on the user stack above
  // the stack arguments, and it is no argument. A variadic function's
  // callee cannot know where that is, so there it is a hidden pointer
  // argument.
  if (ArgFlags.isSRet() && !State.isVarArg()) {
    State.addLoc(CCValAssign::getCustomMem(ValNo, ValVT, 0, LocVT, LocInfo));
    return false;
  }

  // The hidden pointer for a result returned through memory is a pointer,
  // even where its OrigTy is the (floating-point) result type.
  bool Stack = State.getStackSize() != 0 ||
               (!ArgFlags.isSRet() && OrigTy && OrigTy->isFloatingPointTy());
  if (!Stack && ArgFlags.isSplit()) {
    // The first part of an argument wider than a word: all of its words
    // must fit in the registers that are left.
    unsigned Words = 1;
    if (OrigTy && OrigTy->isSized())
      Words = (State.getMachineFunction().getDataLayout().getTypeStoreSize(
                   OrigTy) +
               1) /
              2;
    unsigned Free = 0;
    for (MCPhysReg R : ArgRegs)
      if (!State.isAllocated(R))
        ++Free;
    Stack = Words > Free;
  }
  if (!Stack) {
    if (MCRegister Reg = State.AllocateReg(ArgRegs)) {
      State.addLoc(CCValAssign::getReg(ValNo, ValVT, Reg, LocVT, LocInfo));
      return false;
    }
  }
  // Once anything is on the stack, no register is used any more.
  for (MCPhysReg R : ArgRegs)
    State.AllocateReg(R);
  int64_t Offset = State.AllocateStack(2, Align(2));
  State.addLoc(CCValAssign::getMem(ValNo, ValVT, Offset, LocVT, LocInfo));
  return false;
}

/// The '...' arguments of a variadic function always go on the stack.
static bool CC_C166_VarArg(unsigned ValNo, MVT ValVT, MVT LocVT,
                           CCValAssign::LocInfo LocInfo,
                           ISD::ArgFlagsTy ArgFlags, Type *OrigTy,
                           CCState &State) {
  if (LocVT == MVT::i8) {
    LocVT = MVT::i16;
    LocInfo = ArgFlags.isSExt()   ? CCValAssign::SExt
              : ArgFlags.isZExt() ? CCValAssign::ZExt
                                  : CCValAssign::AExt;
  }
  for (MCPhysReg R : ArgRegs)
    State.AllocateReg(R);
  int64_t Offset = State.AllocateStack(2, Align(2));
  State.addLoc(CCValAssign::getMem(ValNo, ValVT, Offset, LocVT, LocInfo));
  return false;
}

//===----------------------------------------------------------------------===//
// TargetLowering
//===----------------------------------------------------------------------===//

C166TargetLowering::C166TargetLowering(const TargetMachine &TM,
                                       const C166Subtarget &STI)
    : TargetLowering(TM, STI), Subtarget(STI) {
  addRegisterClass(MVT::i16, &C166::GPRRegClass);
  computeRegisterProperties(STI.getRegisterInfo());

  setStackPointerRegisterToSaveRestore(C166::R0);
  setBooleanContents(ZeroOrOneBooleanContent);
  setSchedulingPreference(Sched::Source);

  // Instructions are 2 or 4 bytes; code must stay at even addresses.
  setMinFunctionAlignment(Align(2));
  setPrefFunctionAlignment(Align(2));

  for (MVT VT : MVT::integer_valuetypes()) {
    setLoadExtAction(ISD::EXTLOAD, VT, MVT::i1, Promote);
    setLoadExtAction(ISD::ZEXTLOAD, VT, MVT::i1, Promote);
    setLoadExtAction(ISD::SEXTLOAD, VT, MVT::i1, Promote);
  }

  setOperationAction(ISD::GlobalAddress, MVT::i16, Custom);
  setOperationAction(ISD::ExternalSymbol, MVT::i16, Custom);
  setOperationAction(ISD::BlockAddress, MVT::i16, Custom);
  setOperationAction(ISD::JumpTable, MVT::i16, Custom);

  setOperationAction(ISD::BR_CC, MVT::i16, Custom);
  setOperationAction(ISD::SELECT_CC, MVT::i16, Custom);
  setOperationAction(ISD::BRCOND, MVT::Other, Expand);
  setOperationAction(ISD::BR_JT, MVT::Other, Expand);
  // JMPI only jumps within the current segment, and a jump table of 16-bit
  // label addresses breaks once code is above 64 KB: no jump tables in the
  // segmented models.
  if (C166::segmentedModel(TM.createDataLayout()))
    setMinimumJumpTableEntries(UINT_MAX);
  setOperationAction(ISD::SETCC, MVT::i16, Expand);
  setOperationAction(ISD::SELECT, MVT::i16, Expand);

  // Saturating add/subtract: one pseudo each (operation, jump on carry or
  // overflow, limit). Signed overflow as a value: ADD, then V into a bit.
  for (unsigned Op : {ISD::UADDSAT, ISD::USUBSAT, ISD::SADDSAT, ISD::SSUBSAT})
    setOperationAction(Op, MVT::i16, Legal);
  for (unsigned Op : {ISD::UADDSAT, ISD::USUBSAT, ISD::SADDSAT, ISD::SSUBSAT})
    setOperationAction(Op, MVT::i32, Custom);
  // |a - b| and |a|: SUB, a jump over NEG (ABDU16, ABDS16, ABS16).
  for (unsigned Op : {ISD::ABDU, ISD::ABDS, ISD::ABS})
    setOperationAction(Op, MVT::i16, Legal);
  setOperationAction(ISD::SADDO, MVT::i16, Custom);
  setOperationAction(ISD::SSUBO, MVT::i16, Custom);
  // 32 bits: ADD + ADDC (SUB + SUBC), then the V flag, which ADDC sets for
  // the whole operation, rather than the overflow worked out from signs.
  setOperationAction(ISD::SADDO, MVT::i32, Custom);
  setOperationAction(ISD::SSUBO, MVT::i32, Custom);

  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i1, Expand);

  // MUL leaves both halves in MDH:MDL, DIV both quotient and remainder;
  // the pseudo instructions read one of them, or both (MUL32, MULU32: a
  // 16x16->32 multiply is one MUL/MULU).
  setOperationAction(ISD::SMUL_LOHI, MVT::i16, Legal);
  setOperationAction(ISD::UMUL_LOHI, MVT::i16, Legal);
  setOperationAction(ISD::SDIVREM, MVT::i16, Legal);
  setOperationAction(ISD::UDIVREM, MVT::i16, Legal);

  // PRIOR counts the leading zeros of a nonzero word; ctlz tests for 0.
  setOperationAction(ISD::CTLZ_ZERO_POISON, MVT::i16, Legal);
  // The lowest set bit alone, then 15 - its PRIOR.
  setOperationAction(ISD::CTTZ_ZERO_POISON, MVT::i16, Custom);
  for (unsigned Op : {ISD::CTPOP, ISD::CTLZ, ISD::CTTZ, ISD::BSWAP,
                      ISD::SHL_PARTS, ISD::SRA_PARTS, ISD::SRL_PARTS})
    setOperationAction(Op, MVT::i16, Expand);

  setOperationAction(ISD::DYNAMIC_STACKALLOC, MVT::i16, Expand);
  setOperationAction(ISD::STACKSAVE, MVT::Other, Expand);
  setOperationAction(ISD::STACKRESTORE, MVT::Other, Expand);

  // MOV Rd, [Rs+] and MOVB Rb, [Rs+].
  setIndexedLoadAction(ISD::POST_INC, MVT::i16, Legal);
  setIndexedLoadAction(ISD::POST_INC, MVT::i8, Legal);

  // _far and _huge pointers are 32 bits (address spaces 1 and 2): their
  // loads and stores become EXTP/EXTS sequences, and conversions between
  // near, far and huge are worked out.
  setOperationAction(ISD::LOAD, MVT::i32, Custom);
  setOperationAction(ISD::STORE, MVT::i32, Custom);
  setOperationAction(ISD::ADDRSPACECAST, MVT::i32, Custom);
  setOperationAction(ISD::GlobalAddress, MVT::i32, Custom);

  // 32-bit add/subtract become ADD32/SUB32 (ADD+ADDC, SUB+SUBC).
  setOperationAction(ISD::ADD, MVT::i32, Custom);
  // y +/- the high word of a product rounded (ADDRND, SUBRND).
  setTargetDAGCombine({ISD::ADD, ISD::SUB});
  // / and % of the same operands: one DIV/DIVU (SDIVREM16, UDIVREM16).
  setTargetDAGCombine({ISD::UDIV, ISD::UREM, ISD::SDIV, ISD::SREM});
  // Bits 8-23 of a 32-bit value: byte moves (MID8).
  setTargetDAGCombine({ISD::OR, ISD::FSHR, ISD::FSHL});
  // A 32-bit value saturated to 16 bits: a test of its high word.
  setTargetDAGCombine(ISD::TRUNCATE);
  setOperationAction(ISD::SUB, MVT::i32, Custom);

  setOperationAction(ISD::VASTART, MVT::Other, Custom);
  // ... also when the va_list is reached through a far pointer.
  setOperationAction(ISD::VASTART, MVT::i32, Custom);
  setOperationAction(ISD::VAEND, MVT::i32, Custom);
  setOperationAction(ISD::VACOPY, MVT::i32, Custom);
  setOperationAction(ISD::VAARG, MVT::Other, Expand);
  setOperationAction(ISD::VACOPY, MVT::Other, Expand);
  setOperationAction(ISD::VAEND, MVT::Other, Expand);
}

SDValue C166TargetLowering::LowerOperation(SDValue Op,
                                           SelectionDAG &DAG) const {
  switch (Op.getOpcode()) {
  case ISD::CTTZ_ZERO_POISON: {
    SDLoc DL(Op);
    SDValue X = Op.getOperand(0);
    SDValue Low = DAG.getNode(ISD::AND, DL, MVT::i16, X,
                              DAG.getNegative(X, DL, MVT::i16));
    return DAG.getNode(ISD::SUB, DL, MVT::i16,
                       DAG.getConstant(15, DL, MVT::i16),
                       DAG.getNode(ISD::CTLZ_ZERO_POISON, DL, MVT::i16, Low));
  }
  case ISD::GlobalAddress:
    return lowerGlobalAddress(Op, DAG);
  case ISD::ExternalSymbol:
    return lowerExternalSymbol(Op, DAG);
  case ISD::BlockAddress:
    return lowerBlockAddress(Op, DAG);
  case ISD::JumpTable:
    return lowerJumpTable(Op, DAG);
  case ISD::SADDO:
  case ISD::SSUBO: {
    SDLoc DL(Op);
    SDValue R = DAG.getNode(Op.getOpcode() == ISD::SADDO ? C166ISD::SADDO
                                                         : C166ISD::SSUBO,
                            DL, DAG.getVTList(MVT::i16, MVT::i16),
                            Op.getOperand(0), Op.getOperand(1));
    SDValue Ov = DAG.getZExtOrTrunc(R.getValue(1), DL,
                                    Op.getNode()->getValueType(1));
    return DAG.getMergeValues({R.getValue(0), Ov}, DL);
  }
  case ISD::BR_CC:
    return lowerBR_CC(Op, DAG);
  case ISD::SELECT_CC:
    return lowerSELECT_CC(Op, DAG);
  case ISD::VASTART:
    return lowerVASTART(Op, DAG);
  case ISD::VAEND:
    return Op.getOperand(0);
  case ISD::VACOPY: {
    SDLoc DL(Op);
    EVT PtrVT = C166::farDataModel(DAG.getDataLayout()) ? MVT::i32 : MVT::i16;
    const Value *DstSV = cast<SrcValueSDNode>(Op.getOperand(3))->getValue();
    const Value *SrcSV = cast<SrcValueSDNode>(Op.getOperand(4))->getValue();
    SDValue VAList = DAG.getLoad(PtrVT, DL, Op.getOperand(0), Op.getOperand(2),
                                 MachinePointerInfo(SrcSV));
    return DAG.getStore(VAList.getValue(1), DL, VAList, Op.getOperand(1),
                        MachinePointerInfo(DstSV));
  }
  case ISD::LOAD: {
    auto *LD = cast<LoadSDNode>(Op);
    if (LD->getBasePtr().getValueType() != MVT::i32)
      return SDValue();
    SDValue Chain;
    SDValue V = lowerFarLoad(LD, DAG, Chain);
    return DAG.getMergeValues({V, Chain}, SDLoc(Op));
  }
  case ISD::STORE: {
    auto *ST = cast<StoreSDNode>(Op);
    if (ST->getBasePtr().getValueType() != MVT::i32)
      return SDValue();
    return lowerFarStore(ST, DAG);
  }
  case ISD::ADDRSPACECAST:
    return lowerAddrSpaceCast(Op, DAG);
  default:
    llvm_unreachable("unexpected operation to lower");
  }
}

SDValue C166TargetLowering::lowerGlobalAddress(SDValue Op,
                                               SelectionDAG &DAG) const {
  const auto *N = cast<GlobalAddressSDNode>(Op);
  SDLoc DL(Op);
  SDValue Target = DAG.getTargetGlobalAddress(N->getGlobal(), DL, MVT::i16,
                                              N->getOffset());
  return DAG.getNode(C166ISD::WRAPPER, DL, MVT::i16, Target);
}

SDValue C166TargetLowering::lowerExternalSymbol(SDValue Op,
                                                SelectionDAG &DAG) const {
  const auto *N = cast<ExternalSymbolSDNode>(Op);
  SDLoc DL(Op);
  return DAG.getNode(C166ISD::WRAPPER, DL, MVT::i16,
                     DAG.getTargetExternalSymbol(N->getSymbol(), MVT::i16));
}

SDValue C166TargetLowering::lowerBlockAddress(SDValue Op,
                                              SelectionDAG &DAG) const {
  const auto *N = cast<BlockAddressSDNode>(Op);
  SDLoc DL(Op);
  return DAG.getNode(
      C166ISD::WRAPPER, DL, MVT::i16,
      DAG.getTargetBlockAddress(N->getBlockAddress(), MVT::i16,
                                N->getOffset()));
}

SDValue C166TargetLowering::lowerJumpTable(SDValue Op,
                                           SelectionDAG &DAG) const {
  const auto *N = cast<JumpTableSDNode>(Op);
  SDLoc DL(Op);
  return DAG.getNode(C166ISD::WRAPPER, DL, MVT::i16,
                     DAG.getTargetJumpTable(N->getIndex(), MVT::i16));
}

static C166CC::CondCode toC166CC(ISD::CondCode CC) {
  switch (CC) {
  case ISD::SETEQ:  return C166CC::EQ;
  case ISD::SETNE:  return C166CC::NE;
  case ISD::SETLT:  return C166CC::SLT;
  case ISD::SETLE:  return C166CC::SLE;
  case ISD::SETGT:  return C166CC::SGT;
  case ISD::SETGE:  return C166CC::SGE;
  case ISD::SETULT: return C166CC::ULT;
  case ISD::SETULE: return C166CC::ULE;
  case ISD::SETUGT: return C166CC::UGT;
  case ISD::SETUGE: return C166CC::UGE;
  default:
    llvm_unreachable("unsupported integer condition");
  }
}

/// CMP takes the constant second; swap the operands when it comes first.
static void canonicalize(SDValue &LHS, SDValue &RHS, ISD::CondCode &CC) {
  if (isa<ConstantSDNode>(LHS) && !isa<ConstantSDNode>(RHS)) {
    std::swap(LHS, RHS);
    CC = ISD::getSetCCSwappedOperands(CC);
  }
  // x + k < x is x + k < k (the add carried, either way): the compare with
  // the constant leaves x dead after the ADD, and C166AsmPrinter takes the
  // ADD's carry for it.
  auto PlusK = [](SDValue Sum, SDValue X) {
    if (Sum.getOpcode() != ISD::ADD || Sum.getValueType() != MVT::i16 ||
        Sum.getOperand(0) != X)
      return false;
    auto *K = dyn_cast<ConstantSDNode>(Sum.getOperand(1));
    return K && !K->isZero();
  };
  if ((CC == ISD::SETUGT || CC == ISD::SETULE) && PlusK(RHS, LHS)) {
    std::swap(LHS, RHS);
    CC = ISD::getSetCCSwappedOperands(CC);
  }
  if ((CC == ISD::SETULT || CC == ISD::SETUGE) && PlusK(LHS, RHS))
    RHS = LHS.getOperand(1);
}

/// A test of a boolean that is itself a compare made into 1 or 0 (a SETCC
/// that legalisation turned into SELECT_CC 1, 0, as for the overflow bit
/// of an add or subtract): the test becomes that compare, so the 0/1 value
/// is never made. Cond is the C166 condition of "LHS cc RHS".
static void foldBooleanTest(SDValue &LHS, SDValue &RHS, unsigned &Cond) {
  for (;;) {
    if (Cond != C166CC::EQ && Cond != C166CC::NE)
      return;
    auto *K = dyn_cast<ConstantSDNode>(RHS);
    if (!K || K->getZExtValue() > 1)
      return;
    SDValue V = LHS;
    while ((V.getOpcode() == ISD::AND && isOneConstant(V.getOperand(1))) ||
           V.getOpcode() == ISD::ZERO_EXTEND || V.getOpcode() == ISD::TRUNCATE)
      V = V.getOperand(0);
    // The carry of an unsigned add or subtract not yet expanded: a + b
    // carried when the sum is below a, a - b borrowed when a is below b.
    if ((V.getOpcode() == ISD::UADDO || V.getOpcode() == ISD::USUBO) &&
        V.getResNo() == 1 && V.getOperand(0).getValueType() == MVT::i16) {
      bool TestsOne = (Cond == C166CC::NE) == (K->getZExtValue() == 0);
      Cond = TestsOne ? C166CC::ULT : C166CC::UGE;
      if (V.getOpcode() == ISD::UADDO) {
        LHS = SDValue(V.getNode(), 0);
        RHS = V.getOperand(0);
        // x + k carried when the sum is below k too: x need not live on
        // for a compare that ADD x, #k makes unnecessary.
        for (SDValue K : {V.getOperand(1), V.getOperand(0)})
          if (auto *C = dyn_cast<ConstantSDNode>(K); C && !C->isZero()) {
            RHS = K;
            break;
          }
      } else {
        LHS = V.getOperand(0);
        RHS = V.getOperand(1);
      }
      if (isa<ConstantSDNode>(LHS) && !isa<ConstantSDNode>(RHS)) {
        std::swap(LHS, RHS);
        Cond = Cond == C166CC::ULT ? C166CC::UGT : C166CC::ULE;
      }
      continue;
    }
    // A select of 1 or 0 not yet lowered: (lhs, rhs, true, false, cc).
    if (V.getOpcode() == ISD::SELECT_CC &&
        V.getOperand(0).getValueType() == MVT::i16) {
      auto *T = dyn_cast<ConstantSDNode>(V.getOperand(2));
      auto *F = dyn_cast<ConstantSDNode>(V.getOperand(3));
      if (!T || !F || T->getZExtValue() + F->getZExtValue() != 1)
        return;
      SDValue L = V.getOperand(0), R = V.getOperand(1);
      ISD::CondCode CC = cast<CondCodeSDNode>(V.getOperand(4))->get();
      canonicalize(L, R, CC);
      bool TestsOne = (Cond == C166CC::NE) == (K->getZExtValue() == 0);
      unsigned Inner = toC166CC(CC);
      Cond = TestsOne == (T->getZExtValue() == 1) ? Inner
                                                  : C166CC::reverse(Inner);
      LHS = L;
      RHS = R;
      continue;
    }
    // A compare not yet legalised: the same, with its own condition.
    if (V.getOpcode() == ISD::SETCC &&
        V.getOperand(0).getValueType() == MVT::i16) {
      SDValue L = V.getOperand(0), R = V.getOperand(1);
      ISD::CondCode CC = cast<CondCodeSDNode>(V.getOperand(2))->get();
      canonicalize(L, R, CC);
      bool TestsOne = (Cond == C166CC::NE) == (K->getZExtValue() == 0);
      unsigned Inner = toC166CC(CC);
      Cond = TestsOne ? Inner : C166CC::reverse(Inner);
      LHS = L;
      RHS = R;
      continue;
    }
    if (V.getOpcode() != C166ISD::SELECT_CC)
      return;
    auto *T = dyn_cast<ConstantSDNode>(V.getOperand(0));
    auto *F = dyn_cast<ConstantSDNode>(V.getOperand(1));
    if (!T || !F || T->getZExtValue() + F->getZExtValue() != 1)
      return;
    // V is 1 exactly when the inner compare holds if T is 1.
    bool InnerTrueIsOne = T->getZExtValue() == 1;
    // The outer test is true for V == 1 (NE 0 or EQ 1) or for V == 0.
    bool TestsOne = (Cond == C166CC::NE) == (K->getZExtValue() == 0);
    unsigned Inner = V.getConstantOperandVal(4);
    Cond = TestsOne == InnerTrueIsOne ? Inner : C166CC::reverse(Inner);
    LHS = V.getOperand(2);
    RHS = V.getOperand(3);
  }
}

/// A load from a global or a fixed address that CMP or CMPB can take as
/// its second operand: the width loaded (16 or 8), or 0.
/// A byte read through a pointer (extended to a word) used only here; not
/// one from a fixed address or a global, such as a bit (JB/JNB patterns).
static bool isByteLoad(SDValue V) {
  auto *L = dyn_cast<LoadSDNode>(V);
  if (!L || V.getResNo() != 0 || !V.hasOneUse() || !L->isUnindexed() ||
      L->getValueType(0) != MVT::i16 || L->getMemoryVT() != MVT::i8 ||
      L->getExtensionType() == ISD::NON_EXTLOAD)
    return false;
  SDValue P = L->getBasePtr();
  return P.getOpcode() != C166ISD::WRAPPER && !isa<ConstantSDNode>(P) &&
         !isa<GlobalAddressSDNode>(P) && !isa<FrameIndexSDNode>(P);
}

static unsigned memOperandWidth(SDValue V) {
  auto *L = dyn_cast<LoadSDNode>(V);
  if (!L || V.getResNo() != 0 || !V.hasOneUse() || !L->isUnindexed() ||
      L->getValueType(0) != MVT::i16)
    return 0;
  // The address may not be lowered yet (GlobalAddress, not WRAPPER).
  SDValue P = L->getBasePtr();
  if (P.getOpcode() == C166ISD::WRAPPER)
    P = P.getOperand(0);
  if (!isa<ConstantSDNode>(P) && !isa<GlobalAddressSDNode>(P))
    return 0;
  if (L->getMemoryVT() == MVT::i16 && L->getExtensionType() == ISD::NON_EXTLOAD)
    return 16;
  if (L->getMemoryVT() == MVT::i8 && L->getExtensionType() != ISD::EXTLOAD)
    return 8;
  return 0;
}

/// Puts a load that CMP can take from memory second.
static void memorySecond(SDValue &LHS, SDValue &RHS, unsigned &Cond) {
  if (Cond > C166CC::SGE || !memOperandWidth(LHS) || memOperandWidth(RHS) ||
      isa<ConstantSDNode>(RHS))
    return;
  std::swap(LHS, RHS);
  Cond = C166CC::swap(Cond);
}

/// Whether the compare of LHS and RHS as words can be one of their low
/// bytes (CMPB), and is shorter that way: both are bytes extended the same
/// way, and the zero or sign extension of one of them is saved (a byte
/// load from memory, x & 0FFH, a sign-extended register). LHS and RHS
/// become the operands of the CMPB, Cond its condition. Branch: for a
/// branch, where nothing comes between the read and the compare.
static bool byteCompare(SDValue &LHS, SDValue &RHS, unsigned &Cond,
                        SelectionDAG &DAG, bool Branch) {
  if (Cond > C166CC::SGE)
    return false;
  // What is known of one side: whether it is a zero- or sign-extended
  // byte, the value whose low byte is that byte, and whether using that
  // saves an instruction.
  struct Side {
    bool Zext = false, Sext = false, Saves = false;
    SDValue Byte;
  };
  auto Look = [&](SDValue V, bool Second) {
    Side S;
    S.Byte = V;
    if (auto *K = dyn_cast<ConstantSDNode>(V)) {
      int64_t C = K->getSExtValue();
      S.Zext = (C & 0xFFFF) < 256;
      S.Sext = C >= -128 && C < 128;
      return S;
    }
    // A byte read: compared as a byte, it needs no extension (and on the
    // right, CMPB can read it from memory).
    if ((Second && memOperandWidth(V) == 8) || isByteLoad(V)) {
      auto *L = cast<LoadSDNode>(V);
      S.Zext = L->getExtensionType() == ISD::ZEXTLOAD;
      S.Sext = L->getExtensionType() == ISD::SEXTLOAD;
      S.Saves = true;
      return S;
    }
    // x & 0FFH: the byte is x's low byte, even where the AND is needed
    // elsewhere as well.
    if (V.getOpcode() == ISD::AND && isa<ConstantSDNode>(V.getOperand(1)) &&
        V.getConstantOperandVal(1) == 0xFF) {
      S.Zext = true;
      S.Saves = V.hasOneUse();
      S.Byte = V.getOperand(0);
      return S;
    }
    // A byte read through a _far/_huge pointer: the compare needs only the
    // MOVB (PerformDAGCombine moves the extension to its other users).
    if (V.getOpcode() == C166ISD::FARLD && V.getResNo() == 0) {
      unsigned Mode = V.getConstantOperandVal(3) & 6;
      if (Mode == 2 || Mode == 4) {
        S.Zext = Mode == 2;
        S.Sext = Mode == 4;
        S.Saves = true;
        return S;
      }
    }
    if (V.getOpcode() == ISD::SIGN_EXTEND_INREG && V.hasOneUse() &&
        cast<VTSDNode>(V.getOperand(1))->getVT() == MVT::i8) {
      S.Sext = S.Saves = true;
      S.Byte = V.getOperand(0);
      return S;
    }
    S.Zext = DAG.computeKnownBits(V).countMinLeadingZeros() >= 8;
    S.Sext = DAG.ComputeNumSignBits(V) >= 9;
    return S;
  };
  if (isa<ConstantSDNode>(LHS))
    return false;
  // A byte read on the left goes to the right, where CMPB takes it as a
  // memory operand.
  if (isByteLoad(LHS) && !isByteLoad(RHS) && !isa<ConstantSDNode>(RHS)) {
    std::swap(LHS, RHS);
    Cond = C166CC::swap(Cond);
  }
  Side L = Look(LHS, false), R = Look(RHS, true);
  if (!L.Saves && !R.Saves)
    return false;
  // A test of a byte for 0 is shorter as MOVBZ, whose flags say it, unless
  // a branch tests a byte read through a pointer: there MOVB is all, and
  // its flags say it too.
  if (auto *K = dyn_cast<ConstantSDNode>(RHS))
    if (K->isZero() && (Cond == C166CC::EQ || Cond == C166CC::NE) &&
        !(Branch && L.Saves &&
          (isByteLoad(LHS) || LHS.getOpcode() == C166ISD::FARLD)))
      return false;
  if (L.Zext && R.Zext) {
    // Zero-extended bytes compare as unsigned bytes, signed or not.
    switch (Cond) {
    case C166CC::SLT: Cond = C166CC::ULT; break;
    case C166CC::SLE: Cond = C166CC::ULE; break;
    case C166CC::SGT: Cond = C166CC::UGT; break;
    case C166CC::SGE: Cond = C166CC::UGE; break;
    }
  } else if (!L.Sext || !R.Sext) {
    // Sign-extended bytes compare as bytes in both senses: the order of
    // their words is the order of the bytes.
    return false;
  }
  LHS = L.Byte;
  RHS = R.Byte;
  if (auto *K = dyn_cast<ConstantSDNode>(RHS))
    RHS = DAG.getConstant(K->getZExtValue() & 0xFF, SDLoc(RHS), MVT::i16);
  return true;
}

/// x == 1 as x != 0 (and x != 1 as x == 0) where x is 0 or 1, a bool
/// read: the move that made x has set Z for it, so the compare goes.
static void boolTestAsZero(SDValue LHS, SDValue &RHS, unsigned &Cond,
                           SelectionDAG &DAG) {
  if ((Cond != C166CC::EQ && Cond != C166CC::NE) || !isOneConstant(RHS) ||
      DAG.computeKnownBits(LHS).getMaxValue().ugt(1))
    return;
  RHS = DAG.getConstant(0, SDLoc(RHS), RHS.getValueType());
  Cond = Cond == C166CC::EQ ? C166CC::NE : C166CC::EQ;
}

SDValue C166TargetLowering::lowerBR_CC(SDValue Op, SelectionDAG &DAG) const {
  SDValue Chain = Op.getOperand(0);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(1))->get();
  SDValue LHS = Op.getOperand(2);
  SDValue RHS = Op.getOperand(3);
  SDValue Dest = Op.getOperand(4);
  SDLoc DL(Op);
  canonicalize(LHS, RHS, CC);
  unsigned Cond = toC166CC(CC);
  foldBooleanTest(LHS, RHS, Cond);
  memorySecond(LHS, RHS, Cond);
  bool Byte = byteCompare(LHS, RHS, Cond, DAG, /*Branch=*/true);
  if (!Byte)
    boolTestAsZero(LHS, RHS, Cond, DAG);
  unsigned Opc = Byte ? C166ISD::BRCCB : C166ISD::BRCC;
  return DAG.getNode(Opc, DL, MVT::Other, Chain, LHS, RHS,
                     DAG.getTargetConstant(Cond, DL, MVT::i16), Dest);
}

/// A compare of x with a constant that is a test of x's sign (x > 7FFFH
/// unsigned, x > -1, ...) as x < 0 or x >= 0, which the move or operation
/// that made x has set N for. Where the two values selected are x and the
/// constant, x = constant gives the same either way, so a strict compare
/// may be made non-strict (and back) to get there: max(x, 0) is
/// x >= 0 ? x : 0, min(x, 7FFFH) unsigned x >= 0 ? x : 7FFFH.
static void signTest(SDValue &L, SDValue &R, SDValue T, SDValue F,
                     ISD::CondCode &CC, SelectionDAG &DAG) {
  if (L.getValueType() != MVT::i16)
    return;
  auto *K = dyn_cast<ConstantSDNode>(R);
  uint64_t C = K ? K->getZExtValue() & 0xFFFF : 0x10000;   // none
  // true: x < 0; false: x >= 0.
  auto Sign = [](ISD::CondCode CC, uint64_t C) -> std::optional<bool> {
    switch (CC) {
    case ISD::SETLT:  if (C == 0) return true; break;
    case ISD::SETGE:  if (C == 0) return false; break;
    case ISD::SETLE:  if (C == 0xFFFF) return true; break;
    case ISD::SETGT:  if (C == 0xFFFF) return false; break;
    case ISD::SETUGT: if (C == 0x7FFF) return true; break;
    case ISD::SETUGE: if (C == 0x8000) return true; break;
    case ISD::SETULE: if (C == 0x7FFF) return false; break;
    case ISD::SETULT: if (C == 0x8000) return false; break;
    default: break;
    }
    return std::nullopt;
  };
  std::optional<bool> Neg = Sign(CC, C);
  if (!Neg && ((T == L && F == R) || (T == R && F == L))) {
    ISD::CondCode Flip;
    switch (CC) {
    case ISD::SETLT: Flip = ISD::SETLE; break;
    case ISD::SETLE: Flip = ISD::SETLT; break;
    case ISD::SETGT: Flip = ISD::SETGE; break;
    case ISD::SETGE: Flip = ISD::SETGT; break;
    case ISD::SETULT: Flip = ISD::SETULE; break;
    case ISD::SETULE: Flip = ISD::SETULT; break;
    case ISD::SETUGT: Flip = ISD::SETUGE; break;
    case ISD::SETUGE: Flip = ISD::SETUGT; break;
    default: return;
    }
    Neg = Sign(Flip, C);
  }
  if (!Neg) {
    // A min or max otherwise: non-strict, as a select written x >= m ? x
    // : m (an argmax beside the max) compares, so that the two share one
    // compare and branch (EmitInstrWithCustomInserter).
    if ((T == L && F == R) || (T == R && F == L)) {
      switch (CC) {
      case ISD::SETLT: CC = ISD::SETLE; break;
      case ISD::SETGT: CC = ISD::SETGE; break;
      case ISD::SETULT: CC = ISD::SETULE; break;
      case ISD::SETUGT: CC = ISD::SETUGE; break;
      default: break;
      }
    }
    return;
  }
  R = DAG.getConstant(0, SDLoc(R), MVT::i16);
  CC = *Neg ? ISD::SETLT : ISD::SETGE;
}

SDValue C166TargetLowering::lowerSELECT_CC(SDValue Op,
                                           SelectionDAG &DAG) const {
  SDValue LHS = Op.getOperand(0);
  SDValue RHS = Op.getOperand(1);
  SDValue TrueV = Op.getOperand(2);
  SDValue FalseV = Op.getOperand(3);
  ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(4))->get();
  SDLoc DL(Op);
  // An unsigned compare as 0 or 1: the carry of the CMP, MOV r, #0 / CMP
  // / ADDC r, #0 (a < b) or SUBC r, #0FFFFH (a >= b), no branch.
  if (LHS.getValueType() == MVT::i16 && isa<ConstantSDNode>(TrueV) &&
      isa<ConstantSDNode>(FalseV)) {
    uint64_t T = cast<ConstantSDNode>(TrueV)->getZExtValue() & 0xFFFF;
    uint64_t F = cast<ConstantSDNode>(FalseV)->getZExtValue() & 0xFFFF;
    if (((T == 1 && F == 0) || (T == 0 && F == 1)) &&
        (CC == ISD::SETULT || CC == ISD::SETUGE || CC == ISD::SETUGT ||
         CC == ISD::SETULE)) {
      SDValue A = LHS, B = RHS;
      bool Inv = false, Ok = true;
      if (isa<ConstantSDNode>(A)) {
        std::swap(A, B);
        CC = ISD::getSetCCSwappedOperands(CC);
      }
      switch (CC) {
      case ISD::SETULT: Inv = false; break;
      case ISD::SETUGE: Inv = true; break;
      default:
        Inv = CC == ISD::SETUGT;
        if (auto *K = dyn_cast<ConstantSDNode>(B)) {
          if ((K->getZExtValue() & 0xFFFF) == 0xFFFF)
            Ok = false;
          else
            B = DAG.getConstant((K->getZExtValue() + 1) & 0xFFFF, DL,
                                MVT::i16);
        } else {
          std::swap(A, B);
          Inv = !Inv;
        }
        break;
      }
      if (Ok && !isa<ConstantSDNode>(A)) {
        Inv ^= T == 0;
        return DAG.getNode(C166ISD::ADDCMP, DL, MVT::i16,
                           DAG.getConstant(0, DL, MVT::i16), A, B,
                           DAG.getTargetConstant(Inv ? 1 : 0, DL, MVT::i16));
      }
    }
  }
  signTest(LHS, RHS, TrueV, FalseV, CC, DAG);
  canonicalize(LHS, RHS, CC);
  unsigned Cond = toC166CC(CC);
  foldBooleanTest(LHS, RHS, Cond);
  memorySecond(LHS, RHS, Cond);
  bool Byte = byteCompare(LHS, RHS, Cond, DAG, /*Branch=*/false);
  if (!Byte)
    boolTestAsZero(LHS, RHS, Cond, DAG);
  unsigned Opc = Byte ? C166ISD::SELECT_CCB : C166ISD::SELECT_CC;
  return DAG.getNode(Opc, DL, MVT::i16, TrueV, FalseV, LHS, RHS,
                     DAG.getTargetConstant(Cond, DL, MVT::i16));
}

SDValue C166TargetLowering::lowerVASTART(SDValue Op, SelectionDAG &DAG) const {
  MachineFunction &MF = DAG.getMachineFunction();
  auto *FuncInfo = MF.getInfo<C166MachineFunctionInfo>();
  SDLoc DL(Op);
  // va_list is a pointer to the first variadic argument on the user stack:
  // a far one with far data.
  SDValue FI = DAG.getFrameIndex(FuncInfo->getVarArgsFrameIndex(), MVT::i16);
  const Value *SV = cast<SrcValueSDNode>(Op.getOperand(2))->getValue();
  SDValue Chain = Op.getOperand(0), Ptr = Op.getOperand(1);
  if (!C166::farDataModel(DAG.getDataLayout()))
    return DAG.getStore(Chain, DL, FI, Ptr, MachinePointerInfo(SV));
  auto [Off, Seg] = C166::nearToFar(FI, DAG, DL);
  // A far va_list (only while types are legalised).
  if (Ptr.getValueType() == MVT::i32)
    return DAG.getStore(Chain, DL,
                        DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Off, Seg),
                        Ptr, MachinePointerInfo(SV));
  // A near one: the two words.
  SDValue Lo = DAG.getStore(Chain, DL, Off, Ptr, MachinePointerInfo(SV));
  SDValue Hi = DAG.getStore(
      Chain, DL, Seg,
      DAG.getNode(ISD::ADD, DL, MVT::i16, Ptr, DAG.getConstant(2, DL, MVT::i16)),
      MachinePointerInfo(SV, 2));
  return DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Lo, Hi);
}

// c166_regparam / c166_return (compiler issue 41): the register an argument
// part or result part goes in instead of the one the calling convention
// gives, R<n> for the first word and R<n+1> for the second; 0 for none.
static MCPhysReg gprNumber(int N) {
  static const MCPhysReg R[] = {C166::R0,  C166::R1,  C166::R2,  C166::R3,
                                C166::R4,  C166::R5,  C166::R6,  C166::R7,
                                C166::R8,  C166::R9,  C166::R10, C166::R11,
                                C166::R12, C166::R13, C166::R14, C166::R15};
  return N >= 0 && N <= 15 ? R[N] : 0;
}
static MCPhysReg attrPartRegister(const AttributeList &AL, unsigned ArgIdx,
                                  unsigned PartOffset) {
  int N = C166::attrRegister(AL.getParamAttr(ArgIdx, "c166-reg"));
  return N < 0 ? 0 : gprNumber(N + PartOffset / 2);
}
static MCPhysReg returnPartRegister(const Function *F, MCPhysReg CCReg) {
  int N = F ? C166::returnRegister(*F) : -1;
  if (N < 0)
    return CCReg;
  return gprNumber(N + (CCReg == C166::R5 ? 1 : 0));
}

SDValue C166TargetLowering::LowerFormalArguments(
    SDValue Chain, CallingConv::ID CallConv, bool IsVarArg,
    const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &DL,
    SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const {
  MachineFunction &MF = DAG.getMachineFunction();
  MachineFrameInfo &MFI = MF.getFrameInfo();
  MachineRegisterInfo &RegInfo = MF.getRegInfo();

  SmallVector<CCValAssign, 16> ArgLocs;
  C166CCState CCInfo(CallConv, IsVarArg, MF, ArgLocs, *DAG.getContext());
  for (const ISD::InputArg &In : Ins)
    CCInfo.AttrRegs.push_back(
        In.isOrigArg() && !In.Flags.isByVal()
            ? attrPartRegister(MF.getFunction().getAttributes(),
                               In.getOrigArgIndex(), In.PartOffset)
            : 0);
  CCInfo.AnalyzeFormalArguments(Ins, CC_C166);

  for (const CCValAssign &VA : ArgLocs) {
    SDValue Arg;
    if (VA.isMemLoc() && VA.needsCustom()) {
      // The return block, above the stack arguments.
      const Function &F = MF.getFunction();
      Type *RetTy = F.getParamStructRetType(0);
      if (!RetTy)
        RetTy = F.getReturnType(); // a result LLVM returns through memory
      uint64_t Size = RetTy->isSized()
                          ? MF.getDataLayout().getTypeAllocSize(RetTy)
                          : 2;
      int FI = MFI.CreateFixedObject(alignTo(Size, 2), CCInfo.getStackSize(),
                                     false);
      MF.getInfo<C166MachineFunctionInfo>()->setRetBlockFrameIndex(FI);
      Arg = DAG.getFrameIndex(FI, MVT::i16);
      if (VA.getValVT() == MVT::i32) {
        auto [Off, Seg] = C166::nearToFar(Arg, DAG, DL);
        Arg = DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Off, Seg);
      }
      InVals.push_back(Arg);
      continue;
    }
    if (VA.isRegLoc()) {
      Register VReg = RegInfo.createVirtualRegister(&C166::GPRRegClass);
      RegInfo.addLiveIn(VA.getLocReg(), VReg);
      Arg = DAG.getCopyFromReg(Chain, DL, VReg, VA.getLocVT());
    } else if (Ins[VA.getValNo()].Flags.isByVal()) {
      // A struct passed by value is used where the caller put it. Its
      // address is near; with far data the parameter may be a far pointer.
      ISD::ArgFlagsTy Flags = Ins[VA.getValNo()].Flags;
      int FI = MFI.CreateFixedObject(alignTo(Flags.getByValSize(), 2),
                                     VA.getLocMemOffset(), false);
      Arg = DAG.getFrameIndex(FI, MVT::i16);
      if (VA.getValVT() == MVT::i32) {
        auto [Off, Seg] = C166::nearToFar(Arg, DAG, DL);
        Arg = DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Off, Seg);
      }
      InVals.push_back(Arg);
      continue;
    } else {
      // Stack arguments start at the user stack pointer the function is
      // entered with; the return address is on the system stack.
      int FI = MFI.CreateFixedObject(2, VA.getLocMemOffset(), true);
      SDValue FIN = DAG.getFrameIndex(FI, MVT::i16);
      Arg = DAG.getLoad(VA.getLocVT(), DL, Chain, FIN,
                        MachinePointerInfo::getFixedStack(MF, FI));
    }

    switch (VA.getLocInfo()) {
    case CCValAssign::SExt:
      Arg = DAG.getNode(ISD::AssertSext, DL, VA.getLocVT(), Arg,
                        DAG.getValueType(VA.getValVT()));
      break;
    case CCValAssign::ZExt:
      Arg = DAG.getNode(ISD::AssertZext, DL, VA.getLocVT(), Arg,
                        DAG.getValueType(VA.getValVT()));
      break;
    default:
      break;
    }
    if (VA.getLocInfo() != CCValAssign::Full)
      Arg = DAG.getNode(ISD::TRUNCATE, DL, VA.getValVT(), Arg);
    InVals.push_back(Arg);
  }

  if (IsVarArg) {
    auto *FuncInfo = MF.getInfo<C166MachineFunctionInfo>();
    FuncInfo->setVarArgsFrameIndex(
        MFI.CreateFixedObject(2, CCInfo.getStackSize(), true));
  }
  return Chain;
}

static bool bitOfWord(SDValue V, SDValue &W, unsigned &Bit, bool &Inv);

SDValue C166TargetLowering::LowerCall(TargetLowering::CallLoweringInfo &CLI,
                                      SmallVectorImpl<SDValue> &InVals) const {
  SelectionDAG &DAG = CLI.DAG;
  SDLoc &DL = CLI.DL;
  SmallVectorImpl<ISD::OutputArg> &Outs = CLI.Outs;
  SmallVectorImpl<SDValue> &OutVals = CLI.OutVals;
  SmallVectorImpl<ISD::InputArg> &Ins = CLI.Ins;
  SDValue Chain = CLI.Chain;
  SDValue Callee = CLI.Callee;
  MachineFunction &MF = DAG.getMachineFunction();
  CLI.IsTailCall = false;

  // __c166_divlu_q (_r, __c166_divl_q/_r) from C166DivL: one DIVL node,
  // (lo, hi) of the dividend and the divisor, no call.
  if (const Function *Fn = CLI.CB ? CLI.CB->getCalledFunction() : nullptr;
      Fn && Fn->getName().starts_with("__c166_divl") && OutVals.size() == 3) {
    StringRef Name = Fn->getName();
    bool Signed = !Name.starts_with("__c166_divlu");
    // _qv (32 bits): the quotient, and whether it did not fit (V, 0 or 1)
    // in the high word, the second result in place of the remainder (kind
    // bit 2).
    bool Ov = Name.ends_with("_qv");
    SDValue Div = DAG.getNode(
        C166ISD::DIVL, DL, DAG.getVTList(MVT::i16, MVT::i16), OutVals[0],
        OutVals[1], OutVals[2],
        DAG.getTargetConstant((Signed ? 1 : 0) | (Ov ? 4 : 0), DL, MVT::i16));
    if (Ov) {
      InVals.push_back(Div.getValue(0));
      InVals.push_back(Div.getValue(1));
    } else {
      InVals.push_back(Div.getValue(Name.ends_with("_r") ? 1 : 0));
    }
    return Chain;
  }

  // _putbit (c166.h) calls __c166_putbit(value, &word, n): no call, but
  // one instruction on the bit (C166DAGToDAGISel::selectPutBit), BMOV from
  // the bit of a word the value is.
  if (const Function *Fn = CLI.CB ? CLI.CB->getCalledFunction() : nullptr;
      Fn && Fn->getName() == "__c166_putbit" && OutVals.size() == 3) {
    auto *N = dyn_cast<ConstantSDNode>(OutVals[2]);
    if (!N || N->getZExtValue() > 15) {
      DAG.getContext()->emitError("_putbit: the bit number must be a constant "
                                  "0..15");
      return Chain;
    }
    SDValue NB = DAG.getTargetConstant(N->getZExtValue(), DL, MVT::i16);
    // The word's address from the IR, past casts (an SFR is in address
    // space 4) and constant offsets.
    SDValue Ptr = OutVals[1];
    const DataLayout &TD = DAG.getDataLayout();
    APInt Off(TD.getIndexTypeSizeInBits(CLI.CB->getArgOperand(1)->getType()),
              0);
    const Value *PV = CLI.CB->getArgOperand(1)->stripAndAccumulateConstantOffsets(
        TD, Off, /*AllowNonInbounds=*/true);
    while (auto *CE = dyn_cast<ConstantExpr>(PV)) {
      if (CE->getOpcode() != Instruction::AddrSpaceCast &&
          CE->getOpcode() != Instruction::BitCast)
        break;
      PV = CE->getOperand(0)->stripAndAccumulateConstantOffsets(TD, Off, true);
    }
    if (auto *GV = dyn_cast<GlobalValue>(PV))
      Ptr = DAG.getNode(C166ISD::WRAPPER, DL, MVT::i16,
                        DAG.getTargetGlobalAddress(GV, DL, MVT::i16,
                                                   Off.getSExtValue()));
    else if (auto *CE = dyn_cast<ConstantExpr>(PV);
             CE && CE->getOpcode() == Instruction::IntToPtr &&
             isa<ConstantInt>(CE->getOperand(0)))
      Ptr = DAG.getConstant(
          (cast<ConstantInt>(CE->getOperand(0))->getZExtValue() +
           Off.getZExtValue()) & 0xFFFF,
          DL, MVT::i16);
    SDValue V = OutVals[0], W;
    unsigned Bit;
    bool Inv;
    if (!isa<ConstantSDNode>(V) && bitOfWord(V, W, Bit, Inv)) {
      if (W.getValueType() != MVT::i16)
        W = DAG.getNode(ISD::ANY_EXTEND, DL, MVT::i16, W);
      return DAG.getNode(Inv ? C166ISD::PUTBITNB : C166ISD::PUTBITB, DL,
                         MVT::Other, Chain, Ptr, NB, W,
                         DAG.getTargetConstant(Bit, DL, MVT::i16));
    }
    return DAG.getNode(C166ISD::PUTBIT, DL, MVT::Other, Chain, Ptr, NB, V);
  }

  // c166_regparam / c166_return (issue 41): from the call site, or from the
  // callee when the call carries none.
  AttributeList CallAttrs;
  const Function *Target = nullptr;
  if (CLI.CB) {
    CallAttrs = CLI.CB->getAttributes();
    Target = CLI.CB->getCalledFunction();
    if (Target)
      for (unsigned I = 0, E = Target->arg_size(); I != E; ++I)
        if (!CallAttrs.hasParamAttr(I, "c166-reg") &&
            Target->hasParamAttribute(I, "c166-reg"))
          CallAttrs = CallAttrs.addParamAttribute(
              *DAG.getContext(), I, Target->getAttributes().getParamAttr(I, "c166-reg"));
  }
  int RetReg = -1;
  if (CLI.CB) {
    RetReg = C166::attrRegister(CLI.CB->getFnAttr("c166-return"));
    if (RetReg < 0 && Target)
      RetReg = C166::returnRegister(*Target);
  }
  SmallVector<MCPhysReg, 4> Clobbered; // registers the mask must not keep
  SmallVector<CCValAssign, 16> ArgLocs;
  C166CCState CCInfo(CLI.CallConv, CLI.IsVarArg, MF, ArgLocs,
                     *DAG.getContext());
  for (const ISD::OutputArg &Out : Outs)
    CCInfo.AttrRegs.push_back(
        CLI.CB && Out.OrigArgIndex < CLI.CB->arg_size() && !Out.Flags.isByVal()
            ? attrPartRegister(CallAttrs, Out.OrigArgIndex, Out.PartOffset)
            : 0);
  for (unsigned I = 0, E = Outs.size(); I != E; ++I) {
    MVT VT = Outs[I].VT;
    CCAssignFn *Fn = Outs[I].Flags.isVarArg() ? CC_C166_VarArg : CC_C166;
    if (Fn(I, VT, VT, CCValAssign::Full, Outs[I].Flags, Outs[I].OrigTy,
           CCInfo))
      report_fatal_error("C166: cannot pass this argument");
  }

  // TASKING's return block, above the stack arguments.
  unsigned ArgBytes = CCInfo.getStackSize();
  uint64_t RetBlockBytes = 0;
  SDValue RetDest;
  for (const CCValAssign &VA : ArgLocs) {
    if (!VA.isMemLoc() || !VA.needsCustom())
      continue;
    const TargetLowering::ArgListEntry &E =
        CLI.getArgs()[Outs[VA.getValNo()].OrigArgIndex];
    Type *RetTy = E.IndirectType;
    RetBlockBytes = alignTo(
        RetTy && RetTy->isSized() ? MF.getDataLayout().getTypeAllocSize(RetTy)
                                  : 2,
        2);
    RetDest = OutVals[VA.getValNo()];
  }
  unsigned NumBytes = ArgBytes + RetBlockBytes;
  Chain = DAG.getCALLSEQ_START(Chain, NumBytes, 0, DL);

  SmallVector<std::pair<Register, SDValue>, 4> RegsToPass;
  SmallVector<SDValue, 8> MemOpChains;
  SDValue StackPtr;
  for (unsigned I = 0, E = ArgLocs.size(); I != E; ++I) {
    const CCValAssign &VA = ArgLocs[I];
    SDValue Arg = OutVals[I];
    if (VA.isMemLoc() && VA.needsCustom())
      continue; // the return block: copied out after the call
    switch (VA.getLocInfo()) {
    case CCValAssign::Full:
      break;
    case CCValAssign::SExt:
      Arg = DAG.getNode(ISD::SIGN_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    case CCValAssign::ZExt:
      Arg = DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    case CCValAssign::AExt:
      Arg = DAG.getNode(ISD::ANY_EXTEND, DL, VA.getLocVT(), Arg);
      break;
    default:
      llvm_unreachable("unexpected argument location");
    }

    if (VA.isRegLoc()) {
      RegsToPass.push_back({VA.getLocReg(), Arg});
      if (CCInfo.AttrRegs[I])
        Clobbered.push_back(VA.getLocReg()); // the callee may use it up
      continue;
    }
    // Outgoing stack arguments are at the bottom of the caller's frame,
    // the first at R0.
    if (!StackPtr.getNode())
      StackPtr = DAG.getCopyFromReg(Chain, DL, C166::R0, MVT::i16);
    SDValue Addr =
        DAG.getNode(ISD::ADD, DL, MVT::i16, StackPtr,
                    DAG.getConstant(VA.getLocMemOffset(), DL, MVT::i16));
    ISD::ArgFlagsTy Flags = Outs[VA.getValNo()].Flags;
    if (Flags.isByVal()) {
      // The copy of a struct passed by value, word by word.
      SDValue Size = DAG.getConstant(Flags.getByValSize(), DL, MVT::i16);
      MemOpChains.push_back(DAG.getMemcpy(
          Chain, DL, Addr, Arg, Size, Align(2), Align(2), /*isVol=*/false,
          /*AlwaysInline=*/true, /*CI=*/nullptr, std::nullopt,
          MachinePointerInfo(), MachinePointerInfo()));
      continue;
    }
    MemOpChains.push_back(DAG.getStore(Chain, DL, Arg, Addr,
                                       MachinePointerInfo()));
  }
  if (!MemOpChains.empty())
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other, MemOpChains);

  SDValue Glue;
  for (auto &[Reg, Val] : RegsToPass) {
    Chain = DAG.getCopyToReg(Chain, DL, Reg, Val, Glue);
    Glue = Chain.getValue(1);
  }

  // Far code: CALLS to functions that return with RETS, CALL to near ones
  // (see isNearFunction). A call through a far pointer goes through
  // __c166_icall (PUSH R5, PUSH R4, RETS) with the pointer in R4:R5.
  bool FarCode = C166::farCodeModel(*MF.getFunction().getParent());
  bool Far = FarCode;
  if (auto *G = dyn_cast<GlobalAddressSDNode>(Callee)) {
    if (auto *F = dyn_cast<Function>(G->getGlobal()))
      Far = !C166::isNearFunction(*F);
    Callee = DAG.getTargetGlobalAddress(G->getGlobal(), DL, MVT::i16,
                                        G->getOffset());
  } else if (auto *S = dyn_cast<ExternalSymbolSDNode>(Callee)) {
    Callee = DAG.getTargetExternalSymbol(S->getSymbol(), MVT::i16);
  } else if (FarCode) {
    auto [Off, Seg] = DAG.SplitScalar(Callee, DL, MVT::i16, MVT::i16);
    RegsToPass.push_back({C166::R4, Off});
    RegsToPass.push_back({C166::R5, Seg});
    Chain = DAG.getCopyToReg(Chain, DL, C166::R4, Off, Glue);
    Glue = Chain.getValue(1);
    Chain = DAG.getCopyToReg(Chain, DL, C166::R5, Seg, Glue);
    Glue = Chain.getValue(1);
    Callee = DAG.getTargetExternalSymbol("__c166_icall", MVT::i16);
  }

  SmallVector<SDValue, 8> Ops;
  Ops.push_back(Chain);
  Ops.push_back(Callee);
  for (auto &[Reg, Val] : RegsToPass)
    Ops.push_back(DAG.getRegister(Reg, Val.getValueType()));
  const TargetRegisterInfo *TRI = Subtarget.getRegisterInfo();
  const uint32_t *Mask = TRI->getCallPreservedMask(MF, CLI.CallConv);
  if (RetReg >= 0) {
    Clobbered.push_back(gprNumber(RetReg));
    if (RetReg < 15 && CLI.RetTy->getPrimitiveSizeInBits() > 16)
      Clobbered.push_back(gprNumber(RetReg + 1));
  }
  if (!Clobbered.empty()) {
    // A saved register an argument goes in or a result comes back in.
    uint32_t *M = MF.allocateRegMask();
    std::memcpy(M, Mask,
                sizeof(uint32_t) *
                    MachineOperand::getRegMaskSize(TRI->getNumRegs()));
    for (MCPhysReg R : Clobbered)
      for (MCRegAliasIterator A(R, TRI, true); A.isValid(); ++A)
        M[*A / 32] &= ~(1u << (*A % 32));
    Mask = M;
  }
  Ops.push_back(DAG.getRegisterMask(Mask));
  if (Glue.getNode())
    Ops.push_back(Glue);

  Chain = DAG.getNode(Far ? C166ISD::CALLS : C166ISD::CALL, DL,
                      {MVT::Other, MVT::Glue}, Ops);
  Glue = Chain.getValue(1);

  Chain = DAG.getCALLSEQ_END(Chain, NumBytes, 0, Glue, DL);
  Glue = Chain.getValue(1);

  if (RetBlockBytes) {
    // The result, from the return block to where the caller wants it.
    SDValue Block =
        DAG.getNode(ISD::ADD, DL, MVT::i16,
                    DAG.getCopyFromReg(Chain, DL, C166::R0, MVT::i16),
                    DAG.getConstant(ArgBytes, DL, MVT::i16));
    Chain = DAG.getMemcpy(Chain, DL, RetDest, Block,
                          DAG.getConstant(RetBlockBytes, DL, MVT::i16),
                          Align(2), Align(2), /*isVol=*/false,
                          /*AlwaysInline=*/true, /*CI=*/nullptr, std::nullopt,
                          MachinePointerInfo(), MachinePointerInfo());
  }

  SmallVector<CCValAssign, 4> RVLocs;
  CCState RVInfo(CLI.CallConv, CLI.IsVarArg, MF, RVLocs, *DAG.getContext());
  RVInfo.AnalyzeCallResult(Ins, RetCC_C166);
  for (const CCValAssign &VA : RVLocs) {
    SDValue V;
    if (Ins[VA.getValNo()].OrigTy &&
        Ins[VA.getValNo()].OrigTy->isIntegerTy(1)) {
      // A _Bool result comes in USR0 (TASKING's bit result).
      V = DAG.getNode(C166ISD::GETUSR0, DL,
                      DAG.getVTList(MVT::i16, MVT::Other, MVT::Glue), Chain,
                      Glue);
    } else {
      MCPhysReg R = VA.getLocReg();
      if (RetReg >= 0)
        R = gprNumber(RetReg + (R == C166::R5 ? 1 : 0));
      V = DAG.getCopyFromReg(Chain, DL, R, VA.getLocVT(), Glue);
    }
    Chain = V.getValue(1);
    Glue = V.getValue(2);
    if (VA.getLocInfo() != CCValAssign::Full)
      V = DAG.getNode(ISD::TRUNCATE, DL, VA.getValVT(), V);
    InVals.push_back(V);
  }
  return Chain;
}

bool C166TargetLowering::CanLowerReturn(
    CallingConv::ID CallConv, MachineFunction &MF, bool IsVarArg,
    const SmallVectorImpl<ISD::OutputArg> &Outs, LLVMContext &Context,
    const Type *RetTy) const {
  SmallVector<CCValAssign, 16> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, RVLocs, Context);
  return CCInfo.CheckReturn(Outs, RetCC_C166);
}

/// V (a _Bool, extended) is bit Bit of the word W, or its complement:
/// (W >> n) & 1, (W & 1 << n) != 0, (W & 1 << n) == 0 and the like.
static bool bitOfWord(SDValue V, SDValue &W, unsigned &Bit, bool &Inv) {
  Inv = false;
  while (V.getOpcode() == ISD::ZERO_EXTEND || V.getOpcode() == ISD::ANY_EXTEND ||
         V.getOpcode() == ISD::TRUNCATE)
    V = V.getOperand(0);
  if (V.getOpcode() == ISD::XOR && isOneConstant(V.getOperand(1))) {
    Inv = true;
    V = V.getOperand(0);
    while (V.getOpcode() == ISD::ZERO_EXTEND ||
           V.getOpcode() == ISD::ANY_EXTEND || V.getOpcode() == ISD::TRUNCATE)
      V = V.getOperand(0);
  }
  if (V.getValueType() != MVT::i16 && V.getValueType() != MVT::i1)
    return false;
  auto Pow2 = [](SDValue C, unsigned &N) {
    auto *K = dyn_cast<ConstantSDNode>(C);
    if (!K || !isPowerOf2_64(K->getZExtValue() & 0xFFFF) ||
        (K->getZExtValue() & 0xFFFF) == 0)
      return false;
    N = Log2_64(K->getZExtValue() & 0xFFFF);
    return true;
  };
  // (W & 1 << n) ==/!= 0
  if (V.getOpcode() == ISD::SETCC && isNullConstant(V.getOperand(1)) &&
      V.getOperand(0).getOpcode() == ISD::AND &&
      (V.getOperand(0).getValueType() == MVT::i16 ||
       V.getOperand(0).getValueType() == MVT::i8)) {
    ISD::CondCode CC = cast<CondCodeSDNode>(V.getOperand(2))->get();
    if ((CC != ISD::SETNE && CC != ISD::SETEQ) ||
        !Pow2(V.getOperand(0).getOperand(1), Bit))
      return false;
    W = V.getOperand(0).getOperand(0);
    Inv ^= CC == ISD::SETEQ;
    return true;
  }
  if (V.getValueType() != MVT::i16)
    return false;
  // (W >> n) & 1
  if (V.getOpcode() == ISD::AND && isOneConstant(V.getOperand(1)) &&
      V.getOperand(0).getOpcode() == ISD::SRL) {
    auto *K = dyn_cast<ConstantSDNode>(V.getOperand(0).getOperand(1));
    if (!K || K->getZExtValue() > 15)
      return false;
    W = V.getOperand(0).getOperand(0);
    Bit = K->getZExtValue();
    return true;
  }
  // (W & 1 << n) >> n
  if (V.getOpcode() == ISD::SRL && V.getOperand(0).getOpcode() == ISD::AND) {
    auto *K = dyn_cast<ConstantSDNode>(V.getOperand(1));
    if (!K || !Pow2(V.getOperand(0).getOperand(1), Bit) ||
        Bit != K->getZExtValue())
      return false;
    W = V.getOperand(0).getOperand(0);
    return true;
  }
  return false;
}

SDValue
C166TargetLowering::LowerReturn(SDValue Chain, CallingConv::ID CallConv,
                                bool IsVarArg,
                                const SmallVectorImpl<ISD::OutputArg> &Outs,
                                const SmallVectorImpl<SDValue> &OutVals,
                                const SDLoc &DL, SelectionDAG &DAG) const {
  MachineFunction &MF = DAG.getMachineFunction();
  SmallVector<CCValAssign, 16> RVLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, RVLocs, *DAG.getContext());
  CCInfo.AnalyzeReturn(Outs, RetCC_C166);

  SDValue Glue;
  SmallVector<SDValue, 4> RetOps(1, Chain);
  for (unsigned I = 0, E = RVLocs.size(); I != E; ++I) {
    const CCValAssign &VA = RVLocs[I];
    assert(VA.isRegLoc() && "return value must be in a register");
    SDValue Val = OutVals[I];
    switch (VA.getLocInfo()) {
    case CCValAssign::Full:
      break;
    case CCValAssign::SExt:
      Val = DAG.getNode(ISD::SIGN_EXTEND, DL, VA.getLocVT(), Val);
      break;
    case CCValAssign::ZExt:
      Val = DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), Val);
      break;
    case CCValAssign::AExt:
      Val = DAG.getNode(ISD::ANY_EXTEND, DL, VA.getLocVT(), Val);
      break;
    default:
      llvm_unreachable("unexpected return value location");
    }
    if (Outs[VA.getValNo()].OrigTy &&
        Outs[VA.getValNo()].OrigTy->isIntegerTy(1)) {
      // A _Bool result goes in USR0, as TASKING returns a bit: from the bit
      // of a word it is (BMOV USR0, R4.10), or its complement (BMOVN).
      unsigned Opc = C166ISD::SETUSR0;
      SmallVector<SDValue, 4> Ops{Chain, Val};
      SDValue W;
      unsigned Bit;
      bool Inv;
      if (bitOfWord(Val, W, Bit, Inv)) {
        Opc = Inv ? C166ISD::SETUSR0NB : C166ISD::SETUSR0B;
        if (W.getValueType() != MVT::i16)
          W = DAG.getNode(ISD::ANY_EXTEND, DL, MVT::i16, W);
        Ops = {Chain, W, DAG.getTargetConstant(Bit, DL, MVT::i16)};
      }
      if (Glue)
        Ops.push_back(Glue);
      Chain = DAG.getNode(Opc, DL, DAG.getVTList(MVT::Other, MVT::Glue), Ops);
      Glue = Chain.getValue(1);
      RetOps.push_back(DAG.getRegister(C166::USR0, MVT::i16));
      continue;
    }
    MCPhysReg R = returnPartRegister(&MF.getFunction(), VA.getLocReg());
    Chain = DAG.getCopyToReg(Chain, DL, R, Val, Glue);
    Glue = Chain.getValue(1);
    RetOps.push_back(DAG.getRegister(R, VA.getLocVT()));
  }

  // A function with a return block returns its address in R4, as TASKING
  // does.
  if (std::optional<int> FI =
          MF.getInfo<C166MachineFunctionInfo>()->getRetBlockFrameIndex()) {
    Chain = DAG.getCopyToReg(Chain, DL, C166::R4,
                             DAG.getFrameIndex(*FI, MVT::i16), Glue);
    Glue = Chain.getValue(1);
    RetOps.push_back(DAG.getRegister(C166::R4, MVT::i16));
  }

  RetOps[0] = Chain;
  if (Glue.getNode())
    RetOps.push_back(Glue);
  return DAG.getNode(C166ISD::RET, DL, MVT::Other, RetOps);
}

/// A load followed by "pointer += size of what was read" is a load with
/// post-increment.
bool C166TargetLowering::getPostIndexedAddressParts(
    SDNode *N, SDNode *Op, SDValue &Base, SDValue &Offset,
    ISD::MemIndexedMode &AM, SelectionDAG &DAG) const {
  auto *LD = dyn_cast<LoadSDNode>(N);
  if (!LD || Op->getOpcode() != ISD::ADD)
    return false;
  EVT VT = LD->getMemoryVT();
  if (VT != MVT::i8 && VT != MVT::i16)
    return false;
  auto *C = dyn_cast<ConstantSDNode>(Op->getOperand(1));
  if (!C || C->getSExtValue() != (int64_t)VT.getStoreSize())
    return false;
  Base = Op->getOperand(0);
  Offset = Op->getOperand(1);
  AM = ISD::POST_INC;
  return true;
}

std::pair<unsigned, const TargetRegisterClass *>
C166TargetLowering::getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                                                 StringRef Constraint,
                                                 MVT VT) const {
  if (Constraint == "r")
    return {0U, &C166::GPRRegClass};
  return TargetLowering::getRegForInlineAsmConstraint(TRI, Constraint, VT);
}

/// The variable behind (Off, Seg) if they are the two halves of a _far or
/// _huge variable's address (POF/PAG or SOF/SEG of the same symbol): then
/// the access can name the variable directly. Null otherwise.
static SDValue namedFarVariable(SDValue Off, SDValue Seg, SelectionDAG &DAG,
                                int64_t Extra) {
  if (Off.getOpcode() != C166ISD::WRAPPER || Seg.getOpcode() != C166ISD::WRAPPER)
    return SDValue();
  auto *O = dyn_cast<GlobalAddressSDNode>(Off.getOperand(0));
  auto *S = dyn_cast<GlobalAddressSDNode>(Seg.getOperand(0));
  if (!O || !S || O->getGlobal() != S->getGlobal() ||
      O->getOffset() != S->getOffset() || isa<Function>(O->getGlobal()))
    return SDValue();
  unsigned OF = O->getTargetFlags(), SF = S->getTargetFlags();
  if (!((OF == C166::MO_SOF && SF == C166::MO_SEG) ||
        (OF == C166::MO_POF && SF == C166::MO_PAG)))
    return SDValue();
  return DAG.getTargetGlobalAddress(O->getGlobal(), SDLoc(Off), MVT::i16,
                                    O->getOffset() + Extra);
}

/// A far address plus a few bytes, for the second word or byte of an
/// access. _far and _shuge objects, and unqualified ones outside the huge
/// model, stay inside a 64 KB segment; a _huge object may cross one (and
/// any object in the huge model), so there the carry goes into the
/// segment: a 32-bit value at 0x3FFFE has its high word at 0x40000.
static bool farCarries(const MemSDNode *N, SelectionDAG &DAG) {
  return C166::hugeModel(DAG.getTarget()) || N->getAddressSpace() == 2;
}
static std::pair<SDValue, SDValue> farPlus(std::pair<SDValue, SDValue> A,
                                           int64_t N, SelectionDAG &DAG,
                                           const SDLoc &DL, bool Carry) {
  SDValue C = DAG.getConstant(N, DL, MVT::i16);
  if (!Carry)
    return {DAG.getNode(ISD::ADD, DL, MVT::i16, A.first, C), A.second};
  SDValue R =
      DAG.getNode(C166ISD::ADD32, DL, DAG.getVTList(MVT::i16, MVT::i16),
                  A.first, A.second, C, DAG.getConstant(0, DL, MVT::i16));
  return {R.getValue(0), R.getValue(1)};
}

/// A load through a _far (EXTP) or _huge (EXTS) pointer: word and byte
/// accesses, a 32-bit value as two words.
SDValue C166TargetLowering::lowerFarLoad(LoadSDNode *LD, SelectionDAG &DAG,
                                         SDValue &Chain) const {
  SDLoc DL(LD);
  MachineFunction &MF = DAG.getMachineFunction();
  // _far pointers have the _huge layout (see lowerAddrSpaceCast): EXTS.
  unsigned Far = 0;
  auto [Off, Seg] = DAG.SplitScalar(LD->getBasePtr(), DL, MVT::i16, MVT::i16);
  EVT MemVT = LD->getMemoryVT();
  EVT VT = LD->getValueType(0);
  ISD::LoadExtType Ext = LD->getExtensionType();
  auto Access = [&](Addr A, unsigned Mode, int64_t At, EVT AccVT) {
    MachineMemOperand *MMO = MF.getMachineMemOperand(
        LD->getMemOperand(), At, LocationSize::precise(AccVT.getStoreSize()));
    SDValue M = DAG.getConstant(Mode | Far, DL, MVT::i16);
    if (SDValue Sym = namedFarVariable(Off, Seg, DAG, At))
      return DAG.getMemIntrinsicNode(C166ISD::FARLDA, DL,
                                     DAG.getVTList(MVT::i16, MVT::Other),
                                     {LD->getChain(), Sym, M}, AccVT, MMO);
    return DAG.getMemIntrinsicNode(
        C166ISD::FARLD, DL, DAG.getVTList(MVT::i16, MVT::Other),
        {LD->getChain(), A.first, A.second, M}, AccVT, MMO);
  };
  const bool Carry = farCarries(LD, DAG);
  auto Plus = [&](Addr A, int64_t N) { return farPlus(A, N, DAG, DL, Carry); };
  // A word, as two bytes where it may be at an odd address (LLVM splits
  // such near accesses itself, but far ones are made here, before that).
  bool Unaligned = LD->getAlign() < Align(2);
  auto Word = [&](Addr A, int64_t At) -> std::pair<SDValue, SDValue> {
    if (!Unaligned) {
      SDValue V = Access(A, 0, At, MVT::i16);
      return {V, V.getValue(1)};
    }
    SDValue Lo = Access(A, 2, At, MVT::i8);
    SDValue Hi = Access(Plus(A, 1), 2, At + 1, MVT::i8);
    SDValue V = DAG.getNode(ISD::OR, DL, MVT::i16, Lo,
                            DAG.getNode(ISD::SHL, DL, MVT::i16, Hi,
                                        DAG.getConstant(8, DL, MVT::i16)));
    return {V, DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Lo.getValue(1),
                           Hi.getValue(1))};
  };
  Addr Base{Off, Seg};
  if (MemVT == MVT::i32) {
    auto [Lo, LoChain] = Word(Base, 0);
    auto [Hi, HiChain] = Word(Plus(Base, 2), 2);
    Chain = DAG.getNode(ISD::TokenFactor, DL, MVT::Other, LoChain, HiChain);
    return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Lo, Hi);
  }
  // A bool (i1, as GlobalOpt shrinks a flag) is a byte in memory.
  if (MemVT == MVT::i1)
    MemVT = MVT::i8;
  if (MemVT != MVT::i16 && MemVT != MVT::i8)
    report_fatal_error("C166: unsupported access through a _far/_huge pointer");
  SDValue V;
  if (MemVT == MVT::i16) {
    std::tie(V, Chain) = Word(Base, 0);
  } else {
    V = Access(Base, Ext == ISD::SEXTLOAD ? 4 : 2, 0, MemVT);
    Chain = V.getValue(1);
  }
  if (VT == MVT::i32) {
    SDValue Hi = Ext == ISD::SEXTLOAD
                     ? DAG.getNode(ISD::SRA, DL, MVT::i16, V,
                                   DAG.getConstant(15, DL, MVT::i16))
                     : DAG.getConstant(0, DL, MVT::i16);
    return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, V, Hi);
  }
  return V;
}

SDValue C166TargetLowering::lowerFarStore(StoreSDNode *ST,
                                          SelectionDAG &DAG) const {
  SDLoc DL(ST);
  MachineFunction &MF = DAG.getMachineFunction();
  unsigned Far = 0;
  auto [Off, Seg] = DAG.SplitScalar(ST->getBasePtr(), DL, MVT::i16, MVT::i16);
  EVT MemVT = ST->getMemoryVT();
  SDValue Val = ST->getValue();
  auto Access = [&](SDValue V, Addr A, unsigned Mode, int64_t At,
                    EVT AccVT) {
    MachineMemOperand *MMO = MF.getMachineMemOperand(
        ST->getMemOperand(), At, LocationSize::precise(AccVT.getStoreSize()));
    SDValue M = DAG.getConstant(Mode | Far, DL, MVT::i16);
    if (SDValue Sym = namedFarVariable(Off, Seg, DAG, At))
      return DAG.getMemIntrinsicNode(C166ISD::FARSTA, DL,
                                     DAG.getVTList(MVT::Other),
                                     {ST->getChain(), V, Sym, M}, AccVT, MMO);
    return DAG.getMemIntrinsicNode(
        C166ISD::FARST, DL, DAG.getVTList(MVT::Other),
        {ST->getChain(), V, A.first, A.second, M}, AccVT, MMO);
  };
  const bool Carry = farCarries(ST, DAG);
  auto Plus = [&](Addr A, int64_t N) { return farPlus(A, N, DAG, DL, Carry); };
  Addr Base{Off, Seg};
  // A word, as two bytes where it may be at an odd address.
  bool Unaligned = ST->getAlign() < Align(2);
  auto Word = [&](SDValue V, Addr A, int64_t At) {
    if (!Unaligned)
      return Access(V, A, 0, At, MVT::i16);
    SDValue Hi = DAG.getNode(ISD::SRL, DL, MVT::i16, V,
                             DAG.getConstant(8, DL, MVT::i16));
    return DAG.getNode(ISD::TokenFactor, DL, MVT::Other,
                       Access(V, A, 2, At, MVT::i8),
                       Access(Hi, Plus(A, 1), 2, At + 1, MVT::i8));
  };
  if (MemVT == MVT::i32) {
    auto [Lo, Hi] = DAG.SplitScalar(Val, DL, MVT::i16, MVT::i16);
    return DAG.getNode(ISD::TokenFactor, DL, MVT::Other, Word(Lo, Base, 0),
                       Word(Hi, Plus(Base, 2), 2));
  }
  if (Val.getValueType() == MVT::i32)
    Val = DAG.getNode(ISD::TRUNCATE, DL, MVT::i16, Val);
  // A bool is a byte, 0 or 1.
  if (MemVT == MVT::i1) {
    MemVT = MVT::i8;
    Val = DAG.getNode(ISD::AND, DL, MVT::i16, Val,
                      DAG.getConstant(1, DL, MVT::i16));
  }
  if (MemVT != MVT::i16 && MemVT != MVT::i8)
    report_fatal_error("C166: unsupported access through a _far/_huge pointer");
  if (MemVT == MVT::i16)
    return Word(Val, Base, 0);
  return Access(Val, Base, 2, 0, MemVT);
}

/// Near -> _far/_huge: the page is in the DPP that bits 15-14 of the near
/// address select (DPP0 is at 0FE00H).
///
/// _far and _huge pointers have the same layout here, segment offset and
/// segment (a linear 24-bit address), and both are accessed with EXTS. A
/// page:offset layout, as TASKING has it for _far, cannot carry from the
/// offset into the page in 32-bit arithmetic, and LLVM folds pointer
/// arithmetic freely (p - 4 + 2 * i), so it would go wrong across a page.
/// _pof/_pag/_mkfp in c166.h convert. The cost: a _far pointer passed to or
/// from TASKING-built code has a different layout.
SDValue C166TargetLowering::lowerAddrSpaceCast(SDValue Op,
                                               SelectionDAG &DAG) const {
  auto *N = cast<AddrSpaceCastSDNode>(Op);
  // Every near space is 0 here, every far data space 2 (all far data
  // pointers have one layout); far functions (3) do not convert.
  const DataLayout &Layout = DAG.getDataLayout();
  unsigned Src = N->getSrcAddressSpace(), Dst = N->getDestAddressSpace();
  if (Src == 3 || Dst == 3) {
    if (Src == Dst)
      return N->getOperand(0);
    report_fatal_error("C166: a function pointer cannot be converted to a "
                       "data pointer");
  }
  Src = C166::isFarAS(Layout, Src) ? 2 : 0;
  Dst = C166::isFarAS(Layout, Dst) ? 2 : 0;
  if (Src == 0 && Dst == 0)
    return N->getOperand(0);
  if (Dst == 0)
    report_fatal_error("C166: a _far or _huge pointer cannot be made near");
  if (Src == 2)
    return N->getOperand(0);
  SDLoc DL(Op);
  auto [Off, Seg] = C166::nearToFar(N->getOperand(0), DAG, DL);
  return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Off, Seg);
}

/// A near pointer as a far one (segment offset, segment): the page of its
/// DPP and the low 14 bits.
std::pair<SDValue, SDValue> C166::nearToFar(SDValue P, SelectionDAG &DAG,
                                            const SDLoc &DL) {
  auto C = [&](uint64_t V) { return DAG.getConstant(V, DL, MVT::i16); };
  auto Node = [&](unsigned Opc, SDValue A, SDValue B) {
    return DAG.getNode(Opc, DL, MVT::i16, A, B);
  };
  SDValue DPPAddr =
      Node(ISD::ADD, Node(ISD::AND, Node(ISD::SRL, P, C(13)), C(6)), C(0xFE00));
  SDValue Page = DAG.getLoad(MVT::i16, DL, DAG.getEntryNode(), DPPAddr,
                             MachinePointerInfo());
  SDValue Off14 = Node(ISD::AND, P, C(0x3FFF));
  SDValue Seg = Node(ISD::SRL, Page, C(2));
  SDValue Off = Node(ISD::OR, Node(ISD::SHL, Node(ISD::AND, Page, C(3)), C(14)),
                     Off14);
  return {Off, Seg};
}

/// A _far/_huge address built from a page and a page offset, as _mkfp
/// does it (segment P >> 2, offset P << 14 | O & 3FFFH), is read with
/// EXTP P instead: EXTP takes the page from P and the page offset from the
/// low 14 bits of O.
/// y + (a <u b) and the like, with the compare as 0 or 1 (zero-extended,
/// or sign-extended as 0 or -1): CMP a, b leaves a < b in C, and ADDC or
/// SUBC adds it to y (ADDCMP), where a branch over ADD #1 or a 0/1 value
/// would take more.
static SDValue combineAddCompare(SDNode *N, SelectionDAG &DAG) {
  bool Sub = N->getOpcode() == ISD::SUB;
  for (unsigned I = Sub ? 1 : 0; I != 2; ++I) {
    SDValue X = N->getOperand(I), Y = N->getOperand(1 - I);
    if ((X.getOpcode() != ISD::ZERO_EXTEND &&
         X.getOpcode() != ISD::SIGN_EXTEND) ||
        !X.hasOneUse())
      continue;
    SDValue C = X.getOperand(0);
    if (C.getOpcode() != ISD::SETCC || C.getValueType() != MVT::i1 ||
        !C.hasOneUse() || C.getOperand(0).getValueType() != MVT::i16)
      continue;
    SDValue A = C.getOperand(0), B = C.getOperand(1);
    ISD::CondCode CC = cast<CondCodeSDNode>(C.getOperand(2))->get();
    if (isa<ConstantSDNode>(A)) {
      if (isa<ConstantSDNode>(B))
        continue;
      std::swap(A, B);
      CC = ISD::getSetCCSwappedOperands(CC);
    }
    SDLoc DL(N);
    // The compare as Inv ^ (A <u B).
    bool Inv;
    switch (CC) {
    case ISD::SETULT:
      Inv = false;
      break;
    case ISD::SETUGE:
      Inv = true;
      break;
    case ISD::SETUGT:
    case ISD::SETULE:
      Inv = CC == ISD::SETUGT;
      if (auto *K = dyn_cast<ConstantSDNode>(B)) {
        // a > k: !(a < k + 1); a <= k: a < k + 1.
        if (K->getZExtValue() == 0xFFFF)
          continue;
        B = DAG.getConstant(K->getZExtValue() + 1, DL, MVT::i16);
      } else {
        std::swap(A, B);
        Inv = !Inv;
      }
      break;
    default:
      continue;
    }
    // A sign-extended compare (0 or -1) the other way round.
    bool Minus = Sub != (X.getOpcode() == ISD::SIGN_EXTEND);
    return DAG.getNode(
        C166ISD::ADDCMP, DL, MVT::i16, Y, A, B,
        DAG.getTargetConstant((Inv ? 1 : 0) | (Minus ? 2 : 0), DL, MVT::i16));
  }
  return SDValue();
}

/// The value a 32-bit smin/smax clamp to [Lo, Hi] works on (either order of
/// the two), or none.
static SDValue clampedValue(SDValue In, int64_t Lo, int64_t Hi) {
  auto Const = [](SDValue V, int64_t C) {
    auto *K = dyn_cast<ConstantSDNode>(V);
    return K && K->getSExtValue() == C;
  };
  unsigned Outer = In.getOpcode();
  if (Outer != ISD::SMIN && Outer != ISD::SMAX)
    return SDValue();
  unsigned Inner = Outer == ISD::SMIN ? ISD::SMAX : ISD::SMIN;
  SDValue Mid = In.getOperand(0);
  if (Mid.getOpcode() != Inner || !Mid.hasOneUse() ||
      !Const(In.getOperand(1), Outer == ISD::SMIN ? Hi : Lo) ||
      !Const(Mid.getOperand(1), Inner == ISD::SMIN ? Hi : Lo))
    return SDValue();
  return Mid.getOperand(0);
}

/// trunc (clamp x to the 16-bit signed or unsigned range): x's low word when
/// the high word is its extension (sign, or zero), else the limit on the side
/// of the high word's sign (7FFFH ^ hi >> 15, ~(hi >> 15)): a compare and a
/// select on 16-bit halves instead of 32-bit compares.
static SDValue combineTruncSat(SDNode *N, SelectionDAG &DAG) {
  SDValue In = N->getOperand(0);
  if (N->getValueType(0) != MVT::i16 || In.getValueType() != MVT::i32 ||
      !In.hasOneUse())
    return SDValue();
  bool Signed = true;
  SDValue X = clampedValue(In, -32768, 32767);
  if (!X) {
    X = clampedValue(In, 0, 65535);
    Signed = false;
  }
  if (!X)
    return SDValue();
  SDLoc DL(N);
  SDValue Lo = DAG.getNode(ISD::TRUNCATE, DL, MVT::i16, X);
  SDValue Hi = DAG.getNode(
      ISD::TRUNCATE, DL, MVT::i16,
      DAG.getNode(ISD::SRL, DL, MVT::i32, X, DAG.getConstant(16, DL, MVT::i32)));
  SDValue K15 = DAG.getConstant(15, DL, MVT::i16);
  SDValue HiSign = DAG.getNode(ISD::SRA, DL, MVT::i16, Hi, K15);
  SDValue Ext = Signed ? DAG.getNode(ISD::SRA, DL, MVT::i16, Lo, K15)
                       : DAG.getConstant(0, DL, MVT::i16);
  SDValue Limit =
      DAG.getNode(ISD::XOR, DL, MVT::i16, HiSign,
                  DAG.getConstant(Signed ? 0x7FFF : 0xFFFF, DL, MVT::i16));
  return DAG.getSelectCC(DL, Hi, Ext, Lo, Limit, ISD::SETEQ);
}

SDValue C166TargetLowering::PerformDAGCombine(SDNode *N,
                                              DAGCombinerInfo &DCI) const {
  SelectionDAG &DAG = DCI.DAG;
  unsigned Opc = N->getOpcode();
  if (Opc == ISD::TRUNCATE)
    return combineTruncSat(N, DAG);
  // (lo >> 8) | (hi << 8), bits 8-23 of hi:lo: MID8, whose byte moves
  // take bytes 1 and 2 (from MDL/MDH too, C166MDOperands).
  if (N->getValueType(0) == MVT::i16 &&
      (Opc == ISD::OR || Opc == ISD::FSHR || Opc == ISD::FSHL)) {
    SDValue Lo, Hi;
    if (Opc == ISD::OR) {
      for (int I = 0; I < 2; ++I) {
        SDValue A = N->getOperand(I), B = N->getOperand(1 - I);
        auto *CA = A.getOpcode() == ISD::SRL
                       ? dyn_cast<ConstantSDNode>(A.getOperand(1))
                       : nullptr;
        auto *CB = B.getOpcode() == ISD::SHL
                       ? dyn_cast<ConstantSDNode>(B.getOperand(1))
                       : nullptr;
        if (CA && CB && CA->getZExtValue() == 8 && CB->getZExtValue() == 8 &&
            A.hasOneUse() && B.hasOneUse()) {
          Lo = A.getOperand(0);
          Hi = B.getOperand(0);
          break;
        }
      }
      // (lo >> 15) | (hi << 1), (lo >> 1) | (hi << 15): FUN15, FUN1.
      if (!Lo)
        for (int I = 0; I < 2; ++I) {
          SDValue A = N->getOperand(I), B = N->getOperand(1 - I);
          auto *CA = A.getOpcode() == ISD::SRL
                         ? dyn_cast<ConstantSDNode>(A.getOperand(1))
                         : nullptr;
          auto *CB = B.getOpcode() == ISD::SHL
                         ? dyn_cast<ConstantSDNode>(B.getOperand(1))
                         : nullptr;
          if (!CA || !CB || CA->getZExtValue() + CB->getZExtValue() != 16 ||
              A.getOperand(0) == B.getOperand(0) || !A.hasOneUse() ||
              !B.hasOneUse())
            continue;
          unsigned Fun = CA->getZExtValue() == 15   ? C166ISD::FUN15
                         : CA->getZExtValue() == 1 ? C166ISD::FUN1
                                                   : 0;
          if (Fun)
            return DAG.getNode(Fun, SDLoc(N), MVT::i16, B.getOperand(0),
                               A.getOperand(0));
        }
    } else if (auto *C = dyn_cast<ConstantSDNode>(N->getOperand(2))) {
      // fshr(hi, lo, 8) = fshl(hi, lo, 8) = bits 8-23 of hi:lo.
      unsigned K = C->getZExtValue() & 15;
      if (K == 8) {
        Hi = N->getOperand(0);
        Lo = N->getOperand(1);
      } else if ((K == 1 || K == 15) &&
                 N->getOperand(0) != N->getOperand(1)) {
        // fshr(hi, lo, 15) = fshl(hi, lo, 1) = (hi << 1) | (lo >> 15).
        bool Fifteen = (Opc == ISD::FSHR) == (K == 15);
        return DAG.getNode(Fifteen ? C166ISD::FUN15 : C166ISD::FUN1, SDLoc(N),
                           MVT::i16, N->getOperand(0), N->getOperand(1));
      }
    }
    // Not a rotate (bswap), where the shifts are as short.
    if (Lo && Hi && Lo != Hi) {
      SDLoc DL(N);
      return DAG.getNode(C166ISD::MID8, DL,
                         DAG.getVTList(MVT::i16, MVT::i16), Lo, Hi);
    }
    return SDValue();
  }
  // x / y and x % y both there: one DIVREM node, whose quotient and
  // remainder DIV/DIVU leave in MDL and MDH. (The generic combine leaves
  // them apart, as each is legal on its own.)
  if ((Opc == ISD::UDIV || Opc == ISD::UREM || Opc == ISD::SDIV ||
       Opc == ISD::SREM) &&
      N->getValueType(0) == MVT::i16) {
    bool Signed = Opc == ISD::SDIV || Opc == ISD::SREM;
    bool IsDiv = Opc == ISD::UDIV || Opc == ISD::SDIV;
    unsigned Other = Signed ? (IsDiv ? ISD::SREM : ISD::SDIV)
                            : (IsDiv ? ISD::UREM : ISD::UDIV);
    SDValue A = N->getOperand(0), B = N->getOperand(1);
    for (SDNode *U : A->users()) {
      if (U == N || U->getOpcode() != Other || U->use_empty() ||
          U->getOperand(0) != A || U->getOperand(1) != B)
        continue;
      SDLoc DL(N);
      SDValue DR = DAG.getNode(Signed ? ISD::SDIVREM : ISD::UDIVREM, DL,
                               DAG.getVTList(MVT::i16, MVT::i16), A, B);
      DCI.CombineTo(U, DR.getValue(IsDiv ? 1 : 0));
      return DR.getValue(IsDiv ? 0 : 1);
    }
    return SDValue();
  }
  // A product divided: MUL/MULU leaves it in MDH:MDL, where DIVL/DIVLU
  // takes it (MULDIVL), when nothing else uses it.
  if (Opc == C166ISD::DIVL) {
    SDValue Lo = N->getOperand(0), Hi = N->getOperand(1);
    if (Lo.getNode() == Hi.getNode() && Lo.getResNo() == 0 &&
        Hi.getResNo() == 1 &&
        (Lo.getOpcode() == ISD::UMUL_LOHI ||
         Lo.getOpcode() == ISD::SMUL_LOHI) &&
        Lo.hasOneUse() && Hi.hasOneUse()) {
      SDLoc DL(N);
      unsigned K = N->getConstantOperandVal(3) |
                   (Lo.getOpcode() == ISD::SMUL_LOHI ? 2 : 0);
      return DAG.getNode(C166ISD::MULDIVL, DL, N->getVTList(),
                         Lo.getOperand(0), Lo.getOperand(1), N->getOperand(2),
                         DAG.getTargetConstant(K, DL, MVT::i16));
    }
    return SDValue();
  }
  // y +/- the high word of hi:lo + 8000H, where nothing uses its low word:
  // that is hi plus bit 15 of lo, which ADD lo, lo puts into the carry for
  // ADDC (SUBC) y, hi.
  auto MulOf = [](SDValue Lo, SDValue Hi) {
    return Lo.getNode() == Hi.getNode() && Lo.getResNo() == 0 &&
           Hi.getResNo() == 1 &&
           (Lo.getOpcode() == ISD::UMUL_LOHI ||
            Lo.getOpcode() == ISD::SMUL_LOHI) &&
           Lo.hasOneUse() && Hi.hasOneUse();
  };
  auto IsRound = [](SDNode *A) {
    auto *BLo = dyn_cast<ConstantSDNode>(A->getOperand(2));
    auto *BHi = dyn_cast<ConstantSDNode>(A->getOperand(3));
    return BLo && BHi && (BLo->getZExtValue() & 0xFFFF) == 0x8000 &&
           BHi->isZero() && !A->hasAnyUseOfValue(0);
  };
  // The rounded high word alone: MULRND with y = 0.
  if (Opc == C166ISD::ADD32 && IsRound(N) &&
      MulOf(N->getOperand(0), N->getOperand(1))) {
    SDLoc DL(N);
    SDValue M = N->getOperand(0);
    SDValue R = DAG.getNode(
        C166ISD::MULRND, DL, MVT::i16, DAG.getConstant(0, DL, MVT::i16),
        M.getOperand(0), M.getOperand(1),
        DAG.getTargetConstant(M.getOpcode() == ISD::SMUL_LOHI ? 2 : 0, DL,
                              MVT::i16));
    return DCI.CombineTo(N, DAG.getUNDEF(MVT::i16), R);
  }
  if ((Opc == ISD::ADD || Opc == ISD::SUB) && N->getValueType(0) == MVT::i16) {
    if (SDValue R = combineAddCompare(N, DAG))
      return R;
    for (unsigned I = 0; I != 2; ++I) {
      if (Opc == ISD::SUB && I == 0)
        continue;
      SDValue Y = N->getOperand(1 - I), X = N->getOperand(I);
      // y +/- MULRND(0, a, b): MULRND(y, a, b).
      if (X.getOpcode() == C166ISD::MULRND && X.hasOneUse() &&
          isNullConstant(X.getOperand(0)) &&
          !(X.getConstantOperandVal(3) & 1))
        return DAG.getNode(
            C166ISD::MULRND, SDLoc(N), MVT::i16, Y, X.getOperand(1),
            X.getOperand(2),
            DAG.getTargetConstant(X.getConstantOperandVal(3) |
                                      (Opc == ISD::SUB ? 1 : 0),
                                  SDLoc(N), MVT::i16));
      if (X.getOpcode() != C166ISD::ADD32 || X.getResNo() != 1 ||
          !X.hasOneUse())
        continue;
      if (!IsRound(X.getNode()))
        continue;
      SDLoc DL(N);
      // Straight from MDH:MDL where the product is used for this alone.
      SDValue Lo = X.getOperand(0), Hi = X.getOperand(1);
      if (MulOf(Lo, Hi)) {
        unsigned K = (Opc == ISD::SUB ? 1 : 0) |
                     (Lo.getOpcode() == ISD::SMUL_LOHI ? 2 : 0);
        return DAG.getNode(C166ISD::MULRND, DL, MVT::i16, Y, Lo.getOperand(0),
                           Lo.getOperand(1),
                           DAG.getTargetConstant(K, DL, MVT::i16));
      }
      return DAG.getNode(Opc == ISD::ADD ? C166ISD::ADDRND : C166ISD::SUBRND,
                         DL, DAG.getVTList(MVT::i16, MVT::i16), Y,
                         X.getOperand(0), X.getOperand(1));
    }
    return SDValue();
  }
  // A word compare (unsigned or equality) of x & 0FFH, which only it uses
  // now (the select of it as a byte stored no longer needs the AND: see
  // SimplifyDemandedBitsForTargetNode), with a byte constant: a CMPB of x's
  // low byte, the same compare of zero-extended bytes.
  if (Opc == C166ISD::BRCC || Opc == C166ISD::SELECT_CC) {
    unsigned First = Opc == C166ISD::BRCC ? 1 : 2;
    unsigned Cond = N->getConstantOperandVal(First + 2);
    SDValue L = N->getOperand(First), R = N->getOperand(First + 1);
    // (Not a byte read: MOVBZ Rw, x sets the flags a test needs, and
    // memory compares have their own forms.)
    auto ZextByte = [](SDValue V) {
      return V.getOpcode() == ISD::AND && isa<ConstantSDNode>(V.getOperand(1)) &&
             V.getConstantOperandVal(1) == 0xFF && V.hasOneUse() &&
             !isa<LoadSDNode>(V.getOperand(0));
    };
    auto *K = dyn_cast<ConstantSDNode>(R);
    // A test for 0 takes the flags of what made the value.
    if (K && K->isZero() && (Cond == C166CC::EQ || Cond == C166CC::NE))
      K = nullptr;
    if ((Cond == C166CC::EQ || Cond == C166CC::NE || Cond == C166CC::ULT ||
         Cond == C166CC::UGE || Cond == C166CC::UGT || Cond == C166CC::ULE) &&
        ZextByte(L) && ((K && K->getZExtValue() < 256) || ZextByte(R))) {
      SmallVector<SDValue, 5> Ops(N->ops());
      unsigned NewOpc =
          Opc == C166ISD::BRCC ? C166ISD::BRCCB : C166ISD::SELECT_CCB;
      return DAG.getNode(NewOpc, SDLoc(N), N->getVTList(), Ops);
    }
  }
  // A compare of bytes (CMPB) uses the low bytes of its operands alone:
  // their extensions can go.
  if (Opc == C166ISD::BRCCB || Opc == C166ISD::SELECT_CCB) {
    unsigned First = Opc == C166ISD::BRCCB ? 1 : 2;
    SmallVector<SDValue, 5> Ops(N->ops());
    bool Changed = false;
    for (unsigned I = First; I != First + 2; ++I) {
      SDValue V = Ops[I];
      if ((V.getOpcode() == ISD::AND && isa<ConstantSDNode>(V.getOperand(1)) &&
           (V.getConstantOperandVal(1) & 0xFF) == 0xFF) ||
          (V.getOpcode() == ISD::SIGN_EXTEND_INREG &&
           cast<VTSDNode>(V.getOperand(1))->getVT() == MVT::i8)) {
        Ops[I] = V.getOperand(0);
        Changed = true;
      } else if (isByteLoad(V) &&
                 cast<LoadSDNode>(V)->getExtensionType() != ISD::EXTLOAD) {
        // A byte read through a pointer: MOVB alone.
        auto *L = cast<LoadSDNode>(V);
        SDValue New = DAG.getExtLoad(ISD::EXTLOAD, SDLoc(V), MVT::i16,
                                     L->getChain(), L->getBasePtr(), MVT::i8,
                                     L->getMemOperand());
        DAG.ReplaceAllUsesOfValueWith(V.getValue(1), New.getValue(1));
        Ops[I] = New;
        Changed = true;
      }
    }
    if (Changed)
      return SDValue(DAG.UpdateNodeOperands(N, Ops), 0);
    return SDValue();
  }
  if (Opc != C166ISD::FARLD && Opc != C166ISD::FARST)
    return SDValue();
  // A byte compared as a byte (CMPB) needs no extension there: the load
  // becomes mode 3, and an explicit extension is left for its other users
  // (where Machine Sinking can move it out of a loop).
  if (Opc == C166ISD::FARLD) {
    uint64_t Mode = N->getConstantOperandVal(3);
    if (((Mode & 6) == 2 || (Mode & 6) == 4) &&
        any_of(N->uses(), [&](SDUse &U) {
          if (U.getResNo() != 0)
            return false;
          unsigned UO = U.getUser()->getOpcode();
          // (Or stored as a byte: the store needs no extension either.)
          if (auto *St = dyn_cast<StoreSDNode>(U.getUser()))
            return U.getOperandNo() == 1 && St->getMemoryVT() == MVT::i8;
          return (UO == C166ISD::BRCCB && U.getOperandNo() >= 1 &&
                  U.getOperandNo() <= 2) ||
                 (UO == C166ISD::SELECT_CCB && U.getOperandNo() >= 2 &&
                  U.getOperandNo() <= 3);
        })) {
      SDLoc DL(N);
      auto *M = cast<MemSDNode>(N);
      SmallVector<SDValue, 4> Ops(N->ops());
      Ops[3] = DAG.getConstant((Mode & 1) | 6, DL, MVT::i16);
      SDValue New = DAG.getMemIntrinsicNode(Opc, DL, N->getVTList(), Ops,
                                            M->getMemoryVT(),
                                            M->getMemOperand());
      SDValue Ext =
          (Mode & 6) == 2
              ? DAG.getNode(ISD::AND, DL, MVT::i16, New,
                            DAG.getConstant(0xFF, DL, MVT::i16))
              : DAG.getNode(ISD::SIGN_EXTEND_INREG, DL, MVT::i16, New,
                            DAG.getValueType(MVT::i8));
      return DCI.CombineTo(N, Ext, New.getValue(1));
    }
  }
  unsigned First = Opc == C166ISD::FARLD ? 1 : 2;
  SDValue Off = N->getOperand(First), Seg = N->getOperand(First + 1);
  uint64_t Mode = N->getConstantOperandVal(First + 2);
  if ((Mode & 1) || Seg.getOpcode() != ISD::SRL ||
      !isa<ConstantSDNode>(Seg.getOperand(1)) ||
      Seg.getConstantOperandVal(1) != 2 || Off.getOpcode() != ISD::OR)
    return SDValue();
  SDValue Pag = Seg.getOperand(0), PofV;
  for (unsigned I = 0; I != 2; ++I) {
    SDValue Hi = Off.getOperand(I), Lo = Off.getOperand(1 - I);
    if (Hi.getOpcode() != ISD::SHL || Hi.getOperand(0) != Pag ||
        !isa<ConstantSDNode>(Hi.getOperand(1)) ||
        Hi.getConstantOperandVal(1) != 14)
      continue;
    if (Lo.getOpcode() == ISD::AND && isa<ConstantSDNode>(Lo.getOperand(1)) &&
        Lo.getConstantOperandVal(1) == 0x3FFF)
      PofV = Lo.getOperand(0);
    else if (DAG.computeKnownBits(Lo).countMinLeadingZeros() >= 2)
      PofV = Lo;
    if (PofV)
      break;
  }
  if (!PofV)
    return SDValue();
  // The page from a linear address L:H itself (P = L:H >> 14, the page
  // offset L & 3FFFH): the address is L:H again, EXTS H, [L] without the
  // page made (EXTS takes bits 16-23 of the address from H's low byte).
  // _mkfp((unsigned)lin & 0x3FFF, (unsigned)(lin >> 14)) in a loop over
  // lin: ADD lo, #1 / ADDC hi, #0 / EXTS hi, #1 / MOVB RL1, [lo].
  {
    SDValue L, H;
    if (Pag.getOpcode() == ISD::OR) {
      for (unsigned I = 0; I != 2 && !L; ++I) {
        SDValue A = Pag.getOperand(I), B = Pag.getOperand(1 - I);
        if (A.getOpcode() == ISD::SRL && B.getOpcode() == ISD::SHL &&
            isa<ConstantSDNode>(A.getOperand(1)) &&
            isa<ConstantSDNode>(B.getOperand(1)) &&
            A.getConstantOperandVal(1) == 14 && B.getConstantOperandVal(1) == 2) {
          L = A.getOperand(0);
          H = B.getOperand(0);
        }
      }
    } else if ((Pag.getOpcode() == ISD::FSHR &&
                isa<ConstantSDNode>(Pag.getOperand(2)) &&
                Pag.getConstantOperandVal(2) == 14) ||
               (Pag.getOpcode() == ISD::FSHL &&
                isa<ConstantSDNode>(Pag.getOperand(2)) &&
                Pag.getConstantOperandVal(2) == 2)) {
      H = Pag.getOperand(0);
      L = Pag.getOperand(1);
    }
    if (L && L == PofV) {
      auto *M = cast<MemSDNode>(N);
      SmallVector<SDValue, 5> Ops(N->ops());
      Ops[First] = L;
      Ops[First + 1] = H;
      SDValue New = DAG.getMemIntrinsicNode(Opc, SDLoc(N), N->getVTList(), Ops,
                                            M->getMemoryVT(),
                                            M->getMemOperand());
      if (Opc == C166ISD::FARST)
        return New;
      return DCI.CombineTo(N, New, New.getValue(1));
    }
  }
  // Only where nothing else needs the segment offset: it would be made
  // anyway, and P and O kept as well.
  if (!all_of(Off->users(), [](SDNode *U) {
        return U->getOpcode() == C166ISD::FARLD ||
               U->getOpcode() == C166ISD::FARST;
      }))
    return SDValue();
  auto *M = cast<MemSDNode>(N);
  SmallVector<SDValue, 5> Ops(N->ops());
  Ops[First] = PofV;
  Ops[First + 1] = Pag;
  Ops[First + 2] = DAG.getConstant(Mode | 1, SDLoc(N), MVT::i16);
  SDValue New = DAG.getMemIntrinsicNode(Opc, SDLoc(N), N->getVTList(), Ops,
                                        M->getMemoryVT(), M->getMemOperand());
  if (Opc == C166ISD::FARST)
    return New;
  return DCI.CombineTo(N, New, New.getValue(1));
}

/// The overflow results of SADDO/SSUBO are 0 or 1; a byte read through a
/// _far/_huge pointer is zero-extended (mode 2).
unsigned C166TargetLowering::ComputeNumSignBitsForTargetNode(
    SDValue Op, const APInt &DemandedElts, const SelectionDAG &DAG,
    unsigned Depth) const {
  unsigned Opc = Op.getOpcode();
  if ((Opc == C166ISD::FARLD || Opc == C166ISD::FARLDA) &&
      Op.getResNo() == 0 &&
      (Op.getConstantOperandVal(Op.getNumOperands() - 1) & 6) == 4)
    return 9;
  return 1;
}

void C166TargetLowering::computeKnownBitsForTargetNode(
    const SDValue Op, KnownBits &Known, const APInt &DemandedElts,
    const SelectionDAG &DAG, unsigned Depth) const {
  Known.resetAll();
  switch (Op.getOpcode()) {
  case C166ISD::SADDO:
  case C166ISD::SSUBO:
    if (Op.getResNo() == 1)
      Known.Zero.setBitsFrom(1);
    break;
  case C166ISD::SADDO32:
  case C166ISD::SSUBO32:
    if (Op.getResNo() == 2)
      Known.Zero.setBitsFrom(1);
    break;
  case C166ISD::FARLD:
  case C166ISD::FARLDA:
    if (Op.getResNo() == 0 &&
        (Op.getConstantOperandVal(Op.getNumOperands() - 1) & 6) == 2)
      Known.Zero.setBitsFrom(8);
    break;
  // What both values selected have in common.
  case C166ISD::SELECT_CC:
  case C166ISD::SELECT_CCB:
    Known = DAG.computeKnownBits(Op.getOperand(0), Depth + 1)
                .intersectWith(DAG.computeKnownBits(Op.getOperand(1), Depth + 1));
    break;
  default:
    break;
  }
}

/// A select whose result only some bits of are used (a byte stored: *p =
/// min(*p + c, 80H)) needs only those of the values it selects: an x & 0FFH
/// there goes, and a compare of it with a byte can be a CMPB.
bool C166TargetLowering::SimplifyDemandedBitsForTargetNode(
    SDValue Op, const APInt &DemandedBits, const APInt &DemandedElts,
    KnownBits &Known, TargetLoweringOpt &TLO, unsigned Depth) const {
  if (Op.getOpcode() == C166ISD::SELECT_CC ||
      Op.getOpcode() == C166ISD::SELECT_CCB) {
    // x & m selected where only bits of m are used: x itself (the AND may
    // have other users, so not by simplifying it).
    SmallVector<SDValue, 5> Ops(Op->ops());
    bool Stripped = false;
    for (unsigned I = 0; I != 2; ++I) {
      SDValue V = Ops[I];
      if (V.getOpcode() == ISD::AND && isa<ConstantSDNode>(V.getOperand(1)) &&
          (DemandedBits & ~V.getConstantOperandAPInt(1)).isZero()) {
        Ops[I] = V.getOperand(0);
        Stripped = true;
      }
    }
    if (Stripped)
      return TLO.CombineTo(Op, TLO.DAG.getNode(Op.getOpcode(), SDLoc(Op),
                                               Op.getValueType(), Ops));
    KnownBits K0, K1;
    if (SimplifyDemandedBits(Op.getOperand(0), DemandedBits, DemandedElts, K0,
                             TLO, Depth + 1) ||
        SimplifyDemandedBits(Op.getOperand(1), DemandedBits, DemandedElts, K1,
                             TLO, Depth + 1))
      return true;
    Known = K0.intersectWith(K1);
    return false;
  }
  return TargetLowering::SimplifyDemandedBitsForTargetNode(
      Op, DemandedBits, DemandedElts, Known, TLO, Depth);
}

void C166TargetLowering::ReplaceNodeResults(SDNode *N,
                                            SmallVectorImpl<SDValue> &Results,
                                            SelectionDAG &DAG) const {
  switch (N->getOpcode()) {
  case ISD::LOAD: {
    auto *LD = cast<LoadSDNode>(N);
    if (LD->getBasePtr().getValueType() != MVT::i32)
      return; // the usual expansion into word loads
    SDValue Chain;
    Results.push_back(lowerFarLoad(LD, DAG, Chain));
    Results.push_back(Chain);
    return;
  }
  case ISD::ADDRSPACECAST:
    Results.push_back(lowerAddrSpaceCast(SDValue(N, 0), DAG));
    return;
  case ISD::GlobalAddress: {
    // A far function's or _huge variable's address: segment offset and
    // segment. A _far variable's: page offset and page.
    auto *GA = cast<GlobalAddressSDNode>(N);
    bool Page = false; // _far addresses have the _huge layout too
    SDLoc DL(N);
    auto Part = [&](unsigned Flag) {
      return DAG.getNode(C166ISD::WRAPPER, DL, MVT::i16,
                         DAG.getTargetGlobalAddress(GA->getGlobal(), DL,
                                                    MVT::i16, GA->getOffset(),
                                                    Flag));
    };
    Results.push_back(DAG.getNode(
        ISD::BUILD_PAIR, DL, MVT::i32, Part(Page ? C166::MO_POF : C166::MO_SOF),
        Part(Page ? C166::MO_PAG : C166::MO_SEG)));
    return;
  }
  case ISD::SADDO:
  case ISD::SSUBO: {
    SDLoc DL(N);
    auto [ALo, AHi] = DAG.SplitScalar(N->getOperand(0), DL, MVT::i16, MVT::i16);
    auto [BLo, BHi] = DAG.SplitScalar(N->getOperand(1), DL, MVT::i16, MVT::i16);
    SDValue R = DAG.getNode(N->getOpcode() == ISD::SADDO ? C166ISD::SADDO32
                                                         : C166ISD::SSUBO32,
                            DL, DAG.getVTList(MVT::i16, MVT::i16, MVT::i16),
                            ALo, AHi, BLo, BHi);
    Results.push_back(DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, R.getValue(0),
                                  R.getValue(1)));
    Results.push_back(
        DAG.getZExtOrTrunc(R.getValue(2), DL, N->getValueType(1)));
    return;
  }
  case ISD::UADDSAT:
  case ISD::USUBSAT:
  case ISD::SADDSAT:
  case ISD::SSUBSAT: {
    SDLoc DL(N);
    auto [ALo, AHi] = DAG.SplitScalar(N->getOperand(0), DL, MVT::i16, MVT::i16);
    auto [BLo, BHi] = DAG.SplitScalar(N->getOperand(1), DL, MVT::i16, MVT::i16);
    unsigned Mode = N->getOpcode() == ISD::UADDSAT   ? 0
                    : N->getOpcode() == ISD::USUBSAT ? 1
                    : N->getOpcode() == ISD::SADDSAT ? 2
                                                     : 3;
    SDValue R = DAG.getNode(C166ISD::SAT32, DL,
                            DAG.getVTList(MVT::i16, MVT::i16), ALo, AHi, BLo,
                            BHi, DAG.getTargetConstant(Mode, DL, MVT::i16));
    Results.push_back(DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, R.getValue(0),
                                  R.getValue(1)));
    return;
  }
  case ISD::ADD:
  case ISD::SUB: {
    assert(N->getValueType(0) == MVT::i32 && "expected a 32-bit operation");
    SDLoc DL(N);
    auto [ALo, AHi] = DAG.SplitScalar(N->getOperand(0), DL, MVT::i16, MVT::i16);
    auto [BLo, BHi] = DAG.SplitScalar(N->getOperand(1), DL, MVT::i16, MVT::i16);
    unsigned Opc = N->getOpcode() == ISD::ADD ? C166ISD::ADD32 : C166ISD::SUB32;
    // A constant high half (a zero-extended word) goes second, where
    // ADD32rh takes it as ADDC hi, #n.
    if (Opc == C166ISD::ADD32 && isa<ConstantSDNode>(AHi) &&
        !isa<ConstantSDNode>(BHi) && !isa<ConstantSDNode>(ALo)) {
      std::swap(ALo, BLo);
      std::swap(AHi, BHi);
    }
    SDValue R = DAG.getNode(Opc, DL, DAG.getVTList(MVT::i16, MVT::i16), ALo,
                            AHi, BLo, BHi);
    Results.push_back(DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, R.getValue(0),
                                  R.getValue(1)));
    return;
  }
  default:
    llvm_unreachable("unexpected node to replace");
  }
}

//===----------------------------------------------------------------------===//
// Custom inserters
//===----------------------------------------------------------------------===//

/// SELECT becomes a diamond:
///   ThisMBB:  BRCC a, b, cc, SinkMBB    (true value flows to the sink)
///   FalseMBB: (falls through)
///   SinkMBB:  rd = PHI [t, ThisMBB], [f, FalseMBB]
MachineBasicBlock *
C166TargetLowering::EmitInstrWithCustomInserter(MachineInstr &MI,
                                                MachineBasicBlock *MBB) const {
  unsigned Opc = MI.getOpcode();
  unsigned BrOpc;
  switch (Opc) {
  case C166::SELECTrr:  BrOpc = C166::BRCCrr;  break;
  case C166::SELECTri:  BrOpc = C166::BRCCri;  break;
  case C166::SELECTra:  BrOpc = C166::BRCCra;  break;
  case C166::SELECTBrr: BrOpc = C166::BRCCBrr; break;
  case C166::SELECTBri: BrOpc = C166::BRCCBri; break;
  case C166::SELECTBra: BrOpc = C166::BRCCBra; break;
  case C166::SELECTjb:  BrOpc = C166::JBr;     break;
  case C166::SELECTjnb: BrOpc = C166::JNBr;    break;
  default:
    llvm_unreachable("unexpected instruction with a custom inserter");
  }
  const TargetInstrInfo &TII = *Subtarget.getInstrInfo();
  DebugLoc DL = MI.getDebugLoc();
  const BasicBlock *LLVMBB = MBB->getBasicBlock();
  MachineFunction *MF = MBB->getParent();
  MachineFunction::iterator It = ++MBB->getIterator();

  // Selects on the same condition straight after this one share its
  // branch: one diamond with a PHI each, one compare.
  // What comes between (their constants) moves above the first.
  SmallVector<MachineInstr *, 4> Group{&MI}, Between, Hoist;
  // Debug values between the selects go after their PHIs: with or without
  // them, the same selects share a branch.
  SmallVector<MachineInstr *, 4> Debug, DebugAfter;
  unsigned NOps = MI.getNumExplicitOperands();
  auto UsesGroup = [&](const MachineInstr &I) {
    for (const MachineOperand &O : I.uses())
      if (O.isReg())
        for (MachineInstr *G : Group)
          if (O.getReg() == G->getOperand(0).getReg())
            return true;
    return false;
  };
  // A select on the opposite condition (the same compare) joins with its
  // values the other way round.
  SmallPtrSet<MachineInstr *, 4> Swapped;
  bool HasCC = Opc != C166::SELECTjb && Opc != C166::SELECTjnb;
  auto Inverse = [&](MachineInstr &Nx) {
    if (!HasCC)
      return false;
    for (unsigned I = 3; I + 1 < NOps; ++I)
      if (!Nx.getOperand(I).isIdenticalTo(MI.getOperand(I)))
        return false;
    return Nx.getOperand(NOps - 1).getImm() ==
           C166CC::reverse(MI.getOperand(NOps - 1).getImm());
  };
  for (auto Next = std::next(MI.getIterator()); Next != MBB->end(); ++Next) {
    if (Next->isDebugInstr()) {
      Debug.push_back(&*Next);
      continue;
    }
    if (Next->getOpcode() != Opc) {
      if (Next->mayLoadOrStore() || Next->hasUnmodeledSideEffects() ||
          Next->isCall() || Next->isTerminator() || Next->isPHI() ||
          Next->usesCustomInsertionHook() ||
          Next->readsRegister(C166::PSW, nullptr) || UsesGroup(*Next) ||
          Next->getNumExplicitDefs() != 1 ||
          !Next->getOperand(0).getReg().isVirtual())
        break;
      Between.push_back(&*Next);
      continue;
    }
    bool Same = true;
    for (unsigned I = 3; I != NOps && Same; ++I)
      Same = Next->getOperand(I).isIdenticalTo(MI.getOperand(I));
    bool Inv = !Same && Inverse(*Next);
    if ((!Same && !Inv) || UsesGroup(*Next))
      break;
    if (Inv)
      Swapped.insert(&*Next);
    Group.push_back(&*Next);
    Hoist.append(Between);
    Between.clear();
    DebugAfter.append(Debug);
    Debug.clear();
  }
  for (MachineInstr *H : Hoist)
    MBB->splice(MI.getIterator(), MBB, H->getIterator());

  MachineBasicBlock *FalseMBB = MF->CreateMachineBasicBlock(LLVMBB);
  MachineBasicBlock *SinkMBB = MF->CreateMachineBasicBlock(LLVMBB);
  MF->insert(It, FalseMBB);
  MF->insert(It, SinkMBB);

  SinkMBB->splice(SinkMBB->begin(), MBB,
                  std::next(MachineBasicBlock::iterator(Group.back())),
                  MBB->end());
  SinkMBB->transferSuccessorsAndUpdatePHIs(MBB);
  MBB->addSuccessor(FalseMBB);
  MBB->addSuccessor(SinkMBB);
  FalseMBB->addSuccessor(SinkMBB);

  // A lone select of a value and a constant: the constant in FalseMBB
  // (the condition reversed if it is the true one), where its MOV goes as
  // well, so that the value can be made in the result register and the
  // constant only overwrites it there:
  //   MOV R4, MDL / JMP cc_NV, sink / MOV R4, #0FFFFH
  // rather than MOV R5, MDL / MOV R4, #0FFFFH / JMP cc_V / MOV R4, R5.
  MachineRegisterInfo &MRI = MF->getRegInfo();
  auto SingleConst = [&](Register R) -> MachineInstr * {
    if (!R.isVirtual() || !MRI.hasOneNonDBGUse(R))
      return nullptr;
    MachineInstr *D = MRI.getVRegDef(R);
    return D && D->getOpcode() == C166::MOVri && D->getParent() == MBB ? D
                                                                      : nullptr;
  };
  MachineInstr *MoveConst = nullptr;
  if (Group.size() == 1) {
    MachineInstr *KT = SingleConst(MI.getOperand(1).getReg());
    MachineInstr *KF = SingleConst(MI.getOperand(2).getReg());
    bool CanReverse = HasCC || Opc == C166::SELECTjb || Opc == C166::SELECTjnb;
    if (KT && !KF && CanReverse) {
      if (HasCC)
        MI.getOperand(NOps - 1).setImm(
            C166CC::reverse(MI.getOperand(NOps - 1).getImm()));
      else
        BrOpc = BrOpc == C166::JBr ? C166::JNBr : C166::JBr;
      Swapped.insert(&MI);
      MoveConst = KT;
    } else if (KF && !KT) {
      MoveConst = KF;
    }
  }
  if (MoveConst)
    FalseMBB->splice(FalseMBB->end(), MBB, MoveConst->getIterator());

  MachineInstrBuilder Br = BuildMI(MBB, DL, TII.get(BrOpc));
  for (unsigned I = 3; I != NOps; ++I)
    Br.add(MI.getOperand(I));
  Br.addMBB(SinkMBB);
  Br.cloneMemRefs(MI);

  auto PhiAt = SinkMBB->begin();
  for (MachineInstr *G : Group) {
    bool Sw = Swapped.count(G);
    BuildMI(*SinkMBB, PhiAt, G->getDebugLoc(), TII.get(C166::PHI),
            G->getOperand(0).getReg())
        .addReg(G->getOperand(Sw ? 2 : 1).getReg())
        .addMBB(MBB)
        .addReg(G->getOperand(Sw ? 1 : 2).getReg())
        .addMBB(FalseMBB);
  }
  for (MachineInstr *D : DebugAfter)
    SinkMBB->splice(PhiAt, MBB, D->getIterator());
  for (MachineInstr *G : Group)
    G->eraseFromParent();
  return SinkMBB;
}
