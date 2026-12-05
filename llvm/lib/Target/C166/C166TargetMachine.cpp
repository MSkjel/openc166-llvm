//===-- C166TargetMachine.cpp - Define TargetMachine for C166 -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166TargetMachine.h"
#include "C166AliasAnalysis.h"
#include "llvm/Passes/PassBuilder.h"
#include "C166.h"
#include "C166MachineFunctionInfo.h"
#include "TargetInfo/C166TargetInfo.h"
#include "C166Globals.h"
#include "C166TargetTransformInfo.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/Utils/Local.h"
#include "llvm/IR/Dominators.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/CodeGen/Passes.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Transforms/Scalar.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/CodeGen/TargetPassConfig.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

namespace {
/// ELF sections, which the target streamer maps onto A166 sections. Module
/// metadata (linker options, dependent libraries, the call graph profile of
/// a profile-guided build: .cg_profile) has no A166 form and is left out.
class C166TargetObjectFile : public TargetLoweringObjectFileELF {
public:
  void emitModuleMetadata(MCStreamer &Streamer, Module &M) const override {}
};
} // namespace

C166TargetMachine::C166TargetMachine(const Target &T, const Triple &TT,
                                     StringRef CPU, StringRef FS,
                                     const TargetOptions &Options,
                                     std::optional<Reloc::Model> RM,
                                     std::optional<CodeModel::Model> CM,
                                     CodeGenOptLevel OL, bool JIT)
    : CodeGenTargetMachineImpl(T, TT.computeDataLayout(Options.MCOptions.getABIName()), TT, CPU, FS, Options,
                               RM.value_or(Reloc::Static),
                               getEffectiveCodeModel(CM, CodeModel::Small), OL),
      TLOF(std::make_unique<C166TargetObjectFile>()),
      Subtarget(TT, std::string(CPU), std::string(FS), *this) {
  // .addrsig is an ELF section that A166 has no syntax for.
  this->Options.EmitAddrsig = false;
  // One ELF section per global, which the target streamer maps back onto
  // the module's A166 sections. This keeps zero-initialised statics out of
  // ELF's .local/.comm, which A166 has no syntax for.
  this->Options.DataSections = true;
  initAsmInfo();
}

C166TargetMachine::~C166TargetMachine() = default;

MachineFunctionInfo *C166TargetMachine::createMachineFunctionInfo(
    BumpPtrAllocator &Allocator, const Function &F,
    const TargetSubtargetInfo *STI) const {
  return C166MachineFunctionInfo::create<C166MachineFunctionInfo>(Allocator,
                                                                  F, STI);
}

bool C166TargetMachine::addPassesToEmitFile(
    PassManagerBase &PM, raw_pwrite_stream &Out, raw_pwrite_stream *DwoOut,
    CodeGenFileType FileType, bool DisableVerify,
    MachineModuleInfoWrapperPass *MMIWP) {
  if (FileType == CodeGenFileType::ObjectFile)
    FileType = CodeGenFileType::AssemblyFile;
  return CodeGenTargetMachineImpl::addPassesToEmitFile(
      PM, Out, DwoOut, FileType, DisableVerify, MMIWP);
}

namespace {

/// IR changes for far data (the medium and large models).
///
/// With far data, Clang makes the address of a local va_list far, and
/// va_start, va_arg and va_end take it in that form; InferAddressSpaces
/// does not look into them. Give them the near local itself. va_arg itself
/// becomes loads and a store here (the va_list is a far pointer to the
/// next argument, which moves on by the argument's size in words): the
/// SelectionDAG would make it with 32-bit nodes after type legalisation.
class C166NearVAList : public FunctionPass {
public:
  static char ID;
  C166NearVAList() : FunctionPass(ID) {}
  StringRef getPassName() const override { return "C166 far data fixups"; }

