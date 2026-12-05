//===-- C166ISelLowering.h - C166 DAG lowering interface -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166ISELLOWERING_H
#define LLVM_LIB_TARGET_C166_C166ISELLOWERING_H

#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/CodeGen/TargetLowering.h"

namespace llvm {

class C166Subtarget;

class C166TargetLowering : public TargetLowering {
public:
  /// Shift amounts are 16-bit even when default pointers are 32-bit (far
  /// data), which is what the default would go by.
  MVT getScalarShiftAmountTy(const DataLayout &, EVT) const override {
    return MVT::i16;
  }
  /// Comparisons give a word, too (the default goes by the pointer size).
  EVT getSetCCResultType(const DataLayout &, LLVMContext &,
                         EVT) const override {
    return MVT::i16;
  }

  C166TargetLowering(const TargetMachine &TM, const C166Subtarget &STI);

  SDValue LowerOperation(SDValue Op, SelectionDAG &DAG) const override;

  /// Far function pointers are 32 bits, but the program pointer type also
  /// types the symbol of an inline assembly string, which must stay a legal
  /// type. Calls and function addresses get their types elsewhere.
  MVT getProgramPointerTy(const DataLayout &DL) const override {
    return MVT::i16;
  }

  /// There is no GOT or position-independent code: a global plus a constant
  /// is always one address.
  bool isOffsetFoldingLegal(const GlobalAddressSDNode *GA) const override {
    return true;
  }

  /// A multiply by (2^n +- 1) << m: shifts and an add or subtract, shorter
  /// than MOV #c / MUL / MOV MDL and without the MDU; for a long, ADD/ADDC
  /// (SUB/SUBC) in place of MULU, MUL and the MDL/MDH reads (a word widened
  /// and times 3: 6 instructions, 12 states against 20).
  bool decomposeMulByConstant(LLVMContext &Context, EVT VT,
                              SDValue C) const override {
    auto *N = dyn_cast<ConstantSDNode>(C);
    if ((VT != MVT::i16 && VT != MVT::i32) || !N)
      return false;
    APInt M = N->getAPIntValue().abs();
    if (M.ule(2))
      return false;
    M.lshrInPlace(M.countr_zero());
    return !M.isOne() && ((M - 1).isPowerOf2() || (M + 1).isPowerOf2());
  }

  bool getPostIndexedAddressParts(SDNode *N, SDNode *Op, SDValue &Base,
                                  SDValue &Offset, ISD::MemIndexedMode &AM,
                                  SelectionDAG &DAG) const override;

  std::pair<unsigned, const TargetRegisterClass *>
  getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                               StringRef Constraint, MVT VT) const override;

  SDValue PerformDAGCombine(SDNode *N, DAGCombinerInfo &DCI) const override;
  unsigned ComputeNumSignBitsForTargetNode(SDValue Op,
                                           const APInt &DemandedElts,
                                           const SelectionDAG &DAG,
                                           unsigned Depth) const override;
  void computeKnownBitsForTargetNode(const SDValue Op, KnownBits &Known,
                                     const APInt &DemandedElts,
                                     const SelectionDAG &DAG,
                                     unsigned Depth = 0) const override;
  void ReplaceNodeResults(SDNode *N, SmallVectorImpl<SDValue> &Results,
                          SelectionDAG &DAG) const override;
  bool SimplifyDemandedBitsForTargetNode(SDValue Op, const APInt &DemandedBits,
                                         const APInt &DemandedElts,
                                         KnownBits &Known, TargetLoweringOpt &TLO,
                                         unsigned Depth = 0) const override;

  MachineBasicBlock *
  EmitInstrWithCustomInserter(MachineInstr &MI,
                              MachineBasicBlock *MBB) const override;

private:
  const C166Subtarget &Subtarget;

  SDValue lowerGlobalAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerExternalSymbol(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerBlockAddress(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerJumpTable(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerBR_CC(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerSELECT_CC(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerVASTART(SDValue Op, SelectionDAG &DAG) const;
  SDValue lowerFarLoad(LoadSDNode *LD, SelectionDAG &DAG,
                       SDValue &Chain) const;
  SDValue lowerFarStore(StoreSDNode *ST, SelectionDAG &DAG) const;
  SDValue lowerAddrSpaceCast(SDValue Op, SelectionDAG &DAG) const;

  SDValue LowerFormalArguments(SDValue Chain, CallingConv::ID CallConv,
                               bool IsVarArg,
                               const SmallVectorImpl<ISD::InputArg> &Ins,
                               const SDLoc &DL, SelectionDAG &DAG,
                               SmallVectorImpl<SDValue> &InVals) const override;

  SDValue LowerCall(TargetLowering::CallLoweringInfo &CLI,
                    SmallVectorImpl<SDValue> &InVals) const override;

  bool CanLowerReturn(CallingConv::ID CallConv, MachineFunction &MF,
                      bool IsVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      LLVMContext &Context, const Type *RetTy) const override;

  SDValue LowerReturn(SDValue Chain, CallingConv::ID CallConv, bool IsVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      const SmallVectorImpl<SDValue> &OutVals, const SDLoc &DL,
                      SelectionDAG &DAG) const override;
};

namespace C166 {
/// A near pointer as a far one (segment offset, segment): the page of the
/// DPP that maps it, and its low 14 bits.
std::pair<SDValue, SDValue> nearToFar(SDValue P, SelectionDAG &DAG,
                                      const SDLoc &DL);
} // namespace C166

} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166ISELLOWERING_H
