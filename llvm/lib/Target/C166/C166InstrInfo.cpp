//===-- C166InstrInfo.cpp - C166 instruction information -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166InstrInfo.h"
#include "C166.h"
#include "C166Globals.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineMemOperand.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"

using namespace llvm;

#define GET_INSTRINFO_CTOR_DTOR
#include "C166GenInstrInfo.inc"

void C166InstrInfo::anchor() {}

C166InstrInfo::C166InstrInfo(const C166Subtarget &STI)
    : C166GenInstrInfo(STI, RI, C166::ADJCALLSTACKDOWN, C166::ADJCALLSTACKUP),
      RI() {}

void C166InstrInfo::copyPhysReg(MachineBasicBlock &MBB,
                                MachineBasicBlock::iterator I,
                                const DebugLoc &DL, Register DestReg,
                                Register SrcReg, bool KillSrc,
                                bool RenamableDest, bool RenamableSrc) const {
  if (!C166::GPRRegClass.contains(DestReg, SrcReg))
    report_fatal_error("C166: cannot copy between these registers");
  // Moves change the N and Z flags.
  BuildMI(MBB, I, DL, get(C166::MOVrr), DestReg)
      .addReg(SrcReg, getKillRegState(KillSrc))
      ->addRegisterDead(C166::PSW, &RI);
}

static MachineMemOperand *stackMemOperand(MachineBasicBlock &MBB, int FI,
                                          MachineMemOperand::Flags F) {
  MachineFunction &MF = *MBB.getParent();
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  return MF.getMachineMemOperand(MachinePointerInfo::getFixedStack(MF, FI), F,
                                 MFI.getObjectSize(FI),
                                 MFI.getObjectAlign(FI));
}

void C166InstrInfo::storeRegToStackSlot(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register SrcReg,
    bool IsKill, int FrameIndex, const TargetRegisterClass *RC, Register VReg,
    MachineInstr::MIFlag Flags) const {
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  BuildMI(MBB, MI, DL, get(C166::MOVmr))
      .addFrameIndex(FrameIndex)
      .addImm(0)
      .addReg(SrcReg, getKillRegState(IsKill))
      .addMemOperand(
          stackMemOperand(MBB, FrameIndex, MachineMemOperand::MOStore))
      .setMIFlag(Flags)
      ->addRegisterDead(C166::PSW, &RI);
}

void C166InstrInfo::loadRegFromStackSlot(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register DestReg,
    int FrameIndex, const TargetRegisterClass *RC, Register VReg,
    unsigned SubReg, MachineInstr::MIFlag Flags) const {
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  BuildMI(MBB, MI, DL, get(C166::MOVrm), DestReg)
      .addFrameIndex(FrameIndex)
      .addImm(0)
      .addMemOperand(
          stackMemOperand(MBB, FrameIndex, MachineMemOperand::MOLoad))
      .setMIFlag(Flags)
      ->addRegisterDead(C166::PSW, &RI);
}

static bool isCondBranch(unsigned Opc) {
  switch (Opc) {
  case C166::BRCCrr:
  case C166::BRCCri:
  case C166::BRCCra:
  case C166::BRCCBrr:
  case C166::BRCCBri:
  case C166::BRCCBra:
  case C166::BRCCrind:
  case C166::BRCCBrind:
  case C166::BRCCfi:
  case C166::BRCCBfi:
  case C166::MULBRZ:
  case C166::MULUBRZ:
  case C166::BCMPBR:
  case C166::JBb:
  case C166::JNBb:
  case C166::JBr:
  case C166::JNBr:
  case C166::JBa:
  case C166::JNBa:
  case C166::JBusr0:
  case C166::JNBusr0:
    return true;
  default:
    return false;
  }
}

