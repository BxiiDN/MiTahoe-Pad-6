; MiTahoe test fixture, written by hand as AIR (Apple's LLVM IR for Metal) so the GPU path can be tested
; without Apple's compiler. Assembled to .air with llvm-as. SPDX-License-Identifier: GPL-2.0-or-later
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx14.0.0"

; vertex: position = pos[vid] (buffer 0, float4), uv = uvs[vid] (buffer 1, float2).
; fragment: tex.sample(smp, uv) with texture 0 and sampler 0.
define <{ <4 x float>, <2 x float> }> @textured_quad_vertex(ptr addrspace(1) noundef readonly %pos, ptr addrspace(1) noundef readonly %uvs, i32 %vid) local_unnamed_addr #0 {
  %i = zext i32 %vid to i64
  %pp = getelementptr inbounds <4 x float>, ptr addrspace(1) %pos, i64 %i
  %p = load <4 x float>, ptr addrspace(1) %pp, align 16
  %up = getelementptr inbounds <2 x float>, ptr addrspace(1) %uvs, i64 %i
  %u = load <2 x float>, ptr addrspace(1) %up, align 8
  %o0 = insertvalue <{ <4 x float>, <2 x float> }> undef, <4 x float> %p, 0
  %o1 = insertvalue <{ <4 x float>, <2 x float> }> %o0, <2 x float> %u, 1
  ret <{ <4 x float>, <2 x float> }> %o1
}

define <4 x float> @textured_quad_fragment(<2 x float> %uv, ptr addrspace(1) %tex, ptr addrspace(2) %smp) local_unnamed_addr #0 {
  %s = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %tex, ptr addrspace(2) %smp, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c = extractvalue { <4 x float>, i8 } %s, 0
  ret <4 x float> %c
}

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)

attributes #0 = { nounwind }

!air.vertex = !{!0}
!air.fragment = !{!10}
!0 = !{ptr @textured_quad_vertex, !1, !4}
!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!3 = !{!"air.vertex_output", !"generated(2uvDv2_f)", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"float2", !"air.arg_name", !"uvs"}
!7 = !{i32 2, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!10 = !{ptr @textured_quad_fragment, !11, !13}
!11 = !{!12}
!12 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!13 = !{!14, !15, !16}
!14 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!15 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"tex"}
!16 = !{i32 2, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"smp"}
