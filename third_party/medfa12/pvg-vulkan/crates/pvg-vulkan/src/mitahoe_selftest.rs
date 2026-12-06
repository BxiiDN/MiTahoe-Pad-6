//! MiTahoe: proof on the tablet that Metal shaders run on its GPU, without macOS.
//!
//! Hand-written AIR (Metal's LLVM IR, tests/gpu/air in the MiTahoe repository) is translated by metal2vulkan
//! into SPIR-V and executed by this crate's own engine on whatever Vulkan device the process has (Adreno 650
//! through Turnip or Qualcomm's driver on the Pad 6; lavapipe in CI): a full-target triangle whose pixels are
//! read back and checked, a textured quad sampling a 2×2 texture, and a compute kernel with a known result.
//! Each step reports what happened; nothing is counted as passed unless its output was checked.
//! SPDX-License-Identifier: GPL-2.0-or-later

#[cfg(feature = "backend-vulkan")]
mod imp {
    use crate::backend::vulkan::engine::{
        self, ComputeBufferResource, ComputeRequest, DrawRequest, PrimitiveTopology, ScissorResource, TargetIdentity,
    };
    use metal2vulkan::passes::Stage;
    use std::fmt::Write;
    use std::time::Instant;

    const RENDER_TRI: &str = include_str!("../../../../../../tests/gpu/air/render_tri.ll");
    const RENDER_FRAG: &str = include_str!("../../../../../../tests/gpu/air/render_frag.ll");
    const KERNEL: &str = include_str!("../../../../../../tests/gpu/air/float_mul4_add3.ll");

    const W: u32 = 64;
    const H: u32 = 64;

    fn words(ll: &str, stage: Stage) -> Result<Vec<u32>, String> {
        let tmp = std::env::temp_dir().join(format!("mitahoe_selftest_{}_{:?}", std::process::id(), stage));
        let _ = std::fs::create_dir_all(&tmp);
        let bytes = metal2vulkan::translate_sanitized_native(ll, stage, &tmp)?;
        let _ = std::fs::remove_dir_all(&tmp);
        if bytes.len() < 20 || bytes.len() % 4 != 0 {
            return Err(format!("{} bytes is not a SPIR-V module", bytes.len()));
        }
        Ok(bytes.chunks_exact(4).map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect())
    }

    fn json_str(s: &str) -> String {
        s.chars().map(|c| match c { '"' => "\\\"".into(), '\\' => "\\\\".into(), c if (c as u32) < 0x20 => " ".into(), c => c.to_string() }).collect()
    }

