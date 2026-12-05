//===-- C166InstrInfo.h - C166 instruction information -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166INSTRINFO_H
#define LLVM_LIB_TARGET_C166_C166INSTRINFO_H

#include "C166RegisterInfo.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include <optional>

#define GET_INSTRINFO_HEADER
#include "C166GenInstrInfo.inc"

namespace llvm {

class C166Subtarget;

class C166InstrInfo : public C166GenInstrInfo {
  const C166RegisterInfo RI;
  virtual void anchor();

public:
  explicit C166InstrInfo(const C166Subtarget &STI);

  const C166RegisterInfo &getRegisterInfo() const { return RI; }

  void copyPhysReg(MachineBasicBlock &MBB, MachineBasicBlock::iterator I,
                   const DebugLoc &DL, Register DestReg, Register SrcReg,
                   bool KillSrc, bool RenamableDest = false,
                   bool RenamableSrc = false) const override;

  void storeRegToStackSlot(
      MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register SrcReg,
      bool IsKill, int FrameIndex, const TargetRegisterClass *RC, Register VReg,
      MachineInstr::MIFlag Flags = MachineInstr::NoFlags) const override;
  void loadRegFromStackSlot(
      MachineBasicBlock &MBB, MachineBasicBlock::iterator MI, Register DestReg,
      int FrameIndex, const TargetRegisterClass *RC, Register VReg,
      unsigned SubReg = 0,
      MachineInstr::MIFlag Flags = MachineInstr::NoFlags) const override;

  bool analyzeBranch(MachineBasicBlock &MBB, MachineBasicBlock *&TBB,
                     MachineBasicBlock *&FBB,
                     SmallVectorImpl<MachineOperand> &Cond,
                     bool AllowModify) const override;
  unsigned insertBranch(MachineBasicBlock &MBB, MachineBasicBlock *TBB,
                        MachineBasicBlock *FBB, ArrayRef<MachineOperand> Cond,
                        const DebugLoc &DL,
                        int *BytesAdded = nullptr) const override;
  unsigned removeBranch(MachineBasicBlock &MBB,
                        int *BytesRemoved = nullptr) const override;
  bool
  reverseBranchCondition(SmallVectorImpl<MachineOperand> &Cond) const override;

  unsigned getInstSizeInBytes(const MachineInstr &MI) const override;

  /// Whether MI reaches an ESFR through a short reg or bitoff operand and so
  /// needs an EXTR before it.
  static bool needsEXTR(const MachineInstr &MI);

  /// Whether the instruction sets Z and N from the word it writes.
  static bool setsZN(unsigned Opc);
  /// Whether the instruction is a byte read (MOVB) that sets Z from the byte.
  static bool byteLoadSetsZ(unsigned Opc);
  /// For a test of a word against Imm with condition Cond: the condition on
  /// Z or N alone (Z and N set from the word) that decides it, if any.
  static std::optional<unsigned> signTestCond(int64_t Imm, unsigned Cond);

  MachineInstr *optimizeLoadInstr(MachineInstr &MI,
                                  const MachineRegisterInfo *MRI,
                                  Register &FoldAsLoadDefReg,
                                  MachineInstr *&DefMI,
                                  MachineInstr *&CopyMI) const override;
  bool isBranchOffsetInRange(unsigned BranchOpc,
                             int64_t BrOffset) const override;
  MachineBasicBlock *getBranchDestBlock(const MachineInstr &MI) const override;
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166INSTRINFO_H
