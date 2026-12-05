//===-- C166AliasAnalysis.h - Near words at constant addresses -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166ALIASANALYSIS_H
#define LLVM_LIB_TARGET_C166_C166ALIASANALYSIS_H

#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/IR/Module.h"
#include "llvm/Pass.h"

namespace llvm {

class C166AAResult : public AAResultBase {
  const DataLayout &DL;

public:
  explicit C166AAResult(const DataLayout &DL) : DL(DL) {}
  C166AAResult(C166AAResult &&Arg) : AAResultBase(std::move(Arg)), DL(Arg.DL) {}

  bool invalidate(Function &, const PreservedAnalyses &,
                  FunctionAnalysisManager::Invalidator &) {
    return false;
  }

  AliasResult alias(const MemoryLocation &LocA, const MemoryLocation &LocB,
                    AAQueryInfo &AAQI, const Instruction *CtxI);
};

class C166AA : public AnalysisInfoMixin<C166AA> {
  friend AnalysisInfoMixin<C166AA>;
  static AnalysisKey Key;

public:
  using Result = C166AAResult;
  C166AAResult run(Function &F, FunctionAnalysisManager &) {
    return C166AAResult(F.getDataLayout());
  }
};

class C166AAWrapperPass : public ImmutablePass {
  std::unique_ptr<C166AAResult> Result;

public:
  static char ID;
  C166AAWrapperPass();
  C166AAResult &getResult() { return *Result; }
  bool doInitialization(Module &M) override {
    Result.reset(new C166AAResult(M.getDataLayout()));
    return false;
  }
  bool doFinalization(Module &) override {
    Result.reset();
    return false;
  }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.setPreservesAll();
  }
};

ImmutablePass *createC166AAWrapperPass();
ImmutablePass *createC166ExternalAAWrapperPass();

} // namespace llvm

#endif
