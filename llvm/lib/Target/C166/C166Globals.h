//===-- C166Globals.h - TASKING declarations the back end knows --*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Clang turns the TASKING keywords into sections and asm labels (see
// clang/lib/Basic/Targets/C166.cpp); these functions recognise them.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_C166_C166GLOBALS_H
#define LLVM_LIB_TARGET_C166_C166GLOBALS_H

#include "llvm/ADT/StringRef.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalObject.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Module.h"
#include "llvm/Target/TargetMachine.h"
#include <optional>

namespace llvm {
namespace C166 {

inline StringRef sectionOf(const GlobalValue *GV) {
  if (const auto *GO = dyn_cast<GlobalObject>(GV))
    return GO->getSection();
  return "";
}

/// _sfr, _esfr, _xsfr: a register used by its A166 name. The register
/// header marks the bit-addressable ones (.c166.sfrba, .c166.esfrba).
inline bool isSFR(const GlobalValue *GV) {
  StringRef Sec = sectionOf(GV);
  return Sec == ".c166.sfr" || Sec == ".c166.sfrba" || Sec == ".c166.esfr" ||
         Sec == ".c166.esfrba";
}

/// A word whose bits BSET, BCLR and BMOVN can address: a bit-addressable
/// SFR or ESFR, or a _bitword variable.
inline bool isBitAddressable(const GlobalValue *GV) {
  StringRef Sec = sectionOf(GV);
  return Sec == ".c166.sfrba" || Sec == ".c166.esfrba" ||
         Sec == ".c166.bitword";
}

/// The same for a fixed address: the bit-addressable RAM and the
/// bit-addressable parts of the SFR and ESFR areas.
inline bool isBitAddressable(uint64_t A) {
  return (A >= 0xFD00 && A < 0xFE00) || (A >= 0xFF00 && A < 0xFFE0) ||
         (A >= 0xF100 && A < 0xF1E0);
}

/// _sfrbit, _esfrbit, or a bit from _atbit(): used by its A166 name (IEN,
/// P2.3).
inline bool isBit(const GlobalValue *GV) {
  StringRef Sec = sectionOf(GV);
  if (Sec == ".c166.bit" || Sec == ".c166.esfrbit")
    return true;
  StringRef Name = GV->getName();
  return Name.starts_with("\1") && Name.contains('.');
}

/// An ESFR (0F000H-0F1FFH) or a bit of one: _esfr, _esfrbit, or _atbit()
/// of an _esfr. A short reg or bitoff operand reaches it only after EXTR;
/// without, the same short address is the SFR at 0FExxH/0FFxxH.
inline bool isESFR(const GlobalValue *GV) {
  StringRef Sec = sectionOf(GV);
  if (Sec == ".c166.esfr" || Sec == ".c166.esfrba" || Sec == ".c166.esfrbit")
    return true;
  StringRef Name = GV->getName();
  if (!Name.consume_front("\1") || !Name.contains('.'))
    return false;
  const GlobalValue *Base =
      GV->getParent()->getNamedValue(Name.split('.').first);
  return Base && isESFR(Base);
}
inline bool isESFR(uint64_t A) { return A >= 0xF000 && A < 0xF200; }

/// _bitword: a word in the bit-addressable RAM.
inline bool isBitword(const GlobalValue *GV) {
  return sectionOf(GV) == ".c166.bitword";
}

/// A number from C source: 0x1F, 31, 037, with U/L suffixes.
inline std::optional<uint64_t> parseNumber(StringRef S) {
  S = S.trim().rtrim("uUlL");
  uint64_t V;
  if (S.getAsInteger(0, V))
    return std::nullopt;
  return V;
}

/// _at(address).
inline std::optional<uint64_t> atAddress(const GlobalValue *GV) {
  StringRef Sec = sectionOf(GV);
  if (!Sec.consume_front(".c166.at."))
    return std::nullopt;
  return parseNumber(Sec);
}

/// _interrupt(n): the vector number, or -1 for a symbolic interrupt (no
/// vector, as in TASKING).
inline std::optional<int> interruptNumber(const Function &F) {
  StringRef Sec = F.getSection();
  if (!Sec.consume_front(".c166.interrupt."))
    return std::nullopt;
  Sec = Sec.trim();
  if (Sec == "-1")
    return -1;
  if (std::optional<uint64_t> N = parseNumber(Sec))
    return static_cast<int>(*N);
  return std::nullopt;
}

/// _using(bank): the register bank an interrupt function switches to, from
/// Clang's annotation. _using(push), like no _using, saves the registers
/// the function uses instead.
inline std::optional<StringRef> usingBank(const Function &F) {
  const GlobalVariable *A =
      F.getParent()->getNamedGlobal("llvm.global.annotations");
  if (!A || !A->hasInitializer())
    return std::nullopt;
  const auto *List = dyn_cast<ConstantArray>(A->getInitializer());
  if (!List)
    return std::nullopt;
  for (const Use &U : List->operands()) {
    const auto *Entry = dyn_cast<ConstantStruct>(U.get());
    if (!Entry || Entry->getOperand(0)->stripPointerCasts() != &F)
      continue;
    const auto *Str =
        dyn_cast<GlobalVariable>(Entry->getOperand(1)->stripPointerCasts());
    if (!Str || !Str->hasInitializer())
      continue;
    const auto *Data = dyn_cast<ConstantDataSequential>(Str->getInitializer());
    if (!Data || !Data->isCString())
      continue;
    StringRef Name = Data->getAsCString();
    if (!Name.consume_front("c166.using."))
      continue;
    Name = Name.trim();
    if (Name.empty() || Name == "push")
      return std::nullopt;
    return Name;
  }
  return std::nullopt;
}

/// Code is far (CALLS/RETS, 32-bit function pointers in address space 3)
/// in the small and large memory models.
inline bool farCodeModel(const DataLayout &DL) {
  return DL.getProgramAddressSpace() == 3;
}
inline bool farCodeModel(const Module &M) {
  return farCodeModel(M.getDataLayout());
}

/// Data is far (unqualified pointers are 32-bit, variables in the huge
/// sections) in the medium and large memory models.
inline bool farDataModel(const DataLayout &DL) {
  return DL.getPointerSizeInBits(0) == 32;
}
inline bool farDataModel(const Module &M) {
  return farDataModel(M.getDataLayout());
}

/// The huge model: as large, and objects may be over 64 KB (XDATA and
/// XCONST sections, carries into the segment). The data layout is large's,
/// so the ABI name tells.
inline bool hugeModel(const TargetMachine &TM) {
  return TM.Options.MCOptions.getABIName() == "huge";
}

/// Every model but tiny: A166's $SEGMENTED mode.
inline bool segmentedModel(const DataLayout &DL) {
  return farCodeModel(DL) || farDataModel(DL);
}
inline bool segmentedModel(const Module &M) {
  return segmentedModel(M.getDataLayout());
}

/// Whether pointers into address space AS are 32-bit far ones (_far,
/// _huge, far functions, and unqualified ones with far data) rather than
/// near 16-bit ones (address space 4, and unqualified ones with near data).
inline bool isFarAS(const DataLayout &DL, unsigned AS) {
  return DL.getPointerSizeInBits(AS) == 32;
}

/// Whether calls to F are CALLA/CALLR and it returns with RET: always in
/// the tiny model; for a _near function (TASKING's keyword); and for a
/// local function whose address is never taken, which is in the same code
/// section as all its callers.
inline bool isNearFunction(const Function &F) {
  if (!farCodeModel(*F.getParent()))
    return true;
  if (F.getSection() == ".c166.near")
    return true;
  return F.hasLocalLinkage() && !F.hasAddressTaken();
}

/// Operand flags: the parts of a far function address.
/// Operand flags: the parts of a far function or _huge variable address
/// (segment offset, segment) and of a _far variable address (page offset,
/// page).
enum OperandFlags : unsigned {
  MO_NONE = 0,
  MO_SOF = 1,
  MO_SEG = 2,
  MO_POF = 3,
  MO_PAG = 4,
};

/// The register number (0..15) a c166_regparam / c166_return attribute
/// ("c166-reg" on a parameter, "c166-return" on a function) names, or -1
/// (compiler issue 41).
inline int attrRegister(const Attribute &A) {
  if (!A.isValid() || !A.isStringAttribute())
    return -1;
  StringRef S = A.getValueAsString();
  unsigned N;
  if (S.size() < 2 || (S[0] != 'R' && S[0] != 'r') ||
      S.drop_front().getAsInteger(10, N) || N > 15)
    return -1;
  return N;
}
inline int returnRegister(const Function &F) {
  return attrRegister(F.getFnAttribute("c166-return"));
}

} // namespace C166
} // namespace llvm

#endif // LLVM_LIB_TARGET_C166_C166GLOBALS_H
