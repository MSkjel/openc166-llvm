//===-- C166FoldLoads.cpp - Loads folded into the instructions that use them ===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// ADD, SUB, AND, OR, XOR, CMP and CMPB take their second operand from
// memory as [Rw] or [Rw+] when Rw is R0..R3. A load through a pointer whose
// value only such instructions use becomes part of them, with the pointer
// kept in R1..R3 (GPRI):
//
//   MOV R5, [R12+]; ADD R4, R5       ->  ADD R4, [R2+]
//   EXTP R13, #1; MOVB RL6, [R5]; CMPB RL3, RL6; JMP cc_ULT, L
//                                    ->  EXTP R13, #1; CMPB RL3, [R2]; JMP ...
//
// A compare that ends a block (a search loop) is folded even when the
// value is needed after the block as well: the load then moves into the
// one successor that leads to those uses, which runs it once. A compare
// there of the same bytes or words as the one that led to it becomes the
// same memory compare, which the assembly printer leaves out
// (compareAlreadyMade):
//
//   loop: SUB R2, #1; EXTP R13, #1; CMPB RL3, [R2]; JMP cc_ULT, loop
//         JMP cc_EQ, found         ; no second compare after the loop
//
// For that, a word compare of two zero-extended bytes right after a block
// whose CMPB compared the same bytes takes the CMPB's form first.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166InstrInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "MCTargetDesc/C166MCTargetDesc.h"
#include "llvm/CodeGen/MachineDominators.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineLoopInfo.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"

using namespace llvm;

#define DEBUG_TYPE "c166-fold-loads"

namespace {

/// A load that an instruction can take as its memory operand.
struct Load {
  Register Ptr;         // read at [Ptr]
  Register Seg;         // the page or segment register of a _far/_huge read
  bool Far = false;     // EXTP rather than EXTS (with Seg)
  bool Byte = false;    // MOVB
  bool PostInc = false; // MOV Rd, [Ptr+]; WB is the stepped pointer
  Register WB;
};

class C166FoldLoads : public MachineFunctionPass {
public:
  static char ID;
  C166FoldLoads() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 loads folded into the instructions using them";
  }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.setPreservesCFG();
    AU.addRequired<MachineDominatorTreeWrapperPass>();
    AU.addPreserved<MachineDominatorTreeWrapperPass>();
    AU.addRequired<MachineLoopInfoWrapperPass>();
    AU.addPreserved<MachineLoopInfoWrapperPass>();
    MachineFunctionPass::getAnalysisUsage(AU);
  }
  bool runOnMachineFunction(MachineFunction &MF) override;

private:
  bool byteCompares(MachineFunction &MF);
  bool foldLoad(MachineInstr &L);
  MachineInstr *fold(MachineInstr &U, Register V, const Load &Ld,
                     MachineInstr &L, bool Build);
  bool canUsePointer(Register Ptr) const;

  MachineRegisterInfo *MRI = nullptr;
  const TargetInstrInfo *TII = nullptr;
  const TargetRegisterInfo *TRI = nullptr;
  MachineDominatorTree *MDT = nullptr;
  MachineLoopInfo *MLI = nullptr;
  bool HasCalls = false;
};

} // namespace

char C166FoldLoads::ID = 0;

static std::optional<Load> loadOf(const MachineInstr &MI) {
  Load L;
  switch (MI.getOpcode()) {
  case C166::MOVrm:
  case C166::MOVBrm: {
    const MachineOperand &B = MI.getOperand(1), &D = MI.getOperand(2);
    if (!B.isReg() || !B.getReg().isVirtual() || B.getSubReg() || !D.isImm() ||
        D.getImm() != 0)
      return std::nullopt;
    L.Ptr = B.getReg();
    L.Byte = MI.getOpcode() == C166::MOVBrm;
    return L;
  }
  case C166::MOVrpi: {
    const MachineOperand &B = MI.getOperand(2);
    if (!B.getReg().isVirtual() || B.getSubReg())
      return std::nullopt;
    L.Ptr = B.getReg();
    L.WB = MI.getOperand(1).getReg();
    L.PostInc = true;
    return L;
  }
  case C166::FLDfw:
  case C166::FLDhw:
  case C166::FLDfba:
  case C166::FLDhba: {
    const MachineOperand &B = MI.getOperand(1), &D = MI.getOperand(2),
                         &S = MI.getOperand(3);
    if (!B.isReg() || !B.getReg().isVirtual() || B.getSubReg() || !D.isImm() ||
        D.getImm() != 0 || !S.isReg() || !S.getReg().isVirtual())
      return std::nullopt;
    L.Ptr = B.getReg();
    L.Seg = S.getReg();
    L.Far = MI.getOpcode() == C166::FLDfw || MI.getOpcode() == C166::FLDfba;
    L.Byte = MI.getOpcode() == C166::FLDfba || MI.getOpcode() == C166::FLDhba;
    return L;
  }
  default:
    return std::nullopt;
  }
}