// Cond is {opcode, the branch's operands except the destination}.
bool C166InstrInfo::analyzeBranch(MachineBasicBlock &MBB,
                                  MachineBasicBlock *&TBB,
                                  MachineBasicBlock *&FBB,
                                  SmallVectorImpl<MachineOperand> &Cond,
                                  bool AllowModify) const {
  MachineBasicBlock::iterator I = MBB.end();
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (!isUnpredicatedTerminator(*I))
      break;
    if (!I->isBranch() || I->isIndirectBranch())
      return true;

    if (I->getOpcode() == C166::JMP) {
      MachineBasicBlock *Dest = I->getOperand(0).getMBB();
      if (!AllowModify) {
        TBB = Dest;
        continue;
      }
      while (std::next(I) != MBB.end())
        std::next(I)->eraseFromParent();
      Cond.clear();
      FBB = nullptr;
      if (MBB.isLayoutSuccessor(Dest)) {
        TBB = nullptr;
        I->eraseFromParent();
        I = MBB.end();
        continue;
      }
      TBB = Dest;
      continue;
    }

    if (!isCondBranch(I->getOpcode()) || !Cond.empty())
      return true;
    FBB = TBB;
    unsigned N = I->getNumExplicitOperands();
    TBB = I->getOperand(N - 1).getMBB();
    Cond.push_back(MachineOperand::CreateImm(I->getOpcode()));
    for (unsigned Op = 0; Op + 1 < N; ++Op)
      Cond.push_back(I->getOperand(Op));
  }
  return false;
}

unsigned C166InstrInfo::insertBranch(MachineBasicBlock &MBB,
                                     MachineBasicBlock *TBB,
                                     MachineBasicBlock *FBB,
                                     ArrayRef<MachineOperand> Cond,
                                     const DebugLoc &DL,
                                     int *BytesAdded) const {
  assert(TBB && "insertBranch must not be told to insert a fallthrough");
  unsigned Count = 0, Bytes = 0;
  if (Cond.empty()) {
    BuildMI(&MBB, DL, get(C166::JMP)).addMBB(TBB);
    Count = 1;
  } else {
    MachineInstrBuilder MIB = BuildMI(&MBB, DL, get(Cond[0].getImm()));
    for (const MachineOperand &Op : Cond.drop_front()) {
      if (Op.isReg())
        MIB.addReg(Op.getReg());
      else
        MIB.add(Op);
    }
    MIB.addMBB(TBB);
    Count = 1;
    if (FBB) {
      BuildMI(&MBB, DL, get(C166::JMP)).addMBB(FBB);
      ++Count;
    }
  }
  for (MachineInstr &MI : llvm::reverse(MBB.terminators())) {
    if (Count == 0)
      break;
    Bytes += getInstSizeInBytes(MI);
    --Count;
  }
  if (BytesAdded)
    *BytesAdded = Bytes;
  return Cond.empty() ? 1 : (FBB ? 2 : 1);
}

unsigned C166InstrInfo::removeBranch(MachineBasicBlock &MBB,
                                     int *BytesRemoved) const {
  unsigned Count = 0, Bytes = 0;
  MachineBasicBlock::iterator I = MBB.end();
  while (I != MBB.begin()) {
    --I;
    if (I->isDebugInstr())
      continue;
    if (I->getOpcode() != C166::JMP && !isCondBranch(I->getOpcode()))
      break;
    Bytes += getInstSizeInBytes(*I);
    I->eraseFromParent();
    I = MBB.end();
    ++Count;
  }
  if (BytesRemoved)
    *BytesRemoved = Bytes;
  return Count;
}

bool C166InstrInfo::reverseBranchCondition(
    SmallVectorImpl<MachineOperand> &Cond) const {
  switch (Cond[0].getImm()) {
  case C166::BRCCrr:
  case C166::BRCCri:
  case C166::BRCCra:
  case C166::BRCCBrr:
  case C166::BRCCBri:
  case C166::BRCCBra:
  case C166::BRCCrind:
  case C166::BRCCBrind:
  case C166::MULBRZ:
  case C166::MULUBRZ:
    Cond[3].setImm(C166CC::reverse(Cond[3].getImm()));
    return false;
  case C166::BRCCfi:
  case C166::BRCCBfi:
    Cond[5].setImm(C166CC::reverse(Cond[5].getImm()));
    return false;
  case C166::BCMPBR:
    Cond[4].setImm(C166CC::reverse(Cond[4].getImm()));
    return false;
  case C166::JBb:
    Cond[0].setImm(C166::JNBb);
    return false;
  case C166::JNBb:
    Cond[0].setImm(C166::JBb);
    return false;
  case C166::JBr:
    Cond[0].setImm(C166::JNBr);
    return false;
  case C166::JNBr:
    Cond[0].setImm(C166::JBr);
    return false;
  case C166::JBa:
    Cond[0].setImm(C166::JNBa);
    return false;
  case C166::JNBa:
    Cond[0].setImm(C166::JBa);
    return false;
  case C166::JBusr0:
    Cond[0].setImm(C166::JNBusr0);
    return false;
  case C166::JNBusr0:
    Cond[0].setImm(C166::JBusr0);
    return false;
  }
  return true;
}

