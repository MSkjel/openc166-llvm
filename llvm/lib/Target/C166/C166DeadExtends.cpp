//===-- C166DeadExtends.cpp - Byte extensions nothing reads the top of ----===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// MOVBZ Rw, RLw (MOVBS) makes the word of a byte: a PHI of a byte read and a
// constant, stored as a byte after the join, keeps it although only RLw is
// read before Rw is written again:
//
//   MOVB RL4, [R5+#1601] / MOVBZ R4, RL4  join: MOVB conf_vs, RL4
//
// After register allocation, an extension of a register into itself whose
// flags nothing reads goes when no path from it reads the high byte (or
// the word) before writing it.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166InstrInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166MCTargetDesc.h"
#include "C166RegisterInfo.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"

using namespace llvm;

namespace {

class C166DeadExtends : public MachineFunctionPass {
public:
  static char ID;
  C166DeadExtends() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 byte extensions nothing reads the top of";
  }
  bool runOnMachineFunction(MachineFunction &MF) override;
};

} // namespace

char C166DeadExtends::ID = 0;

enum class Fate { Read, Dead, Unknown };

/// What the instruction does with W outside its low byte L: reads it (or
/// the flags MOVBZ set, through a word compare), writes all of it first.
enum class ByteKind { None, Byte, Extend };

/// Byte instructions, whose register operands are their low bytes: MOVB,
/// CMPB, ADDB and the like (a write leaves the high byte), and MOVBZ/MOVBS
/// (a write of the whole word from a byte).
static ByteKind byteKind(const MachineInstr &MI, const TargetInstrInfo *TII) {
  StringRef N = TII->getName(MI.getOpcode());
  if (N.starts_with("MOVBZ") || N.starts_with("MOVBS"))
    return ByteKind::Extend;
  for (StringRef P : {"MOVB", "CMPB", "ADDB", "SUBB", "ANDB", "ORB", "XORB",
                      "BRCCB", "NEGB", "CPLB"})
    if (N.starts_with(P))
      return ByteKind::Byte;
  return ByteKind::None;
}

static bool isByteOperand(const MachineInstr &MI, unsigned Idx,
                          const TargetInstrInfo *TII) {
  if (Idx >= MI.getDesc().getNumOperands())
    return false;
  const TargetRegisterClass *RC = TII->getRegClass(MI.getDesc(), Idx);
  return RC == &C166::GPRLRegClass;
}

static Fate fateAt(const MachineInstr &MI, Register W, Register L,
                   const TargetRegisterInfo *TRI) {
  const TargetInstrInfo *TII = MI.getMF()->getSubtarget().getInstrInfo();
  ByteKind Kind = byteKind(MI, TII);
  for (const MachineOperand &O : MI.operands()) {
    if (O.isRegMask() && O.clobbersPhysReg(W))
      continue; // checked after the uses
    if (!O.isReg() || !O.getReg() || !O.readsReg())
      continue;
    if (O.getReg() == L || !TRI->regsOverlap(O.getReg(), W))
      continue;
    // A byte instruction's byte operand (GPRL, printed as its low byte)
    // reads RLw, though Rw is written there after coalescing (MOVB x, R4
    // stores RL4); an address register ([R4+#d], GPR) is a word read.
    if (O.getReg() == W && !O.isImplicit() && Kind != ByteKind::None &&
        isByteOperand(MI, O.getOperandNo(), TII))
      continue;
    return Fate::Read;
  }
  if (MI.isReturn() || MI.isCall() || MI.hasUnmodeledSideEffects())
    for (const MachineOperand &O : MI.operands())
      if (O.isReg() && O.isImplicit() && O.isUse() &&
          TRI->regsOverlap(O.getReg(), W))
        return Fate::Read;
  for (const MachineOperand &O : MI.operands()) {
    if (O.isRegMask() && O.clobbersPhysReg(W))
      return Fate::Dead;
    if (O.isReg() && O.isDef() && !O.getSubReg() &&
        !(Kind == ByteKind::Byte && isByteOperand(MI, O.getOperandNo(), TII)) &&
        TRI->isSuperRegisterEq(W, O.getReg()) && !MI.readsRegister(W, TRI))
      return Fate::Dead;
  }
  if (MI.isReturn())
    return Fate::Dead; // the high byte of a value not returned
  return Fate::Unknown;
}

