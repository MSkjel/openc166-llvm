// RUN: %clang --target=c166 -mabi=tiny -Oz -S -emit-llvm -o - %s | FileCheck %s
// RUN: %clang --target=c166 -mabi=tiny -Os -S -emit-llvm -o - %s | FileCheck %s --check-prefix=OS
// At -Oz a call is inlined only where that costs no code: a function with
// two callers stays a function; the one call of a static function, and an
// always_inline one, are inlined still. -Os inlines small functions at their
// callers, as at -O2 (a call that runs often costs a CALLS and a RETS).

extern volatile int a, b, c;

void eight(void) { a = 1; b = 2; c = 3; a = 4; b = 5; c = 6; a = 7; b = 8; }
static void once(void) { a = 1; b = 2; c = 3; a = 4; b = 5; c = 6; a = 7; b = 8; }
static inline __attribute__((always_inline)) void forced(void) { a = 9; b = 9; c = 9; a = 8; b = 8; }

// CHECK-LABEL: define {{.*}} @caller1(
// CHECK: call {{.*}} @eight()
// CHECK-NOT: call
// CHECK: ret void
// OS-LABEL: define {{.*}} @caller1(
// OS-NOT: call
// OS: ret void
void caller1(void) { eight(); once(); forced(); }

// CHECK-LABEL: define {{.*}} @caller2(
// CHECK: call {{.*}} @eight()
void caller2(void) { eight(); }