/// A166 encodes a bit as a bitoff and, for MOV x, ZEROS (ONES), an SFR
/// name x as reg; both are short addresses that mean an ESFR only after
/// EXTR. An address given as a number is a mem operand in the MOV.
bool C166InstrInfo::needsEXTR(const MachineInstr &MI) {
  auto ESFR = [](const MachineOperand &MO) {
    if (MO.isImm())
      return C166::isESFR(MO.getImm() & 0xFFFF);
    return MO.isGlobal() && C166::isESFR(MO.getGlobal());
  };
  switch (MI.getOpcode()) {
  case C166::BSET: case C166::BCLR: case C166::BMOVbr:
  case C166::JBb: case C166::JNBb:
  case C166::BSETa: case C166::BCLRa: case C166::BMOVNa:
  case C166::JBa: case C166::JNBa:
    return ESFR(MI.getOperand(0));
  case C166::BITLD:
    return ESFR(MI.getOperand(1));
  case C166::MOVaZ: case C166::MOVaO: case C166::MOVBaZ: case C166::MOVBaO: {
    // An odd address is no reg either.
    const MachineOperand &MO = MI.getOperand(0);
    return MO.isGlobal() && !(MO.getOffset() & 1) && ESFR(MO);
  }
  default:
    return false;
  }
}