  bool runOnFunction(Function &F) override {
    bool Changed = false;
    auto Near = [](Value *V) -> Value * {
      if (auto *C = dyn_cast<AddrSpaceCastInst>(V))
        if (C->getSrcAddressSpace() == 4)
          return C->getPointerOperand();
      return nullptr;
    };
    for (Instruction &I : make_early_inc_range(instructions(F))) {
      if (auto *VA = dyn_cast<VAArgInst>(&I)) {
        Value *P = VA->getPointerOperand();
        if (Value *N = Near(P))
          P = N;
        const DataLayout &DL = F.getDataLayout();
        IRBuilder<> B(VA);
        Type *PtrTy = B.getPtrTy(0);
        Value *Arg = B.CreateAlignedLoad(PtrTy, P, Align(2));
        Value *V = B.CreateAlignedLoad(VA->getType(), Arg, Align(2));
        uint64_t Size = alignTo(DL.getTypeStoreSize(VA->getType()), 2);
        B.CreateAlignedStore(B.CreateConstInBoundsGEP1_32(B.getInt8Ty(), Arg,
                                                          Size),
                             P, Align(2));
        V->takeName(VA);
        VA->replaceAllUsesWith(V);
        VA->eraseFromParent();
        Changed = true;
        continue;
      }
      auto *II = dyn_cast<IntrinsicInst>(&I);
      if (II && (II->getIntrinsicID() == Intrinsic::modf ||
                 II->getIntrinsicID() == Intrinsic::frexp)) {
        Changed |= callForTwoResults(II);
        continue;
      }
      if (!II || (II->getIntrinsicID() != Intrinsic::vastart &&
                  II->getIntrinsicID() != Intrinsic::vaend &&
                  II->getIntrinsicID() != Intrinsic::vacopy))
        continue;
      // vacopy(dst, src) has one pointer type for both: both must be near.
      SmallVector<Value *, 2> Args;
      for (Value *A : II->args())
        if (Value *P = Near(A))
          Args.push_back(P);
      if (Args.size() != II->arg_size())
        continue;
      IRBuilder<> B(II);
      B.CreateIntrinsic(II->getIntrinsicID(), {Args[0]->getType()}, Args);
      II->eraseFromParent();
      Changed = true;
    }
    return Changed;
  }