/// Whether MI may change memory that a load before it read, or must not
/// have a read moved past it.
static bool clobbers(const MachineInstr &MI, bool Volatile) {
  return MI.mayStore() || MI.isCall() || MI.hasUnmodeledSideEffects() ||
         (Volatile && MI.mayLoad());
}

static bool isCompare(unsigned Opc) {
  return Opc == C166::BRCCrr || Opc == C166::BRCCBrr;
}

/// The memory form of an ALU instruction: [Rw], [Rw+], far.
static std::optional<std::array<unsigned, 3>> aluForms(unsigned Opc) {
  switch (Opc) {
  case C166::ADDrr:
    return std::array<unsigned, 3>{C166::ADDrind, C166::ADDrpi, C166::ADDfi};
  case C166::SUBrr:
    return std::array<unsigned, 3>{C166::SUBrind, C166::SUBrpi, C166::SUBfi};
  case C166::ANDrr:
    return std::array<unsigned, 3>{C166::ANDrind, C166::ANDrpi, C166::ANDfi};
  case C166::ORrr:
    return std::array<unsigned, 3>{C166::ORrind, C166::ORrpi, C166::ORfi};
  case C166::XORrr:
    return std::array<unsigned, 3>{C166::XORrind, C166::XORrpi, C166::XORfi};
  default:
    return std::nullopt;
  }
}

/// U with the value V of load L read from memory instead: built (and put
/// before U) if Build, else only whether it can be (a non-null dummy).
MachineInstr *C166FoldLoads::fold(MachineInstr &U, Register V, const Load &Ld,
                                  MachineInstr &L, bool Build) {
  unsigned Opc = U.getOpcode();
  MachineBasicBlock &MBB = *U.getParent();
  const DebugLoc &DL = U.getDebugLoc();
  auto Reg = [&](unsigned I) -> Register {
    const MachineOperand &MO = U.getOperand(I);
    return MO.isReg() && !MO.getSubReg() ? MO.getReg() : Register();
  };
  auto Finish = [&](MachineInstrBuilder MIB) {
    MIB.cloneMemRefs(L);
    if (U.registerDefIsDead(C166::PSW, TRI))
      MIB->addRegisterDead(C166::PSW, TRI);
    return MIB.getInstr();
  };

  if (isCompare(Opc)) {
    bool Byte = Opc == C166::BRCCBrr;
    if (Byte != Ld.Byte || Ld.PostInc)
      return nullptr;
    Register A = Reg(0), B = Reg(1);
    if (!A || !B)
      return nullptr;
    unsigned CC = U.getOperand(2).getImm();
    if (B == V && A != V) {
      // as it is
    } else if (A == V && B != V) {
      A = B;
      CC = C166CC::swap(CC);
    } else {
      return nullptr;
    }
    if (!Build)
      return &U;
    unsigned New = Ld.Seg ? (Byte ? C166::BRCCBfi : C166::BRCCfi)
                          : (Byte ? C166::BRCCBrind : C166::BRCCrind);
    MachineInstrBuilder MIB =
        BuildMI(MBB, U, DL, TII->get(New)).addReg(A).addReg(Ld.Ptr);
    if (Ld.Seg)
      MIB.addReg(Ld.Seg).addImm(Ld.Far);
    MIB.addImm(CC).add(U.getOperand(3));
    return Finish(MIB);
  }

  auto Forms = aluForms(Opc);
  if (!Forms || Ld.Byte)
    return nullptr;
  Register D = U.getOperand(0).getReg(), S = Reg(1), R = Reg(2);
  if (!S || !R)
    return nullptr;
  bool Commutable = Opc != C166::SUBrr;
  if (R == V && S != V) {
    // as it is
  } else if (S == V && R != V && Commutable) {
    S = R;
  } else {
    return nullptr;
  }
  if (!Build)
    return &U;
  if (Ld.PostInc)
    return Finish(BuildMI(MBB, U, DL, TII->get((*Forms)[1]), D)
                      .addReg(Ld.WB, RegState::Define)
                      .addReg(S)
                      .addReg(Ld.Ptr));
  if (Ld.Seg)
    return Finish(BuildMI(MBB, U, DL, TII->get((*Forms)[2]), D)
                      .addReg(S)
                      .addReg(Ld.Ptr)
                      .addReg(Ld.Seg)
                      .addImm(Ld.Far));
  return Finish(
      BuildMI(MBB, U, DL, TII->get((*Forms)[0]), D).addReg(S).addReg(Ld.Ptr));
}