// Upper bounds: generic JMP and CALL may become the short forms.
unsigned C166InstrInfo::getInstSizeInBytes(const MachineInstr &MI) const {
  switch (MI.getOpcode()) {
  case TargetOpcode::INLINEASM:
  case TargetOpcode::INLINEASM_BR: {
    const MachineFunction &MF = *MI.getMF();
    return getInlineAsmLength(MI.getOperand(0).getSymbolName(),
                              MF.getTarget().getMCAsmInfo());
  }
  case C166::BRCCrr:
  case C166::BRCCBrr:
  case C166::BRCCrind:
  case C166::BRCCBrind:
    return 2 + 4;
  case C166::BRCCfi:
  case C166::BRCCBfi:
    return 2 + 2 + 4;
  case C166::ADDfi: case C166::SUBfi: case C166::ANDfi: case C166::ORfi:
  case C166::XORfi:
    return 2 + 2;
  case C166::BRCCri:
  case C166::BRCCra:
  case C166::BRCCBri:
  case C166::BRCCBra:
    return 4 + 4;
  case C166::MUL16:
  case C166::MULHS16:
  case C166::MULHU16:
    return 2 + 4;
  case C166::MUL32:
  case C166::MULU32:
    return 2 + 4 + 4;
  case C166::MULBRZ:
  case C166::MULUBRZ:
    return 2 + 4;
  case C166::BCMPBR:
    return 4 + 4;
  case C166::SADDO32:
  case C166::SSUBO32:
    return 2 + 2 + 4 + 4;
  case C166::SDIV16:
  case C166::UDIV16:
  case C166::SREM16:
  case C166::UREM16:
    return 4 + 2 + 4;
  case C166::MULRND:
    return 2 + 4 + 4;
  case C166::SDIVREM16:
  case C166::UDIVREM16:
    return 4 + 2 + 4 + 4;
  case C166::DIVL32:
  case C166::DIVL32z:
    return 4 + 4 + 2 + 4 + 4 + 2;   // + 2: MOV/BMOV of V instead of MDH
  case C166::MULDIVL:
    return 2 + 2 + 4 + 4 + 2;
  case C166::ADDCMPrr:
    return 2 + 4;
  case C166::ADDCMPri:
    return 4 + 4;
  case C166::ADD32:
  case C166::SUB32:
  case C166::ADDRND:
  case C166::SUBRND:
    return 2 + 2;
  case C166::ADD32ri:
  case C166::SUB32ri:
    return (MI.getOperand(4).getImm() & 0xFFFF) == 0 ? 4 : 4 + 4;
  case C166::BITLD:
    return (needsEXTR(MI) ? 2 : 0) + 4 + 4;
  case C166::ADD32rh:
  case C166::SUB32rh:
    return 2 + 4;
  case C166::UADDSAT:
  case C166::USUBSAT:
    return 2 + 2 + 4;
  case C166::SADDSAT:
  case C166::SSUBSAT:
    return 2 + 2 + 2 + 4;
  case C166::ABDU16:
  case C166::ABDS16:
    return 2 + 4 + 2;
  case C166::ABS16:
    return 4 + 2;
  case C166::MID8:
    return 2 + 2 + 2;
  case C166::MID8MD:
    return 4 + 4;
  case C166::FUN15:
  case C166::FUN1:
    return 2 + 4;
  case C166::BITX:
  case C166::BITXN:
    return 2 + 4;
  case C166::SETUSR0CMPrr:
  case C166::SETUSR0CMPri:
  case C166::PUTBITCMPrr:
  case C166::PUTBITCMPri:
    return 4 + 4;
  case C166::UADDSATri:
  case C166::USUBSATri:
    return 4 + 2 + 4;
  case C166::SADDSATri:
  case C166::SSUBSATri:
    return 4 + 2 + 2 + 4;
  case C166::SADDO:
  case C166::SSUBO:
    return 2 + 4 + 4;
  case C166::SAT32:
    return 2 + 2 + 2 + 4 + 4;
  case C166::MOVBZrpi:
  case C166::MOVBSrpi:
    return 2 + 2;
  // EXTS/EXTP (left out where an earlier one covers the access), then the
  // access, [Rw] or [Rw+#data16].
  case C166::FLDhw: case C166::FLDfw: case C166::FLDhba: case C166::FLDfba:
  case C166::FSThw: case C166::FSThb: case C166::FSTfw: case C166::FSTfb: {
    const MachineOperand &D = MI.getOperand(2);
    return 2 + (D.isImm() && D.getImm() == 0 ? 2 : 4);
  }
  case C166::FLDhbz: case C166::FLDhbs: case C166::FLDfbz: case C166::FLDfbs: {
    const MachineOperand &D = MI.getOperand(2);
    return 2 + (D.isImm() && D.getImm() == 0 ? 2 : 4) + 2;
  }
  // EXTS #seg / EXTP #pag.
  case C166::FLDIhw: case C166::FLDIfw: case C166::FLDIhba: case C166::FLDIfba:
  case C166::FSTIhw: case C166::FSTIhb: case C166::FSTIfw: case C166::FSTIfb: {
    const MachineOperand &D = MI.getOperand(2);
    return 4 + (D.isImm() && D.getImm() == 0 ? 2 : 4);
  }
  case C166::FLDIhbz: case C166::FLDIhbs: case C166::FLDIfbz:
  case C166::FLDIfbs: {
    const MachineOperand &D = MI.getOperand(2);
    return 4 + (D.isImm() && D.getImm() == 0 ? 2 : 4) + 2;
  }
  case C166::FLDAhw: case C166::FLDAhbz: case C166::FLDAhbs:
  case C166::FLDAfw: case C166::FLDAfbz: case C166::FLDAfbs:
  case C166::FSTAhw: case C166::FSTAhb: case C166::FSTAfw: case C166::FSTAfb:
    return 4 + 4;
  default:
    return (needsEXTR(MI) ? 2 : 0) + get(MI.getOpcode()).getSize();
  }
}

bool C166InstrInfo::isBranchOffsetInRange(unsigned BranchOpc,
                                          int64_t BrOffset) const {
  switch (BranchOpc) {
  case C166::JBb:
  case C166::JNBb:
  case C166::JBr:
  case C166::JNBr:
  case C166::JBa:
  case C166::JNBa:
  case C166::JBusr0:
  case C166::JNBusr0:
    // A signed 8-bit word offset from the next instruction, 4 bytes on;
    // a little margin for the estimate.
    return BrOffset - 4 >= -250 && BrOffset - 4 <= 250;
  default:
    // CMP + generic JMP: openc166 picks the form that reaches.
    return true;
  }
}

