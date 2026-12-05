//===-- C166DivL.cpp - 32 / 16-bit divisions as DIVL/DIVLU ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// DIVLU/DIVL divide a 32-bit MDH:MDL by a 16-bit register, leaving the
// quotient in MDL and the remainder in MDH, when the quotient fits 16 bits.
// c166.h writes _divu32(x, y) as x / y with that assumed:
//
//   %q = udiv i32 %x, %y32          ; %y32 = zext i16 %y
//   %c = icmp ult i32 %q, 65536
//   call void @llvm.assume(i1 %c)
//
// (_div32: -32768 <= q <= 32767; _modu32 and _mod32 take x % y the same
// way). A division or remainder of a 32-bit value by a 16-bit one whose
// quotient an assumption bounds so becomes a call to __c166_divlu_q
// (_r, and __c166_divl_q/_r signed), which LowerCall turns into one
// C166ISD::DIVL node: a quotient and a remainder of the same operands share
// it, and nothing in the C runtime is called. The divisor is any value known
// to fit 16 bits (a char extended, a constant); with a constant one the
// bound may sit on x instead (InstCombine moves it there: x / 3 fits when
// -98307 < x < 98304). Without the assumption (at
// -O0, where the values go through memory) the division stays a library
// call, which gives the same result whenever the quotient fits.
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/ConstantRange.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Pass.h"
#include "llvm/Transforms/Utils/Local.h"

using namespace llvm;
using namespace llvm::PatternMatch;

namespace {

class C166DivL : public FunctionPass {
public:
  static char ID;
  C166DivL() : FunctionPass(ID) {}
  StringRef getPassName() const override {
    return "C166 32 / 16-bit divisions as DIVL/DIVLU";
  }
  void getAnalysisUsage(AnalysisUsage &AU) const override {
    AU.addRequired<AssumptionCacheTracker>();
    AU.addRequired<DominatorTreeWrapperPass>();
  }
  bool runOnFunction(Function &F) override;
};

} // namespace

char C166DivL::ID = 0;

/// The 16-bit divisor that D extends (or a constant that fits), or null.
/// A divisor known to fit some other way (zext i8 y, y & 0FFH) is D
/// truncated, an instruction made at B's point and added to Made.
static Value *divisor16(Value *D, bool Signed, IRBuilder<> &B,
                        SmallVectorImpl<Instruction *> &Made) {
  Value *Y;
  if ((Signed ? match(D, m_SExt(m_Value(Y))) : match(D, m_ZExt(m_Value(Y)))) &&
      Y->getType()->isIntegerTy(16))
    return Y;
  if (auto *C = dyn_cast<ConstantInt>(D)) {
    const APInt &V = C->getValue();
    if (Signed ? V.isSignedIntN(16) : V.isIntN(16))
      return B.getInt16(V.trunc(16).getZExtValue());
    return nullptr;
  }
  auto *I = dyn_cast<Instruction>(B.GetInsertPoint());
  const DataLayout &DL = B.GetInsertBlock()->getDataLayout();
  if (Signed ? ComputeNumSignBits(D, DL, nullptr, I) <= 16
             : computeKnownBits(D, DL, nullptr, I).countMinLeadingZeros() < 16)
    return nullptr;
  auto *T = cast<Instruction>(B.CreateTrunc(D, B.getInt16Ty()));
  Made.push_back(T);
  return T;
}

