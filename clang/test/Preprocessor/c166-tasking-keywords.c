// RUN: %clang_cc1 -triple c166 -E -dM %s -o - | FileCheck %s
// RUN: %clang_cc1 -triple c166 -target-abi large -E -dM %s -o - \
// RUN:   | FileCheck --check-prefix=LARGE %s
// LARGE: #define _MODEL 'l'
// RUN: %clang_cc1 -triple c166 -target-abi huge -E -dM %s -o - \
// RUN:   | FileCheck --check-prefix=HUGE %s
// HUGE: #define _MODEL 'h'
// RUN: not %clang_cc1 -triple c166 -fsyntax-only -DXNEAR %s 2>&1 \
// RUN:   | FileCheck --check-prefix=XNEAR %s

// CHECK: #define _C166 89
// CHECK: #define _MODEL 's'
// CHECK: #define _at(address) __attribute__((section(".c166.at." #address)))
// CHECK: #define _esfr extern volatile unsigned int __attribute__((address_space(4), section(".c166.esfr")))
// CHECK: #define _esfrbit extern volatile _Bool __attribute__((address_space(4), section(".c166.esfrbit")))
// CHECK: #define _far __attribute__((address_space(1)))
// CHECK: #define _huge __attribute__((address_space(2)))
// CHECK: #define _interrupt(number)
// CHECK: #define _near
// CHECK: #define _sfr extern volatile unsigned int __attribute__((address_space(4), section(".c166.sfr")))
// CHECK: #define _shuge __attribute__((address_space(5)))
// CHECK: #define _system __attribute__((address_space(4)))

#ifdef XNEAR
// XNEAR: error: _xnear is not supported
_xnear int x;
#endif
