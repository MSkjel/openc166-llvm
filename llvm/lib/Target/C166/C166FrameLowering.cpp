//===-- C166FrameLowering.cpp - C166 frame lowering -----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166FrameLowering.h"
#include "C166.h"
#include "C166Globals.h"
#include "C166RegisterInfo.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"

using namespace llvm;

/// Bytes the prologue subtracts from R0 after pushing the saved registers.
static uint64_t localBytes(const MachineFunction &MF) {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  return MFI.getStackSize() - 2 * MFI.getCalleeSavedInfo().size();
}

/// Whether inline assembly may change the multiply/divide unit: it has
/// MDL, MDH or MDC as a clobber or output, or its text names one of them,
/// a multiply or divide, or a call or trap.
static bool asmUsesMDUnit(const MachineInstr &MI) {
  for (MCRegister R : {C166::MDL, C166::MDH, C166::MDC})
    if (MI.modifiesRegister(R, /*TRI=*/nullptr))
      return true;
  static const char *const Names[] = {
      "MDL",   "MDH",   "MDC",   "MUL",   "MULU",  "DIV",   "DIVU", "DIVL",
      "DIVLU", "CALLA", "CALLI", "CALLR", "CALLS", "PCALL", "TRAP"};
  StringRef Text = MI.getOperand(0).getSymbolName();
  auto IsName = [](char C) { return isAlnum(C) || C == '_' || C == '?'; };
  while (!Text.empty()) {
    Text = Text.drop_until(IsName);
    StringRef Word = Text.take_while(IsName);
    Text = Text.drop_front(Word.size());
    for (const char *N : Names)
      if (Word.equals_insensitive(N))
        return true;
  }
  return false;
}

/// An interrupt function that multiplies, divides or calls anything must
/// save the multiply/divide unit for the code it interrupted.
static bool usesMDUnit(const MachineFunction &MF) {
  for (const MachineBasicBlock &MBB : MF)
    for (const MachineInstr &MI : MBB)
      if (MI.isCall() || MI.definesRegister(C166::MDL, /*TRI=*/nullptr) ||
          (MI.isInlineAsm() && asmUsesMDUnit(MI)))
        return true;
  return false;
}

/// _using(bank): whether the frame switches banks. Like TASKING, not when
/// the function uses no register at all.
static bool switchesBank(const MachineFunction &MF) {
  if (!C166::interruptNumber(MF.getFunction()) ||
      !C166::usingBank(MF.getFunction()))
    return false;
  if (localBytes(MF))
    return true;
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  for (const MachineBasicBlock &MBB : MF)
    for (const MachineInstr &MI : MBB) {
      if (MI.getOpcode() == C166::BANKIN || MI.getOpcode() == C166::BANKOUT)
        continue;
      if (MI.isCall() || MI.isInlineAsm())
        return true;
      for (const MachineOperand &MO : MI.operands())
        if (MO.isReg() && MO.getReg().isPhysical())
          for (MCPhysReg R : TRI->superregs_inclusive(MO.getReg()))
            if (C166::GPRRegClass.contains(R))
              return true;
    }
  return false;
}

void C166FrameLowering::emitPrologue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  DebugLoc DL;
  if (C166::interruptNumber(MF.getFunction()) && usesMDUnit(MF))
    BuildMI(MBB, MBB.begin(), DL, TII.get(C166::SAVEMD))
        .setMIFlag(MachineInstr::FrameSetup);
  // The bank first, as TASKING does: SCXT CP, then MDC.
  if (switchesBank(MF))
    BuildMI(MBB, MBB.begin(), DL, TII.get(C166::BANKIN))
        .setMIFlag(MachineInstr::FrameSetup);

  uint64_t Bytes = localBytes(MF);
  if (!Bytes)
    return;
  MachineBasicBlock::iterator I = MBB.begin();
  while (I != MBB.end() && I->getFlag(MachineInstr::FrameSetup))
    ++I;
  BuildMI(MBB, I, DL, TII.get(C166::SUBri), C166::R0)
      .addReg(C166::R0)
      .addImm(Bytes)
      .setMIFlag(MachineInstr::FrameSetup);
}