MachineBasicBlock *
C166InstrInfo::getBranchDestBlock(const MachineInstr &MI) const {
  return MI.getOperand(MI.getNumExplicitOperands() - 1).getMBB();
}

/// A direct load whose only use is a JB/JNB on one of its bits becomes a
/// JB/JNB on that bit in memory when the word is bit-addressable:
///   MOVBZ R4, 0FD7BH ; JNB R4.1, L  ->  JNB 0FD7AH.9, L
/// The load may be volatile: it is still one read, at the branch, and
/// nothing between it and the branch touches memory.
MachineInstr *C166InstrInfo::optimizeLoadInstr(MachineInstr &MI,
                                               const MachineRegisterInfo *MRI,
                                               Register &FoldAsLoadDefReg,
                                               MachineInstr *&DefMI,
                                               MachineInstr *&CopyMI) const {
  unsigned Opc = MI.getOpcode();
  bool PutBit = Opc == C166::PUTBITb || Opc == C166::PUTBITNb;
  if (Opc != C166::JBr && Opc != C166::JNBr && Opc != C166::SETUSR0b &&
      Opc != C166::SETUSR0Nb && !PutBit)
    return nullptr;
  // _putbit's BMOV d.n, Rw.m has the word and its bit after the target.
  unsigned RegIdx = PutBit ? 2 : 0;
  const MachineOperand &RegOp = MI.getOperand(RegIdx);
  if (!RegOp.isReg() || RegOp.getReg() != FoldAsLoadDefReg || RegOp.getSubReg())
    return nullptr;
  DefMI = MRI->getVRegDef(FoldAsLoadDefReg);
  if (!DefMI || DefMI->getParent() != MI.getParent() ||
      !MRI->hasOneNonDBGUse(FoldAsLoadDefReg))
    return nullptr;
  unsigned LdOpc = DefMI->getOpcode();
  bool Byte = LdOpc == C166::MOVBZra || LdOpc == C166::MOVBra;
  if (!Byte && LdOpc != C166::MOVra)
    return nullptr;
  unsigned Bit = MI.getOperand(RegIdx + 1).getImm();
  if (Byte && Bit >= 8)
    return nullptr;

  // The bit's word and its number there (a byte at an odd address is the
  // high byte of its word).
  MachineOperand Addr = DefMI->getOperand(1);
  if (Addr.isImm()) {
    uint64_t A = Addr.getImm() & 0xFFFF;
    if (!C166::isBitAddressable(A))
      return nullptr;
    if (A & 1) {
      if (!Byte)
        return nullptr;
      A -= 1;
      Bit += 8;
    }
    Addr = MachineOperand::CreateImm(A);
  } else if (Addr.isGlobal()) {
    if (Addr.getTargetFlags() != C166::MO_NONE ||
        !C166::isBitAddressable(Addr.getGlobal()))
      return nullptr;
    if (Byte && Addr.getOffset() == 1) {
      Addr.setOffset(0);
      Bit += 8;
    } else if (Addr.getOffset() != 0) {
      return nullptr;
    }
  } else {
    return nullptr;
  }
  // BMOV USR0, x.n has two bitoffs: an EXTR would move USR0 too.
  bool ToUSR0 = Opc == C166::SETUSR0b || Opc == C166::SETUSR0Nb;
  if (ToUSR0 && (Addr.isImm() ? C166::isESFR(Addr.getImm())
                              : C166::isESFR(Addr.getGlobal())))
    return nullptr;

  // Nothing between that may write memory, or a volatile read (the read
  // moves past the loads between).
  for (auto I = std::next(DefMI->getIterator()); &*I != &MI; ++I)
    if (I->mayStore() || I->isCall() || I->hasUnmodeledSideEffects() ||
        (I->mayLoad() && I->hasOrderedMemoryRef()))
      return nullptr;

  unsigned NewOpc = Opc == C166::JBr       ? C166::JBa
                    : Opc == C166::JNBr     ? C166::JNBa
                    : Opc == C166::SETUSR0b ? C166::SETUSR0a
                    : Opc == C166::SETUSR0Nb ? C166::SETUSR0Na
                    : Opc == C166::PUTBITb  ? C166::PUTBITa
                                            : C166::PUTBITNa;
  MachineInstrBuilder B =
      BuildMI(*MI.getParent(), MI, MI.getDebugLoc(), get(NewOpc));
  if (PutBit)
    B.add(MI.getOperand(0)).add(MI.getOperand(1));
  B.add(Addr).addImm(Bit);
  if (MI.isBranch())
    B.add(MI.getOperand(2));
  MachineInstr *New = B;
  // (_putbit's BMOV also writes its target: no memory operands, so it is
  // taken to touch any memory.)
  if (!PutBit)
    New->setMemRefs(*MI.getMF(), DefMI->memoperands());
  FoldAsLoadDefReg = 0;
  return New;
}