/// Whether a pointer can go in R1..R3. They are caller-saved, so in a
/// function with calls only a pointer that lives within one block, with no
/// call there while it does.
bool C166FoldLoads::canUsePointer(Register Ptr) const {
  if (!TRI->getCommonSubClass(MRI->getRegClass(Ptr), &C166::GPRIRegClass))
    return false;
  if (!HasCalls)
    return true;
  MachineInstr *Def = MRI->getVRegDef(Ptr);
  if (!Def || Def->isPHI())
    return false;
  MachineBasicBlock *MBB = Def->getParent();
  for (MachineInstr &U : MRI->use_nodbg_instructions(Ptr))
    if (U.getParent() != MBB || U.isPHI())
      return false;
  // No call between the definition and a use.
  bool Call = false;
  for (auto I = std::next(Def->getIterator()); I != MBB->end(); ++I) {
    if (Call && I->readsRegister(Ptr, TRI))
      return false;
    Call |= I->isCall();
  }
  return true;
}

bool C166FoldLoads::foldLoad(MachineInstr &L) {
  std::optional<Load> Ld = loadOf(L);
  if (!Ld)
    return false;
  Register V = L.getOperand(0).getReg();
  if (!V.isVirtual() || V == Ld->Ptr || !canUsePointer(Ld->Ptr))
    return false;
  if (Ld->PostInc && !TRI->getCommonSubClass(MRI->getRegClass(Ld->WB),
                                             &C166::GPRIRegClass))
    return false;
  bool Volatile = L.hasOrderedMemoryRef();
  MachineBasicBlock &MBB = *L.getParent();

  // The instructions after L in its block up to the first that may change
  // memory, and whether there is one.
  SmallPtrSet<MachineInstr *, 16> Reach;
  bool Clobbered = false;
  for (auto I = std::next(L.getIterator()); I != MBB.end(); ++I) {
    if (clobbers(*I, Volatile)) {
      Clobbered = true;
      break;
    }
    Reach.insert(&*I);
  }

  SmallVector<MachineInstr *, 4> Uses;
  for (MachineInstr &U : MRI->use_nodbg_instructions(V))
    if (!is_contained(Uses, &U))
      Uses.push_back(&U);
  if (Uses.empty())
    return false;

  auto Commit = [&](MachineInstr &U) {
    fold(U, V, *Ld, L, true);
    U.eraseFromParent();
  };
  auto Constrain = [&]() {
    MRI->constrainRegClass(Ld->Ptr, &C166::GPRIRegClass);
    if (Ld->PostInc)
      MRI->constrainRegClass(Ld->WB, &C166::GPRIRegClass);
  };

  // Every use folds: the load goes. A far read costs an EXTP/EXTS, so
  // only one use then; a [Rw+] steps once, so only one use too.
  bool AllFold = all_of(Uses, [&](MachineInstr *U) {
    return Reach.count(U) && fold(*U, V, *Ld, L, false);
  });
  if (AllFold && (Uses.size() == 1 || (!Ld->Seg && !Ld->PostInc))) {
    if (Ld->PostInc) {
      // Nothing between may use the stepped pointer.
      for (MachineInstr *I = L.getNextNode(); I != Uses[0];
           I = I->getNextNode())
        if (I->readsRegister(Ld->WB, TRI))
          return false;
    }
    Constrain();
    for (MachineInstr *U : Uses)
      Commit(*U);
    L.eraseFromParent();
    return true;
  }
  if (Ld->PostInc || Clobbered)
    return false;

  // The compare that ends the block, with the other uses in one successor
  // the load can move to.
  MachineBasicBlock::iterator TI = MBB.getFirstTerminator();
  if (TI == MBB.end() || !is_contained(Uses, &*TI) || !Reach.count(&*TI) ||
      !isCompare(TI->getOpcode()) || !fold(*TI, V, *Ld, L, false))
    return false;
  MachineInstr *T = &*TI;
  MachineBasicBlock *Sink = nullptr;
  // The blocks the value is used in after this one. An extension of it
  // here (MOVBZ, which Machine Sinking would move later) whose value is
  // used only after this block moves with the load.
  SmallVector<MachineInstr *, 2> Exts;
  SmallVector<MachineBasicBlock *, 4> UseBlocks;
  for (MachineInstr *U : Uses) {
    if (U == T)
      continue;
    if (U->isPHI())
      return false;
    if (U->getParent() != &MBB) {
      UseBlocks.push_back(U->getParent());
      continue;
    }
    if ((U->getOpcode() != C166::MOVBZ && U->getOpcode() != C166::MOVBS) ||
        !Reach.count(U) || U->getOperand(1).getSubReg())
      return false;
    for (MachineInstr &E : MRI->use_nodbg_instructions(U->getOperand(0).getReg())) {
      if (E.isPHI() || E.getParent() == &MBB)
        return false;
      UseBlocks.push_back(E.getParent());
    }
    Exts.push_back(U);
  }
  for (MachineBasicBlock *S : MBB.successors()) {
    if (S == &MBB || S->pred_size() != 1)
      continue;
    if (all_of(UseBlocks,
               [&](MachineBasicBlock *B) { return MDT->dominates(S, B); })) {
      Sink = S;
      break;
    }
  }
  if (!Sink && Uses.size() > 1)
    return false;
  // The load moved past the block keeps its pointer alive there: only if
  // something after the block uses the pointer anyway (else a loop that
  // steps the pointer after the load has to copy it in every step).
  if (Sink && none_of(MRI->use_nodbg_instructions(Ld->Ptr),
                      [&](MachineInstr &I) { return I.getParent() != &MBB; }))
    return false;
  // A far read is an EXTP/EXTS more: only to take it out of a loop.
  if (Ld->Seg) {
    MachineLoop *Loop = MLI->getLoopFor(&MBB);
    if (!Loop || (Sink && Loop->contains(Sink)))
      return false;
  }

  Constrain();
  Commit(*T);
  MachineInstr *NewT = &*MBB.getFirstTerminator();
  // A compare of the same in the successor, before anything there may
  // change memory: the same memory compare, which is then left out.
  for (MachineInstr *U : Uses) {
    if (U == T)
      continue;
    MachineBasicBlock *B = U->getParent();
    if (B != Sink || &*B->getFirstTerminator() != U || !isCompare(U->getOpcode()))
      continue;
    if (any_of(make_range(B->begin(), MachineBasicBlock::iterator(U)),
               [&](MachineInstr &I) { return clobbers(I, Volatile); }))
      continue;
    MachineInstr *New = fold(*U, V, *Ld, L, true);
    if (!New)
      continue;
    bool Same = New->getOpcode() == NewT->getOpcode();
    unsigned N = New->getNumExplicitOperands();
    for (unsigned I = 0; Same && I + 2 < N; ++I)
      Same = New->getOperand(I).isIdenticalTo(NewT->getOperand(I));
    if (Same)
      U->eraseFromParent();
    else
      New->eraseFromParent();
  }
  if (MRI->use_nodbg_empty(V)) {
    L.eraseFromParent();
    return true;
  }
  MachineBasicBlock::iterator At = Sink->SkipPHIsAndLabels(Sink->begin());
  L.removeFromParent();
  Sink->insert(At, &L);
  for (MachineInstr *E : Exts) {
    E->removeFromParent();
    Sink->insert(At, E);
  }
  return true;
}

