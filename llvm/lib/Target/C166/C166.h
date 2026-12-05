//===-- C166.h - Top-level interface for the C166 back end -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166_H
#define LLVM_LIB_TARGET_C166_C166_H

#include "MCTargetDesc/C166MCTargetDesc.h"
#include "llvm/Target/TargetMachine.h"

namespace llvm {

class C166TargetMachine;
class FunctionPass;
class PassRegistry;

FunctionPass *createC166ISelDag(C166TargetMachine &TM,
                                CodeGenOptLevel OptLevel);
FunctionPass *createC166OverflowSelect();
FunctionPass *createC166FlagBranches();
FunctionPass *createC166FoldLoads();
FunctionPass *createC166WideShifts();
FunctionPass *createC166DivL();
FunctionPass *createC166SubBranch();
FunctionPass *createC166WideCompares();
FunctionPass *createC166MDOperands();
FunctionPass *createC166EdgeMoves();
FunctionPass *createC166FlagSources();
FunctionPass *createC166DeadExtends();
FunctionPass *createC166ReturnJumps();
FunctionPass *createC166BoolReturns();
FunctionPass *createC166DirectStores();
FunctionPass *createC166PutBitPaths();
FunctionPass *createC166ConstantsAfterCalls();
FunctionPass *createC166VolatileBits();
FunctionPass *createC166BranchConditions();
void initializeC166AsmPrinterPass(PassRegistry &);
void initializeC166DAGToDAGISelLegacyPass(PassRegistry &);

} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166_H