/// Whether some path from I on reads W's high byte before writing W.
static bool highRead(MachineBasicBlock &MBB, MachineBasicBlock::iterator I,
                     Register W, Register L, const TargetRegisterInfo *TRI,
                     SmallPtrSetImpl<MachineBasicBlock *> &Seen,
                     unsigned &Budget) {
  for (; I != MBB.end(); ++I) {
    if (I->isDebugInstr())
      continue;
    if (!Budget--)
      return true;
    switch (fateAt(*I, W, L, TRI)) {
    case Fate::Read:
      return true;
    case Fate::Dead:
      return false;
    case Fate::Unknown:
      break;
    }
  }
  for (MachineBasicBlock *S : MBB.successors()) {
    bool Live = false;
    for (MCRegAliasIterator A(W, TRI, true); A.isValid() && !Live; ++A)
      Live = S->isLiveIn(*A);
    if (!Live)
      continue;
    if (!Seen.insert(S).second)
      continue;
    if (highRead(*S, S->begin(), W, L, TRI, Seen, Budget))
      return true;
  }
  return false;
}

/// A word or byte read from x, plus or minus 1, stored back to x with
/// nothing reading the register after: SUB x, ONES (x + 1) or ADD x, ONES
/// (x - 1), SUBB/ADDB for a byte; the read goes too where nothing else
/// read it:
///   MOVBZ R4, x / CMP R4, #4 / ... / ADD R4, #1 / MOVB x, RL4
///   -> MOVBZ R4, x / CMP R4, #4 / ... / SUBB x, ONES
static bool memIncrements(MachineFunction &MF, const TargetRegisterInfo *TRI) {
  const TargetInstrInfo *TII = MF.getSubtarget().getInstrInfo();
  bool Changed = false;
  // (Collected first: a rewrite erases the store after the ADD.)
  SmallVector<MachineInstr *, 16> Adds;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if ((MI.getOpcode() == C166::ADDri || MI.getOpcode() == C166::SUBri) &&
          MI.getOperand(2).isImm())
        Adds.push_back(&MI);
  for (MachineInstr *AI : Adds) {
      MachineInstr &MI = *AI;
      MachineBasicBlock &MBB = *MI.getParent();
      unsigned Opc = MI.getOpcode();
      int64_t K = MI.getOperand(2).getImm() & 0xFFFF;
      if (K != 1 && K != 0xFFFF)
        continue;
      bool Plus = (Opc == C166::ADDri) == (K == 1);
      int PSW = MI.findRegisterDefOperandIdx(C166::PSW, TRI);
      if (PSW < 0 || !MI.getOperand(PSW).isDead())
        continue;
      Register R = MI.getOperand(0).getReg();
      // The store right after, of R (or its low byte), R dead there.
      MachineInstr *St = MI.getNextNode();
      while (St && St->isDebugInstr())
        St = St->getNextNode();
      if (!St || (St->getOpcode() != C166::MOVar && St->getOpcode() != C166::MOVBar))
        continue;
      bool Byte = St->getOpcode() == C166::MOVBar;
      const MachineOperand &SV = St->getOperand(1);
      if (!SV.isReg() ||
          (SV.getReg() != R && SV.getReg() != TRI->getSubReg(R, sub_lo)))
        continue;
      // R needed after the store: SUB x, ONES and R read again from x (that
      // read sets the Z and N the store's MOV would have), where that saves
      // the first read (--t != 0: ADD t, ONES / MOV R4, t / JMP cc_EQ).
      bool Reload = !SV.isKill();
      int SPSW = St->findRegisterDefOperandIdx(C166::PSW, TRI);
      if (!Reload && SPSW >= 0 && !St->getOperand(SPSW).isDead())
        continue;
      // R's value: a read of the same address earlier in the block, with no
      // write of R or of memory between.
      MachineInstr *Ld = nullptr;
      bool Reads = false; // R read between the load and the ADD
      MachineBasicBlock *In = &MBB;
      MachineInstr *Next = MI.getPrevNode();
      for (;;) {
        // On into the one predecessor (the read before the compare that
        // branched here; its branch may read R, so the read is kept).
        if (!Next) {
          if (In->pred_size() != 1 || *In->pred_begin() == In ||
              (*In->pred_begin())->empty())
            break;
          In = *In->pred_begin();
          Next = &In->back();
          Reads = true;
        }
        MachineInstr *P = Next;
        Next = P->getPrevNode();
        if (P->isDebugInstr())
          continue;
        if (P->modifiesRegister(R, TRI)) {
          unsigned LO = P->getOpcode();
          bool IsLoad = Byte ? (LO == C166::MOVBZra || LO == C166::MOVBSra ||
                                LO == C166::MOVBra)
                             : LO == C166::MOVra;
          if (IsLoad && P->getOperand(1).isIdenticalTo(St->getOperand(0)) &&
              !P->hasOrderedMemoryRef() && !St->hasOrderedMemoryRef())
            Ld = P;
          break;
        }
        if (P->mayStore() || P->isCall() || P->hasUnmodeledSideEffects())
          break;
        if (P->readsRegister(R, TRI))
          Reads = true;
      }
      if (!Ld || (Reload && (Reads || Ld->getParent() != &MBB)))
        continue;
      if (Reload) {
        // Only where the first read goes (its flags unused).
        int LP = Ld->findRegisterDefOperandIdx(C166::PSW, TRI);
        if (LP >= 0 && !Ld->getOperand(LP).isDead())
          continue;
      }
      unsigned NewOpc = Byte ? (Plus ? C166::SUBBaO : C166::ADDBaO)
                             : (Plus ? C166::SUBaO : C166::ADDaO);
      MachineInstr *New =
          BuildMI(MBB, *St, St->getDebugLoc(), TII->get(NewOpc))
              .add(St->getOperand(0))
              .cloneMemRefs(*St);
      New->addRegisterDead(C166::PSW, TRI);
      if (Reload) {
        MachineInstr *Again =
            BuildMI(MBB, *St, St->getDebugLoc(), TII->get(Ld->getOpcode()),
                    Ld->getOperand(0).getReg())
                .add(St->getOperand(0))
                .cloneMemRefs(*Ld);
        if (SPSW < 0 || St->getOperand(SPSW).isDead())
          Again->addRegisterDead(C166::PSW, TRI);
      }
      St->eraseFromParent();
      MI.eraseFromParent();
      // The read, if nothing else used it (and its flags are dead).
      int LPSW = Ld->findRegisterDefOperandIdx(C166::PSW, TRI);
      if (!Reads && (LPSW < 0 || Ld->getOperand(LPSW).isDead()))
        Ld->eraseFromParent();
      Changed = true;
    }
  return Changed;
}

