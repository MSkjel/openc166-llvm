// RUN: %clang --target=c166 -Os -S -o - %s | FileCheck %s
// RUN: %clang --target=c166 -Os -g -S -o - %s | FileCheck %s

// Debug information does not change the code: selects on one condition share
// one compare and branch also with debug values between them.

void use(int, int);

// CHECK-LABEL: _f:
// CHECK:       CMP R12, #3
// CHECK-NEXT:  JMP cc_SGT
// CHECK-NOT:   CMP
// CHECK:       JMPS SEG _use, SOF _use
void f(int c, int a, int b, int x, int y)
{
    int p = c > 3 ? a : b;
    int q = c > 3 ? x : y;
    use(p, q);
}
