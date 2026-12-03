//===-- C166ISelDAGToDAG.cpp - C166 instruction selector -===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "C166.h"
#include "C166Globals.h"
#include "MCTargetDesc/C166CondCode.h"
#include "C166SelectionDAGInfo.h"
#include "C166TargetMachine.h"
#include "llvm/CodeGen/SelectionDAGISel.h"

using namespace llvm;

#define DEBUG_TYPE "c166-isel"

static bool isBitGlobal(const GlobalValue *GV) { return C166::isBit(GV); }
#define PASS_NAME "C166 DAG->DAG Pattern Instruction Selection"

namespace {

class C166DAGToDAGISel : public SelectionDAGISel {
public:
  C166DAGToDAGISel() = delete;
  C166DAGToDAGISel(C166TargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISel(TM, OptLevel) {}

  void Select(SDNode *N) override;

  bool SelectAddr(SDValue Addr, SDValue &Base, SDValue &Offset);
  bool SelectFarAddr(SDValue Addr, SDValue &Base, SDValue &Offset);
  bool tryRMW(StoreSDNode *St);

#include "C166GenDAGISel.inc"
};

class C166DAGToDAGISelLegacy : public SelectionDAGISelLegacy {
public:
  static char ID;
  C166DAGToDAGISelLegacy(C166TargetMachine &TM, CodeGenOptLevel OptLevel)
      : SelectionDAGISelLegacy(
            ID, std::make_unique<C166DAGToDAGISel>(TM, OptLevel)) {}
};

char C166DAGToDAGISelLegacy::ID;

} // namespace

INITIALIZE_PASS(C166DAGToDAGISelLegacy, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createC166ISelDag(C166TargetMachine &TM,
                                      CodeGenOptLevel OptLevel) {
  return new C166DAGToDAGISelLegacy(TM, OptLevel);
}

void C166DAGToDAGISel::Select(SDNode *N) {
  if (N->isMachineOpcode()) {
    N->setNodeId(-1);
    return;
  }
  if (auto *St = dyn_cast<StoreSDNode>(N))
    if (tryRMW(St))
      return;
  if (auto *LD = dyn_cast<LoadSDNode>(N))
    if (LD->getAddressingMode() == ISD::POST_INC) {
      unsigned Opc;
      if (LD->getMemoryVT() == MVT::i16)
        Opc = C166::MOVrpi;
      else if (LD->getExtensionType() == ISD::ZEXTLOAD)
        Opc = C166::MOVBZrpi;
      else if (LD->getExtensionType() == ISD::SEXTLOAD)
        Opc = C166::MOVBSrpi;
      else
        Opc = C166::MOVBrpi;
      MachineSDNode *New = CurDAG->getMachineNode(
          Opc, SDLoc(N), MVT::i16, MVT::i16, MVT::Other,
          {LD->getBasePtr(), LD->getChain()});
      CurDAG->setNodeMemRefs(New, {LD->getMemOperand()});
      ReplaceNode(N, New);
      return;
    }
  SelectCode(N);
}

/// A direct address: a global (not a bit name) or a constant. WordOp is the
/// bit-addressable word it is in, if it is in one (for a byte at an odd
/// address, HighByte says it is the word's high byte).
static bool directAddress(SDValue Ptr, SelectionDAG &DAG, SDValue &Op,
                          bool &BitAddressable, SDValue &WordOp,
                          bool &HighByte) {
  HighByte = false;
  if (Ptr.getOpcode() == C166ISD::WRAPPER) {
    auto *GA = dyn_cast<GlobalAddressSDNode>(Ptr.getOperand(0));
    if (!GA || C166::isBit(GA->getGlobal()))
      return false;
    Op = Ptr.getOperand(0);
    int64_t Off = GA->getOffset();
    BitAddressable = (Off == 0 || Off == 1) &&
                     C166::isBitAddressable(GA->getGlobal());
    if (BitAddressable) {
      HighByte = Off == 1;
      WordOp = DAG.getTargetGlobalAddress(GA->getGlobal(), SDLoc(Ptr),
                                          MVT::i16, 0, GA->getTargetFlags());
    }
    return true;
  }
  if (auto *C = dyn_cast<ConstantSDNode>(Ptr)) {
    uint64_t A = C->getZExtValue() & 0xFFFF;
    Op = DAG.getTargetConstant(A, SDLoc(Ptr), MVT::i16);
    BitAddressable = C166::isBitAddressable(A);
    if (BitAddressable) {
      HighByte = A & 1;
      WordOp = DAG.getTargetConstant(A & ~1ULL, SDLoc(Ptr), MVT::i16);
    }
    return true;
  }
  return false;
}

/// store (op (load A), x), A  ->  OP A, x  (ADD, SUB, AND, OR, XOR, words and
/// bytes), and on a bit-addressable word with a one-bit mask:
///   A | bit -> BSET A.n,  A & ~bit -> BCLR A.n,  A ^ bit -> BMOVN A.n, A.n
bool C166DAGToDAGISel::tryRMW(StoreSDNode *St) {
  if (St->isIndexed())
    return false;
  EVT MemVT = St->getMemoryVT();
  bool Byte = MemVT == MVT::i8;
  if (MemVT != MVT::i16 && !Byte)
    return false;
  SDValue Val = St->getValue();
  unsigned Opc = Val.getOpcode();
  if (Opc != ISD::ADD && Opc != ISD::SUB && Opc != ISD::AND &&
      Opc != ISD::OR && Opc != ISD::XOR)
    return false;
  if (!Val.hasOneUse())
    return false;
  SDValue Ptr = St->getBasePtr();
  SDValue AddrOp, WordOp;
  bool BitAddressable = false, HighByte = false;
  if (!directAddress(Ptr, *CurDAG, AddrOp, BitAddressable, WordOp, HighByte))
    return false;
  // A word at an odd address has no bits of its own.
  if (!Byte && HighByte)
    BitAddressable = false;

  for (unsigned I = 0; I != 2; ++I) {
    if (I == 1 && Opc == ISD::SUB)
      break;
    auto *Ld = dyn_cast<LoadSDNode>(Val.getOperand(I));
    if (!Ld || Ld->isIndexed() || Ld->getBasePtr() != Ptr ||
        Ld->getMemoryVT() != MemVT || !Val.getOperand(I).hasOneUse() ||
        St->getChain() != SDValue(Ld, 1))
      continue;
    SDValue Other = Val.getOperand(1 - I);
    SDLoc DL(St);

    unsigned NewOpc = 0;
    SmallVector<SDValue, 3> Ops{AddrOp};
    if (BitAddressable) {
      // A byte's bits are those of its word (the high byte's from 8 on).
      if (auto *C = dyn_cast<ConstantSDNode>(Other)) {
        uint16_t Width = Byte ? 0xFF : 0xFFFF;
        uint16_t M = C->getZExtValue() & Width;
        uint16_t NotM = ~M & Width;
        unsigned Bit = 0;
        if (Opc == ISD::OR && isPowerOf2_32(M)) {
          NewOpc = C166::BSETa;
          Bit = countr_zero(M);
        } else if (Opc == ISD::AND && isPowerOf2_32(NotM)) {
          NewOpc = C166::BCLRa;
          Bit = countr_zero(NotM);
        } else if (Opc == ISD::XOR && isPowerOf2_32(M)) {
          NewOpc = C166::BMOVNa;
          Bit = countr_zero(M);
        }
        if (NewOpc) {
          Ops[0] = WordOp;
          Ops.push_back(CurDAG->getTargetConstant(Bit + (HighByte ? 8 : 0),
                                                  DL, MVT::i16));
        }
      }
    }
    if (!NewOpc) {
      static const unsigned Word[] = {C166::ADDmr, C166::SUBmr, C166::ANDmr,
                                      C166::ORmr, C166::XORmr};
      static const unsigned Bytes[] = {C166::ADDBmr, C166::SUBBmr,
                                       C166::ANDBmr, C166::ORBmr,
                                       C166::XORBmr};
      unsigned K = Opc == ISD::ADD   ? 0
                   : Opc == ISD::SUB ? 1
                   : Opc == ISD::AND ? 2
                   : Opc == ISD::OR  ? 3
                                     : 4;
      NewOpc = Byte ? Bytes[K] : Word[K];
      Ops.push_back(Other);
    }
    Ops.push_back(Ld->getChain());
    MachineSDNode *New = CurDAG->getMachineNode(NewOpc, DL, MVT::Other, Ops);
    CurDAG->setNodeMemRefs(New, {St->getMemOperand(), Ld->getMemOperand()});
    ReplaceUses(SDValue(St, 0), SDValue(New, 0));
    CurDAG->RemoveDeadNode(St);
    return true;
  }
  return false;
}

/// Whether V is used only as the offset word of _far/_huge accesses, or
/// (ViaAdd) also plus a constant that is.
static bool onlyFarAddress(SDValue V, bool ViaAdd) {
  return all_of(V->users(), [&](SDNode *U) {
    switch (U->getOpcode()) {
    case C166ISD::FARLD:
      return U->getOperand(1) == V;
    case C166ISD::FARST:
      return U->getOperand(2) == V && U->getOperand(1) != V;
    case ISD::ADD:
      return ViaAdd && isa<ConstantSDNode>(U->getOperand(1)) &&
             onlyFarAddress(SDValue(U, 0), false);
    default:
      return false;
    }
  });
}

/// The offset word of a _far/_huge access as [Rw+#data16]: the sum wraps
/// at 16 bits either way, and EXTS/EXTP supply the segment or page. Not
/// where the sum is made anyway (a loop counter's next value): the base
/// would have to live on past it.
bool C166DAGToDAGISel::SelectFarAddr(SDValue Addr, SDValue &Base,
                                     SDValue &Offset) {
  SDLoc DL(Addr);
  bool PlusConst = CurDAG->isBaseWithConstantOffset(Addr);
  // Rw + SOF x (+ c): [Rw+#SOF (x+c)], SOF (x+c) being SOF x + c modulo
  // 2^16.
  SDValue Sum = PlusConst ? Addr.getOperand(0) : Addr;
  int64_t C =
      PlusConst ? cast<ConstantSDNode>(Addr.getOperand(1))->getSExtValue() : 0;
  if (Sum.getOpcode() == ISD::ADD && onlyFarAddress(Sum, true)) {
    for (unsigned I = 0; I != 2; ++I) {
      SDValue W = Sum.getOperand(I);
      auto *G = W.getOpcode() == C166ISD::WRAPPER
                    ? dyn_cast<GlobalAddressSDNode>(W.getOperand(0))
                    : nullptr;
      if (!G || (C && G->getTargetFlags() != C166::MO_SOF))
        continue;
      Base = Sum.getOperand(1 - I);
      Offset = CurDAG->getTargetGlobalAddress(G->getGlobal(), DL, MVT::i16,
                                              G->getOffset() + C,
                                              G->getTargetFlags());
      return true;
    }
  }
  if (PlusConst && !isa<ConstantSDNode>(Addr.getOperand(0)) &&
      onlyFarAddress(Addr, false)) {
    Base = Addr.getOperand(0);
    Offset = CurDAG->getTargetConstant(
        Addr.getConstantOperandVal(1) & 0xFFFF, DL, MVT::i16);
    return true;
  }
  Base = Addr;
  Offset = CurDAG->getTargetConstant(0, DL, MVT::i16);
  return true;
}

/// [Rw+#data16]: a register (or a stack object) plus a constant or a
/// global's address. Plain globals and constant addresses are left to the
/// direct "MOV Rw, mem" patterns.
bool C166DAGToDAGISel::SelectAddr(SDValue Addr, SDValue &Base,
                                  SDValue &Offset) {
  SDLoc DL(Addr);
  if (auto *FIN = dyn_cast<FrameIndexSDNode>(Addr)) {
    Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i16);
    Offset = CurDAG->getTargetConstant(0, DL, MVT::i16);
    return true;
  }
  if (Addr.getOpcode() == C166ISD::WRAPPER || isa<ConstantSDNode>(Addr))
    return false;

  if (CurDAG->isBaseWithConstantOffset(Addr)) {
    auto *C = cast<ConstantSDNode>(Addr.getOperand(1));
    SDValue B = Addr.getOperand(0);
    if (auto *FIN = dyn_cast<FrameIndexSDNode>(B))
      Base = CurDAG->getTargetFrameIndex(FIN->getIndex(), MVT::i16);
    else
      Base = B;
    // A 16-bit offset; [Rw+#0FFFFH] is Rw - 1.
    Offset = CurDAG->getTargetConstant(C->getZExtValue(), DL, MVT::i16);
    return true;
  }
  if (Addr.getOpcode() == ISD::ADD) {
    for (unsigned I = 0; I != 2; ++I) {
      SDValue W = Addr.getOperand(I);
      if (W.getOpcode() == C166ISD::WRAPPER &&
          isa<GlobalAddressSDNode>(W.getOperand(0))) {
        Base = Addr.getOperand(1 - I);
        Offset = W.getOperand(0);
        return true;
      }
    }
  }
  Base = Addr;
  Offset = CurDAG->getTargetConstant(0, DL, MVT::i16);
  return true;
}
