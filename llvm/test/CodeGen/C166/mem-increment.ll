; RUN: llc -mtriple=c166 -O2 < %s | FileCheck %s
; A word read, tested, then stored back plus 1: SUB x, ONES (x + 1) in place
; of ADD R, #1 / MOV x, R; minus 1 is ADD x, ONES.

@t = global i16 0
@u = global i16 0

; CHECK-LABEL: _sat_inc:
; CHECK:      CMP R{{[0-9]+}}, #65535
; CHECK:      SUB NOF _t, ONES
; CHECK-NOT:  MOV NOF _t
define void @sat_inc() {
  %v = load i16, ptr @t, align 2
  %c = icmp eq i16 %v, -1
  br i1 %c, label %end, label %inc
inc:
  %n = add i16 %v, 1
  store i16 %n, ptr @t, align 2
  br label %end
end:
  ret void
}

; CHECK-LABEL: _dec:
; CHECK:      ADD NOF _u, ONES
define void @dec() {
  %v = load i16, ptr @u, align 2
  %c = icmp eq i16 %v, 0
  br i1 %c, label %end, label %d
d:
  %n = add i16 %v, -1
  store i16 %n, ptr @u, align 2
  br label %end
end:
  ret void
}

; The new value needed after the store (--t != 0): ADD t, ONES and t read
; again, whose MOV sets the flags for the test.
@v = global i16 0
@w = global i16 0
; CHECK-LABEL: _dec_test:
; CHECK:      ADD NOF _v, ONES
; CHECK-NEXT: MOV R4, NOF _v
; CHECK-NEXT: JMP cc_
define void @dec_test() {
  %a = load i16, ptr @v, align 2
  %n = add i16 %a, -1
  store i16 %n, ptr @v, align 2
  %z = icmp eq i16 %n, 0
  br i1 %z, label %done, label %more
more:
  store i16 1, ptr @w, align 2
  ret void
done:
  ret void
}