/// A zero-extended byte, or a value whose low byte a CMPB compared.
static bool isZextByte(MachineRegisterInfo &MRI, Register R) {
  MachineInstr *D = R.isVirtual() ? MRI.getVRegDef(R) : nullptr;
  if (!D)
    return false;
  switch (D->getOpcode()) {
  case C166::MOVBZ:
  case C166::MOVBZra:
  case C166::FLDfbz:
  case C166::FLDhbz:
  case C166::MOVBZrpi:
    return true;
  case TargetOpcode::COPY:
    return !D->getOperand(1).getSubReg() &&
           isZextByte(MRI, D->getOperand(1).getReg());
  default:
    return false;
  }
}

/// Whether X, a word, is the byte X2 zero-extended.
static bool sameByte(MachineRegisterInfo &MRI, Register X, Register X2) {
  if (!X.isVirtual() || !X2.isVirtual())
    return false;
  if (X == X2)
    return isZextByte(MRI, X);
  MachineInstr *D = MRI.getVRegDef(X);
  return D && D->getOpcode() == C166::MOVBZ && !D->getOperand(1).getSubReg() &&
         D->getOperand(1).getReg() == X2;
}

/// A word compare (unsigned or equality) of zero-extended bytes that the
/// one predecessor compared with CMPB just before: the same CMPB, so that
/// the assembly printer can leave it out.
bool C166FoldLoads::byteCompares(MachineFunction &MF) {
  bool Changed = false;
  for (MachineBasicBlock &B : MF) {
    if (B.pred_size() != 1 || *B.pred_begin() == &B)
      continue;
    MachineBasicBlock &P = **B.pred_begin();
    auto PT = P.getFirstTerminator(), T = B.getFirstTerminator();
    // Only after a byte compare (not a JMP, which has one operand).
    if (PT == P.end() || T == B.end() ||
        (PT->getOpcode() != C166::BRCCBrr && PT->getOpcode() != C166::BRCCBri))
      continue;
    unsigned CC = T->getOpcode() == C166::BRCCrr || T->getOpcode() == C166::BRCCri
                      ? T->getOperand(2).getImm()
                      : C166CC::N;
    switch (CC) {
    case C166CC::EQ: case C166CC::NE: case C166CC::ULT: case C166CC::UGE:
    case C166CC::UGT: case C166CC::ULE:
      break;
    default:
      continue;
    }
    // The predecessor's branch a CMPB (not a JMP or an indirect jump, whose
    // operands are others).
    if (PT->getOpcode() != C166::BRCCBrr && PT->getOpcode() != C166::BRCCBri)
      continue;
    const MachineOperand &A = T->getOperand(0), &Bo = T->getOperand(1);
    const MachineOperand &PA = PT->getOperand(0), &PB = PT->getOperand(1);
    if (!A.isReg() || A.getSubReg() || !PA.isReg() || PA.getSubReg())
      continue;
    std::optional<unsigned> NewCC;
    if (T->getOpcode() == C166::BRCCrr && PT->getOpcode() == C166::BRCCBrr) {
      if (Bo.getSubReg() || PB.getSubReg())
        continue;
      if (sameByte(*MRI, A.getReg(), PA.getReg()) &&
          sameByte(*MRI, Bo.getReg(), PB.getReg()))
        NewCC = CC;
      else if (sameByte(*MRI, A.getReg(), PB.getReg()) &&
               sameByte(*MRI, Bo.getReg(), PA.getReg()))
        NewCC = C166CC::swap(CC);
    } else if (T->getOpcode() == C166::BRCCri &&
               PT->getOpcode() == C166::BRCCBri && Bo.isImm() && PB.isImm() &&
               (Bo.getImm() & 0xFFFF) < 256 &&
               (Bo.getImm() & 0xFFFF) == (PB.getImm() & 0xFFFF) &&
               sameByte(*MRI, A.getReg(), PA.getReg())) {
      NewCC = CC;
    }
    if (!NewCC)
      continue;
    MachineInstrBuilder MIB =
        BuildMI(B, T, T->getDebugLoc(), TII->get(PT->getOpcode()))
            .add(PA)
            .add(PB)
            .addImm(*NewCC)
            .add(T->getOperand(3));
    if (T->registerDefIsDead(C166::PSW, TRI))
      MIB->addRegisterDead(C166::PSW, TRI);
    for (const MachineOperand &MO : {PA, PB})
      if (MO.isReg())
        MRI->clearKillFlags(MO.getReg());
    // The extensions the word compare read, now unused (their flag result
    // keeps Dead Machine Instruction Elimination from removing them).
    SmallVector<Register, 2> Old;
    for (const MachineOperand &MO : {A, Bo})
      if (MO.isReg())
        Old.push_back(MO.getReg());
    T->eraseFromParent();
    for (Register R : Old) {
      MachineInstr *D = R.isVirtual() ? MRI->getVRegDef(R) : nullptr;
      if (D && D->getOpcode() == C166::MOVBZ && MRI->use_nodbg_empty(R))
        D->eraseFromParent();
    }
    Changed = true;
  }
  return Changed;
}

