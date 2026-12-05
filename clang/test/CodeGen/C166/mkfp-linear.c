// RUN: %clang --target=c166 -mabi=small -Os -S -o - %s | FileCheck %s
// _mkfp(lin & 3FFFH, lin >> 14) of a linear address is that address: read
// with EXTS hi, [lo], not with EXTP and the page made from it.
#include <c166.h>

// CHECK-LABEL: _copy:
// CHECK:      EXTS R{{[0-9]+}}, #1
// CHECK-NEXT: MOVB RL{{[0-9]+}}, [R{{[0-9]+}}]
// CHECK-NOT:  SHL
// CHECK:      ADDC R{{[0-9]+}}, #0
void copy(unsigned char *d, unsigned long lin, unsigned n)
{
    unsigned i;
    for (i = 0; i < n; i++, lin++)
        d[i] = *(const unsigned char _far *)_mkfp((unsigned)lin & 0x3FFF,
                                                  (unsigned)(lin >> 14));
}
