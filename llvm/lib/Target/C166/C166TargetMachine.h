//===-- C166TargetMachine.h - Define TargetMachine for C166 -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166TARGETMACHINE_H
#define LLVM_LIB_TARGET_C166_C166TARGETMACHINE_H

#include "C166Subtarget.h"
#include "llvm/CodeGen/CodeGenTargetMachineImpl.h"
#include <optional>

namespace llvm {

class C166TargetMachine : public CodeGenTargetMachineImpl {
  std::unique_ptr<TargetLoweringObjectFile> TLOF;
  C166Subtarget Subtarget;

public:
  C166TargetMachine(const Target &T, const Triple &TT, StringRef CPU,
                    StringRef FS, const TargetOptions &Options,
                    std::optional<Reloc::Model> RM,
                    std::optional<CodeModel::Model> CM, CodeGenOptLevel OL,
                    bool JIT);
  ~C166TargetMachine() override;

  const C166Subtarget *getSubtargetImpl(const Function &) const override {
    return &Subtarget;
  }

  TargetPassConfig *createPassConfig(PassManagerBase &PM) override;

  // C166AA: near words at constant addresses that do not overlap.
  void registerPassBuilderCallbacks(PassBuilder &PB) override;
  void registerDefaultAliasAnalyses(AAManager &AAM) override;

  TargetTransformInfo getTargetTransformInfo(const Function &F) const override;

  /// Interprocedural register allocation: a call to a function of the module
  /// compiled before keeps values in the registers it leaves alone (16
  /// registers; saves and spills go to the user stack).
  bool useIPRA() const override {
    return getOptLevel() != CodeGenOptLevel::None;
  }

  TargetLoweringObjectFile *getObjFileLowering() const override {
    return TLOF.get();
  }

  MachineFunctionInfo *
  createMachineFunctionInfo(BumpPtrAllocator &Allocator, const Function &F,
                            const TargetSubtargetInfo *STI) const override;

  /// An object file for C166 is A166 source: openc166 links modules as
  /// source, and there is no OMF-166 writer. So an object file request
  /// writes assembly, and "clang -c" works with openc166 as the linker.
  bool addPassesToEmitFile(PassManagerBase &PM, raw_pwrite_stream &Out,
                           raw_pwrite_stream *DwoOut, CodeGenFileType FileType,
                           bool DisableVerify = true,
                           MachineModuleInfoWrapperPass *MMIWP =
                               nullptr) override;
};

} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166TARGETMACHINE_H
