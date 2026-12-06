; MiTahoe test fixture, written by hand as AIR (Apple's LLVM IR for Metal) so the GPU path can be tested
; without Apple's compiler. Assembled to .air with llvm-as. SPDX-License-Identifier: GPL-2.0-or-later
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx14.0.0"

; vertex float4 render_tri(uint vid [[vertex_id]]): one triangle covering the whole target, no buffers.
define <{ <4 x float> }> @render_tri(i32 %vid) local_unnamed_addr #0 {
  %is1 = icmp eq i32 %vid, 1
  %is2 = icmp eq i32 %vid, 2
  %x = select i1 %is1, float 3.000000e+00, float -1.000000e+00
  %y = select i1 %is2, float 3.000000e+00, float -1.000000e+00
  %p0 = insertelement <4 x float> poison, float %x, i64 0
  %p1 = insertelement <4 x float> %p0, float %y, i64 1
  %p2 = insertelement <4 x float> %p1, float 5.000000e-01, i64 2
  %p3 = insertelement <4 x float> %p2, float 1.000000e+00, i64 3
  %o = insertvalue <{ <4 x float> }> undef, <4 x float> %p3, 0
  ret <{ <4 x float> }> %o
}

attributes #0 = { nounwind }

!air.vertex = !{!0}
!0 = !{ptr @render_tri, !1, !3}
!1 = !{!2}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!3 = !{!4}
!4 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
