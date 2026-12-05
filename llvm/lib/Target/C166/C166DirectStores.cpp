//===-- C166DirectStores.cpp - Stores to near addresses kept direct -------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// SimplifyCFG merges the two stores of
//
//   if (f) a = 0; else b = 0;     ->   *(f ? &a : &b) = 0
//
// into one store through a selected address. On C166 a store to a near
// variable or constant near address names it in the instruction (MOVB a,
// ZEROS); through a pointer it takes the address in a register and the value
// in another. A store whose address is a select (or a PHI in its block) of
// such addresses goes back onto each path, a direct store on each (compiler
// issue 39):
//
//   MOV R4, #b / JNB f, L / MOV R4, #a / L: MOV R5, #0 / MOVB [R4], RL5
//   ->  JB f, L / MOVB b, ZEROS / RETS / L: MOVB a, ZEROS / RETS
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166Globals.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Operator.h"
#include "llvm/Pass.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

using namespace llvm;

namespace {

class C166DirectStores : public FunctionPass {
public:
  static char ID;
  C166DirectStores() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 stores to near addresses kept direct";
  }
  bool runOnFunction(Function &F) override;
};

} // namespace

char C166DirectStores::ID = 0;

/// A near address an instruction can name: a near global (not an SFR or
/// bit, which have their own forms) or a constant, plus a constant offset.
static bool directAddress(Value *P) {
  if (P->getType()->getPointerAddressSpace() != 0)
    return false;
  P = P->stripInBoundsConstantOffsets();
  if (auto *GV = dyn_cast<GlobalVariable>(P))
    return GV->getAddressSpace() == 0 && !C166::isBit(GV) && !C166::isSFR(GV);
  if (auto *CE = dyn_cast<ConstantExpr>(P))
    return CE->getOpcode() == Instruction::IntToPtr &&
           isa<ConstantInt>(CE->getOperand(0));
  return false;
}

static bool splitSelect(StoreInst *S, SelectInst *Sel) {
  // Only on a condition made just before (in the block, no call between):
  // one kept from further back costs a register and a test of its own.
  auto *Cond = dyn_cast<Instruction>(Sel->getCondition());
  if (!Cond || Cond->getParent() != S->getParent())
    return false;
  for (Instruction *I = Cond->getNextNode(); I != S; I = I->getNextNode())
    if (isa<CallBase>(I))
      return false;
  Instruction *ThenT, *ElseT;
  SplitBlockAndInsertIfThenElse(Sel->getCondition(), S->getIterator(), &ThenT,
                                &ElseT);
  for (auto [Pos, Ptr] : {std::pair(ThenT, Sel->getTrueValue()),
                          std::pair(ElseT, Sel->getFalseValue())}) {
    auto *C = cast<StoreInst>(S->clone());
    C->setOperand(1, Ptr);
    C->insertBefore(Pos->getIterator());
  }
  S->eraseFromParent();
  if (Sel->use_empty())
    Sel->eraseFromParent();
  return true;
}

/// A store first in its block (after PHIs) through a PHI of addresses: the
/// store in each predecessor, on its edge.
static bool splitPhi(StoreInst *S, PHINode *P) {
  BasicBlock *BB = S->getParent();
  if (P->getParent() != BB || BB->getFirstNonPHIIt() != S->getIterator())
    return false;
  // The value stored must be there on each edge: a constant, or from
  // outside the block.
  Value *V = S->getValueOperand();
  auto *VPhi = dyn_cast<PHINode>(V);
  if (auto *VI = dyn_cast<Instruction>(V); VI && VI->getParent() == BB && !VPhi)
    return false;
  SmallSetVector<BasicBlock *, 4> Preds(pred_begin(BB), pred_end(BB));
  for (BasicBlock *Pred : Preds)
    if (!isa<BranchInst>(Pred->getTerminator()))
      return false;
  for (BasicBlock *Pred : Preds) {
    BasicBlock *E = Pred->getSingleSuccessor() == BB ? Pred : SplitEdge(Pred, BB);
    auto *C = cast<StoreInst>(S->clone());
    C->setOperand(1, P->getIncomingValueForBlock(E));
    if (VPhi && VPhi->getParent() == BB)
      C->setOperand(0, VPhi->getIncomingValueForBlock(E));
    C->insertBefore(E->getTerminator()->getIterator());
  }
  S->eraseFromParent();
  if (P->use_empty())
    P->eraseFromParent();
  if (VPhi && VPhi->getParent() == BB && VPhi->use_empty())
    VPhi->eraseFromParent();
  return true;
}