/// Whether a branch that leads to BB tests y > x >> 16 for the division
/// x / y (y 16 bits, zero-extended): the high word of x below y.
static bool guardedHighWord(BinaryOperator *Div, BasicBlock *BB,
                            DominatorTree &DT) {
  Value *X = Div->getOperand(0), *D = Div->getOperand(1);
  auto IsY = [&](Value *V) {
    Value *Y;
    if (V == D)
      return true;
    if (match(D, m_ZExt(m_Value(Y))) && V == Y)
      return true;
    return false;
  };
  auto IsHigh = [&](Value *V) {
    return match(V, m_LShr(m_Specific(X), m_SpecificInt(16))) ||
           match(V, m_Trunc(m_LShr(m_Specific(X), m_SpecificInt(16))));
  };
  DomTreeNode *N = DT.getNode(BB);
  for (unsigned Depth = 0; N && N->getIDom() && Depth < 8; ++Depth) {
    BasicBlock *Dom = N->getIDom()->getBlock();
    N = N->getIDom();
    auto *Br = dyn_cast<BranchInst>(Dom->getTerminator());
    if (!Br || !Br->isConditional())
      continue;
    auto *C = dyn_cast<ICmpInst>(Br->getCondition());
    if (!C)
      continue;
    CmpPredicate P = C->getCmpPredicate();
    Value *A = C->getOperand(0), *B = C->getOperand(1);
    // y > high on the edge taken when it holds
    bool YGreater;
    if (IsY(A) && IsHigh(B) && P == ICmpInst::ICMP_UGT)
      YGreater = true;
    else if (IsHigh(A) && IsY(B) && P == ICmpInst::ICMP_ULT)
      YGreater = true;
    else if (IsY(A) && IsHigh(B) && P == ICmpInst::ICMP_ULE)
      YGreater = false;
    else if (IsHigh(A) && IsY(B) && P == ICmpInst::ICMP_UGE)
      YGreater = false;
    else
      continue;
    BasicBlockEdge E(Dom, Br->getSuccessor(YGreater ? 0 : 1));
    if (DT.dominates(E, BB))
      return true;
  }
  return false;
}

/// The range assumptions valid at CxtI give V: bounds from several of them
/// (v >= -32768, v <= 32767) together, on V or on V + K (InstCombine's form
/// of a two-sided bound).
static ConstantRange assumedRange(Value *V, Instruction *CxtI,
                                  AssumptionCache &AC, DominatorTree &DT) {
  unsigned W = V->getType()->getIntegerBitWidth();
  ConstantRange Got = ConstantRange::getFull(W);
  for (auto &AV : AC.assumptionsFor(V)) {
    auto *A = dyn_cast_or_null<AssumeInst>(AV.Assume);
    if (!A || !isValidAssumeForContext(A, CxtI, &DT))
      continue;
    CmpPredicate Pred;
    Value *L;
    const APInt *C;
    if (!match(A->getArgOperand(0), m_ICmp(Pred, m_Value(L), m_APInt(C))))
      continue;
    const APInt *K = nullptr;
    if (L != V && !match(L, m_Add(m_Specific(V), m_APInt(K))))
      continue;
    ConstantRange R = ConstantRange::makeExactICmpRegion(Pred, *C);
    if (K)
      R = R.subtract(*K);
    Got = Got.intersectWith(R);
  }
  return Got;
}

/// Whether an assumption valid at CxtI bounds Q to 0..65535 (Signed:
/// -32768..32767).
static bool quotientFits(Value *Q, bool Signed, Instruction *CxtI,
                         AssumptionCache &AC, DominatorTree &DT) {
  ConstantRange Want =
      Signed ? ConstantRange(APInt(32, -32768, true), APInt(32, 32768))
             : ConstantRange(APInt(32, 0), APInt(32, 65536));
  // Known without the assumption (which InstCombine then drops): (p >> 1)
  // / (d | 8000H) is below 10000H.
  SimplifyQuery SQ(CxtI->getDataLayout(), &DT, &AC, CxtI);
  if (Signed ? ComputeNumSignBits(Q, SQ.DL, &AC, CxtI, &DT) > 16
             : computeKnownBits(Q, SQ).countMinLeadingZeros() >= 16)
    return true;
  // Unsigned, under a branch on y > x >> 16 (the high word of x below the
  // divisor), as C guards x / y without _divu32: the quotient is below
  // 10000H.
  if (!Signed)
    if (auto *Div = dyn_cast<BinaryOperator>(Q);
        Div && Div->getOpcode() == Instruction::UDiv)
      if (guardedHighWord(Div, CxtI->getParent(), DT))
        return true;
  if (Want.contains(assumedRange(Q, CxtI, AC, DT)))
    return true;
  // A constant divisor: InstCombine turns the bound on x / c into one on x
  // (-98307 < x < 98304 for x / 3), so the quotient's is x's divided.
  if (auto *Div = dyn_cast<BinaryOperator>(Q)) {
    const APInt *C;
    unsigned Opc = Div->getOpcode();
    if ((Opc == Instruction::SDiv || Opc == Instruction::UDiv) &&
        (Opc == Instruction::SDiv) == Signed &&
        match(Div->getOperand(1), m_APInt(C)) && !C->isZero()) {
      Value *X = Div->getOperand(0);
      ConstantRange RX = assumedRange(X, CxtI, AC, DT).intersectWith(
          computeConstantRangeIncludingKnownBits(X, Signed, SQ));
      ConstantRange RQ = Signed ? RX.sdiv(ConstantRange(*C))
                                : RX.udiv(ConstantRange(*C));
      if (Want.contains(RQ))
        return true;
    }
  }
  return false;
}