/// MOV R, #1 (or #0FFFFH) / ADD R, x / MOV x, R (the load folded into the
/// ADD): SUB x, ONES (ADD x, ONES), and R read again from x where it is
/// needed after.
static bool memIncrementsFolded(MachineFunction &MF,
                                const TargetRegisterInfo *TRI) {
  const TargetInstrInfo *TII = MF.getSubtarget().getInstrInfo();
  SmallVector<MachineInstr *, 8> Adds;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == C166::ADDra)
        Adds.push_back(&MI);
  bool Changed = false;
  for (MachineInstr *A : Adds) {
    MachineBasicBlock &MBB = *A->getParent();
    Register R = A->getOperand(0).getReg();
    MachineInstr *K = A->getPrevNode();
    MachineInstr *St = A->getNextNode();
    if (!K || !St || K->getOpcode() != C166::MOVri || !K->getOperand(1).isImm() ||
        K->getOperand(0).getReg() != R || St->getOpcode() != C166::MOVar ||
        !St->getOperand(1).isReg() || St->getOperand(1).getReg() != R ||
        !St->getOperand(0).isIdenticalTo(A->getOperand(2)) ||
        A->hasOrderedMemoryRef() || St->hasOrderedMemoryRef())
      continue;
    int64_t V = K->getOperand(1).getImm() & 0xFFFF;
    if (V != 1 && V != 0xFFFF)
      continue;
    int APSW = A->findRegisterDefOperandIdx(C166::PSW, TRI);
    if (APSW < 0 || !A->getOperand(APSW).isDead())
      continue;
    bool Reload = !St->getOperand(1).isKill();
    int SPSW = St->findRegisterDefOperandIdx(C166::PSW, TRI);
    if (!Reload && SPSW >= 0 && !St->getOperand(SPSW).isDead())
      continue;
    MachineInstr *New = BuildMI(MBB, *St, St->getDebugLoc(),
                                TII->get(V == 1 ? C166::SUBaO : C166::ADDaO))
                            .add(St->getOperand(0))
                            .cloneMemRefs(*St);
    New->addRegisterDead(C166::PSW, TRI);
    if (Reload) {
      MachineInstr *Again =
          BuildMI(MBB, *St, St->getDebugLoc(), TII->get(C166::MOVra), R)
              .add(St->getOperand(0))
              .cloneMemRefs(*A);
      if (SPSW < 0 || St->getOperand(SPSW).isDead())
        Again->addRegisterDead(C166::PSW, TRI);
    }
    St->eraseFromParent();
    A->eraseFromParent();
    K->eraseFromParent();
    Changed = true;
  }
  return Changed;
}

