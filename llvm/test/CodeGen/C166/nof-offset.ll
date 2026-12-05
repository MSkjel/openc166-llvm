; RUN: llc -mtriple=c166 < %s | FileCheck %s

; A displacement from a near variable is (NOF x)+n: a base that loop strength
; reduction moved puts x+n outside x's page, where NOF (x+n) has no near
; address (openc166 error OC38).

@t = global [8 x i16] zeroinitializer

; CHECK-LABEL: _below:
; CHECK:       MOV [R{{[0-9]+}}+#NOF _t-12080], R13
define void @below(i16 %i, i16 %v) {
  %p = getelementptr i8, ptr @t, i16 -12080
  %q = getelementptr i8, ptr %p, i16 %i
  store i16 %v, ptr %q
  ret void
}

; CHECK-LABEL: _inside:
; CHECK:       MOV R4, [R{{[0-9]+}}+#NOF _t+4]
define i16 @inside(i16 %i) {
  %p = getelementptr [8 x i16], ptr @t, i16 0, i16 2
  %q = getelementptr i8, ptr %p, i16 %i
  %v = load i16, ptr %q
  ret i16 %v
}