/// Moves, ALU operations and shifts set Z and N from the value written (the
/// first operand); a far load or a product read ends in one.
bool C166InstrInfo::setsZN(unsigned Opc) {
  switch (Opc) {
  case C166::MOVrr: case C166::MOVri: case C166::MOVrm: case C166::MOVra:
  case C166::MOVrind: case C166::MOVrpi:
  case C166::MOVBZ: case C166::MOVBS: case C166::MOVBZra: case C166::MOVBSra:
  case C166::MOVBZrpi: case C166::MOVBSrpi:
  case C166::POPU: case C166::MOVfromMDL: case C166::MOVfromMDH:
  // Far and huge loads end in the MOV, MOVBZ or MOVBS of the value.
  case C166::FLDhw: case C166::FLDhbz: case C166::FLDhbs:
  case C166::FLDfw: case C166::FLDfbz: case C166::FLDfbs:
  case C166::FLDIhw: case C166::FLDIhbz: case C166::FLDIhbs:
  case C166::FLDIfw: case C166::FLDIfbz: case C166::FLDIfbs:
  case C166::FLDAhw: case C166::FLDAhbz: case C166::FLDAhbs:
  case C166::FLDAfw: case C166::FLDAfbz: case C166::FLDAfbs:
  case C166::ADDrr: case C166::ADDri: case C166::ADDra:
  case C166::SUBrr: case C166::SUBri: case C166::SUBra:
  case C166::ANDrr: case C166::ANDri: case C166::ANDra:
  case C166::ORrr: case C166::ORri: case C166::ORra:
  case C166::XORrr: case C166::XORri: case C166::XORra:
  case C166::NEG: case C166::CPL:
  case C166::SHLrr: case C166::SHLri: case C166::SHRrr: case C166::SHRri:
  case C166::ASHRrr: case C166::ASHRri:
  // These end in MOV Rd, MDL or MOV Rd, MDH.
  case C166::MUL16: case C166::MULHS16: case C166::MULHU16:
  case C166::SDIV16: case C166::UDIV16: case C166::SREM16: case C166::UREM16:
    return true;
  default:
    return false;
  }
}

bool C166InstrInfo::byteLoadSetsZ(unsigned Opc) {
  switch (Opc) {
  case C166::MOVBrm: case C166::MOVBra: case C166::MOVBrind:
  case C166::MOVBrpi: case C166::FLDhba: case C166::FLDfba:
  case C166::FLDIhba: case C166::FLDIfba:
    return true;
  default:
    return false;
  }
}

/// r = 0, != 0, < 0, >= 0 on Z and N; and the sign tests in other words:
/// r > -1, r <= -1; r > 7FFFH, r < 8000H unsigned (as min/max with 0 and
/// 7FFFH become).
std::optional<unsigned> C166InstrInfo::signTestCond(int64_t Imm,
                                                    unsigned Cond) {
  switch (Imm & 0xFFFF) {
  case 0:
    if (Cond == C166CC::EQ || Cond == C166CC::NE)
      return Cond;
    if (Cond == C166CC::SLT)
      return C166CC::N;
    if (Cond == C166CC::SGE)
      return C166CC::NN;
    break;
  case 0xFFFF:
    if (Cond == C166CC::SGT)
      return C166CC::NN;
    if (Cond == C166CC::SLE)
      return C166CC::N;
    break;
  case 0x7FFF:
    if (Cond == C166CC::UGT)
      return C166CC::N;
    if (Cond == C166CC::ULE)
      return C166CC::NN;
    break;
  case 0x8000:
    if (Cond == C166CC::UGE)
      return C166CC::N;
    if (Cond == C166CC::ULT)
      return C166CC::NN;
    break;
  }
  return std::nullopt;
}