/// JMP cc_UC to a block that only returns: the return itself (RET, RETS
/// or RETI; 2 bytes, where JMP takes 4, and no jump at run time). Before
/// branch relaxation (Relax) also a short epilogue (MaxInstrs: two restores
/// and the return, at most 4 bytes more than the JMPR it replaces), but not
/// after a bit test in the block: relaxing it needs the block analyzable,
/// which a return there is not (the pass after relaxation takes those).
static bool returnJumps(MachineFunction &MF, const TargetInstrInfo *TII,
                        unsigned MaxInstrs, bool Relax) {
  bool Changed = false;
  SmallPtrSet<MachineBasicBlock *, 4> Copied;
  for (MachineBasicBlock &MBB : MF) {
    MachineBasicBlock::iterator T = MBB.getLastNonDebugInstr();
    if (T == MBB.end() || T->getOpcode() != C166::JMP ||
        !T->getOperand(0).isMBB())
      continue;
    if (Relax && any_of(MBB.terminators(), [&](const MachineInstr &I) {
          return I.isConditionalBranch() &&
                 !TII->isBranchOffsetInRange(I.getOpcode(), INT32_MAX);
        }))
      continue;
    MachineBasicBlock *Dest = T->getOperand(0).getMBB();
    if (Dest == &MBB || !Dest->succ_empty())
      continue;
    SmallVector<const MachineInstr *, 4> Tail;
    for (const MachineInstr &I : *Dest)
      if (!I.isDebugInstr())
        Tail.push_back(&I);
    if (Tail.empty() || Tail.size() > MaxInstrs || !Tail.back()->isReturn() ||
        any_of(Tail, [](const MachineInstr *I) {
          return I->isNotDuplicable() || I->isInlineAsm();
        }))
      continue;
    for (const MachineInstr *I : Tail)
      MBB.insert(T, MF.CloneMachineInstr(I));
    T->eraseFromParent();
    MBB.removeSuccessor(Dest);
    Copied.insert(Dest);
    Changed = true;
  }
  // A return block only jumps reached is left to none.
  for (MachineBasicBlock *B : Copied)
    if (B->pred_empty() && B != &MF.front())
      B->eraseFromParent();
  return Changed;
}

bool C166DeadExtends::runOnMachineFunction(MachineFunction &MF) {
  if (!MF.getRegInfo().tracksLiveness())
    return false;
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  bool Changed = memIncrements(MF, TRI);
  Changed |= memIncrementsFolded(MF, TRI);
  Changed |= returnJumps(MF, MF.getSubtarget().getInstrInfo(),
                         MF.getFunction().hasMinSize() ? 1 : 3, true);
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : make_early_inc_range(MBB)) {
      if (MI.getOpcode() != C166::MOVBZ && MI.getOpcode() != C166::MOVBS)
        continue;
      // (The source is RLw, or Rw itself after coalescing.)
      Register W = MI.getOperand(0).getReg(), S = MI.getOperand(1).getReg();
      if (!W.isPhysical() || (S != W && TRI->getSubReg(W, sub_lo) != S.asMCReg()))
        continue;
      Register L = TRI->getSubReg(W, sub_lo);
      // Its flags read by nothing.
      int PSW = MI.findRegisterDefOperandIdx(C166::PSW, TRI);
      if (PSW < 0 || !MI.getOperand(PSW).isDead())
        continue;
      SmallPtrSet<MachineBasicBlock *, 8> Seen;
      unsigned Budget = 200;
      if (highRead(MBB, std::next(MI.getIterator()), W, L, TRI, Seen, Budget))
        continue;
      MI.eraseFromParent();
      Changed = true;
    }
  return Changed;
}

FunctionPass *llvm::createC166DeadExtends() { return new C166DeadExtends(); }

namespace {
/// After branch relaxation, which turns a bit test out of range of a
/// return block into a test over JMP cc_UC to it: the return there.
class C166ReturnJumps : public MachineFunctionPass {
public:
  static char ID;
  C166ReturnJumps() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override { return "C166 jumps to returns"; }
  bool runOnMachineFunction(MachineFunction &MF) override {
    return returnJumps(MF, MF.getSubtarget().getInstrInfo(), 1, false);
  }
};
} // namespace
char C166ReturnJumps::ID = 0;

FunctionPass *llvm::createC166ReturnJumps() { return new C166ReturnJumps(); }
