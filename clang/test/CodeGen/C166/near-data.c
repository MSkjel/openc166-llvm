// RUN: %clang --target=c166 -Os -S -o - %s | FileCheck %s
// RUN: %clang --target=c166 -mabi=tiny -Os -S -o - %s | FileCheck --check-prefix=TINY %s

// In the segmented models, near data is reached by its near address
// through the DPP that holds its page: NOF x, which openc166 resolves with
// --dpp (as TASKING's locator does with SND), in code and in data alike.

static const unsigned char tab[4] = {1, 2, 3, 4};
int var;
int *pv = &var;
const unsigned char *pt = tab + 1;

// CHECK-LABEL: _get:
// CHECK:       MOVB RL4, [R12+#NOF _tab]
// TINY-LABEL:  _get:
// TINY:        MOVB RL4, [R12+#_tab]
unsigned char get(unsigned i) { return tab[i & 3]; }

// CHECK-LABEL: _rd:
// CHECK:       MOV R4, NOF _pv
// CHECK:       ADD R4, NOF _var
int rd(void) { return var + *pv; }

// CHECK-LABEL: _addr:
// CHECK:       MOV R4, #NOF _var
int *addr(void) { return &var; }

// CHECK: DW NOF _var
// CHECK: DW NOF _tab+1
// TINY:  DW _var
// TINY:  DW _tab+1
