//===--- C166.cpp - Implement C166 target feature support -----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "clang/Basic/MacroBuilder.h"

using namespace clang;
using namespace clang::targets;

// The multiply/divide unit's registers as clobbers: an interrupt function
// saves them only when something in it changes them.
const char *const C166TargetInfo::GCCRegNames[] = {
    "r0",  "r1",  "r2",  "r3",  "r4",  "r5",  "r6",  "r7",  "r8", "r9",
    "r10", "r11", "r12", "r13", "r14", "r15", "MDL", "MDH", "MDC"};

const TargetInfo::GCCRegAlias C166TargetInfo::GCCRegAliases[] = {
    {{"mdl"}, "MDL"}, {{"mdh"}, "MDH"}, {{"mdc"}, "MDC"}};

ArrayRef<const char *> C166TargetInfo::getGCCRegNames() const {
  return llvm::ArrayRef(GCCRegNames);
}

ArrayRef<TargetInfo::GCCRegAlias> C166TargetInfo::getGCCRegAliases() const {
  return llvm::ArrayRef(GCCRegAliases);
}

void C166TargetInfo::getTargetDefines(const LangOptions &Opts,
                                      MacroBuilder &Builder) const {
  Builder.defineMacro("__c166__");
  Builder.defineMacro("__C166__");
  // TASKING C166/ST10 Classic (C compiler manual v8.9, section 3.5).
  Builder.defineMacro("_C166", "89");
  Builder.defineMacro("_CPUTYPE", "0x167");
  Builder.defineMacro("_MODEL", "'" + std::string(1, ABI[0]) + "'");
  Builder.defineMacro("_USMLIB", "_nousm");
  // -mdouble=32 (TASKING's -F) makes double the same as float.
  if (getDoubleWidth() == 32)
    Builder.defineMacro("_SINGLE_FP");
  else
    Builder.defineMacro("_DOUBLE_FP");

  // The TASKING keywords. They are spelt with a leading underscore and a
  // lower-case letter, names that C reserves for the implementation. Each
  // marks a declaration with a section (or asm label) that the back end
  // turns into the right A166:
  //   .c166.sfr        a special function register, used by its name
  //   .c166.esfr       the same in the extended SFR area (EXTR before a
  //                    short reg or bit operand)
  //   .c166.bit        a bit, used by its name (BSET, BCLR, BMOV, JB)
  //   .c166.esfrbit    a bit of an ESFR
  //   NAME.n (label)   bit n of NAME, from _atbit()
  //   .c166.bitword    a word in the bit-addressable RAM
  //   .c166.at.ADDR    a variable at a fixed address, from _at()
  //   .c166.interrupt.N  an interrupt function for vector N
  Builder.defineMacro("_sfr",
                      "extern volatile unsigned int "
                      "__attribute__((address_space(4), section(\".c166.sfr\")))");
  Builder.defineMacro("_esfr",
                      "extern volatile unsigned int "
                      "__attribute__((address_space(4), section(\".c166.esfr\")))");
  Builder.defineMacro("_xsfr", "_sfr");
  Builder.defineMacro("_sfrbit", "extern volatile _Bool "
                                 "__attribute__((address_space(4), "
                                 "section(\".c166.bit\")))");
  Builder.defineMacro("_esfrbit", "extern volatile _Bool "
                                  "__attribute__((address_space(4), "
                                  "section(\".c166.esfrbit\")))");
  Builder.defineMacro("_atbit(name, offset)", "__asm__(#name \".\" #offset)");
  Builder.defineMacro("_bit", "_Bool");
  Builder.defineMacro("_bitword",
                      "volatile unsigned int "
                      "__attribute__((address_space(4), "
                      "section(\".c166.bitword\")))");
  Builder.defineMacro("_at(address)",
                      "__attribute__((section(\".c166.at.\" #address)))");
  Builder.defineMacro("_interrupt(number)",
                      "__attribute__((section(\".c166.interrupt.\" "
                      "#number), used))");
  // _using(bank): the interrupt function switches to a register bank of that
  // name (the back end reads the annotation). Without it, or with
  // _using(push), the frame pushes the registers the function uses.
  Builder.defineMacro("_using(bank)",
                      "__attribute__((annotate(\"c166.using.\" #bank)))");
  Builder.defineMacro("_inline", "static inline __attribute__((always_inline))");
  Builder.defineMacro("_noinline", "__attribute__((noinline))");
  // Data is near in the tiny and small models. On a function, _near means
  // CALLA/RET instead of CALLS/RETS: the back end reads the mark.
  Builder.defineMacro("_near", "__attribute__((section(\".c166.near\")))");
  // SFRs, bits, the internal RAM: near (address space 4) in every model.
  Builder.defineMacro("_system", "__attribute__((address_space(4)))");
  Builder.defineMacro("_iram", "__attribute__((address_space(4)))");
  Builder.defineMacro("_bita", "__attribute__((address_space(4)))");
  // _far and _huge pointers, address spaces 1 and 2 (32-bit, arithmetic on
  // all 32 bits). _shuge, address space 5: the same layout, for objects
  // within one segment, so arithmetic on the 16-bit segment offset.
  Builder.defineMacro("_far", "__attribute__((address_space(1)))");
  Builder.defineMacro("_huge", "__attribute__((address_space(2)))");
  Builder.defineMacro("_shuge", "__attribute__((address_space(5)))");
  Builder.defineMacro("_xnear", "_Pragma(\"GCC error \\\"_xnear is not "
                                "supported\\\"\")");
}
