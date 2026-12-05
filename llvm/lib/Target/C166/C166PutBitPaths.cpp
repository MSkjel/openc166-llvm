//===-- C166PutBitPaths.cpp - _putbit of a value the paths decide ---------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// _putbit(value, w, n) is a call of __c166_putbit (c166.h), one BMOV, BSET
// or BCLR. Where value is 0 or 1 by the path taken to it (a PHI of
// constants, as an || of tests is), it would be made as a 0/1 value first
// and moved with BMOV w.n, Rw.0; instead the paths that give 1 go through a
// block with _putbit(1, ...) (BSET), those that give 0 through one with
// _putbit(0, ...) (BCLR), as an `if (value)` around BSET and BCLR was:
//
//   ok = !(a & 15 || b & 0E00FH);     JMP cc_NE, clr
//   _putbit(ok, w, 12);         ->    ... JMP cc_NE, clr
//                                     BSET w.12 / JMP join;  clr: BCLR w.12
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Pass.h"

using namespace llvm;

namespace {

class C166PutBitPaths : public FunctionPass {
public:
  static char ID;
  C166PutBitPaths() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 _putbit of a value the paths decide";
  }
  bool runOnFunction(Function &F) override;
};

} // namespace

char C166PutBitPaths::ID = 0;

/// The PHI of constants V is (through a zext, or a select of 1 and 0, with
/// Inv for a select of 0 and 1), in Call's block.
static PHINode *phiOf(Value *V, CallInst *Call, SmallVectorImpl<Instruction *> &Chain,
                      bool &Inv) {
  Inv = false;
  for (;;) {
    auto *I = dyn_cast<Instruction>(V);
    if (!I || I->getParent() != Call->getParent())
      return nullptr;
    if (auto *P = dyn_cast<PHINode>(I)) {
      // Some constants (and other values, each on an edge of its own).
      if (none_of(P->incoming_values(),
                  [](Value *In) { return isa<ConstantInt>(In); }))
        return nullptr;
      return P;
    }
    if (isa<ZExtInst>(I)) {
      Chain.push_back(I);
      V = I->getOperand(0);
      continue;
    }
    if (auto *S = dyn_cast<SelectInst>(I)) {
      auto *T = dyn_cast<ConstantInt>(S->getTrueValue());
      auto *F = dyn_cast<ConstantInt>(S->getFalseValue());
      if (!T || !F || T->getZExtValue() + F->getZExtValue() != 1)
        return nullptr;
      Inv ^= T->isZero();
      Chain.push_back(I);
      V = S->getCondition();
      continue;
    }
    return nullptr;
  }
}

static bool split(CallInst *Call) {
  BasicBlock *BB = Call->getParent();
  SmallVector<Instruction *, 2> Chain;
  bool Inv;
  PHINode *Phi = phiOf(Call->getArgOperand(0), Call, Chain, Inv);
  if (!Phi)
    return false;
  // Only PHIs and the value's chain before the call: moving the call onto
  // the edges moves it past nothing else.
  for (Instruction &I : *BB) {
    if (&I == Call)
      break;
    if (!isa<PHINode>(I) && !is_contained(Chain, &I))
      return false;
  }
  for (BasicBlock *P : predecessors(BB))
    if (!isa<BranchInst>(P->getTerminator()))
      return false;
  SmallSetVector<BasicBlock *, 8> Preds(pred_begin(BB), pred_end(BB));
  // 0 or 1 by the edge, or 2 for a value made on it (whose block, which
  // only leads here, gets _putbit of that value).
  auto BitOf = [&](BasicBlock *P) {
    auto *K = dyn_cast<ConstantInt>(Phi->getIncomingValueForBlock(P));
    return K ? (unsigned)((K->getZExtValue() & 1) ^ Inv) : 2u;
  };
  for (BasicBlock *P : Preds)
    if (BitOf(P) == 2 && P->getSingleSuccessor() != BB)
      return false;
  // The other PHIs: the same value from all the edges that will share a
  // block.
  for (PHINode &Q : BB->phis()) {
    if (&Q == Phi)
      continue;
    Value *Seen[2] = {nullptr, nullptr};
    for (BasicBlock *P : Preds) {
      if (BitOf(P) == 2)
        continue;
      Value *V = Q.getIncomingValueForBlock(P);
      Value *&S = Seen[BitOf(P)];
      if (S && S != V)
        return false;
      S = V;
    }
  }
  // A block for each value, which the edges giving it go through.
  LLVMContext &Ctx = BB->getContext();
  BasicBlock *To[2] = {nullptr, nullptr};
  for (BasicBlock *P : Preds) {
    unsigned Bit = BitOf(P);
    if (Bit == 2) {
      // _putbit(v, ...) where v is made: the value as the call took it,
      // through copies of the zext and select between.
      Instruction *T = P->getTerminator();
      Value *V = Phi->getIncomingValueForBlock(P);
      for (Instruction *I : reverse(Chain)) {
        Instruction *K = I->clone();
        K->setOperand(0, V);   // the zext's value, the select's condition
        K->insertBefore(T->getIterator());
        V = K;
      }
      auto *C = cast<CallInst>(Call->clone());
      C->setArgOperand(0, V);
      C->insertBefore(T->getIterator());
      continue;
    }
    if (!To[Bit]) {
      To[Bit] = BasicBlock::Create(Ctx, Bit ? "putbit.set" : "putbit.clr",
                                   BB->getParent(), BB);
      auto *C = cast<CallInst>(Call->clone());
      C->setArgOperand(0, ConstantInt::get(Call->getArgOperand(0)->getType(),
                                           Bit));
      C->insertInto(To[Bit], To[Bit]->end());
      BranchInst::Create(BB, To[Bit]);
    }
    P->getTerminator()->replaceSuccessorWith(BB, To[Bit]);
    for (PHINode &Q : BB->phis()) {
      // Each value's block brings what the edges into it brought (the same
      // for all of them, or this would not be done for Q).
      int I = Q.getBasicBlockIndex(P);
      while (I >= 0) {
        Q.setIncomingBlock(I, To[Bit]);
        I = Q.getBasicBlockIndex(P);
      }
    }
  }
  // PHI entries from several edges into one block: one each.
  for (PHINode &Q : BB->phis())
    for (BasicBlock *B : To)
      if (B)
        while (Q.getBasicBlockIndex(B) >= 0 &&
               count(Q.blocks(), B) > 1)
          Q.removeIncomingValue(B, /*DeletePHIIfEmpty=*/false);
  Call->eraseFromParent();
  for (Instruction *I : Chain)
    if (I->use_empty())
      I->eraseFromParent();
  return true;
}

bool C166PutBitPaths::runOnFunction(Function &F) {
  SmallVector<CallInst *, 8> Calls;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (auto *C = dyn_cast<CallInst>(&I))
        if (Function *Fn = C->getCalledFunction();
            Fn && Fn->getName() == "__c166_putbit" && C->arg_size() == 3)
          Calls.push_back(C);
  bool Changed = false;
  for (CallInst *C : Calls)
    Changed |= split(C);
  return Changed;
}

FunctionPass *llvm::createC166PutBitPaths() { return new C166PutBitPaths(); }
