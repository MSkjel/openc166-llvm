//===-- C166FlagBranches.cpp - Branches on the flags of MULU and BCMP -----===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// MUL and MULU set Z when the whole 32-bit product is zero. A branch on
// whether a 16x16->32 product is zero, which selection leaves as
//
//   %lo, %hi = MULU32 %a, %b
//   %t = ORrr %lo, %hi
//   BRCCri %t, 0, cc_EQ, %bb.zero
//
// becomes MULU a, b; JMP cc_EQ (the MULUBRZ pseudo), as in hand-written
// interpolation code. The product stays in MDH:MDL: the non-zero successor
// reads the halves it needs first thing, and where the product was zero
// both halves are 0, which is set before the multiply.
//
// And a JB/JNB on bit b of x ^ (x >> n) (or x << n) tests whether two bits
// of x differ, which BCMP x.b1, x.b2 puts in N: BCMP + JMP cc_N (BCMPBR),
// without working out the XOR. And a branch on a _Bool result in USR0 is
// JB/JNB USR0.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166InstrInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "MCTargetDesc/C166MCTargetDesc.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/MachineSSAUpdater.h"

using namespace llvm;

namespace {

class C166FlagBranches : public MachineFunctionPass {
public:
  static char ID;
  C166FlagBranches() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 branches on the flags of MULU and BCMP";
  }
  bool runOnMachineFunction(MachineFunction &MF) override;

private:
  bool mulBranch(MachineBasicBlock &MBB);
  bool bitsDiffer(MachineInstr &Xor);
  MachineRegisterInfo *MRI = nullptr;
  const TargetInstrInfo *TII = nullptr;
};

} // namespace

char C166FlagBranches::ID = 0;

/// R itself, or the register it is a copy of, with the copies on the way.
static Register throughCopies(MachineRegisterInfo &MRI, Register R,
                              SmallVectorImpl<MachineInstr *> &Copies) {
  while (R.isVirtual()) {
    MachineInstr *Def = MRI.getVRegDef(R);
    if (!Def || !Def->isCopy() || !Def->getOperand(1).getReg().isVirtual() ||
        Def->getOperand(1).getSubReg() || !MRI.hasOneNonDBGUse(R))
      break;
    Copies.push_back(Def);
    R = Def->getOperand(1).getReg();
  }
  return R;
}

