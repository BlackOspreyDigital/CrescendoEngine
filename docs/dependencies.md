# Dependencies and upstream provenance

The checkout and CMake pins define the dependency set. See the [third-party notices](../cmake/THIRD_PARTY_NOTICES.md) and [license texts](../cmake/THIRD_PARTY_LICENSES.md) for attribution and redistribution terms. An unrecorded commit below is not an assertion that a header matches an upstream tag byte-for-byte.

## Reviewed vendor updates

| Component | Upstream and revision | License | Local changes |
|---|---|---|---|
| stb_image 2.34 | [nothings/stb](https://github.com/nothings/stb/tree/1da9ade1e66195252114f5da497f244704a6c58d), `1da9ade1e66195252114f5da497f244704a6c58d`; replaces 2.30 (`013ac3beddff3dbffafd5177e7972067cd2b5083`) | MIT or public domain | Byte-identical 2.34 header. Softimage PIC is no longer supported; HDR and 16-bit PNM decoding can differ from 2.30. Unchanged stb_image_write 1.16 is separate. |
| Dear ImGui 1.92.6 WIP | [ocornut/imgui](https://github.com/ocornut/imgui), base `396b33d0d011`; backport [`906c6838ad97ebe87d61110593e28f29fdb211c2`](https://github.com/ocornut/imgui/commit/906c6838ad97ebe87d61110593e28f29fdb211c2) | MIT; embedded font terms in notices | Uses the existing 64-bit format specifier for debug texture IDs. Not a wholesale ImGui update. |
| Miniaudio 0.11.24 | [mackron/miniaudio](https://github.com/mackron/miniaudio), base `347321b27c58d42567e905c715de60ad43a6cb8e`. Backports `1df46ae9a0eed5aa9f58b179d2cc4af5d23f8bde`, `d1d4339538f22931e36e7e6dc7e7f2097e78ccea`, `3651c3fa6e3087b870e9eaf267fdf7fe1258b490`, `87206fca67b449685da294e9e3e6c4269d3c1273`. | MIT-0 or public domain | Upstream backports cover MP3 Xing/Info bounds and 64-bit frame counts and failed resource-manager load cleanup. Crescendo-only changes guard extreme configuration sizes and [release resources on failed device initialization](engineering.md#miniaudio-failed-init-cleanup-local-patch). The base version is unchanged. |
| xatlas (commit snapshot) | [jpcy/xatlas](https://github.com/jpcy/xatlas/tree/f700c7790aaa030e794b52ba7791a05c085faf0c), base `f700c7790aaa030e794b52ba7791a05c085faf0c` | MIT; bundled OpenNL is BSD-3-Clause | Local checked allocation/arithmetic, mesh registration rollback, task publication and output cleanup. Ignored geometry is preserved with image output enabled. Public header unchanged. The private glTF lightmap helper is tested directly, not invoked automatically by the importer. |

## Other bundled dependencies and source pins

| Component | Version / upstream | License |
|---|---|---|
| Jolt Physics | [jrouwe/JoltPhysics](https://github.com/jrouwe/JoltPhysics), CMake tag `v5.0.0` | MIT |
| ENet | [zpl-c/enet](https://github.com/zpl-c/enet), `0f2cd89ece8d2c626d5aaef3a748ea888de388d8` | MIT |
| GLI | [g-truc/gli](https://github.com/g-truc/gli), submodule `7efdcf87dd51cfe828b0da1068f2072542b5631a` | Happy Bunny (Modified MIT) or MIT |
| Ozz Animation | [guillaumeblanc/ozz-animation](https://github.com/guillaumeblanc/ozz-animation), `0.16.0`, submodule `6cbdc790123aa4731d82e255df187b3a8a808256` | MIT |
| ImGuizmo | [CedricGuillemet/ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo), header `1.92.5 WIP` | MIT |
| Vulkan Memory Allocator | [GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator), header `3.4.0` | MIT |
| tinygltf | [syoyo/tinygltf](https://github.com/syoyo/tinygltf), header `2.9.*` | MIT |
| JSON for Modern C++ | [nlohmann/json](https://github.com/nlohmann/json), header `3.12.0` | MIT |
| Sol2 | [ThePhD/sol2](https://github.com/ThePhD/sol2), header `3.5.0` | MIT |
| toml++ | [marzer/tomlplusplus](https://github.com/marzer/tomlplusplus), header `3.4.0` | MIT |
| TinyObjLoader | [tinyobjloader/tinyobjloader](https://github.com/tinyobjloader/tinyobjloader), vendored header | MIT |
| Portable File Dialogs | [samhocevar/portable-file-dialogs](https://github.com/samhocevar/portable-file-dialogs), vendored header | WTFPL v2 |

For rows without a commit hash, the exact upstream commit was not verified; preserve the checkout bytes and inspect local differences before upgrading. Native SDL2, Vulkan, GLM, Lua 5.4, KTX, and threads are system-discovered, not bundled version pins. The Emscripten path separately pins GLM `0.9.9.8`, Vulkan-Headers `v1.3.280`, and Lua `v5.4.6` in [CMake](../CMakeLists.txt); those pins are not evidence of Web runtime validation.

## Update procedure

1. Identify a specific upstream revision and verify the files against that revision. Record the commit, version, source, and exact local patches retained or dropped. Review upstream license or attribution changes before replacing files.
2. Preserve local behavior and SDK interfaces. Compare against the documented base; do not overwrite backend or integration changes with a bulk vendor sync. Update build pins, submodule gitlinks, or vendor files explicitly and keep unrelated project content out of the change.
3. Retain source notices and verify the installed license payload. Check public headers, package configuration, and a relocated SDK consumer when changing packaged dependencies.
4. Run the affected regressions in native Debug and Release, the full unit suite, the GPU suite for rendering or editor integration, and ASan/UBSan for parser and allocation changes. Exercise real assets and audio when relevant; record which platforms and configurations actually ran. See [Engineering and validation](engineering.md).
