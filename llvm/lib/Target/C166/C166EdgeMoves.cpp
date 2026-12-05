//===-- C166EdgeMoves.cpp - Keep a repeated compare's flags ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A block whose branch compares what its one predecessor's branch compared
// is printed without the CMP (C166AsmPrinter::compareAlreadyMade), but only
// when the branch is the first thing in it: every move sets N and Z. Where
// moves come first that only the jump's target needs (a select's constant,
// MOV R4, #0), they go onto that edge:
//
//   JMP cc_ULT, loop            JMP cc_ULT, loop
//   MOV R4, #0                  JMP cc_NE, other     (flags of the loop's CMPB)
//   EXTP R12, #1                MOV R4, #0
//   CMPB RL5, [R1]       ->     RETS
//   JMP cc_EQ, done           other:
//   MOV R4, R1                  MOV R4, R1
//  done: RETS                 done: RETS
//
// Into the target itself when the block is its only predecessor; otherwise
// into a new block that jumps there (or repeats it when it is only a
// return). Moves that only the other path needs go there the same way
// (into a block between the two when it has other predecessors, which
// costs nothing). After register allocation.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166InstrInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "MCTargetDesc/C166MCTargetDesc.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"

using namespace llvm;

namespace {

class C166EdgeMoves : public MachineFunctionPass {
public:
  static char ID;
  C166EdgeMoves() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 moves onto the edge that needs them";
  }
  bool runOnMachineFunction(MachineFunction &MF) override;
};

} // namespace

char C166EdgeMoves::ID = 0;

static bool isCompareBranch(unsigned Opc) {
  switch (Opc) {
  case C166::BRCCrr: case C166::BRCCri: case C166::BRCCra:
  case C166::BRCCBrr: case C166::BRCCBri: case C166::BRCCBra:
  case C166::BRCCrind: case C166::BRCCBrind: case C166::BRCCfi:
  case C166::BRCCBfi:
    return true;
  default:
    return false;
  }
}

/// Br compares what Prev did (C166AsmPrinter::compareAlreadyMade without
/// the checks that the CMP was printed: a compare with 0 may not be).
static bool sameCompare(const MachineInstr &Br, const MachineInstr &Prev) {
  if (Br.getOpcode() != Prev.getOpcode())
    return false;
  unsigned N = Br.getNumExplicitOperands();
  // Operands but the condition and the destination.
  bool Same = true;
  for (unsigned I = 0; I + 2 < N; ++I)
    if (!Br.getOperand(I).isIdenticalTo(Prev.getOperand(I)))
      Same = false;
  if (!Same && (Br.getOpcode() == C166::BRCCrr ||
                Br.getOpcode() == C166::BRCCBrr))
    Same = Br.getOperand(0).isIdenticalTo(Prev.getOperand(1)) &&
           Br.getOperand(1).isIdenticalTo(Prev.getOperand(0));
  if (!Same)
    return false;
  if ((Br.getOpcode() == C166::BRCCri || Br.getOpcode() == C166::BRCCBri) &&
      Br.getOperand(1).isImm() && Br.getOperand(1).getImm() == 0)
    return false;
  return true;
}

