//===-- C166VolatileBits.cpp - One volatile update per path ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The flag words of the firmware (0FD00H-0FDFFH, bit-addressable) are
// shared with interrupts, and a bit of one is set or cleared with one
// instruction (BSET/BCLR) by `w |= 4` and `w &= ~4` alone. SimplifyCFG and
// InstCombine merge such updates from different paths into one read-modify-
// write, legal for volatile accesses (one read and one write on every path)
// but not atomic: an interrupt that changes another bit between the read and
// the write loses its change.
//
//   if (f) w |= 4; else w &= ~4;  ->  w = (w & ~4) | (f ? 4 : 0)
//   if (x) a |= 32; else b |= 32; ->  p = x ? &a : &b; *p |= 32
//
// Here a volatile store whose value is read from the same address by a
// volatile load (an update) goes back onto each path: a select in it
// becomes a branch, with the update repeated on each side; a PHI (the
// update sunk into a join) has it repeated in each predecessor. Each path
// then has an update of one address by a constant, which instruction
// selection makes a BSET/BCLR (compiler issue 33).
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Pass.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"

using namespace llvm;

namespace {

class C166VolatileBits : public FunctionPass {
public:
  static char ID;
  C166VolatileBits() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 one volatile update per path";
  }
  bool runOnFunction(Function &F) override;
};

} // namespace

char C166VolatileBits::ID = 0;

/// The instructions of S's block that S depends on, which nothing else
/// uses (not PHIs, nor the condition of a select), moved to straight
/// before S in block order; false if there is no volatile load of S's
/// address among them, or if they cannot be moved there.
static bool updateOf(StoreInst *S, SmallVectorImpl<Instruction *> &Tree,
                     SmallVectorImpl<PHINode *> &Phis,
                     SmallVectorImpl<SelectInst *> &Selects) {
  BasicBlock *BB = S->getParent();
  SmallPtrSet<Instruction *, 8> Set;
  SmallVector<Instruction *, 8> Work{S};
  bool HasLoad = false;
  Set.insert(S);
  while (!Work.empty()) {
    Instruction *I = Work.pop_back_val();
    for (Use &U : I->operands()) {
      auto *OI = dyn_cast<Instruction>(U.get());
      if (!OI || OI->getParent() != BB || Set.contains(OI))
        continue;
      if (isa<SelectInst>(I) && U.getOperandNo() == 0)
        continue;   // the condition stays where it is
      if (auto *P = dyn_cast<PHINode>(OI)) {
        if (!is_contained(Phis, P))
          Phis.push_back(P);
        continue;
      }
      if (auto *L = dyn_cast<LoadInst>(OI)) {
        if (!L->isVolatile() ||
            L->getPointerOperand() != S->getPointerOperand())
          return false;
        HasLoad = true;
      } else if (OI->mayReadOrWriteMemory() || OI->mayHaveSideEffects()) {
        return false;
      }
      if (auto *Sel = dyn_cast<SelectInst>(OI))
        Selects.push_back(Sel);
      Set.insert(OI);
      Work.push_back(OI);
    }
  }
  if (!HasLoad && Phis.empty())
    return false;
  for (Instruction *I : Set)
    if (I != S && any_of(I->users(), [&](User *U) {
          return !Set.contains(cast<Instruction>(U));
        }))
      return false;
  for (Instruction &I : *BB)
    if (Set.contains(&I))
      Tree.push_back(&I);
  // Nothing else that reads or writes memory between the first of them
  // and the store: they can all go straight before it.
  for (Instruction *I = Tree.front(); I != S; I = I->getNextNode())
    if (!Set.contains(I) && (I->mayReadOrWriteMemory() || I->mayThrow()))
      return false;
  for (Instruction *I : Tree)
    if (I != S)
      I->moveBefore(S->getIterator());
  return true;
}

/// Clones of Tree before Pos, with the values in Map replaced.
static void cloneBefore(ArrayRef<Instruction *> Tree, Instruction *Pos,
                        ValueToValueMapTy &Map) {
  for (Instruction *I : Tree) {
    if (Map.count(I)) {
      // Replaced (the select by one of its values). A value that is itself
      // part of the tree is cloned before the select: use its clone, or the
      // clone of the store would keep using the original, which is erased.
      Value *V = Map[I];
      if (auto *VI = dyn_cast<Instruction>(V); VI && Map.count(VI))
        Map[I] = Map[VI];
      continue;
    }
    Instruction *C = I->clone();
    C->insertBefore(Pos->getIterator());
    RemapInstruction(C, Map, RF_IgnoreMissingLocals | RF_NoModuleLevelChanges);
    Map[I] = C;
  }
}

static void eraseTree(ArrayRef<Instruction *> Tree) {
  for (Instruction *I : reverse(Tree))
    I->eraseFromParent();
}

