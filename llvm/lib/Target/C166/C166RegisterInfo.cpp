//===-- C166RegisterInfo.cpp - C166 register information -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166RegisterInfo.h"
#include "C166.h"
#include "C166FrameLowering.h"
#include "C166Globals.h"
#include "llvm/ADT/BitVector.h"
#include "C166InstrInfo.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include "llvm/Support/ErrorHandling.h"

using namespace llvm;

#define GET_REGINFO_TARGET_DESC
#include "C166GenRegisterInfo.inc"

C166RegisterInfo::C166RegisterInfo() : C166GenRegisterInfo(0) {}

const MCPhysReg *
C166RegisterInfo::getCalleeSavedRegs(const MachineFunction *MF) const {
  if (MF && C166::interruptNumber(MF->getFunction()))
    return C166::usingBank(MF->getFunction()) ? CSR_C166_Bank_SaveList
                                              : CSR_C166_Interrupt_SaveList;
  return CSR_C166_SaveList;
}

const uint32_t *C166RegisterInfo::getCallPreservedMask(const MachineFunction &,
                                                       CallingConv::ID) const {
  return CSR_C166_RegMask;
}

BitVector C166RegisterInfo::getReservedRegs(const MachineFunction &MF) const {
  BitVector Reserved(getNumRegs());
  for (MCPhysReg R : {C166::R0, C166::RL0, C166::RH0}) // user stack pointer
    Reserved.set(R);
  Reserved.set(C166::PSW);
  Reserved.set(C166::MDL);
  Reserved.set(C166::MDH);
  Reserved.set(C166::MDC);
  return Reserved;
}

/// Stack objects are addressed from R0, which points at the bottom of the
/// frame once the prologue has run: [R0+#offset].
bool C166RegisterInfo::eliminateFrameIndex(MachineBasicBlock::iterator II,
                                           int SPAdj, unsigned FIOperandNum,
                                           RegScavenger *RS) const {
  MachineInstr &MI = *II;
  MachineBasicBlock &MBB = *MI.getParent();
  MachineFunction &MF = *MBB.getParent();
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  DebugLoc DL = MI.getDebugLoc();

  int FI = MI.getOperand(FIOperandNum).getIndex();
  int64_t Offset = MFI.getObjectOffset(FI) + MFI.getStackSize() + SPAdj +
                   MI.getOperand(FIOperandNum + 1).getImm();
  assert(Offset >= 0 && "stack object below the user stack pointer");

  if (MI.getOpcode() == C166::FRMIDX) {
    Register Dst = MI.getOperand(0).getReg();
    BuildMI(MBB, II, DL, TII.get(C166::MOVrr), Dst).addReg(C166::R0);
    if (Offset)
      BuildMI(MBB, II, DL, TII.get(C166::ADDri), Dst)
          .addReg(Dst)
          .addImm(Offset);
    MI.eraseFromParent();
    return true;
  }

  MI.getOperand(FIOperandNum).ChangeToRegister(C166::R0, false);
  MI.getOperand(FIOperandNum + 1).ChangeToImmediate(Offset);
  return false;
}

Register C166RegisterInfo::getFrameRegister(const MachineFunction &) const {
  return C166::R0;
}