void C166FrameLowering::emitEpilogue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  MachineBasicBlock::iterator Term = MBB.getFirstTerminator();
  DebugLoc DL = Term != MBB.end() ? Term->getDebugLoc() : DebugLoc();

  if (!C166::interruptNumber(MF.getFunction()) &&
      !C166::isNearFunction(MF.getFunction()) && Term != MBB.end() &&
      Term->getOpcode() == C166::RET) {
    // Keep RET's implicit uses (the result registers), or the copies into
    // them look dead.
    Term = BuildMI(MBB, Term, DL, TII.get(C166::RETS))
               .copyImplicitOps(*Term);
    std::next(Term)->eraseFromParent();
  }
  if (C166::interruptNumber(MF.getFunction())) {
    if (Term != MBB.end() && Term->getOpcode() == C166::RET) {
      Term = BuildMI(MBB, Term, DL, TII.get(C166::RETI))
                 .copyImplicitOps(*Term);
      std::next(Term)->eraseFromParent();
    }
    if (usesMDUnit(MF))
      BuildMI(MBB, Term, DL, TII.get(C166::RESTOREMD))
          .setMIFlag(MachineInstr::FrameDestroy);
    if (switchesBank(MF))
      BuildMI(MBB, Term, DL, TII.get(C166::BANKOUT))
          .setMIFlag(MachineInstr::FrameDestroy);
  }

  uint64_t Bytes = localBytes(MF);
  if (!Bytes)
    return;
  MachineBasicBlock::iterator I = MBB.getFirstTerminator();
  while (I != MBB.begin() &&
         std::prev(I)->getFlag(MachineInstr::FrameDestroy) &&
         std::prev(I)->getOpcode() != C166::RESTOREMD)
    --I;
  // Before the saved registers are popped, and before RESTOREMD.
  while (I != MBB.begin() &&
         std::prev(I)->getFlag(MachineInstr::FrameDestroy))
    --I;
  BuildMI(MBB, I, DL, TII.get(C166::ADDri), C166::R0)
      .addReg(C166::R0)
      .addImm(Bytes)
      .setMIFlag(MachineInstr::FrameDestroy);
}

// Saved highest first and restored lowest first, as TASKING does
// (R9, R8, R7, R6 ... R6, R7, R8, R9).
// A function with c166_return in a saved register (R6..R9, compiler issue
// 41) leaves its result there: neither saved nor restored.
void C166FrameLowering::determineCalleeSaves(MachineFunction &MF,
                                             BitVector &SavedRegs,
                                             RegScavenger *RS) const {
  TargetFrameLowering::determineCalleeSaves(MF, SavedRegs, RS);
  int N = C166::returnRegister(MF.getFunction());
  if (N < 0)
    return;
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  static const MCPhysReg R[] = {C166::R0,  C166::R1,  C166::R2,  C166::R3,
                                C166::R4,  C166::R5,  C166::R6,  C166::R7,
                                C166::R8,  C166::R9,  C166::R10, C166::R11,
                                C166::R12, C166::R13, C166::R14, C166::R15};
  bool Wide = MF.getFunction().getReturnType()->getPrimitiveSizeInBits() > 16;
  for (int I = N; I <= (Wide ? N + 1 : N) && I <= 15; ++I)
    for (MCRegAliasIterator A(R[I], TRI, true); A.isValid(); ++A)
      SavedRegs.reset(*A);
}

bool C166FrameLowering::spillCalleeSavedRegisters(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI,
    ArrayRef<CalleeSavedInfo> CSI, const TargetRegisterInfo *TRI) const {
  const TargetInstrInfo &TII = *MBB.getParent()->getSubtarget().getInstrInfo();
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  for (const CalleeSavedInfo &I : llvm::reverse(CSI)) {
    MBB.addLiveIn(I.getReg());
    BuildMI(MBB, MI, DL, TII.get(C166::PUSHU))
        .addReg(I.getReg(), RegState::Kill)
        .setMIFlag(MachineInstr::FrameSetup);
  }
  return true;
}

bool C166FrameLowering::restoreCalleeSavedRegisters(
    MachineBasicBlock &MBB, MachineBasicBlock::iterator MI,
    MutableArrayRef<CalleeSavedInfo> CSI, const TargetRegisterInfo *TRI) const {
  const TargetInstrInfo &TII = *MBB.getParent()->getSubtarget().getInstrInfo();
  DebugLoc DL = MI != MBB.end() ? MI->getDebugLoc() : DebugLoc();
  for (const CalleeSavedInfo &I : CSI)
    BuildMI(MBB, MI, DL, TII.get(C166::POPU), I.getReg())
        .setMIFlag(MachineInstr::FrameDestroy);
  return true;
}

// The outgoing argument area is part of the frame, so the call frame
// pseudo instructions have nothing to do.
MachineBasicBlock::iterator C166FrameLowering::eliminateCallFramePseudoInstr(
    MachineFunction &MF, MachineBasicBlock &MBB,
    MachineBasicBlock::iterator I) const {
  return MBB.erase(I);
}
