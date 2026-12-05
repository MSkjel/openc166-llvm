//===-- C166FrameLowering.h - C166 frame lowering ---------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166FRAMELOWERING_H
#define LLVM_LIB_TARGET_C166_C166FRAMELOWERING_H

#include "llvm/CodeGen/TargetFrameLowering.h"

namespace llvm {

/// The frame is on the user stack, addressed through R0 (TASKING C166):
///
///   incoming stack arguments    <- R0 on entry
///   saved R9..R6 (those used)      MOV [-R0], Rn
///   locals and spill slots
///   outgoing stack arguments    <- R0 after the prologue
///
/// The system stack holds only return addresses.
class C166FrameLowering : public TargetFrameLowering {
public:
  C166FrameLowering()
      : TargetFrameLowering(TargetFrameLowering::StackGrowsDown, Align(2), 0) {
  }

  void emitPrologue(MachineFunction &MF, MachineBasicBlock &MBB) const override;
  void emitEpilogue(MachineFunction &MF, MachineBasicBlock &MBB) const override;

  void determineCalleeSaves(MachineFunction &MF, BitVector &SavedRegs,
                            RegScavenger *RS) const override;
  /// With IPRA, every function still saves R6..R9 it changes: a local one
  /// that left them to its callers would make a caller that calls it only
  /// on a rare path save them on every call (no shrink-wrapping).
  bool isProfitableForNoCSROpt(const Function &F) const override {
    return false;
  }

  bool spillCalleeSavedRegisters(MachineBasicBlock &MBB,
                                 MachineBasicBlock::iterator MI,
                                 ArrayRef<CalleeSavedInfo> CSI,
                                 const TargetRegisterInfo *TRI) const override;
  bool
  restoreCalleeSavedRegisters(MachineBasicBlock &MBB,
                              MachineBasicBlock::iterator MI,
                              MutableArrayRef<CalleeSavedInfo> CSI,
                              const TargetRegisterInfo *TRI) const override;

  MachineBasicBlock::iterator
  eliminateCallFramePseudoInstr(MachineFunction &MF, MachineBasicBlock &MBB,
                                MachineBasicBlock::iterator I) const override;

protected:
  bool hasFPImpl(const MachineFunction &MF) const override { return false; }
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166FRAMELOWERING_H
