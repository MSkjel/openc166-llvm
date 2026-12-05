//===-- C166AsmPrinter.cpp - C166 assembly writer -------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Writes assembly in Keil A166 syntax for openc166.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166Globals.h"
#include "C166TargetMachine.h"
#include "MCTargetDesc/C166CondCode.h"
#include "MCTargetDesc/C166MCExpr.h"
#include "MCTargetDesc/C166InstPrinter.h"
#include "MCTargetDesc/C166TargetStreamer.h"
#include "TargetInfo/C166TargetInfo.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/CodeGen/AsmPrinter.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/CodeGen/MachineInstr.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"
#include "llvm/CodeGen/TargetLoweringObjectFileImpl.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/Module.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCSectionELF.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Compiler.h"
#include <map>
#include <optional>
#include <set>
#include <vector>

using namespace llvm;

#define DEBUG_TYPE "asm-printer"

namespace {

/// A load or store through a _far/_huge pointer (FLD*, FST*) or of a named
/// _far/_huge variable (FLDA*, FSTA*): whether it is EXTP rather than EXTS,
/// its segment or page (a register, or the variable for a named one), and
/// how many instructions it prints (a byte load extends after the MOVB).
struct FarAccess {
  bool Far;
  const MachineOperand *Seg;
  bool Named;
  unsigned Count;
};

class C166AsmPrinter : public AsmPrinter {
  /// Names defined elsewhere that this module uses, as "name : TYPE".
  SetVector<std::string, std::vector<std::string>, std::set<std::string>>
      Externals;
  /// Interrupt functions with a vector: (number, symbol).
  std::vector<std::pair<int, MCSymbol *>> Vectors;
  /// _using() register banks: name and the highest register used.
  std::map<std::string, unsigned> Banks;
  /// The last instruction written changed CP (SCXT CP): the next may not
  /// use a GPR.
  bool CPChanged = false;
  bool TailJumped = false; // the RETS after a CALLS emitted as JMPS
  /// How many of the _far/_huge accesses that follow the last EXTS/EXTP
  /// written it still covers.
  unsigned ExtCovered = 0;
  /// How many of the ESFR accesses that follow the last EXTR it still
  /// covers.
  unsigned ExtrCovered = 0;
  /// The source position of the last line marker written.
  const DIFile *MarkerFile = nullptr;
  unsigned MarkerLine = 0;

public:
  static char ID;

  C166AsmPrinter(TargetMachine &TM, std::unique_ptr<MCStreamer> Streamer)
      : AsmPrinter(TM, std::move(Streamer), ID) {}

  StringRef getPassName() const override { return "C166 Assembly Printer"; }

  bool doInitialization(Module &M) override;
  void emitInstruction(const MachineInstr *MI) override;
  void emitFunctionBodyEnd() override;
  void emitGlobalVariable(const GlobalVariable *GV) override;
  void emitLinkage(const GlobalValue *GV, MCSymbol *GVSym) const override;
  void emitFixedVariable(const GlobalVariable *GV);
  void emitFarVariable(const GlobalVariable *GV);
  void emitGlobalAlias(const Module &M, const GlobalAlias &GA) override;
  const MCExpr *lowerConstant(const Constant *CV, const Constant *BaseCV,
                              uint64_t Offset) override;
  void emitEndOfAsmFile(Module &M) override;
  void emitFunctionEntryLabel() override;
  bool PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                       const char *ExtraCode, raw_ostream &OS) override;

private:
  MCSymbol *symbolFor(const GlobalValue *GV);
  bool sameSegment(const FarAccess &A, const FarAccess &B) const;
  void emitFarExt(const MachineInstr *MI);
  void emitExtr(const MachineInstr *MI);
  MCOperand lowerOperand(const MachineOperand &MO);
  bool isNearData(const GlobalValue *GV) const;
  // Lowering the operands of a bit instruction (BSET, JB, ...).
  bool BitOperand = false;
  MCOperand lowerSymbol(const MCSymbol *Sym, int64_t Offset);
  void lowerInstruction(const MachineInstr *MI, MCInst &Inst);
  void emit(unsigned Opcode, ArrayRef<MCOperand> Ops);
  bool expandPseudo(const MachineInstr *MI);
  std::optional<unsigned> flagsAlreadySet(const MachineInstr *MI) const;
  std::optional<unsigned> carryAlreadySet(const MachineInstr *MI) const;
  std::optional<unsigned> compareAlreadyMade(const MachineInstr *MI) const;
  bool byteFlagsSet(const MachineInstr *MI) const;
  const MachineInstr *stepFor(const MachineInstr *Branch) const;
  bool stepAbsorbed(const MachineInstr *Step) const;
  // A branch on the overflow of the SADDO/SSUBO just printed, which is
  // printed as JMP cc_V / cc_NV on the flags of its ADD or SUB.
  const MachineInstr *OverflowBranch = nullptr;
  void overflowBit(const MachineInstr *MI, unsigned OvIdx);
  unsigned OverflowCond = 0;
  void emitLineMarker(const MachineInstr *MI);
};

} // namespace

bool C166AsmPrinter::doInitialization(Module &M) {
  // A166 names cannot contain '.', which LLVM uses in the names it makes up
  // (.str, f.counter for a static local). Those names are private to the
  // module, so they can be changed.
  for (GlobalValue &GV : M.global_values()) {
    if (!GV.hasLocalLinkage() || !GV.getName().contains('.'))
      continue;
    std::string Name = GV.getName().str();
    std::replace(Name.begin(), Name.end(), '.', '?');
    GV.setName(Name);
  }

  // The section names are made from the module name, so the target streamer
  // must know it before the first section is opened.
  if (auto *TS =
          static_cast<C166TargetAsmStreamer *>(OutStreamer->getTargetStreamer()))
  {
    TS->setModuleName(M.getSourceFileName());
    TS->setSegmented(C166::segmentedModel(M));
  }
  return AsmPrinter::doInitialization(M);
}

/// The A166 type of an external variable: BYTE for a char (or an array
/// of them), WORD otherwise.
static const char *dataType(const GlobalValue *GV) {
  Type *T = GV->getValueType();
  while (auto *A = dyn_cast<ArrayType>(T))
    T = A->getElementType();
  return T->isIntegerTy(8) ? " : BYTE" : " : WORD";
}

/// The A166 name of a global. SFRs and SFR bits are used by the names the
/// register file gives them (P2, IEN, P2.3); a bit of a C variable from
/// _atbit(bw, 3) is "_bw.3". Names defined elsewhere get an EXTRN.
MCSymbol *C166AsmPrinter::symbolFor(const GlobalValue *GV) {
  if (C166::isSFR(GV) || (C166::isBit(GV) && !GV->getName().contains('.')))
    return OutContext.getOrCreateSymbol(GV->getName());
  StringRef Name = GV->getName();
  if (Name.starts_with("\1") && Name.contains('.')) {
    auto [Base, Bit] = Name.drop_front().split('.');
    const GlobalValue *BaseGV = GV->getParent()->getNamedValue(Base);
    if (!BaseGV || C166::isSFR(BaseGV))
      return OutContext.getOrCreateSymbol(Base + "." + Bit);
    MCSymbol *BaseSym = getSymbol(BaseGV);
    if (BaseGV->isDeclaration())
      Externals.insert(BaseSym->getName().str() + dataType(BaseGV));
    return OutContext.getOrCreateSymbol(BaseSym->getName() + "." + Bit);
  }
  MCSymbol *Sym = getSymbol(GV);
  if (GV->isDeclaration()) {
    // A function's type is how it is called: FAR for CALLS/RETS (far code
    // models), NEAR for CALL/RET.
    const char *Type = dataType(GV);
    if (const auto *F = dyn_cast<Function>(GV))
      Type = C166::isNearFunction(*F) ? " : NEAR" : " : FAR";
    Externals.insert(Sym->getName().str() + Type);
  }
  return Sym;
}

// Operands of inline assembly: %0 prints a register, a number or a
// symbol (with "i"(&var), the A166 name of var). %S0 prints a source
// operand for MOV reg, ...: a register, ZEROS for 0, ONES for 0FFFFH, or
// #n for another constant (for "ri" operands).
bool C166AsmPrinter::PrintAsmOperand(const MachineInstr *MI, unsigned OpNo,
                                     const char *ExtraCode, raw_ostream &OS) {
  if (ExtraCode && ExtraCode[0] == 'S' && !ExtraCode[1] &&
      MI->getOperand(OpNo).isImm()) {
    int64_t V = MI->getOperand(OpNo).getImm() & 0xFFFF;
    if (V == 0) {
      OS << "ZEROS";
      return false;
    }
    if (V == 0xFFFF) {
      OS << "ONES";
      return false;
    }
    OS << '#';
    return PrintAsmOperand(MI, OpNo, nullptr, OS);
  }
  if (ExtraCode && ExtraCode[0] == 'S' && !ExtraCode[1])
    return PrintAsmOperand(MI, OpNo, nullptr, OS);
  if (ExtraCode && ExtraCode[0])
    return AsmPrinter::PrintAsmOperand(MI, OpNo, ExtraCode, OS);
  const MachineOperand &MO = MI->getOperand(OpNo);
  switch (MO.getType()) {
  case MachineOperand::MO_Register:
    OS << C166InstPrinter::getRegisterName(MO.getReg());
    return false;
  case MachineOperand::MO_Immediate: {
    // Addresses from 8000H on (such as "i"(&*(int *)0xFD10)) in A166 hex,
    // 0FD10H: a 16-bit one comes as a negative number (-752), and a
    // decimal word before a bit number reads as a real number (64784.3).
    int64_t V = MO.getImm();
    if (V < 0 && V >= -32768)
      V &= 0xFFFF;
    if (V >= 0x8000) {
      std::string Hex = utohexstr(static_cast<uint64_t>(V));
      OS << (isDigit(Hex[0]) ? "" : "0") << Hex << 'H';
    } else {
      OS << V;
    }
    return false;
  }
  case MachineOperand::MO_GlobalAddress:
    OS << symbolFor(MO.getGlobal())->getName();
    if (MO.getOffset())
      OS << '+' << MO.getOffset();
    return false;
  default:
    return true;
  }
}

void C166AsmPrinter::emitFunctionEntryLabel() {
  AsmPrinter::emitFunctionEntryLabel();
  std::optional<int> N = C166::interruptNumber(MF->getFunction());
  if (!N) {
    // A166 wants RETS inside a far procedure.
    if (!C166::isNearFunction(MF->getFunction()))
      OutStreamer->emitRawText(CurrentFnSym->getName() + "?F\tPROC\tFAR");
    return;
  }
  // A166 wants RETI inside an interrupt procedure (PROC TASK).
  OutStreamer->emitRawText(CurrentFnSym->getName() + "?T\tPROC\tTASK");
  if (*N >= 0)
    Vectors.push_back({*N, CurrentFnSym});
}

MCOperand C166AsmPrinter::lowerSymbol(const MCSymbol *Sym, int64_t Offset) {
  const MCExpr *Expr = MCSymbolRefExpr::create(Sym, OutContext);
  if (Offset)
    Expr = MCBinaryExpr::createAdd(
        Expr, MCConstantExpr::create(Offset, OutContext), OutContext);
  return MCOperand::createExpr(Expr);
}

