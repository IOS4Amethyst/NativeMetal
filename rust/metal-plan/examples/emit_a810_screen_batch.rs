// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Emits screen-sized passes like a compositor's (1220x2712 BGRA8, linear, 5120-byte rows): five blended layers over a
//! `fetch` as second argument: the same in RGBA16F, and every draw reads back the picture it draws into.
//! loaded and over a cleared picture, a single-draw pass and one of two draws (tiles only with NM_A810_GMEM_BY_AREA=1). For checking Adreno 810 tiled drawing on the host.

use std::env;
use std::fs;

use metal_plan::{
    CacheOwnershipTracker, CommandPlan, DepthStencilState, MemoryLimits, RenderPassAttachment,
    RenderPassDescriptor, RenderPipelineState, ResourceRegistry, ScissorRect, VertexAttributeSpec,
    VertexBufferBindingSpec, ViewportRect,
};
use native_metal_schema::{
    batch_flags, visibility_flags, BackendKind, BlendFactor, BlendOp, CoherencyMode,     CullMode, ImageLayout, LoadAction, NmGpuAddress, NmResourceDescriptor, NmResourceToken,
    NmVisibilityContract, PixelFormat, PrimitiveType, RenderMode, ResourceKind, StoreAction,
    VertexFormat, ADRENO740_VA_START,
};

