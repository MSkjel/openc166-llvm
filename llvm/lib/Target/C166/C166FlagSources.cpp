//===-- C166FlagSources.cpp - Zero tests next to what set their flags -----===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A test of a register against 0 (BRCC r, #0) needs no CMP when the
// instruction right before it set Z and N from r (C166AsmPrinter). After
// register allocation, spill code, constants and other moves often come
// between the two:
//
//   MOVBZ R4, NOF flag / MOV R5, #0 / MOV R8, [R0+#2] / CMP R4, #0 / JMP
//
// The instruction that made r goes down to the test when nothing between
// reads or changes r, changes what it reads, reads the flags, or (for a
// load) stores where it reads:
//
//   MOV R5, #0 / MOV R8, [R0+#2] / MOVBZ R4, NOF flag / JMP
//
// Not a step by 1, which the AsmPrinter makes one CMPD1/CMPI1 with the test.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166InstrInfo.h"
#include "C166Subtarget.h"
#include "MCTargetDesc/C166CondCode.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"

using namespace llvm;

namespace {

class C166FlagSources : public MachineFunctionPass {
public:
  static char ID;
  C166FlagSources() : MachineFunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 zero tests next to what set their flags";
  }
  bool runOnMachineFunction(MachineFunction &MF) override;
};

} // namespace

char C166FlagSources::ID = 0;

/// Instructions looked at above a test.
static constexpr unsigned MaxDistance = 8;

/// The register a BRCC tests against 0 on Z and N alone, if it is one.
static Register testedRegister(const MachineInstr &MI, bool &Byte) {
  switch (MI.getOpcode()) {
  case C166::BRCCri:
    Byte = false;
    return MI.getOperand(1).isImm() &&
                   C166InstrInfo::signTestCond(MI.getOperand(1).getImm(),
                                               MI.getOperand(2).getImm())
               ? MI.getOperand(0).getReg()
               : Register();
  case C166::BRCCBri: {
    Byte = true;
    unsigned Cond = MI.getOperand(2).getImm();
    return MI.getOperand(1).isImm() &&
                   (MI.getOperand(1).getImm() & 0xFF) == 0 &&
                   (Cond == C166CC::EQ || Cond == C166CC::NE)
               ? MI.getOperand(0).getReg()
               : Register();
  }
  default:
    return Register();
  }
}

/// Whether Src, which sets the flags of R, can go down past Between.
static bool canSinkPast(const MachineInstr &Src, const MachineInstr &Between,
                        const TargetRegisterInfo *TRI) {
  if (Between.isDebugInstr())
    return true;
  if (Between.readsRegister(C166::PSW, TRI))
    return false;
  for (const MachineOperand &O : Src.operands()) {
    if (!O.isReg() || !O.getReg() || O.getReg() == C166::PSW)
      continue;
    if (Between.modifiesRegister(O.getReg(), TRI))
      return false;
    if (O.isDef() && Between.readsRegister(O.getReg(), TRI))
      return false;
  }
  if (!Src.mayLoadOrStore())
    return true;
  if (Between.hasUnmodeledSideEffects())
    return false;
  if (!Between.mayLoadOrStore())
    return true;
  if (Src.hasOrderedMemoryRef() && Between.hasOrderedMemoryRef())
    return false;
  if (!Src.mayStore() && !Between.mayStore())
    return true;
  return !Src.mayAlias(static_cast<AAResults *>(nullptr), Between,
                       /*UseTBAA=*/false);
}

bool C166FlagSources::runOnMachineFunction(MachineFunction &MF) {
  if (skipFunction(MF.getFunction()))
    return false;
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  bool Changed = false;
  for (MachineBasicBlock &MBB : MF) {
    for (MachineInstr &Test : MBB.terminators()) {
      bool Byte;
      Register R = testedRegister(Test, Byte);
      if (!R)
        continue;
      // The last instruction above the test that writes R, with nothing
      // between that reads it.
      MachineInstr *Src = nullptr;
      SmallVector<MachineInstr *, MaxDistance> Between;
      for (auto I = Test.getIterator(); I != MBB.begin();) {
        --I;
        if (I->isDebugInstr())
          continue;
        if (I->isTerminator() || I->isCall())
          break;
        if (I->modifiesRegister(R, TRI)) {
          Src = &*I;
          break;
        }
        if (I->readsRegister(R, TRI) || Between.size() == MaxDistance)
          break;
        Between.push_back(&*I);
      }
      if (!Src || Between.empty() || !Src->getNumExplicitDefs() ||
          !Src->getOperand(0).isReg() || Src->getOperand(0).getReg() != R ||
          Src->isCall() || Src->hasUnmodeledSideEffects() ||
          Src->isInlineAsm() ||
          !(Byte ? C166InstrInfo::byteLoadSetsZ(Src->getOpcode())
                 : C166InstrInfo::setsZN(Src->getOpcode())))
        continue;
      // A step by 1 with the test is one CMPD1/CMPI1 already
      // (C166AsmPrinter::stepFor).
      if ((Src->getOpcode() == C166::SUBri || Src->getOpcode() == C166::ADDri) &&
          Src->getOperand(2).isImm() && Src->getOperand(2).getImm() == 1)
        continue;
      if (!all_of(Between, [&](const MachineInstr *B) {
            return canSinkPast(*Src, *B, TRI);
          }))
        continue;
      MBB.splice(Test.getIterator(), &MBB, Src->getIterator());
      Changed = true;
    }
  }
  return Changed;
}

FunctionPass *llvm::createC166FlagSources() { return new C166FlagSources(); }