MCOperand C166AsmPrinter::lowerOperand(const MachineOperand &MO) {
  switch (MO.getType()) {
  case MachineOperand::MO_Register:
    if (MO.isImplicit())
      return MCOperand();
    return MCOperand::createReg(MO.getReg());
  case MachineOperand::MO_Immediate:
    return MCOperand::createImm(MO.getImm());
  case MachineOperand::MO_MachineBasicBlock:
    return lowerSymbol(MO.getMBB()->getSymbol(), 0);
  case MachineOperand::MO_GlobalAddress: {
    MCOperand Op = lowerSymbol(symbolFor(MO.getGlobal()), MO.getOffset());
    // Segmented: near data by its near address, through the DPP that holds
    // its page (NOF).
    const GlobalValue *GV = MO.getGlobal();
    if (MO.getTargetFlags() == C166::MO_NONE && !BitOperand && isNearData(GV))
      return MCOperand::createExpr(
          MCSpecifierExpr::create(Op.getExpr(), C166MCExpr::NOF, OutContext));
    static const C166MCExpr::Specifier Spec[] = {
        C166MCExpr::NONE, C166MCExpr::SOF, C166MCExpr::SEG, C166MCExpr::POF,
        C166MCExpr::PAG};
    if (MO.getTargetFlags() != C166::MO_NONE)
      return MCOperand::createExpr(MCSpecifierExpr::create(
          Op.getExpr(), Spec[MO.getTargetFlags()], OutContext));
    return Op;
  }
  case MachineOperand::MO_ExternalSymbol: {
    MCSymbol *Sym = GetExternalSymbolSymbol(MO.getSymbolName());
    // Runtime functions are called with CALLS in the far code models.
    Externals.insert(Sym->getName().str() +
                     (C166::farCodeModel(getDataLayout()) ? " : FAR"
                                                          : " : NEAR"));
    return lowerSymbol(Sym, MO.getOffset());
  }
  case MachineOperand::MO_BlockAddress:
    return lowerSymbol(GetBlockAddressSymbol(MO.getBlockAddress()),
                       MO.getOffset());
  case MachineOperand::MO_JumpTableIndex:
    return lowerSymbol(GetJTISymbol(MO.getIndex()), 0);
  case MachineOperand::MO_ConstantPoolIndex:
    return lowerSymbol(GetCPISymbol(MO.getIndex()), MO.getOffset());
  case MachineOperand::MO_RegisterMask:
    return MCOperand();
  default:
    report_fatal_error("C166: operand kind not supported yet");
  }
}

void C166AsmPrinter::lowerInstruction(const MachineInstr *MI, MCInst &Inst) {
  Inst.setOpcode(MI->getOpcode());
  // A bit of a word in memory is named by the word's address (_bw.3), not
  // by its offset (SOF _bw.3, which A166 does not take).
  switch (MI->getOpcode()) {
  case C166::BSETa:
  case C166::BCLRa:
  case C166::BMOVNa:
  case C166::JBa:
  case C166::JNBa:
  case C166::SETUSR0a:
  case C166::SETUSR0Na:
    BitOperand = true;
    break;
  default:
    break;
  }
  for (const MachineOperand &MO : MI->operands()) {
    MCOperand Op = lowerOperand(MO);
    if (Op.isValid())
      Inst.addOperand(Op);
  }
  BitOperand = false;
}

void C166AsmPrinter::emit(unsigned Opcode, ArrayRef<MCOperand> Ops) {
  MCInst Inst;
  Inst.setOpcode(Opcode);
  for (const MCOperand &Op : Ops)
    Inst.addOperand(Op);
  EmitToStreamer(*OutStreamer, Inst);
}

/// Whether MI writes register R (or a part of it).
static bool writes(const MachineInstr *MI, Register R) {
  const TargetRegisterInfo *TRI = MI->getMF()->getSubtarget().getRegisterInfo();
  return MI->modifiesRegister(R, TRI);
}

/// Moves, which leave C and V alone (they set only N, Z and E).
static bool isMove(unsigned Opc) {
  switch (Opc) {
  case C166::MOVrr: case C166::MOVri: case C166::MOVrm: case C166::MOVBrm:
  case C166::MOVra: case C166::MOVBra: case C166::MOVmr: case C166::MOVBmr:
  case C166::MOVar: case C166::MOVBar: case C166::MOVBZ: case C166::MOVBS:
  case C166::MOVBZra: case C166::MOVBSra: case C166::MOVrind:
  case C166::MOVind: case C166::MOVBrind: case C166::MOVBind:
  case C166::MOVaZ: case C166::MOVaO: case C166::MOVBaZ: case C166::MOVBaO:
    return true;
  default:
    return false;
  }
}

static const MachineInstr *prevReal(const MachineInstr *MI) {
  const MachineInstr *P = MI->getPrevNode();
  while (P && P->isDebugInstr())
    P = P->getPrevNode();
  return P;
}

/// Whether a BRCCB of a byte for = or != 0 needs no CMPB: the MOVB that
/// read the byte straight before has set Z from it.
bool C166AsmPrinter::byteFlagsSet(const MachineInstr *MI) const {
  if (MI->getOpcode() != C166::BRCCBri || !MI->getOperand(1).isImm() ||
      (MI->getOperand(1).getImm() & 0xFF) != 0)
    return false;
  unsigned Cond = MI->getOperand(2).getImm();
  const MachineInstr *Prev = prevReal(MI);
  if ((Cond != C166CC::EQ && Cond != C166CC::NE) || !Prev)
    return false;
  switch (Prev->getOpcode()) {
  case C166::MOVBrm: case C166::MOVBra: case C166::MOVBrind:
  case C166::MOVBrpi: case C166::FLDhba: case C166::FLDfba:
  case C166::FLDIhba: case C166::FLDIfba:
    return Prev->getOperand(0).getReg() == MI->getOperand(0).getReg();
  default:
    return false;
  }
}

/// For BRCC a, b, cc: the condition to jump on without the CMP when an
/// ADD or SUB just before has set the flags the CMP would:
///  - ADD d, s; CMP d, s, ULT/UGE (or CMP s, d, UGT/ULE): the sum is below
///    an addend exactly when the ADD carried, so cc_C / cc_NC. MOVs to
///    other registers may come between, as MOV leaves C alone.
///  - MOV d, a; SUB d, s; CMP a, s (or SUB d, #n; CMP a, #n): the SUB sets
///    every flag as CMP would, so cc itself.
std::optional<unsigned>
C166AsmPrinter::carryAlreadySet(const MachineInstr *MI) const {
  if (MI->getOpcode() != C166::BRCCrr && MI->getOpcode() != C166::BRCCri)
    return std::nullopt;
  bool Imm = MI->getOpcode() == C166::BRCCri;
  if (!MI->getOperand(0).isReg())
    return std::nullopt;
  Register A = MI->getOperand(0).getReg();
  Register B = Imm ? Register() : MI->getOperand(1).getReg();
  if (!Imm && !MI->getOperand(1).isReg())
    return std::nullopt;
  unsigned CC = MI->getOperand(2).getImm();

  const MachineInstr *Prev = prevReal(MI);
  if (Prev && !Imm && Prev->getOpcode() == C166::SUBrr &&
      Prev->getOperand(2).getReg() == B) {
    const MachineInstr *Copy = prevReal(Prev);
    Register D = Prev->getOperand(0).getReg();
    if (Copy && Copy->getOpcode() == C166::MOVrr &&
        Copy->getOperand(0).getReg() == D &&
        Copy->getOperand(1).getReg() == A && D != A && D != B)
      return CC;
  }
  if (Prev && Imm && Prev->getOpcode() == C166::SUBri &&
      MI->getOperand(1).isImm() && Prev->getOperand(2).isImm() &&
      ((Prev->getOperand(2).getImm() ^ MI->getOperand(1).getImm()) & 0xFFFF) == 0) {
    const MachineInstr *Copy = prevReal(Prev);
    Register D = Prev->getOperand(0).getReg();
    if (Copy && Copy->getOpcode() == C166::MOVrr &&
        Copy->getOperand(0).getReg() == D &&
        Copy->getOperand(1).getReg() == A && D != A)
      return CC;
  }
  // a < b (a >= b) after MOV d, a / SUB d, b with only moves and bit jumps
  // (in a block whose one predecessor ends in them) between: the SUB's
  // borrow, C. JB/JNB and MOV leave C alone.
  if (!Imm && (CC == C166CC::ULT || CC == C166CC::UGE)) {
    const MachineInstr *P = MI;
    for (unsigned Steps = 0; Steps < 16; ++Steps) {
      const MachineInstr *Q = prevReal(P);
      if (!Q) {
        const MachineBasicBlock *MBB = P->getParent();
        if (MBB->pred_size() != 1 || *MBB->pred_begin() == MBB)
          break;
        const MachineBasicBlock *Pred = *MBB->pred_begin();
        auto T = Pred->getFirstTerminator();
        bool BitJumps = true;
        for (auto I = T; I != Pred->end(); ++I)
          switch (I->getOpcode()) {
          case C166::JBr: case C166::JNBr: case C166::JBa: case C166::JNBa:
          case C166::JMP:
            break;
          default:
            if (!I->isDebugInstr())
              BitJumps = false;
          }
        if (!BitJumps || T == Pred->begin())
          break;
        Q = &*std::prev(T);
        while (Q && Q->isDebugInstr())
          Q = prevReal(Q);
        if (!Q)
          break;
      }
      P = Q;
      if (isMove(P->getOpcode()) && !writes(P, A) && !writes(P, B))
        continue;
      if (P->getOpcode() == C166::SUBrr && P->getOperand(2).getReg() == B) {
        Register D = P->getOperand(0).getReg();
        const MachineInstr *Copy = prevReal(P);
        if (Copy && Copy->getOpcode() == C166::MOVrr &&
            Copy->getOperand(0).getReg() == D &&
            Copy->getOperand(1).getReg() == A && D != A && D != B)
          return CC == C166CC::ULT ? C166CC::C : C166CC::NC;
      }
      break;
    }
  }
  // ADD d, #k; CMP d, #k: the sum is below k exactly when the ADD carried
  // (MOVs to other registers between leave C alone).
  if (Imm && (CC == C166CC::ULT || CC == C166CC::UGE) &&
      MI->getOperand(1).isImm()) {
    const MachineInstr *P = Prev;
    while (P && isMove(P->getOpcode()) && !writes(P, A))
      P = prevReal(P);
    if (P && P->getOpcode() == C166::ADDri &&
        P->getOperand(0).getReg() == A && P->getOperand(2).isImm() &&
        ((P->getOperand(2).getImm() ^ MI->getOperand(1).getImm()) & 0xFFFF) == 0 &&
        (MI->getOperand(1).getImm() & 0xFFFF) != 0)
      return CC == C166CC::ULT ? C166CC::C : C166CC::NC;
  }
  if (Imm)
    return std::nullopt;
  // The carry (borrow) cases: MOVs between leave C alone, as long as they
  // write neither compared register.
  while (Prev && isMove(Prev->getOpcode()) && !writes(Prev, A) &&
         !writes(Prev, B))
    Prev = prevReal(Prev);
  if (!Prev)
    return std::nullopt;
  // ADD d, s: the sum is below an addend exactly when the ADD carried.
  // The other addend is what d held before: MOV d, a; ADD d, #n (or s).
  if (Prev->getOpcode() == C166::ADDrr || Prev->getOpcode() == C166::ADDri) {
    Register D = Prev->getOperand(0).getReg();
    Register S = Prev->getOperand(2).isReg() ? Prev->getOperand(2).getReg()
                                             : Register();
    if (const MachineInstr *Copy = prevReal(Prev);
        Copy && Copy->getOpcode() == C166::MOVrr &&
        Copy->getOperand(0).getReg() == D) {
      Register Orig = Copy->getOperand(1).getReg();
      if (Orig != D && Orig != S) {
        if (A == D && B == Orig) {
          if (CC == C166CC::ULT)
            return C166CC::C;
          if (CC == C166CC::UGE)
            return C166CC::NC;
        }
        if (A == Orig && B == D) {
          if (CC == C166CC::UGT)
            return C166CC::C;
          if (CC == C166CC::ULE)
            return C166CC::NC;
        }
      }
    }
    if (!S)
      return std::nullopt;
    if (A == D && B == S) {
      if (CC == C166CC::ULT)
        return C166CC::C;
      if (CC == C166CC::UGE)
        return C166CC::NC;
    }
    if (A == S && B == D) {
      if (CC == C166CC::UGT)
        return C166CC::C;
      if (CC == C166CC::ULE)
        return C166CC::NC;
    }
    return std::nullopt;
  }
  // MOV d, a; SUB d, s: a - s is above a exactly when the SUB borrowed,
  // and a is below s then too.
  if (Prev->getOpcode() == C166::SUBrr) {
    const MachineInstr *Copy = prevReal(Prev);
    Register D = Prev->getOperand(0).getReg(), S = Prev->getOperand(2).getReg();
    if (!Copy || Copy->getOpcode() != C166::MOVrr ||
        Copy->getOperand(0).getReg() != D)
      return std::nullopt;
    Register Orig = Copy->getOperand(1).getReg();
    if ((A == D && B == Orig) || (A == S && B == Orig)) {
      // d > a, or s > a: borrow.
      if (CC == C166CC::UGT)
        return C166CC::C;
      if (CC == C166CC::ULE)
        return C166CC::NC;
    }
    if ((A == Orig && B == D) || (A == Orig && B == S)) {
      if (CC == C166CC::ULT)
        return C166CC::C;
      if (CC == C166CC::UGE)
        return C166CC::NC;
    }
  }
  return std::nullopt;
}

