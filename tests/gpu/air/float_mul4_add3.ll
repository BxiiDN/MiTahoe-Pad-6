; MiTahoe test fixture, written by hand as AIR (Apple's LLVM IR for Metal) so the GPU path can be tested
; without Apple's compiler. Assembled to .air with llvm-as. SPDX-License-Identifier: GPL-2.0-or-later
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx14.0.0"

; kernel void float_mul4_add3(device float *buf [[buffer(0)]], uint gid [[thread_position_in_grid]])
; { if (gid < 8) buf[gid] = buf[gid] * 4 + 3; }
define void @float_mul4_add3(ptr addrspace(1) noundef %buf, i32 %gid) local_unnamed_addr #0 {
entry:
  %in = icmp ult i32 %gid, 8
  br i1 %in, label %body, label %done
body:
  %i = zext i32 %gid to i64
  %p = getelementptr inbounds float, ptr addrspace(1) %buf, i64 %i
  %v = load float, ptr addrspace(1) %p, align 4
  %m = fmul float %v, 4.000000e+00
  %a = fadd float %m, 3.000000e+00
  store float %a, ptr addrspace(1) %p, align 4
  br label %done
done:
  ret void
}

attributes #0 = { nounwind }

!air.kernel = !{!0}
!0 = !{ptr @float_mul4_add3, !1, !2}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"buf"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
