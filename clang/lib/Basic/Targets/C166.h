//===--- C166.h - Declare C166 target feature support -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// This file declares the Infineon C166/C167 (and ST10) TargetInfo. Types and
// predefined macros follow the TASKING C166/ST10 Classic compiler, small
// memory model.
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_LIB_BASIC_TARGETS_C166_H
#define LLVM_CLANG_LIB_BASIC_TARGETS_C166_H

#include "clang/Basic/TargetInfo.h"
#include "clang/Basic/TargetOptions.h"
#include "llvm/Support/Compiler.h"
#include "llvm/TargetParser/Triple.h"

namespace clang {
namespace targets {

class LLVM_LIBRARY_VISIBILITY C166TargetInfo : public TargetInfo {
  static const char *const GCCRegNames[];
  static const TargetInfo::GCCRegAlias GCCRegAliases[];

public:
  /// The memory model, as the ABI name, as in TASKING: "tiny" (near code
  /// and data), "small" (the default: far code, near data), "medium" (near
  /// code, far data), "large" (far code, far data), "huge" (as large, and
  /// objects may be over 64 KB).
  std::string ABI = "small";

  bool farData() const {
    return ABI == "medium" || ABI == "large" || ABI == "huge";
  }
  bool farCode() const {
    return ABI == "small" || ABI == "large" || ABI == "huge";
  }

  C166TargetInfo(const llvm::Triple &Triple, const TargetOptions &)
      : TargetInfo(Triple) {
    TLSSupported = false;
    TheCXXABI.set(TargetCXXABI::GenericItanium);
    IntWidth = 16;
    IntAlign = 16;
    LongWidth = 32;
    LongLongWidth = 64;
    LongAlign = LongLongAlign = 16;
    FloatWidth = 32;
    FloatAlign = 16;
    DoubleWidth = LongDoubleWidth = 64;
    DoubleAlign = LongDoubleAlign = 16;
    PointerWidth = 16;
    PointerAlign = 16;
    SuitableAlign = 16;
    MaxAtomicPromoteWidth = MaxAtomicInlineWidth = 16;
    SizeType = UnsignedInt;
    IntMaxType = SignedLongLong;
    IntPtrType = SignedInt;
    PtrDiffType = SignedInt;
    SigAtomicType = SignedInt;
    WCharType = UnsignedShort;
    // C names get a leading underscore, as in TASKING (and the data
    // layout's mangling).
    UserLabelPrefix = "_";
    setModel();
  }

  /// Far code (CALLS/RETS, 32-bit function pointers in address space 3)
  /// except in the tiny model.
  void setModel() {
    ProgramAddrSpace = farCode() ? 3 : farData() ? 4 : 0;
    // Far data: unqualified pointers are 32-bit far ones.
    PointerWidth = farData() ? 32 : 16;
    IntPtrType = farData() ? SignedLong : SignedInt;
    PtrDiffType = farData() ? SignedLong : SignedInt;
    // Objects over 64 KB: size_t is 32-bit in the huge model.
    SizeType = ABI == "huge" ? UnsignedLong : UnsignedInt;
    resetDataLayout();
  }

  StringRef getABI() const override { return ABI; }
  bool setABI(const std::string &Name) override {
    if (Name != "small" && Name != "tiny" && Name != "medium" &&
        Name != "large" && Name != "huge")
      return false;
    ABI = Name;
    setModel();
    return true;
  }

  void getTargetDefines(const LangOptions &Opts,
                        MacroBuilder &Builder) const override;

  llvm::SmallVector<Builtin::InfosShard> getTargetBuiltins() const override {
    return {};
  }

  bool isCLZForZeroUndef() const override { return false; }

  bool allowsLargerPreferedTypeAlignment() const override { return false; }

  bool hasFeature(StringRef Feature) const override {
    return Feature == "c166";
  }

  // _far is address space 1, _huge 2 and _shuge 5: 32-bit pointers, low
  // word first (segment offset, segment; see the back end for _far).
  // Address spaces: 1 _far, 2 _huge, 3 far functions, 5 _shuge (32-bit);
  // 4 near (16-bit): the stack, SFRs, bits. The default one is near or far
  // by the model.
  static unsigned targetAS(LangAS AS) {
    return isTargetAddressSpace(AS) ? toTargetAddressSpace(AS) : 0;
  }
  bool isFar(LangAS AS) const {
    unsigned N = targetAS(AS);
    return N == 1 || N == 2 || N == 3 || N == 5 || (N == 0 && farData());
  }
  uint64_t getPointerWidthV(LangAS AS) const override {
    return isFar(AS) ? 32 : 16;
  }
  uint64_t getPointerAlignV(LangAS AS) const override { return 16; }
  // A _shuge object is within one segment: differences fit an int.
  IntType getPtrDiffTypeV(LangAS AS) const override {
    return isFar(AS) && targetAS(AS) != 5 ? SignedLong : SignedInt;
  }

  // A near pointer converts to a far one; all far data pointers (_far,
  // _huge, and default ones with far data) have one layout and convert into
  // each other; near ones (default ones with near data, and address space
  // 4) likewise.
  bool isAddressSpaceSupersetOf(LangAS A, LangAS B) const override {
    if (A == B)
      return true;
    unsigned NA = targetAS(A), NB = targetAS(B);
    if (NA == 3 || NB == 3)
      return false;
    return isFar(A) || !isFar(B);
  }

  ArrayRef<const char *> getGCCRegNames() const override;

  ArrayRef<TargetInfo::GCCRegAlias> getGCCRegAliases() const override;

  bool validateAsmConstraint(const char *&Name,
                             TargetInfo::ConstraintInfo &Info) const override {
    return false;
  }

  std::string_view getClobbers() const override { return ""; }

  BuiltinVaListKind getBuiltinVaListKind() const override {
    return TargetInfo::CharPtrBuiltinVaList;
  }
};

} // namespace targets
} // namespace clang
#endif // LLVM_CLANG_LIB_BASIC_TARGETS_C166_H