/// Whether the instruction sets Z and N from the value it writes (a move, an
/// ALU operation, a shift; a far load or a product read ends in one).
static bool setsZN(unsigned Opc) {
  switch (Opc) {
  // Moves, ALU operations and shifts set Z and N from the value written.
  case C166::MOVrr: case C166::MOVri: case C166::MOVrm: case C166::MOVra:
  case C166::MOVBZ: case C166::MOVBS: case C166::MOVBZra: case C166::MOVBSra:
  case C166::POPU: case C166::MOVfromMDL: case C166::MOVfromMDH:
  // Far and huge loads end in the MOV, MOVBZ or MOVBS of the value.
  case C166::FLDhw: case C166::FLDhbz: case C166::FLDhbs:
  case C166::FLDfw: case C166::FLDfbz: case C166::FLDfbs:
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

/// For BRCC r, #0, cc: the condition to jump on without the CMP, if the
/// instruction just before set Z and N from r. Only Z and N are known
/// (an ADD or SUB sets C and V from its own operands), so this works for
/// = and != 0, and for < 0 and >= 0 as cc_N/cc_NN.
std::optional<unsigned>
C166AsmPrinter::flagsAlreadySet(const MachineInstr *MI) const {
  if (MI->getOpcode() != C166::BRCCri || !MI->getOperand(1).isImm())
    return std::nullopt;
  std::optional<unsigned> CC;
  unsigned Cond = MI->getOperand(2).getImm();
  switch (MI->getOperand(1).getImm() & 0xFFFF) {
  case 0:
    if (Cond == C166CC::EQ || Cond == C166CC::NE)
      CC = Cond;
    else if (Cond == C166CC::SLT)
      CC = C166CC::N;
    else if (Cond == C166CC::SGE)
      CC = C166CC::NN;
    break;
  // Sign tests in other words: r > -1, r <= -1; r > 7FFFH, r < 8000H
  // unsigned (as min/max with 0 and 7FFFH become).
  case 0xFFFF:
    if (Cond == C166CC::SGT)
      CC = C166CC::NN;
    else if (Cond == C166CC::SLE)
      CC = C166CC::N;
    break;
  case 0x7FFF:
    if (Cond == C166CC::UGT)
      CC = C166CC::N;
    else if (Cond == C166CC::ULE)
      CC = C166CC::NN;
    break;
  case 0x8000:
    if (Cond == C166CC::UGE)
      CC = C166CC::N;
    else if (Cond == C166CC::ULT)
      CC = C166CC::NN;
    break;
  }
  if (!CC)
    return std::nullopt;
  const MachineInstr *Prev = MI->getPrevNode();
  while (Prev && Prev->isDebugInstr())
    Prev = Prev->getPrevNode();
  if (!Prev)
    return std::nullopt;
  Register R = MI->getOperand(0).getReg();
  // The high word of an unsigned product against 0: MULU sets V when the
  // product does not fit 16 bits, and the moves since leave it.
  if ((*CC == C166CC::EQ || *CC == C166CC::NE) &&
      MI->getOperand(1).getImm() == 0) {
    const MachineInstr *P = Prev;
    while (P && (P->isDebugInstr() ||
                 (isMove(P->getOpcode()) && !writes(P, R))))
      P = P->getPrevNode();
    if (P && P->getOpcode() == C166::MULU32 &&
        !P->getOperand(1).isDead() && P->getOperand(1).getReg() == R)
      return *CC == C166CC::NE ? C166CC::V : C166CC::NV;
  }
  // MUL32 ends in MOV hi, MDH, or MOV lo, MDL when hi is not needed.
  if (Prev->getOpcode() == C166::MUL32 || Prev->getOpcode() == C166::MULU32) {
    const MachineOperand &Last =
        Prev->getOperand(Prev->getOperand(1).isDead() ? 0 : 1);
    return !Last.isDead() && Last.getReg() == R ? CC : std::nullopt;
  }
  // MOV mem, R sets Z and N from R too (the value it moves).
  if (Prev->getOpcode() == C166::MOVar && Prev->getOperand(1).isReg() &&
      Prev->getOperand(1).getReg() == R)
    return CC;
  if (Prev->getNumExplicitDefs() != 1 || !Prev->getOperand(0).isReg() ||
      Prev->getOperand(0).getReg() != R || Prev->getOperand(0).isDead())
    return std::nullopt;
  return setsZN(Prev->getOpcode()) ? CC : std::nullopt;
}

/// For BRCC a, b, cc first in a block whose one predecessor ends in a
/// BRCC that compared a and b (either way round) with a CMP: the flags
/// still hold that compare, as only jumps come between, so the condition
/// to jump on (swapped if the operands were) without a second CMP.
std::optional<unsigned>
C166AsmPrinter::compareAlreadyMade(const MachineInstr *MI) const {
  const MachineBasicBlock *MBB = MI->getParent();
  if (prevReal(MI) || MBB->pred_size() != 1)
    return std::nullopt;
  const MachineBasicBlock *Pred = *MBB->pred_begin();
  if (Pred == MBB)
    return std::nullopt;
  auto T = Pred->getFirstTerminator();
  if (T == Pred->end() || T->getOpcode() != MI->getOpcode())
    return std::nullopt;
  // The memory compares (CMP Rn, [Rw], with EXTP/EXTS): the same operands.
  switch (MI->getOpcode()) {
  case C166::BRCCrind: case C166::BRCCBrind: case C166::BRCCfi:
  case C166::BRCCBfi: {
    for (auto I = std::next(T); I != Pred->end(); ++I)
      if (!I->isDebugInstr() && I->getOpcode() != C166::JMP)
        return std::nullopt;
    unsigned N = MI->getNumExplicitOperands();
    for (unsigned I = 0; I + 2 < N; ++I)
      if (!MI->getOperand(I).isIdenticalTo(T->getOperand(I)))
        return std::nullopt;
    return MI->getOperand(N - 2).getImm();
  }
  default:
    break;
  }
  for (auto I = std::next(T); I != Pred->end(); ++I)
    if (!I->isDebugInstr() && I->getOpcode() != C166::JMP)
      return std::nullopt;
  // That BRCC must have printed its CMP: not after an operation whose flags
  // it reused, and not as the jump on an overflow bit.
  if (flagsAlreadySet(&*T) || carryAlreadySet(&*T) || stepFor(&*T) ||
      byteFlagsSet(&*T))
    return std::nullopt;
  for (const MachineInstr &I : *Pred)
    switch (I.getOpcode()) {
    case C166::SADDO: case C166::SSUBO: case C166::SADDO32: case C166::SSUBO32:
      return std::nullopt;
    case C166::DIVL32: case C166::DIVL32z: case C166::MULDIVL:
      if (I.getOperand(I.getNumExplicitOperands() - 1).getImm() & 4)
        return std::nullopt;
      break;
    }
  const MachineOperand &A = MI->getOperand(0), &B = MI->getOperand(1);
  const MachineOperand &PA = T->getOperand(0), &PB = T->getOperand(1);
  unsigned CC = MI->getOperand(2).getImm();
  if (A.isIdenticalTo(PA) && B.isIdenticalTo(PB))
    return CC;
  if ((MI->getOpcode() == C166::BRCCrr || MI->getOpcode() == C166::BRCCBrr) &&
      A.isIdenticalTo(PB) &&
      B.isIdenticalTo(PA))
    return C166CC::swap(CC);
  return std::nullopt;
}

/// For BRCC x, #k, cc_EQ/cc_NE: the SUB x, #1 (ADD x, #1) before it in the
/// block, if nothing between reads or writes x. The BRCC is then printed as
/// CMPD1 x, #k+1 (CMPI1 x, #k-1), which compares x before the step and
/// then steps it, and the SUB (ADD) is left out: a loop counter's step and
/// test in one instruction. Not when the SUB is right before the BRCC and
/// k is 0, where the SUB's own flags serve.
const MachineInstr *
C166AsmPrinter::stepFor(const MachineInstr *Branch) const {
  if (Branch->getOpcode() != C166::BRCCri || !Branch->getOperand(1).isImm())
    return nullptr;
  unsigned CC = Branch->getOperand(2).getImm();
  if (CC != C166CC::EQ && CC != C166CC::NE)
    return nullptr;
  Register X = Branch->getOperand(0).getReg();
  const TargetRegisterInfo *TRI = MF->getSubtarget().getRegisterInfo();
  for (const MachineInstr *P = prevReal(Branch); P; P = prevReal(P)) {
    if (!P->modifiesRegister(X, TRI)) {
      if (P->readsRegister(X, TRI) || P->isCall() || P->isInlineAsm())
        return nullptr;
      continue;
    }
    unsigned Opc = P->getOpcode();
    if ((Opc != C166::SUBri && Opc != C166::ADDri) ||
        P->getOperand(0).getReg() != X || !P->getOperand(2).isImm() ||
        (P->getOperand(2).getImm() & 0xFFFF) != 1)
      return nullptr;
    if (prevReal(Branch) == P && (Branch->getOperand(1).getImm() & 0xFFFF) == 0)
      return nullptr;
    return P;
  }
  return nullptr;
}

/// Whether a SUB x, #1 (ADD x, #1) is left out for the CMPD1 (CMPI1) of a
/// BRCC after it (stepFor).
bool C166AsmPrinter::stepAbsorbed(const MachineInstr *Step) const {
  unsigned Opc = Step->getOpcode();
  if ((Opc != C166::SUBri && Opc != C166::ADDri) ||
      !Step->getOperand(2).isImm() ||
      (Step->getOperand(2).getImm() & 0xFFFF) != 1)
    return false;
  Register X = Step->getOperand(0).getReg();
  const TargetRegisterInfo *TRI = MF->getSubtarget().getRegisterInfo();
  for (const MachineInstr *N = Step->getNextNode(); N; N = N->getNextNode()) {
    if (N->isDebugInstr())
      continue;
    if (N->readsRegister(X, TRI) || N->modifiesRegister(X, TRI))
      return stepFor(N) == Step;
  }
  return false;
}

/// The pseudo instructions that stand for a short sequence, kept whole so
/// that nothing could come between the parts.
/// Whether MI reads or writes a GPR (or a byte half of one).
static bool usesGPR(const MachineInstr *MI) {
  if (MI->isInlineAsm())
    return true;
  const TargetRegisterInfo *TRI = MI->getMF()->getSubtarget().getRegisterInfo();
  for (const MachineOperand &MO : MI->operands()) {
    if (!MO.isReg() || !MO.getReg().isPhysical())
      continue;
    for (MCPhysReg R : TRI->superregs_inclusive(MO.getReg()))
      if (C166::GPRRegClass.contains(R))
        return true;
  }
  return false;
}

/// The highest GPR a _using() function needs in its bank: R15 if it calls
/// anything (the callee may use them all).
static unsigned highestGPR(const MachineFunction &MF) {
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  unsigned Max = 0;
  for (const MachineBasicBlock &MBB : MF)
    for (const MachineInstr &MI : MBB) {
      if (MI.isCall() || MI.isInlineAsm())
        return 15;
      for (const MachineOperand &MO : MI.operands()) {
        if (!MO.isReg() || !MO.getReg().isPhysical())
          continue;
        for (MCPhysReg R : TRI->superregs_inclusive(MO.getReg()))
          if (C166::GPRRegClass.contains(R))
            Max = std::max<unsigned>(Max, TRI->getEncodingValue(R));
      }
    }
  return Max;
}

/// After the ADD (ADD, ADDC) of a SADDO pseudo: its overflow, operand
/// OvIdx, as 0 or 1 (MOV ov, #0; BMOV ov.0, V; MOV leaves V alone). When
/// the only use is a branch on it right after, that branch is printed as
/// JMP cc_V / cc_NV instead and the 0/1 is not made.
/// Whether MDH (High) or MDL holds register R where MI is: the multiply or
/// divide that left R there (MOV R, MDL / MDH) comes before it, through
/// blocks with one predecessor, with nothing between that writes MDL, MDH
/// or R.
static bool mdHolds(const MachineInstr *MI, Register R, bool High) {
  const MachineBasicBlock *MBB = MI->getParent();
  const MachineInstr *I = MI;
  for (unsigned Steps = 0; Steps < 64; ++Steps) {
    I = I ? I->getPrevNode() : nullptr;
    if (!I) {
      if (MBB->pred_size() != 1)
        return false;
      MBB = *MBB->pred_begin();
      if (MBB == MI->getParent() || MBB->empty())
        return false;
      I = &MBB->back();
    }
    if (I->isDebugInstr())
      continue;
    // Its results: (operand, from MDH).
    SmallVector<std::pair<unsigned, bool>, 2> Res;
    switch (I->getOpcode()) {
    case C166::MUL32: case C166::MULU32:
    case C166::SDIVREM16: case C166::UDIVREM16:
      Res = {{0, false}, {1, true}};
      break;
    case C166::DIVL32: case C166::DIVL32z: case C166::MULDIVL:
      if (I->getOperand(I->getNumExplicitOperands() - 1).getImm() & 4)
        Res = {{0, false}};
      else
        Res = {{0, false}, {1, true}};
      break;
    case C166::MUL16: case C166::SDIV16: case C166::UDIV16:
      Res = {{0, false}};
      break;
    case C166::MULHS16: case C166::MULHU16: case C166::SREM16:
    case C166::UREM16:
      Res = {{0, true}};
      break;
    default:
      break;
    }
    if (!Res.empty()) {
      for (auto [Idx, H] : Res)
        if (H == High && I->getOperand(Idx).getReg() == R &&
            !I->getOperand(Idx).isDead())
          return true;
      return false;
    }
    if (I->isCall() || I->isInlineAsm() ||
        I->modifiesRegister(C166::MDL, nullptr) ||
        I->modifiesRegister(C166::MDH, nullptr) ||
        I->modifiesRegister(R, nullptr))
      return false;
  }
  return false;
}

void C166AsmPrinter::overflowBit(const MachineInstr *MI, unsigned OvIdx) {
  Register Ov = MI->getOperand(OvIdx).getReg();
  // MOVs between leave V alone.
  const MachineInstr *Next = MI->getNextNode();
  while (Next && (Next->isDebugInstr() ||
                  (isMove(Next->getOpcode()) && !writes(Next, Ov))))
    Next = Next->getNextNode();
  // BRCC ov, #0 or #1, NE/EQ, or JB/JNB ov.0.
  auto IsTest = [&](const MachineInstr *B) {
    if (B->getOpcode() == C166::BRCCri)
      return B->getOperand(0).getReg() == Ov && B->getOperand(1).isImm() &&
             (B->getOperand(1).getImm() == 0 ||
              B->getOperand(1).getImm() == 1) &&
             (B->getOperand(2).getImm() == C166CC::NE ||
              B->getOperand(2).getImm() == C166CC::EQ);
    if (B->getOpcode() == C166::JBr || B->getOpcode() == C166::JNBr)
      return B->getOperand(0).getReg() == Ov && B->getOperand(1).getImm() == 0;
    return false;
  };
  if (Next && IsTest(Next) &&
      none_of(MI->getParent()->successors(),
              [&](const MachineBasicBlock *S) { return S->isLiveIn(Ov); })) {
    bool LaterUse = false;
    for (const MachineInstr *I = Next->getNextNode(); I; I = I->getNextNode())
      LaterUse |= I->readsRegister(Ov, nullptr);
    if (!LaterUse) {
      OverflowBranch = Next;
      bool OnSet = Next->getOpcode() == C166::JBr ||
                   (Next->getOpcode() == C166::BRCCri &&
                    (Next->getOperand(2).getImm() == C166CC::NE) ==
                        (Next->getOperand(1).getImm() == 0));
      OverflowCond = OnSet ? C166CC::V : C166CC::NV;
      return;
    }
  }
  MCOperand OvOp = lowerOperand(MI->getOperand(OvIdx));
  emit(C166::MOVri, {OvOp, MCOperand::createImm(0)});
  emit(C166::BMOVrb, {OvOp, MCOperand::createExpr(MCSymbolRefExpr::create(
                                OutContext.getOrCreateSymbol("V"),
                                OutContext))});
}

namespace {
std::optional<FarAccess> farAccess(const MachineInstr &MI) {
  auto Get = [&](bool Far, unsigned SegIdx, unsigned Count = 1,
                 bool Named = false) {
    return FarAccess{Far, &MI.getOperand(SegIdx), Named, Count};
  };
  switch (MI.getOpcode()) {
  // Memory operands through a far pointer: (.., ptr, seg, far, ..).
  case C166::BRCCfi: case C166::BRCCBfi:
    return Get(MI.getOperand(3).getImm() != 0, 2);
  case C166::ADDfi: case C166::SUBfi: case C166::ANDfi: case C166::ORfi:
  case C166::XORfi:
    return Get(MI.getOperand(4).getImm() != 0, 3);
  case C166::FLDhw: case C166::FLDhba: case C166::FSThw: case C166::FSThb:
    return Get(false, 3);
  case C166::FLDfw: case C166::FLDfba: case C166::FSTfw: case C166::FSTfb:
    return Get(true, 3);
  case C166::FLDhbz: case C166::FLDhbs:
    return Get(false, 3, 2);
  case C166::FLDfbz: case C166::FLDfbs:
    return Get(true, 3, 2);
  case C166::FLDIhw: case C166::FLDIhba: case C166::FSTIhw: case C166::FSTIhb:
    return Get(false, 3);
  case C166::FLDIfw: case C166::FLDIfba: case C166::FSTIfw: case C166::FSTIfb:
    return Get(true, 3);
  case C166::FLDIhbz: case C166::FLDIhbs:
    return Get(false, 3, 2);
  case C166::FLDIfbz: case C166::FLDIfbs:
    return Get(true, 3, 2);
  case C166::FLDAhw: case C166::FLDAhbz: case C166::FLDAhbs:
  case C166::FSTAhw: case C166::FSTAhb:
    return Get(false, 1, 1, true);
  case C166::FLDAfw: case C166::FLDAfbz: case C166::FLDAfbs:
  case C166::FSTAfw: case C166::FSTAfb:
    return Get(true, 1, 1, true);
  default:
    return std::nullopt;
  }
}
} // namespace

/// Whether accesses A and B are in the same segment (page). Accesses to one
/// variable are, unless it may cross a segment (huge model, not _shuge).
bool C166AsmPrinter::sameSegment(const FarAccess &A, const FarAccess &B) const {
  const MachineOperand &X = *A.Seg, &Y = *B.Seg;
  if (A.Far != B.Far || X.isReg() != Y.isReg())
    return false;
  if (X.isReg())
    return X.getReg() == Y.getReg();
  if (X.isImm() || Y.isImm())
    return X.isImm() && Y.isImm() && X.getImm() == Y.getImm();
  if (!X.isGlobal() || !Y.isGlobal() || X.getGlobal() != Y.getGlobal())
    return false;
  return A.Far || !C166::hugeModel(TM) || X.getGlobal()->getAddressSpace() == 5;
}

/// EXTS Rseg, #n (EXTP Rpag, #n), or EXTS #SEG x, #n (EXTP #PAG x, #n) for
/// a named variable, before a _far/_huge access, unless an earlier one
/// covers it. It covers the accesses right after it in the same segment,
/// and those with register-only instructions between them, as long as none
/// of them changes the segment register and the last one is at most the
/// fourth instruction.
void C166AsmPrinter::emitFarExt(const MachineInstr *MI) {
  if (ExtCovered) {
    --ExtCovered;
    return;
  }
  const TargetRegisterInfo *TRI = MF->getSubtarget().getRegisterInfo();
  FarAccess A = *farAccess(*MI);
  Register SegReg = A.Seg->isReg() ? A.Seg->getReg() : Register();
  unsigned N = 1, Used = A.Count, Pending = 0;
  const MachineInstr *Prev = MI;
  // An instruction between two accesses that the sequence may cover: one
  // printed instruction on registers only (no memory, MDL/MDH, ESFR or
  // jump), which leaves the segment register alone.
  auto Plain = [&](const MachineInstr &I) {
    return !I.isPseudo() && !I.mayLoadOrStore() && !I.isBranch() &&
           !I.isCall() && !I.isReturn() && !I.hasUnmodeledSideEffects() &&
           !I.readsRegister(C166::MDL, TRI) &&
           !I.readsRegister(C166::MDH, TRI) &&
           !I.modifiesRegister(C166::MDL, TRI) &&
           !I.modifiesRegister(C166::MDH, TRI) &&
           !(SegReg && I.modifiesRegister(SegReg, TRI)) && !I.isInlineAsm() &&
           !C166InstrInfo::needsEXTR(I) && !stepAbsorbed(&I);
  };
  // A load into the segment register ends the run.
  auto LoadsSeg = [&](const MachineInstr &I) {
    return SegReg && I.getNumExplicitDefs() && I.getOperand(0).isReg() &&
           TRI->regsOverlap(I.getOperand(0).getReg(), SegReg);
  };
  for (const MachineInstr *Next = MI->getNextNode(); Next;
       Next = Next->getNextNode()) {
    if (Next->isMetaInstruction())
      continue;
    std::optional<FarAccess> B = farAccess(*Next);
    if (!B) {
      if (!Plain(*Next) || Used + Pending + 2 > 4 || LoadsSeg(*Prev))
        break;
      ++Pending;
      continue;
    }
    if (!sameSegment(A, *B) || Used + Pending + 1 > 4 || LoadsSeg(*Prev))
      break;
    N = Used + Pending + 1;
    Used += Pending + B->Count;
    Pending = 0;
    ++ExtCovered;
    Prev = Next;
  }
  MCOperand Seg = lowerOperand(*A.Seg);
  if (A.Named)
    Seg = MCOperand::createExpr(MCSpecifierExpr::create(
        Seg.getExpr(), A.Far ? C166MCExpr::PAG : C166MCExpr::SEG, OutContext));
  unsigned Opc = Seg.isReg() ? (A.Far ? C166::EXTPr : C166::EXTSr)
                             : (A.Far ? C166::EXTPi : C166::EXTSi);
  emit(Opc, {Seg, MCOperand::createImm(N)});
}

/// EXTR #n before an instruction that reaches an ESFR by a short operand,
/// unless an earlier one covers it. It covers the ESFR accesses right
/// after it, up to four instructions; a jump ends the run.
void C166AsmPrinter::emitExtr(const MachineInstr *MI) {
  if (ExtrCovered) {
    --ExtrCovered;
    return;
  }
  auto Length = [](const MachineInstr &I) {
    return I.getOpcode() == C166::BITLD ? 2u : 1u;
  };
  unsigned N = Length(*MI);
  const MachineInstr *Last = MI;
  for (const MachineInstr *Next = MI->getNextNode(); Next && !Last->isBranch();
       Next = Next->getNextNode()) {
    if (Next->isMetaInstruction())
      continue;
    if (!C166InstrInfo::needsEXTR(*Next) || N + Length(*Next) > 4)
      break;
    N += Length(*Next);
    ++ExtrCovered;
    Last = Next;
  }
  emit(C166::EXTR, {MCOperand::createImm(N)});
}

bool C166AsmPrinter::expandPseudo(const MachineInstr *MI) {
  auto Op = [&](unsigned I) { return lowerOperand(MI->getOperand(I)); };
  switch (MI->getOpcode()) {
  case C166::BANKIN: {
    std::string Bank = C166::usingBank(MF->getFunction())->str();
    unsigned &Max = Banks[Bank];
    Max = std::max(Max, highestGPR(*MF));
    OutStreamer->emitRawText("\tMOV\tDPP3:" + Bank + ", R0\n\tSCXT\tCP, #DPP3:" +
                             Bank);
    return true;
  }
  case C166::BANKOUT:
    OutStreamer->emitRawText("\tPOP\tCP");
    return true;
  case C166::JBr:
  case C166::JNBr:
    if (MI != OverflowBranch)
      return false;
    OverflowBranch = nullptr;
    emit(C166::JMPcc, {MCOperand::createImm(OverflowCond), Op(2)});
    return true;
  case C166::BRCCrr:
  case C166::BRCCri: {
    if (MI == OverflowBranch) {
      OverflowBranch = nullptr;
      emit(C166::JMPcc, {MCOperand::createImm(OverflowCond), Op(3)});
      return true;
    }
    if (const MachineInstr *Step = stepFor(MI)) {
      bool Down = Step->getOpcode() == C166::SUBri;
      int64_t K = MI->getOperand(1).getImm() + (Down ? 1 : -1);
      emit(Down ? C166::CMPD1ri : C166::CMPI1ri,
           {Op(0), MCOperand::createImm(K & 0xFFFF)});
      emit(C166::JMPcc, {Op(2), Op(3)});
      return true;
    }
    // CMP Rn, #0 after an instruction that has just set the flags from Rn
    // is left out (Z and N already say what CMP would), and so is a CMP
    // whose carry (or all of whose flags) an ADD or SUB just before gave,
    // or the one the block before has just made.
    std::optional<unsigned> CC = flagsAlreadySet(MI);
    if (!CC)
      CC = carryAlreadySet(MI);
    if (!CC)
      CC = compareAlreadyMade(MI);
    if (CC) {
      emit(C166::JMPcc, {MCOperand::createImm(*CC), Op(3)});
      return true;
    }
    emit(MI->getOpcode() == C166::BRCCrr ? C166::CMPrr : C166::CMPri,
         {Op(0), Op(1)});
    emit(C166::JMPcc, {Op(2), Op(3)});
    return true;
  }
  case C166::BRCCra:
  case C166::BRCCBrr:
  case C166::BRCCBri:
  case C166::BRCCBra: {
    // The compare the block before has just made is left out, and so is a
    // test for 0 of a byte just read.
    if (std::optional<unsigned> CC = compareAlreadyMade(MI)) {
      emit(C166::JMPcc, {MCOperand::createImm(*CC), Op(3)});
      return true;
    }
    if (byteFlagsSet(MI)) {
      emit(C166::JMPcc, {Op(2), Op(3)});
      return true;
    }
    unsigned Cmp = MI->getOpcode() == C166::BRCCra    ? C166::CMPra
                   : MI->getOpcode() == C166::BRCCBrr ? C166::CMPBrr
                   : MI->getOpcode() == C166::BRCCBri ? C166::CMPBri
                                                      : C166::CMPBra;
    emit(Cmp, {Op(0), Op(1)});
    emit(C166::JMPcc, {Op(2), Op(3)});
    return true;
  }
  case C166::BRCCrind:
  case C166::BRCCBrind:
  case C166::BRCCfi:
  case C166::BRCCBfi: {
    unsigned Opc = MI->getOpcode();
    unsigned N = MI->getNumExplicitOperands();
    if (std::optional<unsigned> CC = compareAlreadyMade(MI)) {
      emit(C166::JMPcc, {MCOperand::createImm(*CC), Op(N - 1)});
      return true;
    }
    if (Opc == C166::BRCCfi || Opc == C166::BRCCBfi)
      emitFarExt(MI);
    bool Byte = Opc == C166::BRCCBrind || Opc == C166::BRCCBfi;
    emit(Byte ? C166::CMPBrind : C166::CMPrind, {Op(0), Op(1)});
    emit(C166::JMPcc, {Op(N - 2), Op(N - 1)});
    return true;
  }
  case C166::ADDfi: case C166::SUBfi: case C166::ANDfi: case C166::ORfi:
  case C166::XORfi: {
    emitFarExt(MI);
    unsigned Ind;
    switch (MI->getOpcode()) {
    case C166::ADDfi: Ind = C166::ADDrind; break;
    case C166::SUBfi: Ind = C166::SUBrind; break;
    case C166::ANDfi: Ind = C166::ANDrind; break;
    case C166::ORfi:  Ind = C166::ORrind;  break;
    default:          Ind = C166::XORrind; break;
    }
    emit(Ind, {Op(0), Op(1), Op(2)});
    return true;
  }
  case C166::FLDhw: case C166::FLDhbz: case C166::FLDhbs:
  case C166::FLDfw: case C166::FLDfbz: case C166::FLDfbs:
  case C166::FLDhba: case C166::FLDfba:
  case C166::FLDIhw: case C166::FLDIhbz: case C166::FLDIhbs:
  case C166::FLDIfw: case C166::FLDIfbz: case C166::FLDIfbs:
  case C166::FLDIhba: case C166::FLDIfba: {
    unsigned Opc = MI->getOpcode();
    emitFarExt(MI);
    if (Opc == C166::FLDhw || Opc == C166::FLDfw || Opc == C166::FLDIhw ||
        Opc == C166::FLDIfw) {
      emit(C166::MOVrm, {Op(0), Op(1), Op(2)});
    } else if (Opc == C166::FLDhba || Opc == C166::FLDfba ||
               Opc == C166::FLDIhba || Opc == C166::FLDIfba) {
      emit(C166::MOVBrm, {Op(0), Op(1), Op(2)});
    } else {
      emit(C166::MOVBrm, {Op(0), Op(1), Op(2)});
      bool Signed = Opc == C166::FLDhbs || Opc == C166::FLDfbs ||
                    Opc == C166::FLDIhbs || Opc == C166::FLDIfbs;
      emit(Signed ? C166::MOVBS : C166::MOVBZ, {Op(0), Op(0)});
    }
    return true;
  }
  // A named _huge/_far variable: EXTS #SEG x, #1 / EXTP #PAG x, #1, then
  // the access with SOF x / POF x as its address.
  case C166::FLDAhw: case C166::FLDAhbz: case C166::FLDAhbs:
  case C166::FLDAfw: case C166::FLDAfbz: case C166::FLDAfbs:
  case C166::FSTAhw: case C166::FSTAhb: case C166::FSTAfw: case C166::FSTAfb: {
    unsigned Opc = MI->getOpcode();
    bool Far = Opc == C166::FLDAfw || Opc == C166::FLDAfbz ||
               Opc == C166::FLDAfbs || Opc == C166::FSTAfw ||
               Opc == C166::FSTAfb;
    emitFarExt(MI);
    MCOperand Addr = MCOperand::createExpr(MCSpecifierExpr::create(
        Op(1).getExpr(), Far ? C166MCExpr::POF : C166MCExpr::SOF, OutContext));
    switch (Opc) {
    case C166::FLDAhw: case C166::FLDAfw:
      emit(C166::MOVra, {Op(0), Addr});
      break;
    case C166::FLDAhbz: case C166::FLDAfbz:
      emit(C166::MOVBZra, {Op(0), Addr});
      break;
    case C166::FLDAhbs: case C166::FLDAfbs:
      emit(C166::MOVBSra, {Op(0), Addr});
      break;
    case C166::FSTAhw: case C166::FSTAfw:
      emit(C166::MOVar, {Addr, Op(0)});
      break;
    default:
      emit(C166::MOVBar, {Addr, Op(0)});
      break;
    }
    return true;
  }
  case C166::FSThw: case C166::FSThb: case C166::FSTfw: case C166::FSTfb:
  case C166::FSTIhw: case C166::FSTIhb: case C166::FSTIfw: case C166::FSTIfb: {
    unsigned Opc = MI->getOpcode();
    emitFarExt(MI);
    bool Word = Opc == C166::FSThw || Opc == C166::FSTfw ||
                Opc == C166::FSTIhw || Opc == C166::FSTIfw;
    emit(Word ? C166::MOVmr : C166::MOVBmr, {Op(1), Op(2), Op(0)});
    return true;
  }
  case C166::MOVBZrpi:
  case C166::MOVBSrpi:
    emit(C166::MOVBrpi, {Op(0), Op(1), Op(2)});
    emit(MI->getOpcode() == C166::MOVBZrpi ? C166::MOVBZ : C166::MOVBS,
         {Op(0), Op(0)});
    return true;
  case C166::BITLD:
    emit(C166::MOVri, {Op(0), MCOperand::createImm(0)});
    emit(C166::BMOVrb, {Op(0), Op(1)});
    return true;
  case C166::ADD32:
  case C166::SUB32: {
    bool Add = MI->getOpcode() == C166::ADD32;
    emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(4)});
    emit(Add ? C166::ADDCrr : C166::SUBCrr, {Op(1), Op(5)});
    return true;
  }
  case C166::MULRND: {
    unsigned K = MI->getOperand(4).getImm();
    emit(K & 2 ? C166::MULrr : C166::MULUrr, {Op(2), Op(3)});
    emit(C166::ADDMDLMDL, {});
    emit(K & 1 ? C166::SUBCfromMDH : C166::ADDCfromMDH, {Op(0)});
    return true;
  }
  case C166::ADDCMPrr:
  case C166::ADDCMPri: {
    unsigned K = MI->getOperand(4).getImm();
    if (MI->getOpcode() == C166::ADDCMPrr)
      emit(C166::CMPrr, {Op(2), Op(3)});
    else
      emit(C166::CMPri,
           {Op(2), MCOperand::createImm(MI->getOperand(3).getImm() & 0xFFFF)});
    // y + C, y + 1 - C, y - C, y - 1 + C.
    static const unsigned Opcs[4] = {C166::ADDCri, C166::SUBCri, C166::SUBCri,
                                     C166::ADDCri};
    emit(Opcs[K & 3], {Op(0), MCOperand::createImm(K & 1 ? 0xFFFF : 0)});
    return true;
  }
  case C166::ADDRND:
  case C166::SUBRND:
    emit(C166::ADDrr, {Op(1), Op(1), Op(1)});
    emit(MI->getOpcode() == C166::ADDRND ? C166::ADDCrr : C166::SUBCrr,
         {Op(0), Op(4)});
    return true;
  case C166::ADD32rh:
  case C166::SUB32rh: {
    bool Add = MI->getOpcode() == C166::ADD32rh;
    emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(4)});
    emit(Add ? C166::ADDCri : C166::SUBCri,
         {Op(1), MCOperand::createImm(MI->getOperand(5).getImm() & 0xFFFF)});
    return true;
  }
  case C166::MID8: {
    auto IsByteReg = [](Register R) {
      return C166::GPRLRegClass.contains(R);
    };
    if (IsByteReg(MI->getOperand(0).getReg()) &&
        IsByteReg(MI->getOperand(1).getReg())) {
      emit(C166::MOVBlh, {Op(0), Op(0)});
      emit(C166::MOVBhl, {Op(0), Op(1)});
    } else {
      emit(C166::SHRri, {Op(0), Op(0), MCOperand::createImm(8)});
      emit(C166::SHLri, {Op(1), Op(1), MCOperand::createImm(8)});
      emit(C166::ORrr, {Op(0), Op(0), Op(1)});
    }
    return true;
  }
  case C166::PUTBITCMPrr:
  case C166::PUTBITCMPri: {
    // Z of a value against 0 is set already by the instruction that made
    // it (AND R13, #99 / BMOV x.n, Z).
    const MachineInstr *Prev = prevReal(MI);
    bool ZSet = MI->getOpcode() == C166::PUTBITCMPri &&
                (MI->getOperand(4).getImm() & 2) &&
                (MI->getOperand(3).getImm() & 0xFFFF) == 0 && Prev &&
                setsZN(Prev->getOpcode()) && Prev->getNumExplicitDefs() == 1 &&
                Prev->getOperand(0).isReg() &&
                Prev->getOperand(0).getReg() == MI->getOperand(2).getReg();
    if (ZSet)
      ;
    else if (MI->getOpcode() == C166::PUTBITCMPrr)
      emit(C166::CMPrr, {Op(2), Op(3)});
    else
      emit(C166::CMPri,
           {Op(2), MCOperand::createImm(MI->getOperand(3).getImm() & 0xFFFF)});
    if (MI->getOperand(4).getImm() & 2)
      emit(MI->getOperand(4).getImm() & 1 ? C166::BMOVNaZ : C166::BMOVaZ,
           {Op(0), Op(1)});
    else
      emit(MI->getOperand(4).getImm() & 1 ? C166::BMOVNaC : C166::BMOVaC,
           {Op(0), Op(1)});
    return true;
  }
  case C166::SETUSR0CMPrr:
  case C166::SETUSR0CMPri: {
    if (MI->getOpcode() == C166::SETUSR0CMPrr)
      emit(C166::CMPrr, {Op(0), Op(1)});
    else
      emit(C166::CMPri,
           {Op(0), MCOperand::createImm(MI->getOperand(1).getImm() & 0xFFFF)});
    OutStreamer->emitRawText(MI->getOperand(2).getImm() & 1
                                 ? "\tBMOVN\tUSR0, C"
                                 : "\tBMOV\tUSR0, C");
    return true;
  }
  case C166::BITX:
  case C166::BITXN:
    emit(C166::MOVri, {Op(0), MCOperand::createImm(0)});
    emit(MI->getOpcode() == C166::BITX ? C166::BMOVrbit : C166::BMOVNrbit,
         {Op(0), MCOperand::createImm(0), Op(1), Op(2)});
    return true;
  case C166::FUN15:
    emit(C166::SHLri, {Op(0), Op(0), MCOperand::createImm(1)});
    emit(C166::BMOVrbit, {Op(0), MCOperand::createImm(0), Op(2),
                          MCOperand::createImm(15)});
    return true;
  case C166::FUN1:
    emit(C166::SHRri, {Op(0), Op(0), MCOperand::createImm(1)});
    emit(C166::BMOVrbit, {Op(0), MCOperand::createImm(15), Op(1),
                          MCOperand::createImm(0)});
    return true;
  case C166::MID8MD:
    emit(C166::MOVBra, {Op(0), MCOperand::createImm(0xFE0F)});
    emit(C166::MOVBha, {Op(0), MCOperand::createImm(0xFE0C)});
    return true;
  case C166::ABDU16:
  case C166::ABDS16:
  case C166::ABS16: {
    MCSymbol *Done = OutContext.createTempSymbol();
    MCOperand To = MCOperand::createExpr(MCSymbolRefExpr::create(Done, OutContext));
    if (MI->getOpcode() == C166::ABS16) {
      emit(C166::JNBr, {Op(0), MCOperand::createImm(15), To});
    } else {
      emit(C166::SUBrr, {Op(0), Op(0), Op(2)});
      emit(C166::JMPcc,
           {MCOperand::createImm(MI->getOpcode() == C166::ABDU16 ? C166CC::NC
                                                                  : C166CC::SGE),
            To});
    }
    emit(C166::NEG, {Op(0), Op(0)});
    OutStreamer->emitLabel(Done);
    return true;
  }
  case C166::UADDSAT:
  case C166::USUBSAT:
  case C166::SADDSAT:
  case C166::SSUBSAT:
  case C166::UADDSATri:
  case C166::USUBSATri:
  case C166::SADDSATri:
  case C166::SSUBSATri: {
    unsigned Opc = MI->getOpcode();
    bool Add = Opc == C166::UADDSAT || Opc == C166::SADDSAT ||
               Opc == C166::UADDSATri || Opc == C166::SADDSATri;
    bool Signed = Opc == C166::SADDSAT || Opc == C166::SSUBSAT ||
                  Opc == C166::SADDSATri || Opc == C166::SSUBSATri;
    MCSymbol *Done = OutContext.createTempSymbol();
    if (MI->getOperand(2).isImm())
      emit(Add ? C166::ADDri : C166::SUBri,
           {Op(0), Op(0),
            MCOperand::createImm(MI->getOperand(2).getImm() & 0xFFFF)});
    else
      emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(2)});
    emit(C166::JMPcc,
         {MCOperand::createImm(Signed ? C166CC::NV : C166CC::NC),
          MCOperand::createExpr(MCSymbolRefExpr::create(Done, OutContext))});
    if (Signed) {
      // The wrapped result has the wrong sign: FFFFH or 0 from it, then
      // 7FFFH (it went over) or 8000H (under).
      emit(C166::ASHRri, {Op(0), Op(0), MCOperand::createImm(15)});
      emit(C166::XORri, {Op(0), Op(0), MCOperand::createImm(0x8000)});
    } else {
      emit(C166::MOVri, {Op(0), MCOperand::createImm(Add ? 0xFFFF : 0)});
    }
    OutStreamer->emitLabel(Done);
    return true;
  }
  case C166::SAT32: {
    unsigned Mode = MI->getOperand(6).getImm();
    bool Add = Mode == 0 || Mode == 2, Signed = Mode >= 2;
    MCSymbol *Done = OutContext.createTempSymbol();
    emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(4)});
    emit(Add ? C166::ADDCrr : C166::SUBCrr, {Op(1), Op(5)});
    emit(C166::JMPcc,
         {MCOperand::createImm(Signed ? C166CC::NV : C166CC::NC),
          MCOperand::createExpr(MCSymbolRefExpr::create(Done, OutContext))});
    if (Signed) {
      emit(C166::ASHRri, {Op(1), Op(1), MCOperand::createImm(15)});
      emit(C166::MOVrr, {Op(0), Op(1)});
      emit(C166::XORri, {Op(1), Op(1), MCOperand::createImm(0x8000)});
    } else {
      MCOperand Limit = MCOperand::createImm(Add ? 0xFFFF : 0);
      emit(C166::MOVri, {Op(0), Limit});
      emit(C166::MOVri, {Op(1), Limit});
    }
    OutStreamer->emitLabel(Done);
    return true;
  }
  case C166::SADDO:
  case C166::SSUBO: {
    bool Add = MI->getOpcode() == C166::SADDO;
    emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(3)});
    overflowBit(MI, 1);
    return true;
  }
  case C166::SADDO32:
  case C166::SSUBO32: {
    bool Add = MI->getOpcode() == C166::SADDO32;
    emit(Add ? C166::ADDrr : C166::SUBrr, {Op(0), Op(0), Op(5)});
    emit(Add ? C166::ADDCrr : C166::SUBCrr, {Op(1), Op(6)});
    overflowBit(MI, 2);
    return true;
  }
  case C166::ADD32ri:
  case C166::SUB32ri: {
    bool Add = MI->getOpcode() == C166::ADD32ri;
    auto Imm = [&](unsigned I) {
      return MCOperand::createImm(MI->getOperand(I).getImm() & 0xFFFF);
    };
    if ((MI->getOperand(4).getImm() & 0xFFFF) == 0) {
      emit(Add ? C166::ADDri : C166::SUBri, {Op(1), Op(1), Imm(5)});
      return true;
    }
    emit(Add ? C166::ADDri : C166::SUBri, {Op(0), Op(0), Imm(4)});
    emit(Add ? C166::ADDCri : C166::SUBCri, {Op(1), Imm(5)});
    return true;
  }
  case C166::MUL32:
  case C166::MULU32: {
    emit(MI->getOpcode() == C166::MUL32 ? C166::MULrr : C166::MULUrr,
         {Op(2), Op(3)});
    if (!MI->getOperand(0).isDead())
      emit(C166::MOVfromMDL, {Op(0)});
    // The high word read only by a test against 0 that jumps on V instead
    // (flagsAlreadySet) is not needed.
    bool HiForV = false;
    if (MI->getOpcode() == C166::MULU32 && !MI->getOperand(1).isDead()) {
      Register Hi = MI->getOperand(1).getReg();
      const MachineInstr *N = MI->getNextNode();
      while (N && (N->isDebugInstr() ||
                   (isMove(N->getOpcode()) && !N->readsRegister(Hi, nullptr) &&
                    !writes(N, Hi))))
        N = N->getNextNode();
      bool ReadLater = false;
      if (N)
        for (const MachineInstr *I = N->getNextNode(); I; I = I->getNextNode())
          ReadLater |= I->readsRegister(Hi, nullptr);
      if (N && N->getOpcode() == C166::BRCCri &&
          N->getOperand(0).getReg() == Hi && !ReadLater) {
        std::optional<unsigned> CC = flagsAlreadySet(N);
        HiForV = CC && (*CC == C166CC::V || *CC == C166CC::NV) &&
                 none_of(MI->getParent()->successors(),
                         [&](const MachineBasicBlock *S) {
                   return S->isLiveIn(Hi);
                 });
      }
    }
    if (!MI->getOperand(1).isDead() && !HiForV)
      emit(C166::MOVfromMDH, {Op(1)});
    return true;
  }
  case C166::BCMPBR:
    emit(C166::BCMPrr, {Op(0), Op(1), Op(2)});
    emit(C166::JMPcc, {Op(3), Op(4)});
    return true;
  case C166::MULBRZ:
  case C166::MULUBRZ:
    emit(MI->getOpcode() == C166::MULBRZ ? C166::MULrr : C166::MULUrr,
         {Op(0), Op(1)});
    emit(C166::JMPcc, {Op(2), Op(3)});
    return true;
  case C166::MUL16:
  case C166::MULHS16:
  case C166::MULHU16: {
    bool Signed = MI->getOpcode() != C166::MULHU16;
    emit(Signed ? C166::MULrr : C166::MULUrr, {Op(1), Op(2)});
    // Left out where the next instruction reads MDL/MDH (C166MDOperands).
    if (!MI->getOperand(0).isDead())
      emit(MI->getOpcode() == C166::MUL16 ? C166::MOVfromMDL
                                          : C166::MOVfromMDH,
           {Op(0)});
    return true;
  }
  case C166::SDIVREM16:
  case C166::UDIVREM16:
    emit(C166::MOVtoMDL, {Op(2)});
    emit(MI->getOpcode() == C166::SDIVREM16 ? C166::DIVr : C166::DIVUr,
         {Op(3)});
    if (!MI->getOperand(0).isDead())
      emit(C166::MOVfromMDL, {Op(0)});
    if (!MI->getOperand(1).isDead())
      emit(C166::MOVfromMDH, {Op(1)});
    return true;
  case C166::DIVL32:
  case C166::DIVL32z:
  case C166::MULDIVL: {
    unsigned Opc = MI->getOpcode();
    unsigned NIn = Opc == C166::DIVL32z ? 2 : 3;
    unsigned K = MI->getOperand(2 + NIn).getImm();
    if (Opc == C166::MULDIVL) {
      emit(K & 2 ? C166::MULrr : C166::MULUrr, {Op(2), Op(3)});
    } else {
      // Not the halves MDL/MDH still hold (from the multiply or division
      // that made them).
      if (Opc == C166::DIVL32z)
        emit(C166::MOVZtoMDL, {});
      else if (!mdHolds(MI, MI->getOperand(2).getReg(), false))
        emit(C166::MOVtoMDL, {Op(2)});
      if (!mdHolds(MI, MI->getOperand(NIn).getReg(), true))
        emit(C166::MOVtoMDH, {Op(NIn)});
    }
    emit(K & 1 ? C166::DIVLr : C166::DIVLUr, {Op(1 + NIn)});
    if (!MI->getOperand(0).isDead())
      emit(C166::MOVfromMDL, {Op(0)});
    if (K & 4) {
      // Whether the quotient did not fit: V (MOV leaves it), or a branch
      // on it as JMP cc_V.
      if (!MI->getOperand(1).isDead())
        overflowBit(MI, 1);
    } else if (!MI->getOperand(1).isDead()) {
      emit(C166::MOVfromMDH, {Op(1)});
    }
    return true;
  }
  case C166::SDIV16:
  case C166::UDIV16:
  case C166::SREM16:
  case C166::UREM16: {
    unsigned Opc = MI->getOpcode();
    bool Signed = Opc == C166::SDIV16 || Opc == C166::SREM16;
    bool Rem = Opc == C166::SREM16 || Opc == C166::UREM16;
    emit(C166::MOVtoMDL, {Op(1)});
    emit(Signed ? C166::DIVr : C166::DIVUr, {Op(2)});
    if (!MI->getOperand(0).isDead())
      emit(Rem ? C166::MOVfromMDH : C166::MOVfromMDL, {Op(0)});
    return true;
  }
  default:
    return false;
  }
}

