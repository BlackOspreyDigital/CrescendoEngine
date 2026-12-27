# Native VFX rendering roadmap

Project Graphics ABI v1 keeps simulation and asset authoring outside the renderer. The texture-binding extension and explicit SPIR-V reload are implemented; the remaining changes below are separate milestones.

| Milestone | Status | Engine contract and proof required |
| --- | --- | --- |
| CPU particle runtime | Implemented | [Flux](flux.md) supplies fixed-step CPU playback, shared immutable definitions, bounded storage, and caller-owned render snapshots in the native SDK. |
| Storage buffers and textures | Textures implemented; storage buffers planned | Set 0 combined `sampler2D` bindings 0–3, per-material descriptor sets, white fallback, material texture bank reuse and deferred descriptor replacement are implemented and tested. Storage buffers still need a versioned reflected resource layout, access declarations and quota policy. |
| Compute dispatch | Planned | Schedule registered passes on the renderer's queue with declared resource reads/writes, barriers and completion semantics. Validate compute-to-vertex/fragment/indirect dependencies including swapchain recreation and project teardown. Do not expose raw queue submit to sessions. |
| GPU particles | Planned; CPU baseline remains | Start with fixed-capacity emitter buffers and deterministic test fixtures. Batch dispatch and rendering, account for overflow and indirect counts, and compare visually against the CPU baseline before switching by default. |
| Instanced billboards | Native procedural and textured additive paths | [Billboards](billboards.md) submit bounded per-frame instance data in one draw per used material. UV rectangles support project-controlled atlas animation. Sorted alpha and custom billboard shaders remain planned. |
| Ribbons and trails | Planned | Allocate bounded per-frame stream buffers; define strip joins, lifetime, update frequency and depth order without forcing mesh re-upload or device idle per frame. |
| Shader hot reload | Explicit reload implemented; automatic watching/compilation planned | Re-read compiled SPIR-V, validate modules and descriptors, build replacement MSAA pipelines, preserve the last working pipelines on error, and retire old pipelines after frame fences. Optional file watching and editor-driven compile remain development-only work. |
| Serializable VFX assets | Versioned authoring format implemented | [`.vfx` assets](vfx-assets.md) provide validated JSON authoring data, immutable compiled runtime definitions, exposed controls, atlas configuration, transactional reload and a generic SDK consumer. Undo/redo and the visual workspace remain planned. |
| Spectra effect graph | Planned | Build graph authoring on top of versioned VFX assets, with compile diagnostics, live parameter preview, and renderer-owned scheduling. Add actual GPU timestamp and draw counters before treating preview metrics as performance evidence. |