/// A byte read from a named address in one block and zero- or sign-extended
/// only in the block after it (IR hoisted the load over the branch between,
/// so instruction selection saw the two apart): MOVBZ Rw, mem in its place,
/// as when they are together (MOVB RL4, x; ... MOVBZ R4, RL4 -> MOVBZ R4, x).
static bool extendLoads(MachineFunction &MF, MachineRegisterInfo &MRI,
                        const TargetInstrInfo &TII) {
  SmallVector<MachineInstr *, 8> Exts;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if ((MI.getOpcode() == C166::MOVBZ || MI.getOpcode() == C166::MOVBS) &&
          MI.getOperand(1).isReg() && MI.getOperand(1).getReg().isVirtual() &&
          !MI.getOperand(1).getSubReg())
        Exts.push_back(&MI);
  bool Changed = false;
  for (MachineInstr *E : Exts) {
    Register B = E->getOperand(1).getReg();
    MachineInstr *L = MRI.getVRegDef(B);
    // Through a copy to another byte register class.
    MachineInstr *Copy = nullptr;
    if (L && L->isCopy() && MRI.hasOneNonDBGUse(B) &&
        L->getOperand(1).getReg().isVirtual() && !L->getOperand(1).getSubReg()) {
      Copy = L;
      B = L->getOperand(1).getReg();
      L = MRI.getVRegDef(B);
    }
    if (!L || L->getOpcode() != C166::MOVBra || !MRI.hasOneNonDBGUse(B) ||
        L->hasOrderedMemoryRef() ||
        (Copy && !MRI.hasOneNonDBGUse(Copy->getOperand(0).getReg())))
      continue;
    MachineBasicBlock *LB = L->getParent(), *EB = E->getParent();
    if (LB == EB || EB->pred_size() != 1 || *EB->pred_begin() != LB)
      continue;
    auto Clobbers = [](const MachineInstr &I) {
      return I.mayStore() || I.isCall() || I.hasUnmodeledSideEffects();
    };
    bool Safe = true;
    for (auto I = std::next(L->getIterator()); I != LB->end() && Safe; ++I)
      Safe = !Clobbers(*I);
    for (auto I = EB->begin(); I != E->getIterator() && Safe; ++I)
      Safe = !Clobbers(*I);
    if (!Safe)
      continue;
    bool Signed = E->getOpcode() == C166::MOVBS;
    MachineInstr *N =
        BuildMI(*EB, E, E->getDebugLoc(),
                TII.get(Signed ? C166::MOVBSra : C166::MOVBZra),
                E->getOperand(0).getReg())
            .add(L->getOperand(1))
            .cloneMemRefs(*L);
    if (E->registerDefIsDead(C166::PSW, MRI.getTargetRegisterInfo()))
      N->addRegisterDead(C166::PSW, MRI.getTargetRegisterInfo());
    E->eraseFromParent();
    if (Copy)
      Copy->eraseFromParent();
    L->eraseFromParent();
    Changed = true;
  }
  return Changed;
}

bool C166FoldLoads::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  MRI = &MF.getRegInfo();
  TII = MF.getSubtarget().getInstrInfo();
  TRI = MF.getSubtarget().getRegisterInfo();
  MDT = &getAnalysis<MachineDominatorTreeWrapperPass>().getDomTree();
  MLI = &getAnalysis<MachineLoopInfoWrapperPass>().getLI();
  HasCalls = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      HasCalls |= MI.isCall();

  bool Changed = extendLoads(MF, *MRI, *TII);
  Changed |= byteCompares(MF);
  SmallVector<MachineInstr *, 32> Loads;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (loadOf(MI))
        Loads.push_back(&MI);
  for (MachineInstr *L : Loads)
    Changed |= foldLoad(*L);
  return Changed;
}

FunctionPass *llvm::createC166FoldLoads() { return new C166FoldLoads(); }