/// The division (x / y, x 32 bits) whose 16-bit quotient V times its
/// divisor is, as c166.h's _modu32 and _mod32 write x % y (x - q * y in 16
/// bits, which InstCombine may reassociate with what is added to it).
/// Neg: V is q times the negated constant divisor (x + q * -3, InstCombine's
/// form of x - q * 3).
static BinaryOperator *productOf(Value *V, bool &Neg) {
  Neg = false;
  Value *Q, *Y;
  if (!match(V, m_c_Mul(m_Trunc(m_Value(Q)), m_Value(Y))))
    return nullptr;
  auto *Div = dyn_cast<BinaryOperator>(Q);
  if (!Div || !Div->getType()->isIntegerTy(32))
    return nullptr;
  bool Signed = Div->getOpcode() == Instruction::SDiv;
  if (!Signed && Div->getOpcode() != Instruction::UDiv)
    return nullptr;
  // y extended, or the same constant.
  Value *D = Div->getOperand(1);
  if (Signed ? match(D, m_SExt(m_Specific(Y)))
             : match(D, m_ZExt(m_Specific(Y))))
    return Div;
  auto *CD = dyn_cast<ConstantInt>(D);
  auto *CY = dyn_cast<ConstantInt>(Y);
  if (CD && CY && CD->getValue().trunc(16) == CY->getValue())
    return Div;
  if (CD && CY && CD->getValue().trunc(16) == -CY->getValue()) {
    Neg = true;
    return Div;
  }
  return nullptr;
}

namespace {
/// A value to take from one DIVL/DIVLU of X by Y.
struct Job {
  enum Kind { Quotient, Remainder, Product, NegProduct } K;
  Instruction *I;
  Value *X, *Y;
  bool Signed;
};
} // namespace

/// For a use of the 32-bit quotient Q: whether it is a test of whether Q
/// fits 16 bits (Fits: true when the test is true for a quotient that
/// fits), as C writes it: (long)(int)q != q, q > 32767 || q < -32768
/// (InstCombine: q + 32768 >= 65536), q > 0xFFFF and the like.
static bool fitTest(ICmpInst *C, Value *Q, bool Signed, bool &Fits) {
  ConstantRange Want =
      Signed ? ConstantRange(APInt(32, -32768, true), APInt(32, 32768))
             : ConstantRange(APInt(32, 0), APInt(32, 65536));
  Value *L = C->getOperand(0), *R = C->getOperand(1);
  CmpPredicate Pred = C->getCmpPredicate();
  // q ==/!= (long)(int)q
  if (C->isEquality()) {
    Value *O = L == Q ? R : R == Q ? L : nullptr;
    if (O && (Signed ? match(O, m_SExt(m_Trunc(m_Specific(Q))))
                     : match(O, m_ZExt(m_Trunc(m_Specific(Q))))) &&
        cast<CastInst>(cast<CastInst>(O)->getOperand(0))
            ->getType()
            ->isIntegerTy(16)) {
      Fits = Pred == ICmpInst::ICMP_EQ;
      return true;
    }
  }
  const APInt *K = nullptr, *Cst;
  if (!match(R, m_APInt(Cst)))
    return false;
  if (L != Q && !match(L, m_Add(m_Specific(Q), m_APInt(K))))
    return false;
  ConstantRange Reg = ConstantRange::makeExactICmpRegion(Pred, *Cst);
  if (K)
    Reg = Reg.subtract(*K);
  if (Reg == Want) {
    Fits = true;
    return true;
  }
  if (Reg == Want.inverse()) {
    Fits = false;
    return true;
  }
  return false;
}