/// JB/JNB t.b with t = x ^ (x >> n): BCMP x.(b + n), x.b; JMP cc_N/cc_NN.
/// Every use of t must be such a jump (they may be in different blocks, as
/// for the two sides of a saturation); the XOR and the shift then go.
/// Several jumps only when not optimising for size.
bool C166FlagBranches::bitsDiffer(MachineInstr &Xor) {
  Register T = Xor.getOperand(0).getReg();
  if (!T.isVirtual())
    return false;
  SmallVector<MachineInstr *, 4> Copies;
  Register P = throughCopies(*MRI, Xor.getOperand(1).getReg(), Copies);
  Register Q = throughCopies(*MRI, Xor.getOperand(2).getReg(), Copies);
  if (!P.isVirtual() || !Q.isVirtual())
    return false;
  // One side is x shifted by n: the other bit for bit b, if there is one.
  MachineInstr *Sh = nullptr;
  Register X;
  auto IsShiftOf = [&](Register S, Register Y) {
    MachineInstr *D = MRI->getVRegDef(S);
    if (!D || !MRI->hasOneNonDBGUse(S))
      return false;
    unsigned Opc = D->getOpcode();
    if ((Opc != C166::SHRri && Opc != C166::SHLri && Opc != C166::ASHRri) ||
        (D->getOperand(2).getImm() & 15) == 0)
      return false;
    SmallVector<MachineInstr *, 2> Inner;
    if (throughCopies(*MRI, D->getOperand(1).getReg(), Inner) != Y)
      return false;
    Copies.append(Inner.begin(), Inner.end());
    Copies.push_back(D);
    Sh = D;
    X = Y;
    return true;
  };
  if (!IsShiftOf(P, Q) && !IsShiftOf(Q, P))
    return false;
  unsigned N = Sh->getOperand(2).getImm() & 15;
  auto OtherBit = [&](unsigned Bit) -> std::optional<unsigned> {
    switch (Sh->getOpcode()) {
    case C166::SHLri:
      return Bit >= N ? std::optional<unsigned>(Bit - N) : std::nullopt;
    case C166::SHRri:
      return Bit + N <= 15 ? std::optional<unsigned>(Bit + N) : std::nullopt;
    default:
      return std::min(Bit + N, 15u);
    }
  };

  // The jumps on bits of t, each perhaps through one copy.
  SmallVector<std::pair<MachineInstr *, MachineInstr *>, 2> Jumps;
  for (MachineInstr &U : MRI->use_nodbg_instructions(T)) {
    MachineInstr *J = &U, *Copy = nullptr;
    if (U.isCopy()) {
      Register C = U.getOperand(0).getReg();
      if (!C.isVirtual() || !MRI->hasOneNonDBGUse(C))
        return false;
      Copy = &U;
      J = &*MRI->use_instr_nodbg_begin(C);
    }
    if ((J->getOpcode() != C166::JBr && J->getOpcode() != C166::JNBr) ||
        J->getOperand(0).getSubReg() ||
        !OtherBit(J->getOperand(1).getImm()))
      return false;
    Jumps.push_back({J, Copy});
  }
  // BCMP + JMP is 4 bytes more than JB, the XOR and the shift 4 less: with
  // more than one jump it is faster but larger.
  if (Jumps.empty() ||
      (Jumps.size() > 1 && Xor.getMF()->getFunction().hasOptSize()))
    return false;

  MRI->clearKillFlags(X);
  for (auto [J, Copy] : Jumps) {
    unsigned Bit = J->getOperand(1).getImm();
    BuildMI(*J->getParent(), J, J->getDebugLoc(), TII->get(C166::BCMPBR))
        .addReg(X)
        .addImm(*OtherBit(Bit))
        .addImm(Bit)
        .addImm(J->getOpcode() == C166::JBr ? C166CC::N : C166CC::NN)
        .add(J->getOperand(2));
    J->eraseFromParent();
    if (Copy)
      Copy->eraseFromParent();
  }
  Xor.eraseFromParent();
  // The shift and copies, once nothing reads them (each may free another).
  for (bool Erased = true; Erased;) {
    Erased = false;
    for (MachineInstr *&C : Copies)
      if (C && MRI->use_nodbg_empty(C->getOperand(0).getReg())) {
        C->eraseFromParent();
        C = nullptr;
        Erased = true;
      }
  }
  return true;
}