  /// llvm.modf and llvm.frexp as calls to modf/modff and frexp/frexpf with
  /// a far pointer to a local for the second result. The SelectionDAG would
  /// make the call with a near pointer where a far one is expected.
  static bool callForTwoResults(IntrinsicInst *II) {
    Type *FT = II->getArgOperand(0)->getType();
    if (!FT->isFloatTy() && !FT->isDoubleTy())
      return false;
    bool Modf = II->getIntrinsicID() == Intrinsic::modf;
    auto *ST = cast<StructType>(II->getType());
    Type *SecondTy = ST->getElementType(1);
    std::string Name = Modf ? "modf" : "frexp";
    if (FT->isFloatTy())
      Name += "f";
    Module &M = *II->getModule();
    const DataLayout &DL = M.getDataLayout();
    IRBuilder<> Entry(&*II->getFunction()->getEntryBlock().getFirstInsertionPt());
    AllocaInst *Slot = Entry.CreateAlloca(SecondTy, DL.getAllocaAddrSpace());
    IRBuilder<> B(II);
    Value *Far = B.CreateAddrSpaceCast(Slot, B.getPtrTy(0));
    FunctionCallee Fn = M.getOrInsertFunction(
        Name, FunctionType::get(FT, {FT, B.getPtrTy(0)}, false));
    Value *First = B.CreateCall(Fn, {II->getArgOperand(0), Far});
    Value *Second = B.CreateLoad(SecondTy, Slot);
    Value *R = B.CreateInsertValue(PoisonValue::get(ST), First, 0);
    R = B.CreateInsertValue(R, Second, 1);
    II->replaceAllUsesWith(R);
    II->eraseFromParent();
    return true;
  }
};
char C166NearVAList::ID = 0;

/// Far address arithmetic before instruction selection.
///
/// _shuge pointers (address space 5) point into one segment: their
/// arithmetic is on the 16-bit segment offset only, the segment stays. The
/// data layout gives them a 16-bit index, but the SelectionDAG would add
/// the offset to all 32 bits (ADD/ADDC); here each GEP becomes the add on
/// the low word. Runs after CodeGenPrepare, which makes GEPs of its own.
class C166ShugeArith : public FunctionPass {
public:
  static char ID;
  C166ShugeArith() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 _shuge pointer arithmetic";
  }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.setPreservesCFG();
  }

  /// A far address made from a page and page offset as _mkfp does it:
  /// (P >> 2) << 16 | Lo, Lo = P << 14 | O & 3FFFH.
  static bool matchPageAddress(Value *V, Value *&P, Value *&O, Value *&Lo,
                               uint64_t &Mask) {
    using namespace PatternMatch;
    Value *X;
    if (!match(V, m_c_Or(m_Shl(m_ZExt(m_LShr(m_Value(P), m_SpecificInt(2))),
                               m_SpecificInt(16)),
                         m_ZExt(m_Value(Lo)))) ||
        !P->getType()->isIntegerTy(16) || !Lo->getType()->isIntegerTy(16))
      return false;
    const APInt *M;
    return match(Lo, m_c_Or(m_Shl(m_Specific(P), m_SpecificInt(14)),
                            m_Value(X))) &&
           match(X, m_And(m_Value(O), m_APInt(M))) && M->ule(0x3FFF) &&
           ((Mask = M->getZExtValue()), true);
  }

  /// The address of a load or store through such a pointer made again
  /// right before it, so that the SelectionDAG sees all of it and reads with
  /// EXTP P (see C166TargetLowering::PerformDAGCombine).
  static bool remakePageAddress(Instruction &I) {
    Value *Ptr = getLoadStorePointerOperand(&I);
    auto *Cast = dyn_cast_or_null<IntToPtrInst>(Ptr);
    Value *P, *O, *Lo;
    uint64_t Mask;
    if (!Cast || !matchPageAddress(Cast->getOperand(0), P, O, Lo, Mask))
      return false;
    // Not where the segment offset is used for more than addresses: it is
    // made anyway then, and P and O would be kept as well.
    auto AddressOnly = [](Value *V) {
      return all_of(V->users(), [](User *Z) {
        return isa<ZExtInst>(Z) && all_of(Z->users(), [](User *Or) {
                 return all_of(Or->users(),
                               [](User *C) { return isa<IntToPtrInst>(C); });
               });
      });
    };
    if (!AddressOnly(Lo))
      return false;
    IRBuilder<> B(&I);
    Type *I32 = B.getInt32Ty();
    Value *Seg = B.CreateShl(B.CreateZExt(B.CreateLShr(P, 2), I32), 16);
    Value *Sof = B.CreateOr(B.CreateShl(P, 14), B.CreateAnd(O, Mask));
    Value *NewP = B.CreateIntToPtr(B.CreateOr(Seg, B.CreateZExt(Sof, I32)),
                                   Ptr->getType());
    I.replaceUsesOfWith(Ptr, NewP);
    RecursivelyDeleteTriviallyDeadInstructions(Ptr);
    return true;
  }

  bool runOnFunction(Function &F) override {
    const DataLayout &DL = F.getDataLayout();
    bool Changed = false;
    SmallVector<Instruction *, 16> Accesses;
    for (Instruction &I : instructions(F))
      if (isa<LoadInst>(I) || isa<StoreInst>(I))
        Accesses.push_back(&I);
    for (Instruction *I : Accesses)
      Changed |= remakePageAddress(*I);
    for (Instruction &I : make_early_inc_range(instructions(F))) {
      auto *GEP = dyn_cast<GetElementPtrInst>(&I);
      if (!GEP || GEP->getAddressSpace() != 5 ||
          !GEP->getType()->isPointerTy())
        continue;
      IRBuilder<> B(GEP);
      Value *Off = emitGEPOffset(&B, DL, GEP);
      Type *I16 = B.getInt16Ty(), *I32 = B.getInt32Ty();
      Value *P = B.CreatePtrToInt(GEP->getPointerOperand(), I32);
      Value *Lo = B.CreateAdd(B.CreateTrunc(P, I16),
                              B.CreateSExtOrTrunc(Off, I16));
      Value *R = B.CreateOr(B.CreateAnd(P, 0xFFFF0000u),
                            B.CreateZExt(Lo, I32));
      Value *NewP = B.CreateIntToPtr(R, GEP->getType());
      NewP->takeName(GEP);
      GEP->replaceAllUsesWith(NewP);
      GEP->eraseFromParent();
      Changed = true;
    }
    return Changed;
  }
};
char C166ShugeArith::ID = 0;