bool C166EdgeMoves::runOnMachineFunction(MachineFunction &MF) {
  const TargetInstrInfo *TII = MF.getSubtarget().getInstrInfo();
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  if (!MF.getRegInfo().tracksLiveness())
    return false;
  bool Changed = false;
  SmallVector<MachineBasicBlock *, 16> Blocks;
  for (MachineBasicBlock &MBB : MF)
    Blocks.push_back(&MBB);
  for (MachineBasicBlock *B : Blocks) {
    MachineBasicBlock *TBB = nullptr, *FBB = nullptr;
    SmallVector<MachineOperand, 6> Cond;
    if (TII->analyzeBranch(*B, TBB, FBB, Cond, false) || Cond.empty() ||
        !isCompareBranch(Cond[0].getImm()))
      continue;
    MachineBasicBlock *F = FBB ? FBB : B->getFallThrough();
    if (!F || TBB == B || F == TBB)
      continue;
    MachineBasicBlock::iterator BrI = B->getFirstTerminator();
    // The instructions to move: all before the branch when the predecessor's
    // branch compared the same; or the moves between an operation that set
    // Z and N from r and a BRCC r, #0 that could take those flags
    // (C166AsmPrinter::flagsAlreadySet: x = a | b; r = x ? r : -1).
    MachineBasicBlock::iterator From = B->end();
    if (B->pred_size() == 1 && *B->pred_begin() != B) {
      MachineBasicBlock *P = *B->pred_begin();
      auto PT = P->getFirstTerminator();
      bool OnlyJumps = PT != P->end() && sameCompare(*BrI, *PT);
      if (OnlyJumps)
        for (auto I = std::next(PT); I != P->end(); ++I)
          if (!I->isDebugInstr() && I->getOpcode() != C166::JMP)
            OnlyJumps = false;
      if (OnlyJumps)
        From = B->begin();
    }
    // Only a CMP is saved when the flags come from an operation here: not
    // worth a JMP to a block of its own.
    bool CmpOnly = From == B->end();
    if (From == B->end() && BrI->getOpcode() == C166::BRCCri &&
        BrI->getOperand(1).isImm() && BrI->getOperand(1).getImm() == 0) {
      Register R = BrI->getOperand(0).getReg();
      auto I = BrI;
      while (I != B->begin()) {
        auto P = std::prev(I);
        if (P->isDebugInstr() ||
            ((P->getOpcode() == C166::MOVri || P->getOpcode() == C166::MOVrr) &&
             !P->modifiesRegister(R, TRI))) {
          I = P;
          continue;
        }
        if (I != BrI && P->getNumExplicitDefs() == 1 &&
            P->getOperand(0).isReg() && P->getOperand(0).getReg() == R)
          switch (P->getOpcode()) {
          case C166::ADDrr: case C166::ADDri: case C166::SUBrr:
          case C166::SUBri: case C166::ANDrr: case C166::ANDri:
          case C166::ORrr: case C166::ORri: case C166::XORrr:
          case C166::XORri: case C166::NEG: case C166::CPL:
          case C166::SHLri: case C166::SHRri: case C166::ASHRri:
          // Moves and loads set Z and N from the value too.
          case C166::MOVrm: case C166::MOVra: case C166::MOVBZ:
          case C166::MOVBS: case C166::MOVBZra: case C166::MOVBSra:
          case C166::FLDhw: case C166::FLDhbz: case C166::FLDhbs:
          case C166::FLDfw: case C166::FLDfbz: case C166::FLDfbs:
          case C166::FLDAhw: case C166::FLDAhbz: case C166::FLDAhbs:
          case C166::FLDAfw: case C166::FLDAfbz: case C166::FLDAfbs:
            From = I;
            break;
          default:
            break;
          }
        break;
      }
    }
    if (From == B->end())
      continue;
    // The moves before the branch: nothing the branch reads, nothing with
    // side effects; what they set is read on one of the two paths only.
    SmallVector<MachineInstr *, 4> Moves;
    bool OK = true, LiveF = false, LiveT = false;
    for (MachineInstr &MI : make_range(From, BrI)) {
      if (MI.isDebugInstr())
        continue;
      if (MI.mayStore() || MI.hasUnmodeledSideEffects() || MI.isCall() ||
          MI.readsRegister(C166::PSW, TRI) || MI.getNumExplicitDefs() != 1) {
        OK = false;
        break;
      }
      Register D = MI.getOperand(0).getReg();
      for (const MachineOperand &O : BrI->operands())
        if (O.isReg() && O.getReg() && TRI->regsOverlap(O.getReg(), D))
          OK = false;
      for (MCRegAliasIterator A(D, TRI, true); A.isValid(); ++A) {
        LiveF |= F->isLiveIn(*A);
        LiveT |= TBB->isLiveIn(*A);
      }
      if (!OK)
        break;
      Moves.push_back(&MI);
    }
    if (!OK || Moves.empty() || (LiveF && LiveT))
      continue;

    auto MoveInto = [&](MachineBasicBlock &To, MachineBasicBlock::iterator At) {
      for (MachineInstr *MI : Moves) {
        To.splice(At, B, MI->getIterator());
        To.removeLiveIn(MI->getOperand(0).getReg());
      }
      for (MachineInstr *MI : Moves)
        for (const MachineOperand &O : MI->uses())
          if (O.isReg() && O.getReg() && !To.isLiveIn(O.getReg()))
            To.addLiveIn(O.getReg());
      To.sortUniqueLiveIns();
    };
    auto NewBlockFor = [&](MachineBasicBlock *Succ) {
      MachineBasicBlock *N = MF.CreateMachineBasicBlock(B->getBasicBlock());
      MF.insert(std::next(B->getIterator()), N);
      for (const auto &LI : Succ->liveins())
        N->addLiveIn(LI);
      BranchProbability Prob =
          B->getSuccProbability(find(B->successors(), Succ));
      B->replaceSuccessor(Succ, N);
      B->setSuccProbability(find(B->successors(), N), Prob);
      return N;
    };
    DebugLoc DL = BrI->getDebugLoc();

    if (LiveT) {
      // Needed where the branch goes.
      if (TBB->pred_size() == 1) {
        MoveInto(*TBB, TBB->begin());
        Changed = true;
        continue;
      }
      // A block of its own on the edge, laid out after B: B jumps to F on
      // the opposite condition and falls into it.
      auto FirstT = TBB->getFirstNonDebugInstr();
      bool LoneReturn = FirstT != TBB->end() && FirstT->isReturn() &&
                        std::next(FirstT) == TBB->end();
      if (CmpOnly && !LoneReturn)
        continue;
      if (TII->reverseBranchCondition(Cond))
        continue;
      MachineBasicBlock *N = NewBlockFor(TBB);
      TII->removeBranch(*B);
      TII->insertBranch(*B, F, nullptr, Cond, DL);
      MoveInto(*N, N->end());
      // A return alone is repeated; anything else is jumped to.
      auto First = TBB->getFirstNonDebugInstr();
      if (First != TBB->end() && First->isReturn() &&
          std::next(First) == TBB->end()) {
        N->push_back(MF.CloneMachineInstr(&*First));
      } else {
        N->addSuccessor(TBB);
        TII->insertBranch(*N, TBB, nullptr, {}, DL);
      }
      Changed = true;
      continue;
    }
    // Needed where the branch falls through: there, or in a block between
    // B and its layout successor.
    if (F->pred_size() == 1) {
      MoveInto(*F, F->begin());
      Changed = true;
      continue;
    }
    if (FBB)
      continue;
    MachineBasicBlock *N = NewBlockFor(F);   // no jump: B falls into it
    N->addSuccessor(F);
    MoveInto(*N, N->end());
    Changed = true;
  }
  return Changed;
}

FunctionPass *llvm::createC166EdgeMoves() { return new C166EdgeMoves(); }
