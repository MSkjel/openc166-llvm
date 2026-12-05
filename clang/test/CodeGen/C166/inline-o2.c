// RUN: %clang --target=c166 -mabi=tiny -O2 -S -emit-llvm -o - %s | FileCheck %s
// Not optimising for size, a small function is inlined at its callers.

extern volatile int a, b, c;
void eight(void) { a = 1; b = 2; c = 3; a = 4; b = 5; c = 6; a = 7; b = 8; }

// CHECK-LABEL: define {{.*}} @caller1(
// CHECK-NOT: call
// CHECK: ret void
void caller1(void) { eight(); }
void caller2(void) { eight(); }
