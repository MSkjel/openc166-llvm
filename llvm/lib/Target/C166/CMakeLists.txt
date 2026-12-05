add_llvm_component_group(C166)

set(LLVM_TARGET_DEFINITIONS C166.td)

tablegen(LLVM C166GenAsmWriter.inc -gen-asm-writer)
tablegen(LLVM C166GenCallingConv.inc -gen-callingconv)
tablegen(LLVM C166GenDAGISel.inc -gen-dag-isel)
tablegen(LLVM C166GenInstrInfo.inc -gen-instr-info)
tablegen(LLVM C166GenRegisterInfo.inc -gen-register-info)
tablegen(LLVM C166GenSDNodeInfo.inc -gen-sd-node-info)
tablegen(LLVM C166GenSubtargetInfo.inc -gen-subtarget)

add_public_tablegen_target(C166CommonTableGen)

add_llvm_target(C166CodeGen
  C166AliasAnalysis.cpp
  C166AsmPrinter.cpp
  C166DivL.cpp
  C166FrameLowering.cpp
  C166InstrInfo.cpp
  C166ISelDAGToDAG.cpp
  C166ISelLowering.cpp
  C166MDOperands.cpp
  C166EdgeMoves.cpp
  C166FlagSources.cpp
  C166DeadExtends.cpp
  C166BoolReturns.cpp
  C166DirectStores.cpp
  C166PutBitPaths.cpp
  C166ConstantsAfterCalls.cpp
  C166VolatileBits.cpp
  C166FlagBranches.cpp
  C166FoldLoads.cpp
  C166OverflowSelect.cpp
  C166RegisterInfo.cpp
  C166SelectionDAGInfo.cpp
  C166SubBranch.cpp
  C166Subtarget.cpp
  C166TargetMachine.cpp
  C166WideCompares.cpp
  C166WideShifts.cpp

  LINK_COMPONENTS
  Analysis
  AsmPrinter
  C166Desc
  C166Info
  CodeGen
  CodeGenTypes
  Core
  MC
  Passes
  ScalarOpts
  SelectionDAG
  Support
  Target
  TargetParser
  TransformUtils

  ADD_TO_COMPONENT
  C166
  )

add_subdirectory(MCTargetDesc)
add_subdirectory(TargetInfo)
