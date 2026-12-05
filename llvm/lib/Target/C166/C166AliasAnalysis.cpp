//===-- C166AliasAnalysis.cpp - Near words at constant addresses ----------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Firmware C reads and writes RAM words and SFRs at constant near addresses
// (*(unsigned *)0F890H), which BasicAA cannot tell apart: an inttoptr is no
// object of its own. So a store to 0F694H made the next read of 0F890H a
// load again, and every NVM read built its page and offset anew.
//
// A near address is a 14-bit page offset and a DPP number (its top two
// bits); whatever the DPPs hold, pages are 16 KB apart, so two accesses
// whose page offsets do not overlap never touch the same byte.
//
//===----------------------------------------------------------------------===//

#include "C166AliasAnalysis.h"
#include "llvm/Analysis/MemoryLocation.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Operator.h"

using namespace llvm;

AnalysisKey C166AA::Key;

char C166AAWrapperPass::ID = 0;
C166AAWrapperPass::C166AAWrapperPass() : ImmutablePass(ID) {}

namespace {
class C166ExternalAAWrapper : public ExternalAAWrapperPass {
public:
  static char ID;
  C166ExternalAAWrapper()
      : ExternalAAWrapperPass([](Pass &P, Function &, AAResults &AAR) {
          if (auto *W = P.getAnalysisIfAvailable<C166AAWrapperPass>())
            AAR.addAAResult(W->getResult());
        }) {}
};
char C166ExternalAAWrapper::ID = 0;
} // namespace

ImmutablePass *llvm::createC166AAWrapperPass() { return new C166AAWrapperPass(); }
ImmutablePass *llvm::createC166ExternalAAWrapperPass() {
  return new C166ExternalAAWrapper();
}

/// The near address P is constant at: an inttoptr of a constant, plus
/// constant GEP offsets.
static std::optional<uint64_t> nearAddress(const Value *P,
                                           const DataLayout &DL) {
  if (P->getType()->getPointerAddressSpace() != 0)
    return std::nullopt;
  APInt Off(DL.getIndexTypeSizeInBits(P->getType()), 0);
  P = P->stripAndAccumulateConstantOffsets(DL, Off, /*AllowNonInbounds=*/true);
  auto *CE = dyn_cast<ConstantExpr>(P);
  if (!CE || CE->getOpcode() != Instruction::IntToPtr)
    return std::nullopt;
  auto *CI = dyn_cast<ConstantInt>(CE->getOperand(0));
  if (!CI)
    return std::nullopt;
  return (CI->getZExtValue() + Off.getZExtValue()) & 0xFFFF;
}

AliasResult C166AAResult::alias(const MemoryLocation &LocA,
                                const MemoryLocation &LocB, AAQueryInfo &AAQI,
                                const Instruction *CtxI) {
  if (!LocA.Size.hasValue() || !LocB.Size.hasValue())
    return AAResultBase::alias(LocA, LocB, AAQI, CtxI);
  std::optional<uint64_t> A = nearAddress(LocA.Ptr, DL);
  std::optional<uint64_t> B = nearAddress(LocB.Ptr, DL);
  if (!A || !B)
    return AAResultBase::alias(LocA, LocB, AAQI, CtxI);
  uint64_t OA = *A & 0x3FFF, OB = *B & 0x3FFF;
  uint64_t SA = LocA.Size.getValue(), SB = LocB.Size.getValue();
  // Within the page (an access across its end is left alone).
  if (OA + SA > 0x4000 || OB + SB > 0x4000)
    return AAResultBase::alias(LocA, LocB, AAQI, CtxI);
  if (OA + SA <= OB || OB + SB <= OA)
    return AliasResult::NoAlias;
  return AAResultBase::alias(LocA, LocB, AAQI, CtxI);
}