/// "# 42 "main.c"" whenever the source line changes, so that openc166 maps
/// the code to the C source (docs/compatibility.md, "Line markers").
void C166AsmPrinter::emitLineMarker(const MachineInstr *MI) {
  const DebugLoc &DL = MI->getDebugLoc();
  if (!DL || DL.getLine() == 0)
    return;
  const DIFile *File = DL->getFile();
  if (File == MarkerFile && DL.getLine() == MarkerLine)
    return;
  MarkerFile = File;
  MarkerLine = DL.getLine();
  std::string Name;
  for (char C : File->getFilename()) {
    if (C == '\\' || C == '"')
      Name += '\\';
    Name += C;
  }
  OutStreamer->emitRawText("# " + utostr(MarkerLine) + " \"" + Name + "\"");
}

void C166AsmPrinter::emitInstruction(const MachineInstr *MI) {
  C166_MC::verifyInstructionPredicates(MI->getOpcode(),
                                       getSubtargetInfo().getFeatureBits());
  emitLineMarker(MI);
  // The instruction after SCXT CP still finds the GPRs through the old CP
  // (C167 manual, "Context Pointer Updating").
  if (CPChanged && usesGPR(MI))
    OutStreamer->emitRawText("\tNOP");
  CPChanged = MI->getOpcode() == C166::BANKIN;
  if (stepAbsorbed(MI))
    return;
  // CALLS f directly before the RETS the function ends with: JMPS f, and f
  // returns to this function's caller (a tail call; no frame to undo, since
  // nothing is between them).
  if (MI->getOpcode() == C166::RETS && TailJumped) {
    TailJumped = false;
    return;
  }
  TailJumped = false;
  if (MI->getOpcode() == C166::CALLS &&
      (MI->getOperand(0).isGlobal() || MI->getOperand(0).isSymbol())) {
    auto Next = std::next(MI->getIterator());
    while (Next != MI->getParent()->instr_end() && Next->isMetaInstruction())
      ++Next;
    if (Next != MI->getParent()->instr_end() &&
        Next->getOpcode() == C166::RETS) {
      MCInst Call, Jump;
      lowerInstruction(MI, Call);
      Jump.setOpcode(C166::JMPS);
      Jump.addOperand(Call.getOperand(0));
      EmitToStreamer(*OutStreamer, Jump);
      TailJumped = true;
      return;
    }
  }
  if (C166InstrInfo::needsEXTR(*MI))
    emitExtr(MI);
  if (expandPseudo(MI))
    return;
  MCInst Inst;
  lowerInstruction(MI, Inst);
  EmitToStreamer(*OutStreamer, Inst);
}

