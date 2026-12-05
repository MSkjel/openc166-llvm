// RUN: %clang --target=c166 -mabi=small -Os -S -emit-llvm -o - %s | FileCheck %s
// Words at constant near addresses whose page offsets differ do not alias
// (C166AA): the NVM base at 0F890H is read once, not again after each store
// to 0F694H, 0F696H. The same offset through another DPP (0790H, 0C790H) may
// be the same word.

#define W(a) (*(unsigned *)(a))

// CHECK-LABEL: @copy(
// CHECK:     load i16, ptr inttoptr (i16 -1904 to ptr)
// CHECK-NOT: load i16, ptr inttoptr (i16 -1904 to ptr)
// CHECK:     ret void
void copy(void)
{
    W(0xF694) = W(W(0xF890) + 1458);
    W(0xF696) = W(W(0xF890) + 1460);
}

// CHECK-LABEL: @other_dpp(
// CHECK: load i16, ptr inttoptr (i16 1936 to ptr)
// CHECK: store
// CHECK: load i16, ptr inttoptr (i16 1936 to ptr)
unsigned other_dpp(void)
{
    unsigned a = W(0x0790);
    W(0xC790) = 1;
    return a + W(0x0790);
}