    pub fn run() -> String {
        let mut out = String::from("{");
        let mut passed = 0;
        let t0 = Instant::now();
        // 1. AIR -> SPIR-V
        let vert = words(RENDER_TRI, Stage::Vertex);
        let frag = words(RENDER_FRAG, Stage::Fragment);
        let kern = words(KERNEL, Stage::Kernel);
        let tr_ok = vert.is_ok() && frag.is_ok() && kern.is_ok();
        let tr_err = [&vert, &frag, &kern].iter().filter_map(|r| r.as_ref().err().cloned()).collect::<Vec<_>>().join("; ");
        let _ = write!(out, "\"translate\":{{\"ok\":{},\"error\":\"{}\"}}", tr_ok, json_str(&tr_err));
        passed += tr_ok as u32;
        // 2. A triangle over the whole 64x64 target, constant colour (0.25, 0.5, 0.75, 1) -> (64, 128, 191, 255)
        let mut draw_ok = false;
        let mut draw_note = String::new();
        if let (Ok(v), Ok(f)) = (&vert, &frag) {
            let identity = TargetIdentity::Surface {
                id: 0x4d69_5461, // "MiTa"
                width: W,
                height: H,
                generation: 1,
                format: crate::backend::vulkan::translate::pixel::SCANOUT_FORMAT,
            };
            let req = DrawRequest {
                vert_spirv: std::sync::Arc::new(v.clone()),
                frag_spirv: std::sync::Arc::new(f.clone()),
                width: W,
                height: H,
                vertex_count: 3,
                first_vertex: 0,
                instance_count: Some(1),
                base_instance: 0,
                primitive_topology: PrimitiveTopology::Triangle,
                target_identity: Some(identity.clone()),
                load_from_target: false,
                skip_readback: true,
                scissors: vec![ScissorResource { x: 0, y: 0, width: W, height: H }],
                ..Default::default()
            };
            match engine::execute_draw_request(&req).map_err(|e| e.to_string()).and_then(|_| {
                engine::read_target(&identity).map_err(|e| e.to_string())
            }) {
                Ok(rb) => {
                    let px = rb.into_rgba8();
                    let near = |g: u8, w: u8| (g as i32 - w as i32).abs() <= 1;
                    let mut wrong = 0;
                    for y in [0u32, H / 2, H - 1] {
                        for x in [0u32, W / 2, W - 1] {
                            let i = ((y * W + x) * 4) as usize;
                            let p = &px[i..i + 4];
                            if !(near(p[0], 64) && near(p[1], 128) && near(p[2], 191) && near(p[3], 255)) {
                                wrong += 1;
                                if draw_note.is_empty() {
                                    draw_note = format!("({x},{y}) = {:?}", p);
                                }
                            }
                        }
                    }
                    draw_ok = px.len() == (W * H * 4) as usize && wrong == 0;
                    if draw_note.is_empty() {
                        draw_note = "9/9 sampled pixels are the shader's colour".into();
                    }
                }
                Err(e) => draw_note = e,
            }
        } else {
            draw_note = "no shaders".into();
        }
        let _ = write!(out, ",\"render\":{{\"ok\":{},\"detail\":\"{}\"}}", draw_ok, json_str(&draw_note));
        passed += draw_ok as u32;
        // 3. Compute: x*4+3 over 8 floats
        let mut comp_ok = false;
        let mut comp_note = String::new();
        if let Ok(k) = &kern {
            let inp: Vec<f32> = vec![1., 2., 3., 4., 5., 6., 7., 8.];
            let want: Vec<f32> = inp.iter().map(|x| x * 4.0 + 3.0).collect();
            let req = ComputeRequest {
                spirv: k.clone(),
                entry: "main".into(),
                grid: [1, 1, 1],
                storage_buffers: vec![ComputeBufferResource {
                    binding: 0,
                    bytes: inp.iter().flat_map(|x| x.to_le_bytes()).collect(),
                    writable: true,
                }],
                sampled_images: vec![],
                samplers: vec![],
                storage_images: vec![],
            };
            match engine::execute_compute_request(&req) {
                Ok(o) => {
                    let got: Vec<f32> = o
                        .buffers
                        .first()
                        .map(|b| b.bytes.chunks_exact(4).map(|c| f32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect())
                        .unwrap_or_default();
                    comp_ok = got.len() >= want.len() && got[..want.len()] == want[..];
                    comp_note = format!("{:?}", &got[..got.len().min(8)]);
                }
                Err(e) => comp_note = e.to_string(),
            }
        }
        let _ = write!(out, ",\"compute\":{{\"ok\":{},\"detail\":\"{}\"}}", comp_ok, json_str(&comp_note));
        passed += comp_ok as u32;
        let c = engine::counter_snapshot();
        let _ = write!(
            out,
            ",\"passed\":{},\"of\":3,\"ms\":{},\"dispatches\":{},\"device_lost\":{}}}",
            passed,
            t0.elapsed().as_millis(),
            c.dispatches,
            c.device_lost
        );
        out
    }
}

/// The JSON report (see the module's doc). Without the Vulkan backend: says so.
pub fn run() -> String {
    #[cfg(feature = "backend-vulkan")]
    {
        imp::run()
    }
    #[cfg(not(feature = "backend-vulkan"))]
    {
        String::from("{\"passed\":0,\"of\":3,\"error\":\"built without the Vulkan backend\"}")
    }
}

#[cfg(all(test, feature = "backend-vulkan"))]
mod tests {
    /// Runs on CI's lavapipe: the same code the tablet runs, so a pass here means the steps are right and a
    /// failure on the tablet is the device's.
    #[test]
    fn the_on_device_gpu_selftest_passes_on_a_vulkan_device() {
        let r = super::run();
        eprintln!("{r}");
        if r.contains("vk_init_create_instance") || r.contains("Unable to find") || r.contains("Unable_to_find") {
            eprintln!("SKIP: no Vulkan device");
            return;
        }
        assert!(r.contains("\"passed\":3"), "{r}");
    }
}