void C166AsmPrinter::emitFunctionBodyEnd() {
  if (C166::interruptNumber(MF->getFunction()))
    OutStreamer->emitRawText(CurrentFnSym->getName() + "?T\tENDP");
  else if (!C166::isNearFunction(MF->getFunction()))
    OutStreamer->emitRawText(CurrentFnSym->getName() + "?F\tENDP");
  // What follows the function is not C source any more.
  if (MarkerFile)
    OutStreamer->emitRawText("# 0");
  MarkerFile = nullptr;
  MarkerLine = 0;
}

/// Variables live in RAM, which has no bytes in the image.
/// Zero-initialised ones only get space, in C166_BSS.
/// Initialised variables also need their values in ROM. The
/// variable gets its space in C166_DATA (RAM) and its value goes, at the
/// same offset, into C166_DATA_INIT (ROM). Both sections are combined
/// across modules in the same order, so the startup code copies one onto
/// the other in one go.
void C166AsmPrinter::emitGlobalVariable(const GlobalVariable *GV) {
  // _sfrbit and _atbit() bits are names of bits that exist elsewhere: no
  // storage.
  if (C166::isBit(GV) || C166::isSFR(GV))
    return;
  // _far and _huge variables, and with far data unqualified ones (unless
  // _near or placed by _at() or a section).
  if (C166::isFarAS(GV->getDataLayout(), GV->getAddressSpace()) &&
      !GV->isDeclarationForLinker() && GV->hasInitializer() &&
      (GV->getAddressSpace() != 0 || !GV->hasSection())) {
    emitFarVariable(GV);
    return;
  }
  if (!GV->isDeclarationForLinker() && GV->hasInitializer() &&
      (C166::isBitword(GV) || C166::atAddress(GV))) {
    emitFixedVariable(GV);
    return;
  }
  // _near on a variable only says what is true anyway (data is near).
  bool Near = GV->getSection() == ".c166.near";
  if (GV->isDeclarationForLinker() || !GV->hasInitializer() ||
      (GV->hasSection() && !Near)) {
    AsmPrinter::emitGlobalVariable(GV);
    return;
  }
  const TargetLoweringObjectFile &TLOF = getObjFileLowering();
  SectionKind Kind = TLOF.getKindForGlobal(GV, TM);
  if (!Kind.isData() && !Kind.isBSS()) {
    AsmPrinter::emitGlobalVariable(GV);
    return;
  }

  const DataLayout &DL = GV->getDataLayout();
  MCSymbol *Sym = getSymbol(GV);
  uint64_t Size = DL.getTypeAllocSize(GV->getValueType());
  Align Alignment = getGVAlignment(GV, DL);

  if (Near)
    OutStreamer->switchSection(OutContext.getELFSection(
        Kind.isBSS() ? ".bss" : ".data",
        Kind.isBSS() ? ELF::SHT_NOBITS : ELF::SHT_PROGBITS,
        ELF::SHF_ALLOC | ELF::SHF_WRITE));
  else
    OutStreamer->switchSection(TLOF.SectionForGlobal(GV, Kind, TM));
  emitVisibility(Sym, GV->getVisibility(), true);
  emitLinkage(GV, Sym);
  emitAlignment(Alignment, GV);
  OutStreamer->emitLabel(Sym);
  // Only space: RAM has no bytes in the image. Zero-initialised variables
  // are cleared by the startup code.
  OutStreamer->emitZeros(Size);
  if (Kind.isBSS())
    return;

  OutStreamer->switchSection(
      OutContext.getELFSection(".c166.data_init", ELF::SHT_PROGBITS, 0));
  emitAlignment(Alignment, GV);
  emitGlobalConstant(DL, GV->getInitializer());
}