fn main() {
    let out_path = env::args()
        .nth(1)
        .expect("usage: emit_a810_screen_batch <out.batch>");
    let fetch = env::args().nth(2).as_deref() == Some("fetch");
    let as_gen = 7u64;
    let mut reg = ResourceRegistry::new(as_gen, MemoryLimits::default());
    let mut cache = CacheOwnershipTracker::default();

    let mk_buf = |id: u64, va: u64, sz: u64, kind: ResourceKind, gmem_ok: bool| NmResourceDescriptor {
        token: NmResourceToken {
            id,
            generation: 1,
            kind: kind as u16,
            flags: 0,
        },
        gpu_addr: NmGpuAddress {
            va,
            address_space_generation: as_gen,
            size_bytes: sz,
            align_bytes: 4096,
            flags: 0,
        },
        visibility: NmVisibilityContract {
            coherency_mode: CoherencyMode::OwnedCoherent as u32,
            cpu_access_mask: 3,
            gpu_access_mask: 3,
            capability_flags: if gmem_ok {
                visibility_flags::GMEM_APPROVED_BY_BACKEND
            } else {
                0
            },
        },
        layout: ImageLayout::Linear as u16,
        pixel_format: PixelFormat::None as u16,
        width: sz as u32,
        height: 1,
        stride_bytes: sz as u32,
    };

    let color = reg
        .register_resource(
            NmResourceDescriptor {
                pixel_format: if fetch { PixelFormat::Rgba16Float } else { PixelFormat::Bgra8Unorm } as u16,
                width: 1220,
                height: 2712,
                stride_bytes: if fetch { 10240 } else { 5120 },
                ..mk_buf(1, ADRENO740_VA_START + 0x0300_0000, if fetch { 10240 } else { 5120 } * 2712, ResourceKind::Texture2D, true)
            },
            None,
            None,
        )
        .unwrap();
    let vs = reg
        .register_resource(mk_buf(3, ADRENO740_VA_START + 0x0580_0000, 4096, ResourceKind::ShaderBinary, false), None, None)
        .unwrap();
    let fs = reg
        .register_resource(mk_buf(4, ADRENO740_VA_START + 0x0580_4000, 4096, ResourceKind::ShaderBinary, false), None, None)
        .unwrap();
    let vb = reg
        .register_resource(mk_buf(5, ADRENO740_VA_START + 0x0590_0000, 4096, ResourceKind::Buffer, false), None, None)
        .unwrap();

    let mut plan = CommandPlan::new(
        302,
        BackendKind::XnuAdreno,
        0,
        batch_flags::RELEASE_NO_SAMPLING | batch_flags::ALLOW_GMEM_BINNING,
    );
    plan.set_chip_id(native_metal_schema::ADRENO810_CHIP_ID);

    let pso = RenderPipelineState {
        vs_shader: vs,
        vs_offset: 0,
        vs_constlen_vec4s: 4,
        vs_instrlen: 6,
        vs_full_regs: 4,
        vs_half_regs: 2,
        vs_branchstack: 1,
        vs_flags: 0,
        fs_shader: fs,
        fs_offset: 0,
        fs_constlen_vec4s: 2,
        fs_instrlen: 6,
        fs_full_regs: 4,
        fs_half_regs: 2,
        fs_branchstack: 1,
        fs_flags: if fetch { 1 << 8 } else { 0 },
        vpc_stride: 8,
        pos_loc: 0,
        psize_loc: 255,
        num_nonpos_var: 4,
        vs_out_count: 2,
        vfd_vertex_regid: 0,
        vfd_instance_regid: 0xFC,
        ps_ij_persp_pixel_regid: 0,
        vs_out_reg: [0x0000_0F00, 0, 0, 0],
        vs_vpc_dst: [0x0000_0004, 0, 0, 0],
        cull_mode: CullMode::None,
        front_facing_cw: false,
        sample_count: 1,
        color_write_mask: 0xF,
        blend_enable: true,
        src_rgb_factor: BlendFactor::One,
        dst_rgb_factor: BlendFactor::OneMinusSrcAlpha,
        rgb_blend_op: BlendOp::Add,
        src_alpha_factor: BlendFactor::One,
        dst_alpha_factor: BlendFactor::OneMinusSrcAlpha,
        alpha_blend_op: BlendOp::Add,
        mrt0_format: if fetch { PixelFormat::Rgba16Float } else { PixelFormat::Bgra8Unorm } as u16,
        ps_output_regid: 0,
        ps_sysval_regs: 0,
    };

    // The last three say what their draws touch and surely fill: part of the screen, all but the first tile, everything. Their
    // heights differ, so that they are not joined.
    let area = |x0: u64, y0: u64, x1: u64, y1: u64| x0 | y0 << 16 | x1 << 32 | y1 << 48;
    for (load, draws, height, areas) in [
        (LoadAction::Load, 5, 2712u32, None),
        (LoadAction::Clear, 5, 2712, None),
        (LoadAction::Load, 1, 2712, None),
        (LoadAction::Load, 2, 2712, None),
        (LoadAction::Load, 5, 2700, Some((area(0, 0, 1220, 500), 0))),
        (LoadAction::Load, 5, 2712, Some((area(0, 0, 1220, 2712), area(1, 0, 1220, 2712)))),
        (LoadAction::Load, 5, 2700, Some((area(0, 0, 1220, 2700), area(0, 0, 1220, 2700)))),
    ] {
        plan.begin_render_pass_with_desc(
            RenderPassDescriptor {
                color_attachments: vec![RenderPassAttachment {
                    texture: color,
                    resolve_texture: None,
                    load_action: load,
                    store_action: StoreAction::Store,
                    clear_value: [0, 0, 0, 0x3F80_0000],
                }],
                depth_stencil_attachment: None,
                render_width: 1220,
                render_height: height,
                sample_count: 1,
                render_mode: RenderMode::Gmem,
                stencil_clear_value: 0,
                stencil_flags: 0,
            },
            true,
        )
        .unwrap();
        if let Some((touched, filled)) = areas {
            plan.set_pass_areas(touched, filled);
        }
        plan.bind_render_pipeline(pso.clone()).unwrap();
        plan.set_viewport_and_scissor(
            ViewportRect { origin_x: 0.0, origin_y: 0.0, width: 1220.0, height: height as f32, znear: 0.0, zfar: 1.0 },
            ScissorRect { x: 0, y: 0, width: 1220, height },
            0,
        )
        .unwrap();
        plan.set_vertex_buffers(
            vec![VertexBufferBindingSpec { buffer: vb, offset: 0, stride: 16, per_instance: false }],
            vec![VertexAttributeSpec { buffer_index: 0, offset: 0, format: VertexFormat::Float4, dst_regid: 0 }],
        )
        .unwrap();
        plan.set_depth_stencil_state(DepthStencilState::default()).unwrap();
        for _ in 0..draws {
            if fetch {
                plan.explicit_barrier_ex(true, false, true);
            }
            plan.draw_primitives(PrimitiveType::TriangleList, 0, 6, 1, 0).unwrap();
        }
        plan.end_render_pass().unwrap();
    }

    let frozen = plan.freeze_to_batch(&reg, &mut cache, as_gen).unwrap();
    fs::write(&out_path, &frozen.batch_bytes).unwrap();
    println!(
        "PASS: metal-plan serialized Layer 2 GMEM 3D CommandBatch ({} bytes) -> {}",
        frozen.batch_bytes.len(),
        out_path
    );
}