/// After a loop, the value its counter had in the last step is the step's
/// new value minus the increment. Using that keeps the old value from
/// living past the increment in every step, which costs a register copy
/// there (MOV Rn, Rm; SUB Rm, #2), for an ADD (or a displacement) once
/// after the loop.
class C166LoopExitValues : public FunctionPass {
public:
  static char ID;
  C166LoopExitValues() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 loop counter values after the loop";
  }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<LoopInfoWrapperPass>();
    AU.addRequired<DominatorTreeWrapperPass>();
  }

  static bool rewrite(Loop &L, DominatorTree &DT, LoopInfo &LI) {
    bool Changed = false;
    BasicBlock *Latch = L.getLoopLatch();
    if (!Latch)
      return false;
    for (PHINode &P : L.getHeader()->phis()) {
      if (!P.getType()->isIntegerTy(16))
        continue;
      auto *S = dyn_cast<BinaryOperator>(P.getIncomingValueForBlock(Latch));
      const APInt *C;
      if (!S || !L.contains(S) ||
          !PatternMatch::match(
              S, PatternMatch::m_c_Add(PatternMatch::m_Specific(&P),
                                       PatternMatch::m_APInt(C))))
        continue;
      // Only if every use after the loop can take it: the old value is
      // live across the increment otherwise anyway. A phi's use is at the
      // end of the block it comes from; from inside the loop, on an edge
      // of its own.
      SmallVector<std::pair<Use *, BasicBlock *>, 4> Outside;
      bool All = true;
      for (Use &U : P.uses()) {
        auto *I = cast<Instruction>(U.getUser());
        BasicBlock *From = nullptr;
        if (auto *Phi = dyn_cast<PHINode>(I)) {
          From = Phi->getIncomingBlock(U);
          if (!L.contains(From) && !DT.dominates(S, From->getTerminator()))
            All = false;
          else if (L.contains(From) &&
                   (L.contains(I) || !DT.dominates(S, From->getTerminator())))
            All = false;
        } else if (L.contains(I)) {
          continue;
        } else if (!DT.dominates(S, U)) {
          All = false;
        }
        if (!All)
          break;
        Outside.push_back({&U, From});
      }
      if (!All || Outside.empty())
        continue;
      for (auto [U, From] : Outside) {
        Instruction *At = cast<Instruction>(U->getUser());
        if (From) {
          if (L.contains(From)) {
            BasicBlock *To = cast<PHINode>(At)->getParent();
            From = SplitEdge(From, To, &DT, &LI);
          }
          At = From->getTerminator();
        }
        IRBuilder<> B(At);
        U->set(B.CreateSub(S, B.getInt(*C)));
      }
      Changed = true;
    }
    for (Loop *Sub : L)
      Changed |= rewrite(*Sub, DT, LI);
    return Changed;
  }

  bool runOnFunction(Function &F) override {
    if (skipFunction(F))
      return false;
    auto &LI = getAnalysis<LoopInfoWrapperPass>().getLoopInfo();
    auto &DT = getAnalysis<DominatorTreeWrapperPass>().getDomTree();
    bool Changed = false;
    for (Loop *L : LI)
      Changed |= rewrite(*L, DT, LI);
    return Changed;
  }
};
char C166LoopExitValues::ID = 0;

class C166PassConfig : public TargetPassConfig {
public:
  C166PassConfig(C166TargetMachine &TM, PassManagerBase &PM)
      : TargetPassConfig(TM, PM) {}

  C166TargetMachine &getC166TargetMachine() const {
    return getTM<C166TargetMachine>();
  }