/// A166 has no weak symbols. An ODR definition (a C++ inline function or
/// template that was not inlined) is the same everywhere, so each module
/// keeps its own copy, local; a weak one (__attribute__((weak)), common)
/// becomes an ordinary PUBLIC one.
void C166AsmPrinter::emitLinkage(const GlobalValue *GV, MCSymbol *GVSym) const {
  switch (GV->getLinkage()) {
  case GlobalValue::LinkOnceODRLinkage:
  case GlobalValue::WeakODRLinkage:
    return;
  case GlobalValue::LinkOnceAnyLinkage:
  case GlobalValue::WeakAnyLinkage:
  case GlobalValue::CommonLinkage:
    OutStreamer->emitSymbolAttribute(GVSym, MCSA_Global);
    return;
  default:
    AsmPrinter::emitLinkage(GV, GVSym);
  }
}

/// _huge (address space 2) and _far (1) variables. As for near ones,
/// variables only get space in RAM, in sections that all modules share and
/// that the startup code clears or fills from their _INIT twins in ROM;
/// constants go into the module's own ROM section.
///   _huge: C166_HDATA, C166_HDATA_INIT, C166_HBSS, MODULE_HC (HDATA/HCONST)
///   _far:  C166_FDATA, C166_FDATA_INIT, C166_FBSS, MODULE_FC (DATA/CONST)
void C166AsmPrinter::emitFarVariable(const GlobalVariable *GV) {
  // As in TASKING: the tiny model has no far data.
  if (!C166::segmentedModel(*GV->getParent()))
    report_fatal_error("C166: _far and _huge variables need the small "
                       "memory model, not the tiny one");
  const DataLayout &DL = GV->getDataLayout();
  MCSymbol *Sym = getSymbol(GV);
  uint64_t Size = DL.getTypeAllocSize(GV->getValueType());
  Align Alignment = getGVAlignment(GV, DL);
  // In the huge model _huge and unqualified variables may be over 64 KB:
  // XDATA and XCONST sections.
  // _shuge ones (address space 5) are within a segment: HDATA/HCONST.
  unsigned AS = GV->getAddressSpace();
  std::string P = AS == 1                        ? ".c166.f"
                  : C166::hugeModel(TM) && AS != 5 ? ".c166.x"
                                                   : ".c166.h";
  bool Zero = GV->getInitializer()->isNullValue();
  auto Switch = [&](const std::string &Name) {
    OutStreamer->switchSection(
        OutContext.getELFSection(Name, ELF::SHT_PROGBITS, ELF::SHF_ALLOC));
  };
  if (GV->isConstant()) {
    Switch(P + "const");
    emitLinkage(GV, Sym);
    emitAlignment(Alignment, GV);
    OutStreamer->emitLabel(Sym);
    emitGlobalConstant(DL, GV->getInitializer());
    return;
  }
  Switch(P + (Zero ? "bss" : "data"));
  emitLinkage(GV, Sym);
  emitAlignment(Alignment, GV);
  OutStreamer->emitLabel(Sym);
  OutStreamer->emitZeros(Size);
  if (Zero)
    return;
  Switch(P + "data_init");
  emitAlignment(Alignment, GV);
  emitGlobalConstant(DL, GV->getInitializer());
}

