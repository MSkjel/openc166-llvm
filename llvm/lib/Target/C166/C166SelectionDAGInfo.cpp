//===-- C166SelectionDAGInfo.cpp - C166 SelectionDAG info -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166SelectionDAGInfo.h"
#include "C166Globals.h"
#include "C166ISelLowering.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/IR/DerivedTypes.h"

#define GET_SDNODE_DESC
#include "C166GenSDNodeInfo.inc"

using namespace llvm;

C166SelectionDAGInfo::C166SelectionDAGInfo()
    : SelectionDAGGenTargetInfo(C166GenSDNodeInfo) {}

C166SelectionDAGInfo::~C166SelectionDAGInfo() = default;

/// A call with far pointers for the near ones (16-bit values where a
/// pointer is expected), or nothing where LLVM's own call does: all the
/// pointers near with near data, all far with far data.
/// With far data that is Name(Args...), whose pointers are far. With near
/// data Name takes near pointers, so an operation on a _far or _huge pointer
/// calls HugeName instead (__hmemcpy, __hmemmove, __hmemset: _huge pointers,
/// a 32-bit size, since a loop with a long counter becomes one with a 32-bit
/// length). LLVM's own call would fail there: it cannot pass a far pointer
/// to a function that takes a near one.
static SDValue callWithFarPointers(SelectionDAG &DAG, const SDLoc &DL,
                                   SDValue Chain, const char *Name,
                                   const char *HugeName, SDValue Dst,
                                   SDValue Second, bool SecondPtr,
                                   SDValue Size) {
  bool FarData = C166::farDataModel(DAG.getDataLayout());
  bool AnyNear = Dst.getValueType() == MVT::i16 ||
                 (SecondPtr && Second.getValueType() == MVT::i16);
  bool AnyFar = Dst.getValueType() == MVT::i32 ||
                (SecondPtr && Second.getValueType() == MVT::i32);
  if (FarData ? !AnyNear : !AnyFar)
    return SDValue();
  if (!FarData)
    Name = HugeName;
  auto Far = [&](SDValue P) {
    if (P.getValueType() != MVT::i16)
      return P;
    auto [Off, Seg] = C166::nearToFar(P, DAG, DL);
    return DAG.getNode(ISD::BUILD_PAIR, DL, MVT::i32, Off, Seg);
  };
  LLVMContext &Ctx = *DAG.getContext();
  // The callee's pointers: unqualified (far) with far data, else _huge.
  Type *PtrTy = PointerType::get(Ctx, FarData ? 0 : 2);
  Type *IntTy = Type::getInt16Ty(Ctx);
  // int is 16-bit, and so is size_t but in the huge model. The __h
  // functions take a 32-bit size in every model.
  bool LongSize = C166::hugeModel(DAG.getTarget()) || !FarData;
  Type *SizeTy = LongSize ? Type::getInt32Ty(Ctx) : IntTy;
  auto Word = [&](SDValue V) { return DAG.getZExtOrTrunc(V, DL, MVT::i16); };
  auto Size_ = [&](SDValue V) {
    return DAG.getZExtOrTrunc(V, DL, LongSize ? MVT::i32 : MVT::i16);
  };
  TargetLowering::ArgListTy Args;
  Args.emplace_back(Far(Dst), PtrTy);
  Args.emplace_back(SecondPtr ? Far(Second) : Word(Second),
                    SecondPtr ? PtrTy : IntTy);
  Args.emplace_back(Size_(Size), SizeTy);
  const TargetLowering &TLI = DAG.getTargetLoweringInfo();
  TargetLowering::CallLoweringInfo CLI(DAG);
  CLI.setDebugLoc(DL).setChain(Chain).setLibCallee(
      CallingConv::C, PtrTy, DAG.getExternalSymbol(Name, MVT::i16),
      std::move(Args));
  return TLI.LowerCallTo(CLI).second;
}

SDValue C166SelectionDAGInfo::EmitTargetCodeForMemcpy(
    SelectionDAG &DAG, const SDLoc &DL, SDValue Chain, SDValue Dst,
    SDValue Src, SDValue Size, Align, Align, bool, bool AlwaysInline,
    MachinePointerInfo, MachinePointerInfo) const {
  // A copy that must be inline (a struct passed by value) is LLVM's.
  if (AlwaysInline)
    return SDValue();
  return callWithFarPointers(DAG, DL, Chain, "memcpy", "__hmemcpy", Dst, Src,
                             true, Size);
}

SDValue C166SelectionDAGInfo::EmitTargetCodeForMemmove(
    SelectionDAG &DAG, const SDLoc &DL, SDValue Chain, SDValue Dst,
    SDValue Src, SDValue Size, Align, Align, bool, MachinePointerInfo,
    MachinePointerInfo) const {
  return callWithFarPointers(DAG, DL, Chain, "memmove", "__hmemmove", Dst,
                             Src, true, Size);
}

SDValue C166SelectionDAGInfo::EmitTargetCodeForMemset(
    SelectionDAG &DAG, const SDLoc &DL, SDValue Chain, SDValue Dst,
    SDValue Value, SDValue Size, Align, bool, bool AlwaysInline,
    MachinePointerInfo) const {
  if (AlwaysInline)
    return SDValue();
  return callWithFarPointers(DAG, DL, Chain, "memset", "__hmemset", Dst,
                             Value, false, Size);
}
