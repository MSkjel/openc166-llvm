//===-- C166RegisterInfo.td - C166 registers -*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

def sub_lo : SubRegIndex<8, 0>;
def sub_hi : SubRegIndex<8, 8>;

class C166Reg<bits<16> num, string n> : Register<n> {
  let HWEncoding = num;
  let Namespace = "C166";
}

class C166RegWithSubRegs<bits<16> num, string n, list<Register> subregs>
    : RegisterWithSubRegs<n, subregs> {
  let HWEncoding = num;
  let Namespace = "C166";
  let SubRegIndices = [sub_lo, sub_hi];
  let CoveredBySubRegs = 1;
}

// Byte registers: the low (RLn) and high (RHn) halves of R0..R7.
foreach i = 0 - 7 in {
  def RL#i : C166Reg<!mul(i, 2), "RL"#i>;
  def RH#i : C166Reg<!add(!mul(i, 2), 1), "RH"#i>;
}

// R6 and R7, the byte registers beyond R1-R5, are callee-saved (TASKING):
// using one costs a save and a restore, so the register allocator rather
// moves a long-lived word value out of R1-R5 (into R10-R15) than takes one
// for a short-lived byte (compiler issue 20).
foreach i = 0 - 5 in
  def R#i : C166RegWithSubRegs<i, "R"#i,
                               [!cast<Register>("RL"#i),
                                !cast<Register>("RH"#i)]>,
            DwarfRegNum<[i]>;
let CostPerUse = [1] in {
foreach i = 6 - 7 in
  def R#i : C166RegWithSubRegs<i, "R"#i,
                               [!cast<Register>("RL"#i),
                                !cast<Register>("RH"#i)]>,
            DwarfRegNum<[i]>;
}
foreach i = 8 - 15 in
  def R#i : C166Reg<i, "R"#i>, DwarfRegNum<[i]>;

// Processor status word: the flags that compares and ALU instructions set.
// Every data move sets N and Z too, so the code generator never lets a
// register copy come between a flag-setting instruction and its user.
def PSW : C166Reg<0, "PSW">;
// PSW.6, which TASKING returns a bit result in. Apart from PSW, since no
// flag-setting instruction changes it.
def USR0 : C166Reg<0, "USR0">;
// Multiply/divide registers and the unit's control register (an inline
// assembly clobber).
def MDL : C166Reg<0, "MDL">;
def MDH : C166Reg<0, "MDH">;
def MDC : C166Reg<0, "MDC">;

// Allocation order: caller-saved registers first (TASKING: R1-R5, R10-R15),
// then the callee-saved R6-R9. R0 is the user stack pointer and reserved.
// R1-R3 after R10-R15: they are the ones that can be a memory operand's
// pointer ([Rw], [Rw+]) and have byte halves, so values that need neither
// leave them to those that do (compiler issue 22).
def GPR : RegisterClass<"C166", [i16], 16,
                        (add R4, R5, R10, R11, R12, R13, R14, R15, R1, R2, R3,
                             R6, R7, R8, R9, R0)>;

// Word registers that have byte halves.
def GPRL : RegisterClass<"C166", [i16], 16,
                         (add R4, R5, R1, R2, R3, R6, R7, R0)>;

// Pointers in R1..R3, which ADD, SUB, CMP and the other two-operand
// instructions take as [Rw] and [Rw+] (R0, also allowed there, is the user
// stack pointer).
def GPRI : RegisterClass<"C166", [i16], 16, (add R1, R2, R3)>;

def CCR : RegisterClass<"C166", [i16], 16, (add PSW)> {
  let CopyCost = -1;
  let isAllocatable = 0;
}

def MDR : RegisterClass<"C166", [i16], 16, (add MDL, MDH, MDC)> {
  let CopyCost = -1;
  let isAllocatable = 0;
}