/// _bitword variables (in the bit-addressable RAM, cleared at startup like
/// C166_BSS) and _at() variables (a section AT the address: space for a
/// variable, the bytes for a constant).
void C166AsmPrinter::emitFixedVariable(const GlobalVariable *GV) {
  const DataLayout &DL = GV->getDataLayout();
  MCSymbol *Sym = getSymbol(GV);
  uint64_t Size = DL.getTypeAllocSize(GV->getValueType());
  bool Rom = GV->isConstant();
  bool Zero = GV->getInitializer()->isNullValue();
  std::string Section;
  if (C166::isBitword(GV)) {
    if (!Zero)
      report_fatal_error("C166: a _bitword cannot have an initial value");
    Section = ".c166.bitword";
  } else {
    if (!Rom && !Zero)
      report_fatal_error("C166: _at() variables cannot have an initial "
                         "value; make them const or leave them out");
    Section = (Rom ? ".c166.at.rom." : ".c166.at.ram.") +
              utohexstr(*C166::atAddress(GV));
  }
  OutStreamer->switchSection(
      OutContext.getELFSection(Section, ELF::SHT_PROGBITS, 0));
  emitLinkage(GV, Sym);
  if (C166::isBitword(GV))
    emitAlignment(Align(2), GV);
  OutStreamer->emitLabel(Sym);
  if (Rom)
    emitGlobalConstant(DL, GV->getInitializer());
  else
    OutStreamer->emitZeros(Size);
}