/// Whether the use U (of the quotient truncated to 16 bits) only matters
/// when the quotient fits: a select on a fit test, or in a block reached
/// only on the fitting side of a branch on one.
static bool guardedUse(Use &U, ArrayRef<std::pair<ICmpInst *, bool>> Tests,
                       DominatorTree &DT) {
  auto *UI = cast<Instruction>(U.getUser());
  auto FitsWhen = [&](Value *Cond, bool &Fits) {
    for (auto [T, F] : Tests)
      if (T == Cond) {
        Fits = F;
        return true;
      }
    return false;
  };
  bool Fits;
  if (auto *Sel = dyn_cast<SelectInst>(UI))
    if (U.getOperandNo() != 0 && FitsWhen(Sel->getCondition(), Fits) &&
        (U.getOperandNo() == 1) == Fits)
      return true;
  BasicBlock *UseBB = UI->getParent();
  if (auto *Phi = dyn_cast<PHINode>(UI))
    UseBB = Phi->getIncomingBlock(U);
  for (auto [T, F] : Tests)
    for (User *TU : T->users())
      if (auto *Br = dyn_cast<BranchInst>(TU))
        if (Br->isConditional() && Br->getCondition() == T) {
          BasicBlockEdge E(Br->getParent(), Br->getSuccessor(F ? 0 : 1));
          if (isa<PHINode>(UI) ? (E.getEnd() == UI->getParent() &&
                                  E.getStart() == UseBB) ||
                                     DT.dominates(E, UseBB)
                               : DT.dominates(E, UseBB))
            return true;
        }
  return false;
}

/// A 32 / 16-bit division whose quotient is used only when it fits 16 bits:
/// the quotient's fit tests and the uses of it truncated to 16 bits, as
/// DIVL/DIVLU gives both (V set when it does not fit).
struct Checked {
  BinaryOperator *Div;
  Value *X, *Y;
  bool Signed;
  SmallVector<std::pair<ICmpInst *, bool>, 2> Tests;
  SmallVector<TruncInst *, 2> Truncs;
  SmallVector<IntrinsicInst *, 1> Clamps;   // umin(q, 0FFFFH)
};

static bool checkedDivision(BinaryOperator *Div, Value *X, Value *Y,
                            bool Signed, DominatorTree &DT, Checked &C) {
  C = {Div, X, Y, Signed, {}, {}, {}};
  for (User *U : Div->users()) {
    if (auto *Cmp = dyn_cast<ICmpInst>(U)) {
      bool Fits;
      if (!fitTest(Cmp, Div, Signed, Fits))
        return false;
      C.Tests.push_back({Cmp, Fits});
    } else if (auto *T = dyn_cast<TruncInst>(U)) {
      if (!T->getType()->isIntegerTy(16))
        return false;
      C.Truncs.push_back(T);
    } else if (auto *A = dyn_cast<BinaryOperator>(U)) {
      // q + K of a fit test
      if (A->getOpcode() != Instruction::Add ||
          !isa<ConstantInt>(A->getOperand(1)))
        return false;
      for (User *AU : A->users()) {
        auto *Cmp = dyn_cast<ICmpInst>(AU);
        bool Fits;
        if (!Cmp || !fitTest(Cmp, Div, Signed, Fits))
          return false;
        C.Tests.push_back({Cmp, Fits});
      }
    } else if (auto *II = dyn_cast<IntrinsicInst>(U)) {
      // umin(q, 0FFFFH), truncated: 0FFFFH where q does not fit.
      const APInt *M;
      if (Signed || II->getIntrinsicID() != Intrinsic::umin ||
          !match(II->getArgOperand(1), m_APInt(M)) || *M != 0xFFFF ||
          any_of(II->users(), [](User *IU) {
            return !isa<TruncInst>(IU) ||
                   !cast<TruncInst>(IU)->getType()->isIntegerTy(16);
          }))
        return false;
      C.Clamps.push_back(II);
    } else if (auto *SE = dyn_cast<CastInst>(U)) {
      return false;
    } else {
      return false;
    }
  }
  if (C.Truncs.empty() && C.Clamps.empty())
    return false;
  if (C.Tests.empty() && C.Clamps.empty())
    return false;
  // Every use of the 16-bit quotient only where it fits (but the
  // extension back to 32 bits of a fit test).
  for (TruncInst *T : C.Truncs)
    for (Use &U : T->uses()) {
      auto *Ext = dyn_cast<CastInst>(U.getUser());
      if (Ext && (isa<SExtInst>(Ext) || isa<ZExtInst>(Ext)) &&
          all_of(Ext->users(), [&](User *EU) {
            return any_of(C.Tests,
                          [&](auto &P) { return P.first == EU; });
          }))
        continue;
      if (!guardedUse(U, C.Tests, DT))
        return false;
    }
  return true;
}