bool C166FlagBranches::mulBranch(MachineBasicBlock &MBB) {
  MachineBasicBlock::iterator T = MBB.getFirstTerminator();
  if (T == MBB.end() || T->getOpcode() != C166::BRCCri ||
      !T->getOperand(0).isReg() || !T->getOperand(1).isImm() ||
      T->getOperand(1).getImm() != 0)
    return false;
  unsigned CC = T->getOperand(2).getImm();
  if (CC != C166CC::EQ && CC != C166CC::NE)
    return false;
  Register TReg = T->getOperand(0).getReg();
  if (!TReg.isVirtual() || !MRI->hasOneNonDBGUse(TReg))
    return false;
  MachineInstr *Or = MRI->getVRegDef(TReg);
  if (!Or || Or->getOpcode() != C166::ORrr || Or->getParent() != &MBB)
    return false;

  SmallVector<MachineInstr *, 4> Copies;
  Register X = throughCopies(*MRI, Or->getOperand(1).getReg(), Copies);
  Register Y = throughCopies(*MRI, Or->getOperand(2).getReg(), Copies);
  if (!X.isVirtual() || !Y.isVirtual() || X == Y)
    return false;
  MachineInstr *Mul = MRI->getVRegDef(X);
  if (!Mul || Mul != MRI->getVRegDef(Y) || Mul->getParent() != &MBB ||
      (Mul->getOpcode() != C166::MULU32 && Mul->getOpcode() != C166::MUL32))
    return false;
  Register Lo = Mul->getOperand(0).getReg(), Hi = Mul->getOperand(1).getReg();

  // The successors: on a zero product, and otherwise.
  if (MBB.succ_size() != 2)
    return false;
  MachineBasicBlock *Dest = T->getOperand(3).getMBB();
  MachineBasicBlock *Other = *MBB.succ_begin() == Dest ? *MBB.succ_rbegin()
                                                      : *MBB.succ_begin();
  if (Other == Dest || Other == &MBB || Dest == &MBB)
    return false;
  MachineBasicBlock *Zero = CC == C166CC::EQ ? Dest : Other;
  MachineBasicBlock *NonZero = CC == C166CC::EQ ? Other : Dest;

  // Every other use of the halves is after the branch, and one in a PHI of
  // the non-zero successor (on the edge from here) cannot be served.
  SmallPtrSet<MachineInstr *, 4> Skip(Copies.begin(), Copies.end());
  Skip.insert(Or);
  bool NeedLo = false, NeedHi = false;
  for (Register R : {Lo, Hi})
    for (MachineInstr &U : MRI->use_nodbg_instructions(R)) {
      if (Skip.count(&U))
        continue;
      if (U.getParent() == &MBB)
        return false;
      if (U.isPHI() && U.getParent() == NonZero)
        return false;
      (R == Lo ? NeedLo : NeedHi) = true;
    }
  if ((NeedLo || NeedHi) && NonZero->pred_size() != 1)
    return false;

  const DebugLoc &DL = T->getDebugLoc();
  Register A = Mul->getOperand(2).getReg(), B = Mul->getOperand(3).getReg();
  MRI->clearKillFlags(A);
  MRI->clearKillFlags(B);
  MachineInstr *Branch =
      BuildMI(MBB, T, DL,
              TII->get(Mul->getOpcode() == C166::MUL32 ? C166::MULBRZ
                                                       : C166::MULUBRZ))
          .addReg(A)
          .addReg(B)
          .addImm(CC)
          .addMBB(Dest);
  // 0 for the halves on the zero path, set before the multiply (and taken
  // out again if no path needs it).
  MachineInstr *ZeroDef = nullptr;
  auto ZeroValue = [&]() {
    if (!ZeroDef)
      ZeroDef = BuildMI(MBB, Branch, DL, TII->get(C166::MOVri),
                        MRI->createVirtualRegister(&C166::GPRRegClass))
                    .addImm(0);
    return ZeroDef->getOperand(0).getReg();
  };

  MachineBasicBlock::iterator Top = NonZero->getFirstNonPHI();
  for (Register R : {Lo, Hi}) {
    if (!(R == Lo ? NeedLo : NeedHi))
      continue;
    Register Copy = MRI->createVirtualRegister(&C166::GPRRegClass);
    BuildMI(*NonZero, Top, DL,
            TII->get(R == Lo ? C166::MOVfromMDL : C166::MOVfromMDH), Copy);
    NonZero->addLiveIn(R == Lo ? C166::MDL : C166::MDH);

    // In the non-zero successor itself the copy is the value; elsewhere
    // it is the copy or 0, as the paths from here go.
    MachineSSAUpdater SSA(*MBB.getParent());
    SSA.Initialize(R);
    bool SSAInit = false;
    for (MachineOperand &MO :
         make_early_inc_range(MRI->use_nodbg_operands(R))) {
      MachineInstr *U = MO.getParent();
      if (Skip.count(U))
        continue;
      if (!U->isPHI() && U->getParent() == NonZero) {
        MO.setReg(Copy);
        continue;
      }
      if (!SSAInit) {
        SSA.AddAvailableValue(&MBB, ZeroValue());
        SSA.AddAvailableValue(NonZero, Copy);
        SSAInit = true;
      }
      SSA.RewriteUse(MO);
    }
  }
  (void)Zero;
  if (ZeroDef && MRI->use_nodbg_empty(ZeroDef->getOperand(0).getReg()))
    ZeroDef->eraseFromParent();

  T->eraseFromParent();
  Or->eraseFromParent();
  for (MachineInstr *C : Copies)
    C->eraseFromParent();
  Mul->eraseFromParent();
  return true;
}