/// Whether V is x's value read before: a load of P, or a PHI of such.
static bool readOf(Value *V, Value *P, SmallPtrSetImpl<PHINode *> &Seen) {
  if (auto *L = dyn_cast<LoadInst>(V))
    return L->getPointerOperand() == P && L->isSimple();
  if (auto *Phi = dyn_cast<PHINode>(V)) {
    if (!Seen.insert(Phi).second)
      return true;
    return all_of(Phi->incoming_values(),
                  [&](Value *In) { return readOf(In, P, Seen); });
  }
  return false;
}

/// x = x + k with x's value a PHI of earlier reads of x (GVN reused them
/// over the paths to here): x read again where it is updated, which is
/// what the C does, so that selection makes the update in memory
/// (B(f)++ at the end of a function: SUBB f, ONES, not the value kept in a
/// register across the calls between and stored back).
static bool rereadUpdate(StoreInst *S) {
  auto *Op = dyn_cast<BinaryOperator>(S->getValueOperand());
  if (!Op || !Op->hasOneUse() || Op->getParent() != S->getParent() ||
      (Op->getOpcode() != Instruction::Add &&
       Op->getOpcode() != Instruction::Sub) ||
      !isa<ConstantInt>(Op->getOperand(1)))
    return false;
  auto *Phi = dyn_cast<PHINode>(Op->getOperand(0));
  Value *P = S->getPointerOperand();
  SmallPtrSet<PHINode *, 4> Seen;
  if (!Phi || !Phi->hasOneUse() || !readOf(Phi, P, Seen) ||
      Phi->getType() != S->getValueOperand()->getType())
    return false;
  // Nothing between the block's start and the store that writes memory
  // (the PHI's value is x's there, as GVN found).
  for (Instruction *I = &*Phi->getParent()->getFirstNonPHIIt(); I != S;
       I = I->getNextNode())
    if (I->mayWriteToMemory())
      return false;
  auto *L = new LoadInst(Phi->getType(), P, "reread", false, S->getAlign(),
                         Op->getIterator());
  Op->setOperand(0, L);
  if (Phi->use_empty())
    Phi->eraseFromParent();
  return true;
}

bool C166DirectStores::runOnFunction(Function &F) {
  SmallVector<StoreInst *, 8> Stores;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (auto *S = dyn_cast<StoreInst>(&I))
        if (!S->isVolatile() && !S->isAtomic())
          Stores.push_back(S);
  bool Changed = false;
  for (StoreInst *S : Stores)
    Changed |= rereadUpdate(S);
  for (StoreInst *S : Stores) {
    Value *Ptr = S->getPointerOperand();
    if (auto *Sel = dyn_cast<SelectInst>(Ptr)) {
      if (directAddress(Sel->getTrueValue()) &&
          directAddress(Sel->getFalseValue()) && Sel->hasOneUse())
        Changed |= splitSelect(S, Sel);
    } else if (auto *P = dyn_cast<PHINode>(Ptr)) {
      if (P->hasOneUse() && all_of(P->incoming_values(), directAddress) &&
          P->getNumIncomingValues() <= 4)
        Changed |= splitPhi(S, P);
    }
  }
  return Changed;
}

FunctionPass *llvm::createC166DirectStores() { return new C166DirectStores(); }