static bool rewrite(StoreInst *S, SmallVectorImpl<StoreInst *> &Next) {
  if (!S->isVolatile())
    return false;
  SmallVector<Instruction *, 8> Tree;
  SmallVector<PHINode *, 2> Phis;
  SmallVector<SelectInst *, 2> Selects;
  if (!updateOf(S, Tree, Phis, Selects))
    return false;
  BasicBlock *BB = S->getParent();
  if (!Selects.empty()) {
    // A branch on the select's condition, the update on each side.
    SelectInst *Sel = Selects.front();
    Value *C = Sel->getCondition();
    Instruction *ThenT, *ElseT;
    SplitBlockAndInsertIfThenElse(C, Tree.front()->getIterator(), &ThenT,
                                  &ElseT);
    for (auto [Pos, Arm] : {std::pair(ThenT, Sel->getTrueValue()),
                            std::pair(ElseT, Sel->getFalseValue())}) {
      ValueToValueMapTy Map;
      Map[Sel] = Arm;
      cloneBefore(Tree, Pos, Map);
      Next.push_back(cast<StoreInst>(Map[S]));
    }
    eraseTree(Tree);    // the select with it
    return true;
  }
  if (Phis.empty())
    return false;
  // Sunk into a join: the update in each predecessor, on its own edge.
  SmallVector<BasicBlock *, 4> Preds(predecessors(BB));
  // Only the store here: each predecessor computes an update of the
  // address from its own volatile load.
  if (none_of(Tree, [](Instruction *I) { return isa<LoadInst>(I); })) {
    if (Tree.size() != 1)
      return false;
    auto *VPhi = dyn_cast<PHINode>(S->getValueOperand());
    if (!VPhi || VPhi->getParent() != BB)
      return false;
    for (BasicBlock *P : Preds) {
      Value *Ptr = S->getPointerOperand();
      if (auto *PP = dyn_cast<PHINode>(Ptr); PP && PP->getParent() == BB)
        Ptr = PP->getIncomingValueForBlock(P);
      auto *V = dyn_cast<BinaryOperator>(VPhi->getIncomingValueForBlock(P));
      if (!V || V->getParent() != P ||
          none_of(V->operands(), [&](Value *Op) {
            auto *L = dyn_cast<LoadInst>(Op);
            return L && L->isVolatile() && L->getParent() == P &&
                   L->getPointerOperand() == Ptr;
          }))
        return false;
    }
  }
  if (Preds.size() < 2 || any_of(Preds, [](BasicBlock *P) {
        return isa<IndirectBrInst>(P->getTerminator()) ||
               isa<CallBrInst>(P->getTerminator());
      }))
    return false;
  for (BasicBlock *P : Preds) {
    BasicBlock *E = P->getSingleSuccessor() == BB ? P : SplitEdge(P, BB);
    ValueToValueMapTy Map;
    for (PHINode *Phi : Phis)
      Map[Phi] = Phi->getIncomingValueForBlock(E);
    cloneBefore(Tree, E->getTerminator(), Map);
    Next.push_back(cast<StoreInst>(Map[S]));
  }
  eraseTree(Tree);
  for (PHINode *Phi : Phis)
    if (Phi->use_empty())
      Phi->eraseFromParent();
  return true;
}

/// A volatile load used only in the blocks its block branches to, each of
/// which it alone leads to, and with nothing after it that reads or writes
/// memory: the load in each of them instead (one read on every path still),
/// next to the update it is part of.
static bool sinkLoad(LoadInst *L) {
  BasicBlock *BB = L->getParent();
  Instruction *T = BB->getTerminator();
  if (!L->isVolatile() || !isa<BranchInst>(T) || T->getNumSuccessors() < 2 ||
      L->use_empty())
    return false;
  for (Instruction *I = L->getNextNode(); I != T; I = I->getNextNode())
    if (I->mayReadOrWriteMemory() || I->mayThrow())
      return false;
  SmallVector<BasicBlock *, 2> Succs(successors(BB));
  for (BasicBlock *S : Succs)
    if (S->getSinglePredecessor() != BB)
      return false;
  // Only for an update: what uses it are AND, OR or XOR.
  for (User *U : L->users()) {
    auto *UI = dyn_cast<Instruction>(U);
    if (!UI || !is_contained(Succs, UI->getParent()) ||
        (UI->getOpcode() != Instruction::And &&
         UI->getOpcode() != Instruction::Or &&
         UI->getOpcode() != Instruction::Xor))
      return false;
  }
  for (BasicBlock *S : Succs) {
    Instruction *C = L->clone();
    C->insertBefore(S->getFirstInsertionPt());
    L->replaceUsesWithIf(C, [&](Use &U) {
      return cast<Instruction>(U.getUser())->getParent() == S;
    });
  }
  L->eraseFromParent();
  return true;
}

bool C166VolatileBits::runOnFunction(Function &F) {
  SmallVector<LoadInst *, 8> Loads;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (auto *L = dyn_cast<LoadInst>(&I))
        if (L->isVolatile())
          Loads.push_back(L);
  bool Changed = false;
  for (LoadInst *L : Loads)
    Changed |= sinkLoad(L);
  SmallVector<StoreInst *, 8> Work;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (auto *S = dyn_cast<StoreInst>(&I))
        if (S->isVolatile())
          Work.push_back(S);
  unsigned Budget = 64;
  while (!Work.empty() && Budget) {
    StoreInst *S = Work.pop_back_val();
    if (rewrite(S, Work)) {
      Changed = true;
      --Budget;
    }
  }
  return Changed;
}

FunctionPass *llvm::createC166VolatileBits() { return new C166VolatileBits(); }
