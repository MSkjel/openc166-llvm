//===-- C166MCAsmInfo.cpp - C166 asm properties -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166MCAsmInfo.h"
#include "C166TargetStreamer.h"
#include "C166MCExpr.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

void C166MCAsmInfo::anchor() {}

C166MCAsmInfo::C166MCAsmInfo(const Triple &TT, const MCTargetOptions &Options)
    : MCAsmInfoELF(Options) {
  CodePointerSize = 2;
  CalleeSaveStackSlotSize = 2;
  IsLittleEndian = true;
  MinInstAlignment = 2;

  CommentString = ";";
  // A166 names may contain '?', not '.', so local labels start with "?L".
  InternalSymbolPrefix = "?L";

  GlobalDirective = "\tPUBLIC\t";
  HasDotTypeDotSizeDirective = false;
  HasSingleParameterDotFile = false;
  HasIdentDirective = false;
  HasFunctionAlignment = false;

  Data8bitsDirective = "\tDB\t";
  Data16bitsDirective = "\tDW\t";
  // No DD: A166 aligns DD to 4 bytes, and a label on its own line keeps
  // the address before the alignment. 32-bit values are written as two DW.
  Data32bitsDirective = nullptr;
  Data64bitsDirective = nullptr;
  ZeroDirective = "\tDSB\t";
  // No symbol visibility in A166.
  HiddenVisibilityAttr = MCSA_Invalid;
  HiddenDeclarationVisibilityAttr = MCSA_Invalid;
  ProtectedVisibilityAttr = MCSA_Invalid;
  AsciiDirective = nullptr;
  AscizDirective = nullptr;

  // openc166 assembles the output; there is no integrated assembler.
  UseIntegratedAssembler = false;
  SupportsDebugInformation = false;
  ExceptionsType = ExceptionHandling::None;
}

/// DSB only reserves space: in ROM, and for any value but 0, the bytes
/// (of an initial value or a constant) must be written out.
bool C166MCAsmInfo::printFill(raw_ostream &OS, const MCSection *Section,
                              uint64_t NumBytes, uint8_t Value) const {
  if (Value == 0 && (!Section || !C166::isRomSection(*Section)))
    return false;
  for (uint64_t I = 0; I < NumBytes; I += 16) {
    if (I)
      OS << '\n';
    OS << "\tDB\t" << unsigned(Value);
    for (uint64_t J = I + 1; J < std::min(I + 16, NumBytes); ++J)
      OS << ',' << unsigned(Value);
  }
  return true;
}

bool C166MCAsmInfo::printAlignmentDirective(raw_ostream &OS, Align Alignment,
                                            std::optional<int64_t> Value,
                                            unsigned ValueSize,
                                            unsigned MaxBytesToEmit) const {
  // Words are the largest alignment the C166 needs, and A166 has only
  // EVEN. LLVM asks for more on its own (16 bytes for any large initialised
  // global), so anything above 2 bytes gets word alignment too.
  if (Alignment.value() >= 2)
    OS << "\tEVEN";
  return true;
}

bool C166MCAsmInfo::isAcceptableChar(char C) const {
  // '.' only appears in bit names (P2.3); C names never contain it.
  return isAlnum(C) || C == '_' || C == '?' || C == '.';
}

// SOF sym, SEG sym: the segment offset and the segment of a far function;
// NOF sym: the near address of near data, through the DPP that holds its
// page (an openc166 operator).
void C166MCAsmInfo::printSpecifierExpr(raw_ostream &OS,
                                       const MCSpecifierExpr &Expr) const {
  switch (Expr.getSpecifier()) {
  case C166MCExpr::SOF:
    OS << "SOF ";
    break;
  case C166MCExpr::SEG:
    OS << "SEG ";
    break;
  case C166MCExpr::POF:
    OS << "POF ";
    break;
  case C166MCExpr::PAG:
    OS << "PAG ";
    break;
  case C166MCExpr::NOF: {
    // A displacement: the near address of x, plus n in 16 bits, as
    // (NOF x)+n. Loop strength reduction moves the base so that x+n may lie
    // outside x's page, where NOF (x+n) has no near address.
    OS << "NOF ";
    const auto *B = dyn_cast<MCBinaryExpr>(Expr.getSubExpr());
    const auto *C = B ? dyn_cast<MCConstantExpr>(B->getRHS()) : nullptr;
    if (B && B->getOpcode() == MCBinaryExpr::Add && C &&
        isa<MCSymbolRefExpr>(B->getLHS())) {
      printExpr(OS, *B->getLHS());
      if (C->getValue() >= 0)
        OS << '+';
      OS << C->getValue();
      return;
    }
    break;
  }
  default:
    llvm_unreachable("unknown C166 specifier");
  }
  printOperandOf(OS, *Expr.getSubExpr());
}

// The operand of SOF, SEG, POF, PAG: A166 reads "SEG x+2" as (SEG x)+2, so
// anything but a plain name goes in parentheses.
void C166MCAsmInfo::printOperandOf(raw_ostream &OS, const MCExpr &E) const {
  if (isa<MCSymbolRefExpr>(E)) {
    printExpr(OS, E);
    return;
  }
  OS << '(';
  printExpr(OS, E);
  OS << ')';
}

// A far function pointer in data: two words, segment offset first.
bool C166MCAsmInfo::printDataValue(raw_ostream &OS, const MCExpr &Value,
                                   unsigned Size) const {
  const auto *S = dyn_cast<MCSpecifierExpr>(&Value);
  if (Size != 4 || !S ||
      (S->getSpecifier() != C166MCExpr::FAR &&
       S->getSpecifier() != C166MCExpr::FARPAGE))
    return false;
  bool Page = S->getSpecifier() == C166MCExpr::FARPAGE;
  OS << (Page ? "\tDW\tPOF " : "\tDW\tSOF ");
  printOperandOf(OS, *S->getSubExpr());
  OS << (Page ? "\n\tDW\tPAG " : "\n\tDW\tSEG ");
  printOperandOf(OS, *S->getSubExpr());
  return true;
}
