//===-- C166TargetStreamer.cpp - C166 target streamer -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166TargetStreamer.h"
#include "llvm/MC/MCSection.h"
#include "llvm/Support/FormattedStream.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Path.h"

using namespace llvm;

C166TargetAsmStreamer::C166TargetAsmStreamer(MCStreamer &S,
                                             formatted_raw_ostream &OS)
    : MCTargetStreamer(S), OS(OS) {}

void C166TargetAsmStreamer::setModuleName(StringRef SourceFileName) {
  StringRef Base = sys::path::filename(SourceFileName);
  size_t Dot = Base.rfind('.');
  if (Dot != StringRef::npos && Dot != 0)
    Base = Base.substr(0, Dot);
  std::string Name;
  for (char C : Base)
    Name += isAlnum(C) ? toUpper(C) : '_';
  if (Name.empty())
    Name = "MODULE";
  if (isDigit(Name[0]))
    Name[0] = '_';
  ModuleName = Name;
}

void C166TargetAsmStreamer::start(raw_ostream &Out) {
  if (Started)
    return;
  Started = true;
  // No macro processing, as in Keil C166's output: LLVM's comments contain
  // '%', which would start an MPL call. C names are case-sensitive.
  // The register file gives the SFR and bit names (P2, IEN) that _sfr and
  // _sfrbit declarations use.
  Out << "$NOMACRO\n$CASE\n$MOD167\n";
  if (Segmented)
    Out << "$SEGMENTED\n";
  Out << "$INCLUDE(REG167.INC)\n";
  // Segmented: SFR names go through DPP3; near data is written with NOF,
  // which openc166 resolves through the DPP that holds its page (--dpp,
  // DPPn = n by default), as TASKING's locator does.
  if (Segmented)
    Out << "\tASSUME\tDPP3:SYSTEM\n";
}

namespace {
struct KeilSection {
  std::string Name;
  std::string Attributes;
};

/// A166 hexadecimal: 0E000H.
std::string hex(uint64_t V) {
  std::string S = utohexstr(V);
  if (!isDigit(S[0]))
    S = "0" + S;
  return S + "H";
}
std::string hex(StringRef HexDigits) {
  uint64_t V = 0;
  HexDigits.getAsInteger(16, V);
  return hex(V);
}
} // namespace

// Code and constants are named after the module, as TASKING names them
// ("main.c" -> MAIN_PR). Variables go into sections shared by all modules,
// which openc166 combines in module order, so the startup code finds all
// of them through ?SECTION_START?/?SECTION_SIZE?:
//   C166_BSS        zero-initialised variables, cleared by the startup code
//   C166_DATA       initialised variables
//   C166_DATA_INIT  their initial values, copied to C166_DATA at startup
static KeilSection classify(const MCSection *Section,
                            const std::string &Module) {
  StringRef ELFName = Section->getName();
  bool Code = Section->isText();
  if (ELFName.starts_with(".text") || ELFName.starts_with(".c166.interrupt") ||
      (Code && !ELFName.starts_with(".c166.vector.")))
    return {Module + "_PR", "CODE WORD PUBLIC 'CPROGRAM'"};
  StringRef Rest = ELFName;
  if (Rest.consume_front(".c166.vector.")) {
    unsigned N = 0;
    Rest.getAsInteger(10, N);
    return {"C166_VEC_" + Rest.str(),
            "CODE WORD AT " + hex(4 * N)};
  }
  bool Rom = Rest.consume_front(".c166.at.rom.");
  if (Rom || Rest.consume_front(".c166.at.ram."))
    return {"C166_AT_" + Rest.str(),
            std::string("DATA BYTE AT ") + hex(Rest) +
                (Rom ? " 'CNEARROM'" : " 'CNEAR'")};
  // _huge and _far variables and constants.
  static const struct {
    const char *ELF, *Name, *Attributes;
    bool PerModule;
  } Far[] = {
      {".c166.hconst", "_HC", "HCONST WORD PUBLIC 'CHUGEROM'", true},
      {".c166.hdata_init", "C166_HDATA_INIT", "HCONST WORD PUBLIC 'CHUGEROM'",
       false},
      {".c166.hdata", "C166_HDATA", "HDATA WORD PUBLIC 'CHUGE'", false},
      {".c166.hbss", "C166_HBSS", "HDATA WORD PUBLIC 'CHUGE'", false},
      // The huge model's: objects may be over 64 KB.
      {".c166.xconst", "_XC", "XCONST WORD PUBLIC 'CHUGEROM'", true},
      {".c166.xdata_init", "C166_XDATA_INIT", "XCONST WORD PUBLIC 'CHUGEROM'",
       false},
      {".c166.xdata", "C166_XDATA", "XDATA WORD PUBLIC 'CHUGE'", false},
      {".c166.xbss", "C166_XBSS", "XDATA WORD PUBLIC 'CHUGE'", false},
      {".c166.fconst", "_FC", "CONST WORD PUBLIC 'CFARROM'", true},
      {".c166.fdata_init", "C166_FDATA_INIT", "CONST WORD PUBLIC 'CFARROM'",
       false},
      {".c166.fdata", "C166_FDATA", "DATA WORD PUBLIC 'CFAR'", false},
      {".c166.fbss", "C166_FBSS", "DATA WORD PUBLIC 'CFAR'", false},
  };
  for (const auto &F : Far)
    if (ELFName == F.ELF)
      return {F.PerModule ? Module + F.Name : std::string(F.Name),
              F.Attributes};
  // More user stack (_ustack in c166.h): added to the startup code's.
  if (ELFName == ".c166.ustack")
    return {"C166_USTACK", "DATA WORD PUBLIC 'CNEAR'"};
  if (ELFName == ".c166.bitword")
    return {"C166_BITWORD", "DATA BITADDRESSABLE PUBLIC 'CBITWORDS'"};
  // A variable's own section (C166AsmPrinter::emitOwnSectionVariable): the
  // class is its name.
  if (!ELFName.starts_with("."))
    return {ELFName.str(), "DATA WORD PUBLIC '" + ELFName.str() + "'"};
  if (ELFName.starts_with(".rodata"))
    return {Module + "_NC", "DATA WORD PUBLIC 'CNEARROM'"};
  if (ELFName.starts_with(".bss"))
    return {"C166_BSS", "DATA WORD PUBLIC 'CNEAR'"};
  if (ELFName.starts_with(".c166.data_init"))
    return {"C166_DATA_INIT", "DATA WORD PUBLIC 'CNEARROM'"};
  return {"C166_DATA", "DATA WORD PUBLIC 'CNEAR'"};
}

bool C166::isRomSection(const MCSection &Section) {
  std::string A = classify(&Section, "").Attributes;
  return StringRef(A).starts_with("CODE") || StringRef(A).ends_with("ROM'");
}

void C166TargetAsmStreamer::changeSection(const MCSection *CurSection,
                                          MCSection *Section,
                                          uint32_t SubSection,
                                          raw_ostream &Out) {
  start(Out);
  KeilSection K = classify(Section, ModuleName);
  const std::string &Name = K.Name;
  if (Name == OpenSection)
    return;
  if (!OpenSection.empty())
    Out << OpenSection << "\tENDS\n";
  Out << Name << "\tSECTION\t" << K.Attributes << '\n';
  OpenSection = Name;
}

void C166TargetAsmStreamer::finish() {
  start(OS);
  if (!OpenSection.empty())
    OS << OpenSection << "\tENDS\n";
  OpenSection.clear();
  OS << "\tEND\n";
}