  // With far data, unqualified pointers are far, and Clang makes the
  // address of a local (address space 4) far as soon as it is taken. Where
  // the pointer is only used to access the local, use the near one.
  void addIRPasses() override {
    // Near words at constant addresses told apart for the codegen passes
    // too (C166AA).
    addPass(createC166AAWrapperPass());
    addPass(createC166ExternalAAWrapperPass());
    if (C166::farDataModel(TM->createDataLayout())) {
      addPass(new C166NearVAList());
      addPass(createInferAddressSpacesPass(0));
    }
    // _divu32 and friends as DIVLU/DIVL, while their assumptions are there,
    // and divisions whose quotient is used where it fits 16 bits as DIVL
    // and V, before their fit tests become compares of words. At every
    // optimisation level (as WideShifts below).
    bool Opt = getOptLevel() != CodeGenOptLevel::None;
    if (Opt) {
      // A _Bool result decided by branches: their constants on each path,
      // before the conditions are cloned next to their branches.
      addPass(createC166BoolReturns());
      // _putbit of a 0/1 value the paths decide: BSET and BCLR on them.
      addPass(createC166PutBitPaths());
      // Volatile bit updates merged across paths back onto each path
      // (BSET/BCLR, no read-modify-write).
      addPass(createC166VolatileBits());
      // A store through a select of near addresses: a direct store on each
      // path (compiler issue 39).
      addPass(createC166DirectStores());
      addPass(createC166DivL());
      // 32-bit compares as compares of words before the selects on them
      // become branches.
      addPass(createC166WideCompares());
      addPass(createC166OverflowSelect());
      // The constant part of an array index into the displacement
      // ([Rw+#SOF (x+2s)]), so that the index it is added to is all a
      // conditional step changes (a search step: OR i, #s on its path).
      addPass(createSeparateConstOffsetFromGEPPass());
      addPass(createEarlyCSEPass());
    }
    // At every optimisation level: the library calls it replaces are not
    // there without the C runtime. Before CodeGenPrepare, which drops the
    // assumptions that bound a count.
    addPass(createC166WideShifts());
    if (!Opt)
      addPass(createC166DivL());
    TargetPassConfig::addIRPasses();
  }

  void addCodeGenPrepare() override {
    TargetPassConfig::addCodeGenPrepare();
    addPass(new C166ShugeArith());
    if (getOptLevel() != CodeGenOptLevel::None) {
      addPass(new C166LoopExitValues());
      // After CodeGenPrepare, which would sink the SUB back to its users.
      addPass(createC166SubBranch());
      addPass(createC166BranchConditions());
    }
  }

  // Loads folded into their users first, so that Machine Sinking can move
  // what that leaves out of loops.
  void addMachineSSAOptimization() override {
    addPass(createC166FoldLoads());
    TargetPassConfig::addMachineSSAOptimization();
  }

  void addPreRegAlloc() override {
    if (getOptLevel() != CodeGenOptLevel::None) {
      addPass(createC166FlagBranches());
      addPass(createC166ConstantsAfterCalls());
    }
  }

  bool addInstSelector() override {
    addPass(createC166ISelDag(getC166TargetMachine(), getOptLevel()));
    return false;
  }

  // JB/JNB reach only about 256 bytes.
  void addPreEmitPass() override {
    if (getOptLevel() != CodeGenOptLevel::None) {
      addPass(createC166MDOperands());
      addPass(createC166DeadExtends());
      addPass(createC166EdgeMoves());
      addPass(createC166FlagSources());
    }
    addPass(&BranchRelaxationPassID);
    if (getOptLevel() != CodeGenOptLevel::None)
      addPass(createC166ReturnJumps());
  }
};

} // namespace

TargetTransformInfo
C166TargetMachine::getTargetTransformInfo(const Function &F) const {
  return TargetTransformInfo(std::make_unique<C166TTIImpl>(this, F));
}

void C166TargetMachine::registerPassBuilderCallbacks(PassBuilder &PB) {
  PB.registerAnalysisRegistrationCallback([](FunctionAnalysisManager &FAM) {
    FAM.registerPass([] { return C166AA(); });
  });
  PB.registerParseAACallback([](StringRef Name, AAManager &AAM) {
    if (Name != "c166-aa")
      return false;
    AAM.registerFunctionAnalysis<C166AA>();
    return true;
  });
}

void C166TargetMachine::registerDefaultAliasAnalyses(AAManager &AAM) {
  AAM.registerFunctionAnalysis<C166AA>();
}

TargetPassConfig *C166TargetMachine::createPassConfig(PassManagerBase &PM) {
  return new C166PassConfig(*this, PM);
}

extern "C" LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC166Target() {
  RegisterTargetMachine<C166TargetMachine> X(getTheC166Target());
  PassRegistry &PR = *PassRegistry::getPassRegistry();
  initializeC166AsmPrinterPass(PR);
  initializeC166DAGToDAGISelLegacyPass(PR);
}