/// A far function pointer in data is a whole far address: DW SOF / DW SEG
/// (C166MCAsmInfo::printDataValue).
const MCExpr *C166AsmPrinter::lowerConstant(const Constant *CV,
                                            const Constant *BaseCV,
                                            uint64_t Offset) {
  // A 32-bit pointer (far function, _far or _huge variable, maybe plus an
  // offset) in data: two words.
  if (CV->getType()->isPointerTy() &&
      C166::isFarAS(getDataLayout(),
                    CV->getType()->getPointerAddressSpace())) {
    const DataLayout &DL = getDataLayout();
    APInt Off(DL.getIndexTypeSizeInBits(CV->getType()), 0);
    const Value *Base = CV->stripAndAccumulateConstantOffsets(DL, Off, true);
    if (const auto *GV = dyn_cast<GlobalValue>(Base)) {
      const MCExpr *E = MCSymbolRefExpr::create(symbolFor(GV), OutContext);
      if (!Off.isZero())
        E = MCBinaryExpr::createAdd(
            E, MCConstantExpr::create(Off.getSExtValue(), OutContext),
            OutContext);
      return MCSpecifierExpr::create(E, C166MCExpr::FAR, OutContext);
    }
  }
  // A near pointer to near data: its near address (DW NOF x).
  if (CV->getType()->isPointerTy()) {
    const DataLayout &DL = getDataLayout();
    APInt Off(DL.getIndexTypeSizeInBits(CV->getType()), 0);
    const Value *Base = CV->stripAndAccumulateConstantOffsets(DL, Off, true);
    if (const auto *GV = dyn_cast<GlobalValue>(Base); GV && isNearData(GV)) {
      const MCExpr *E = MCSymbolRefExpr::create(symbolFor(GV), OutContext);
      if (!Off.isZero())
        E = MCBinaryExpr::createAdd(
            E, MCConstantExpr::create(Off.getSExtValue(), OutContext),
            OutContext);
      return MCSpecifierExpr::create(E, C166MCExpr::NOF, OutContext);
    }
  }
  return AsmPrinter::lowerConstant(CV, BaseCV, Offset);
}

/// Near data in a segmented model, which code reaches through a DPP: not a
/// function, a far object, an SFR or a bit.
bool C166AsmPrinter::isNearData(const GlobalValue *GV) const {
  return C166::segmentedModel(*GV->getParent()) && !isa<Function>(GV) &&
         !C166::isFarAS(GV->getDataLayout(), GV->getAddressSpace()) &&
         !C166::isSFR(GV) && !C166::isBit(GV);
}

/// An alias is "name EQU target" in A166 (LLVM writes "name = target").
void C166AsmPrinter::emitGlobalAlias(const Module &M, const GlobalAlias &GA) {
  MCSymbol *Name = getSymbol(&GA);
  // An alias of a function or variable names its symbol (also for a far
  // function, whose address in data would be two words).
  const MCExpr *Target;
  if (auto *GV = dyn_cast<GlobalValue>(GA.getAliasee()->stripPointerCasts()))
    Target = MCSymbolRefExpr::create(symbolFor(GV), OutContext);
  else
    Target = AsmPrinter::lowerConstant(GA.getAliasee(), nullptr, 0);
  emitLinkage(&GA, Name);
  std::string Text;
  raw_string_ostream OS(Text);
  OS << Name->getName() << "\tEQU\t";
  MAI.printExpr(OS, *Target);
  OutStreamer->emitRawText(OS.str());
}

void C166AsmPrinter::emitEndOfAsmFile(Module &M) {
  // _using() banks, as big as the functions here need them (the linker
  // makes a bank of the same name in several modules as big as the
  // biggest).
  for (const auto &[Name, Max] : Banks)
    OutStreamer->emitRawText(Name + "\tREGDEF\tR0-R" + utostr(Max));

  // Interrupt vectors: JMPS to the function at 4 * number.
  for (auto [N, Sym] : Vectors) {
    OutStreamer->switchSection(OutContext.getELFSection(
        ".c166.vector." + utostr(N), ELF::SHT_PROGBITS, ELF::SHF_EXECINSTR));
    OutStreamer->emitRawText("\tJMPS\tSEG " + Sym->getName() + ", SOF " +
                             Sym->getName());
  }

  // Data that is only read or written by address still needs its EXTRN.
  for (const GlobalVariable &GV : M.globals())
    if (GV.isDeclaration() && !GV.use_empty() && !C166::isSFR(&GV) &&
        !C166::isBit(&GV))
      Externals.insert(getSymbol(&GV)->getName().str() + dataType(&GV));
  for (const std::string &E : Externals)
    OutStreamer->emitRawText("\tEXTRN\t" + E);
}

char C166AsmPrinter::ID = 0;

INITIALIZE_PASS(C166AsmPrinter, "c166-asm-printer", "C166 Assembly Printer",
                false, false)

extern "C" LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC166AsmPrinter() {
  RegisterAsmPrinter<C166AsmPrinter> X(getTheC166Target());
}
