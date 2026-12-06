; MiTahoe test fixture, written by hand as AIR (Apple's LLVM IR for Metal) so the GPU path can be tested
; without Apple's compiler. Assembled to .air with llvm-as. SPDX-License-Identifier: GPL-2.0-or-later
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx14.0.0"

; fragment float4 render_frag(): the constant colour (0.25, 0.5, 0.75, 1.0).
define <4 x float> @render_frag() local_unnamed_addr #0 {
  ret <4 x float> <float 2.500000e-01, float 5.000000e-01, float 7.500000e-01, float 1.000000e+00>
}

attributes #0 = { nounwind }

!air.fragment = !{!0}
!0 = !{ptr @render_frag, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!3 = !{}
