//===-- C166TargetTransformInfo.h - C166 specific TTI -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The generic cost model, with one change for loop strength reduction.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166TARGETTRANSFORMINFO_H
#define LLVM_LIB_TARGET_C166_C166TARGETTRANSFORMINFO_H

#include "C166TargetMachine.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/CodeGen/BasicTTIImpl.h"

namespace llvm {

class C166TTIImpl final : public BasicTTIImplBase<C166TTIImpl> {
  using BaseT = BasicTTIImplBase<C166TTIImpl>;
  friend BaseT;

  const C166Subtarget *ST;
  const C166TargetLowering *TLI;

  const C166Subtarget *getST() const { return ST; }
  const C166TargetLowering *getTLI() const { return TLI; }

public:
  explicit C166TTIImpl(const C166TargetMachine *TM, const Function &F)
      : BaseT(TM, F.getDataLayout()), ST(TM->getSubtargetImpl(F)),
        TLI(ST->getTargetLowering()) {}

  /// Keep a loop as it is where LSR's own cost model finds its solution
  /// worse: with 16 registers and no scaled addressing, a second induction
  /// variable for a value used after the loop costs an add per step.
  bool shouldDropLSRSolutionIfLessProfitable() const override { return true; }

  /// DIVU/DIV leave quotient and remainder in MDL and MDH, and DIVLU/DIVL
  /// (C166DivL: _divu32, _modu32) a 32-bit dividend's: a / and % of the
  /// same operands are one division, not a division and x - q * y.
  bool hasDivRemOp(Type *DataType, bool IsSigned) const override {
    return DataType->isIntegerTy(16) || DataType->isIntegerTy(32);
  }
};

} // namespace llvm

#endif