bool C166DivL::runOnFunction(Function &F) {
  AssumptionCache &AC =
      getAnalysis<AssumptionCacheTracker>().getAssumptionCache(F);
  DominatorTree &DT = getAnalysis<DominatorTreeWrapperPass>().getDomTree();
  Module &M = *F.getParent();

  // Everything is checked before anything changes: a remainder finds its
  // quotient's bound through the division.
  SmallVector<Job, 8> Jobs;
  SmallVector<Checked, 2> Checks;
  SmallVector<Instruction *, 2> Made;   // divisors truncated
  for (Instruction &Inst : instructions(F)) {
    auto *I = dyn_cast<BinaryOperator>(&Inst);
    if (!I)
      continue;
    IRBuilder<> B(I);
    // q * y in 16 bits, q = x / y: x - (the remainder), the remainder in
    // MDH after the division.
    if (I->getType()->isIntegerTy(16)) {
      bool Neg;
      BinaryOperator *Div = productOf(I, Neg);
      if (!Div)
        continue;
      bool Signed = Div->getOpcode() == Instruction::SDiv;
      Value *Y = divisor16(Div->getOperand(1), Signed, B, Made);
      if (Y && quotientFits(Div, Signed, I, AC, DT))
        Jobs.push_back({Neg ? Job::NegProduct : Job::Product, I,
                        Div->getOperand(0), Y, Signed});
      continue;
    }
    unsigned Opc = I->getOpcode();
    if (!I->getType()->isIntegerTy(32) ||
        (Opc != Instruction::UDiv && Opc != Instruction::URem &&
         Opc != Instruction::SDiv && Opc != Instruction::SRem))
      continue;
    bool Signed = Opc == Instruction::SDiv || Opc == Instruction::SRem;
    bool Rem = Opc == Instruction::URem || Opc == Instruction::SRem;
    Value *X = I->getOperand(0), *D = I->getOperand(1);
    Value *Y = divisor16(D, Signed, B, Made);
    if (!Y)
      continue;
    // The quotient whose bound counts: I itself, or the division of the
    // same operands a remainder goes with.
    Value *Q = nullptr;
    if (!Rem) {
      Q = I;
    } else {
      for (User *U : X->users())
        if (auto *Div = dyn_cast<BinaryOperator>(U))
          if (Div->getOpcode() ==
                  (Signed ? Instruction::SDiv : Instruction::UDiv) &&
              Div->getOperand(0) == X && Div->getOperand(1) == D) {
            Q = Div;
            break;
          }
    }
    if (Q && quotientFits(Q, Signed, I, AC, DT)) {
      Jobs.push_back({Rem ? Job::Remainder : Job::Quotient, I, X, Y, Signed});
      continue;
    }
    Checked C;
    if (!Rem && checkedDivision(I, X, Y, Signed, DT, C))
      Checks.push_back(C);
  }

  for (const Job &J : Jobs) {
    IRBuilder<> B(J.I);
    bool Quot = J.K == Job::Quotient;
    std::string Name = std::string(J.Signed ? "__c166_divl" : "__c166_divlu") +
                       (Quot ? "_q" : "_r");
    FunctionCallee Callee = M.getOrInsertFunction(
        Name, FunctionType::get(B.getInt16Ty(),
                                {B.getInt32Ty(), B.getInt16Ty()}, false));
    if (auto *Fn = dyn_cast<Function>(Callee.getCallee())) {
      Fn->setDoesNotThrow();
      Fn->setDoesNotAccessMemory();
      Fn->setWillReturn();
    }
    CallInst *Call = B.CreateCall(Callee, {J.X, J.Y});
    Call->setDoesNotThrow();
    Call->setDoesNotAccessMemory();
    Value *R;
    if (J.K == Job::Product || J.K == Job::NegProduct) {
      // a - q * y (a + q * -y) where a is x or x + z: the remainder, or
      // z + it (x cancels); otherwise x - the remainder in q * y's place
      // (the remainder - x in q * -y's).
      bool Neg = J.K == Job::NegProduct;
      Value *Z, *A = nullptr;
      Instruction *S = J.I->hasOneUse() ? J.I->user_back() : nullptr;
      if (S && (Neg ? match(S, m_c_Add(m_Value(A), m_Specific(J.I)))
                    : match(S, m_Sub(m_Value(A), m_Specific(J.I))))) {
        Value *New = nullptr;
        if (match(A, m_Trunc(m_Specific(J.X))))
          New = Call;
        else if (A->hasOneUse() &&
                 match(A, m_c_Add(m_Trunc(m_Specific(J.X)), m_Value(Z))))
          New = IRBuilder<>(S).CreateAdd(Z, Call);
        if (New) {
          S->replaceAllUsesWith(New);
          New->takeName(S);
          S->eraseFromParent();
          if (A->use_empty())
            cast<Instruction>(A)->eraseFromParent();
          continue;
        }
      }
      Value *X16 = B.CreateTrunc(J.X, B.getInt16Ty());
      R = Neg ? B.CreateSub(Call, X16) : B.CreateSub(X16, Call);
    } else if (J.Signed) {
      R = B.CreateSExt(Call, J.I->getType());
    } else {
      R = B.CreateZExt(Call, J.I->getType());
    }
    R->takeName(J.I);
    J.I->replaceAllUsesWith(R);
  }
  // The divisions replaced (their assumptions now use the extended call),
  // and products whose subtraction went.
  for (const Job &J : Jobs)
    if (J.I->use_empty())
      J.I->eraseFromParent();

  // Divisions used where they fit: the quotient and V of one DIVL/DIVLU
  // (__c166_divl[u]_qv), at the division.
  for (Checked &C : Checks) {
    IRBuilder<> B(C.Div);
    auto Callee = [&](const char *Suffix, Type *Ty) {
      FunctionCallee FC = M.getOrInsertFunction(
          std::string(C.Signed ? "__c166_divl" : "__c166_divlu") + Suffix,
          FunctionType::get(Ty, {B.getInt32Ty(), B.getInt16Ty()}, false));
      if (auto *Fn = dyn_cast<Function>(FC.getCallee())) {
        Fn->setDoesNotThrow();
        Fn->setDoesNotAccessMemory();
        Fn->setWillReturn();
      }
      return FC;
    };
    // One call (one DIVL node): the quotient in the low word, V (0 or 1) in
    // the high one.
    CallInst *QV = B.CreateCall(Callee("_qv", B.getInt32Ty()), {C.X, C.Y});
    QV->setDoesNotThrow();
    QV->setDoesNotAccessMemory();
    Value *Q = B.CreateTrunc(QV, B.getInt16Ty());
    Value *V = B.CreateTrunc(B.CreateLShr(QV, 16), B.getInt16Ty());
    Value *Ok = B.CreateICmpEQ(V, B.getInt16(0), "fits");
    for (auto [T, Fits] : C.Tests) {
      T->replaceAllUsesWith(Fits ? Ok : B.CreateNot(Ok));
    }
    for (TruncInst *T : C.Truncs)
      T->replaceAllUsesWith(Q);
    for (IntrinsicInst *II : C.Clamps)
      for (User *U : make_early_inc_range(II->users())) {
        auto *T = cast<TruncInst>(U);
        T->replaceAllUsesWith(B.CreateSelect(Ok, Q, B.getInt16(0xFFFF)));
        T->eraseFromParent();
      }
  }
  // What is left of them goes as dead code (the tests and extensions).
  SmallVector<WeakTrackingVH, 16> Dead;
  for (Checked &C : Checks) {
    for (auto [T, Fits] : C.Tests)
      Dead.push_back(T);
    for (TruncInst *T : C.Truncs)
      Dead.push_back(T);
    for (IntrinsicInst *II : C.Clamps)
      Dead.push_back(II);
    Dead.push_back(C.Div);
  }
  RecursivelyDeleteTriviallyDeadInstructionsPermissive(Dead);
  // Truncated divisors of divisions that stayed.
  for (Instruction *T : Made)
    if (T->use_empty())
      T->eraseFromParent();
  return !Jobs.empty() || !Checks.empty();
}

FunctionPass *llvm::createC166DivL() { return new C166DivL(); }
