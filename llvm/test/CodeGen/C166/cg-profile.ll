; RUN: llc -mtriple=c166 < %s | FileCheck %s

; The call graph profile of a profile-guided build (-fprofile-sample-use)
; has no A166 form: no .cg_profile.

; CHECK-LABEL: _f:
; CHECK:       JMPS SEG _g, SOF _g
; CHECK-NOT:   cg_profile
; CHECK:       END

declare void @g()

define void @f() {
  call void @g()
  ret void
}

!llvm.module.flags = !{!0}
!0 = !{i32 5, !"CG Profile", !1}
!1 = !{!2}
!2 = !{ptr addrspace(3) @f, ptr addrspace(3) @g, i64 100}