/// A branch on a _Bool result just returned in USR0, which selection reads
/// into a register (MOV r, #0 / BMOV r.0, USR0) and compares with 0: JB or
/// JNB USR0, when nothing between the two changes USR0.
static bool usr0Branch(MachineInstr &Br, MachineRegisterInfo &MRI,
                       const TargetInstrInfo &TII) {
  if (Br.getOpcode() != C166::BRCCri || !Br.getOperand(0).isReg() ||
      !Br.getOperand(1).isImm() || Br.getOperand(1).getImm() != 0)
    return false;
  unsigned CC = Br.getOperand(2).getImm();
  if (CC != C166CC::EQ && CC != C166CC::NE)
    return false;
  SmallVector<MachineInstr *, 2> Copies;
  Register R = throughCopies(MRI, Br.getOperand(0).getReg(), Copies);
  if (!R.isVirtual() || !MRI.hasOneNonDBGUse(R))
    return false;
  MachineInstr *Get = MRI.getVRegDef(R);
  if (!Get || Get->getOpcode() != C166::GETUSR0 ||
      Get->getParent() != Br.getParent())
    return false;
  for (auto I = std::next(Get->getIterator()); &*I != &Br; ++I)
    if (I->isCall() || I->isInlineAsm() ||
        I->modifiesRegister(C166::USR0, nullptr))
      return false;
  BuildMI(*Br.getParent(), Br, Br.getDebugLoc(),
          TII.get(CC == C166CC::NE ? C166::JBusr0 : C166::JNBusr0))
      .add(Br.getOperand(3));
  Br.eraseFromParent();
  for (MachineInstr *C : Copies)
    C->eraseFromParent();
  Get->eraseFromParent();
  return true;
}

/// _putbit(f(), w, n) of a _Bool f returned in USR0: BMOV w.n, USR0 (BMOVN
/// for its complement), not MOV r, #0 / BMOV r.0, USR0 / BMOV w.n, r.0, when
/// nothing between the two changes USR0.
static bool usr0PutBit(MachineInstr &PB, MachineRegisterInfo &MRI,
                       const TargetInstrInfo &TII) {
  unsigned Opc = PB.getOpcode();
  bool Inv = Opc == C166::PUTBITNb;
  if (Opc != C166::PUTBITr && Opc != C166::PUTBITb && Opc != C166::PUTBITNb)
    return false;
  if (Opc != C166::PUTBITr && PB.getOperand(3).getImm() != 0)
    return false;
  if (!PB.getOperand(2).isReg())
    return false;
  SmallVector<MachineInstr *, 2> Copies;
  Register R = throughCopies(MRI, PB.getOperand(2).getReg(), Copies);
  if (!R.isVirtual() || !MRI.hasOneNonDBGUse(R))
    return false;
  MachineInstr *Get = MRI.getVRegDef(R);
  // The complement, XOR r, #1: BMOVN.
  if (Get && Get->getOpcode() == C166::XORri && Get->getOperand(2).isImm() &&
      Get->getOperand(2).getImm() == 1 &&
      Get->getOperand(1).getReg().isVirtual() &&
      MRI.hasOneNonDBGUse(Get->getOperand(1).getReg())) {
    Copies.push_back(Get);
    Inv = !Inv;
    R = Get->getOperand(1).getReg();
    Get = MRI.getVRegDef(R);
  }
  if (!Get || Get->getOpcode() != C166::GETUSR0 ||
      Get->getParent() != PB.getParent())
    return false;
  for (auto I = std::next(Get->getIterator()); &*I != &PB; ++I)
    if (I->isCall() || I->isInlineAsm() ||
        I->modifiesRegister(C166::USR0, nullptr))
      return false;
  BuildMI(*PB.getParent(), PB, PB.getDebugLoc(),
          TII.get(Inv ? C166::BMOVNaU : C166::BMOVaU))
      .add(PB.getOperand(0))
      .add(PB.getOperand(1));
  PB.eraseFromParent();
  for (MachineInstr *C : Copies)
    C->eraseFromParent();
  Get->eraseFromParent();
  return true;
}

bool C166FlagBranches::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  MRI = &MF.getRegInfo();
  TII = MF.getSubtarget().getInstrInfo();
  bool Changed = false;
  for (MachineBasicBlock &MBB : MF)
    Changed |= mulBranch(MBB);
  SmallVector<MachineInstr *, 8> Xors;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == C166::XORrr)
        Xors.push_back(&MI);
  for (MachineInstr *Xor : Xors)
    Changed |= bitsDiffer(*Xor);
  SmallVector<MachineInstr *, 8> PutBits;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == C166::PUTBITr || MI.getOpcode() == C166::PUTBITb ||
          MI.getOpcode() == C166::PUTBITNb)
        PutBits.push_back(&MI);
  for (MachineInstr *PB : PutBits)
    Changed |= usr0PutBit(*PB, *MRI, *TII);
  SmallVector<MachineInstr *, 8> Brs;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == C166::BRCCri)
        Brs.push_back(&MI);
  for (MachineInstr *Br : Brs)
    Changed |= usr0Branch(*Br, *MRI, *TII);
  return Changed;
}

FunctionPass *llvm::createC166FlagBranches() { return new C166FlagBranches(); }
