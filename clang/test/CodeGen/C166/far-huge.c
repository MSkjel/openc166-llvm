// RUN: %clang --target=c166 -Os -S -o - %s | FileCheck %s

// _huge and _far pointers: segment offset and segment (a linear address),
// EXTS Rseg, #1. 32 bits, low word first (R12 offset, R13 segment, as
// TASKING passes _huge pointers). _far pointers have this layout too, not
// TASKING's page offset and page, so that pointer arithmetic carries.

#include <c166.h>

// CHECK-LABEL: _peek:
// CHECK:       EXTS R13, #1
// CHECK-NEXT:  MOV R4, [R12]
unsigned peek(const unsigned _huge *p) { return *p; }

// CHECK-LABEL: _pokeb:
// CHECK:       EXTS R13, #1
// CHECK-NEXT:  MOVB [R12], RL{{[0-9]}}
void pokeb(unsigned char _huge *p, unsigned char v) { *p = v; }

// CHECK-LABEL: _farword:
// CHECK:       EXTS R13, #1
// CHECK-NEXT:  MOV R4, [R12]
int farword(const int _far *p) { return *p; }

// Huge pointer arithmetic is 32-bit.
// CHECK-LABEL: _next:
// CHECK:       ADD R4,
// CHECK:       ADDC R5,
const char _huge *next(const char _huge *p, long n) { return p + n; }

// A near pointer made huge: its page comes from the DPP that selects it.
// CHECK-LABEL: _tohuge:
// CHECK:       SHR R12, #13
// CHECK:       MOV R5, [R12+#65024]
void _huge *tohuge(void *p) { return p; }

// A constant segment: EXTS #seg, no register for it.
// CHECK-LABEL: _flash:
// CHECK:       MOV [[OFF:R[0-9]+]], #4096
// CHECK-NEXT:  EXTS #8H, #1
// CHECK-NEXT:  MOV R4, {{\[}}[[OFF]]{{\]}}
unsigned flash(void) { return *(const unsigned _huge *)_mkhp(0x1000, 8); }

// Variables: named directly inside EXTS, offsets in parentheses (A166 reads
// SEG x+2 as (SEG x)+2).
_huge int htab[4] = {1, 2, 3, 4};
_far int fvar;
// CHECK-LABEL: _vars:
// CHECK:       EXTS #SEG (_htab+4), #1
// CHECK-NEXT:  MOV R4, SOF (_htab+4)
// CHECK:       EXTS #SEG _fvar, #1
// CHECK-NEXT:  MOV SOF _fvar, R4
void vars(void) { fvar = htab[2]; }

// A pointer into a _huge array in data: two words.
int _huge *hp = &htab[1];
// CHECK:      C166_HDATA SECTION HDATA WORD PUBLIC 'CHUGE'
// CHECK:      C166_HDATA_INIT SECTION HCONST WORD PUBLIC 'CHUGEROM'
// CHECK:      C166_FBSS SECTION DATA WORD PUBLIC 'CFAR'
// CHECK:      DW SOF (_htab+2)
// CHECK-NEXT: DW SEG (_htab+2)
