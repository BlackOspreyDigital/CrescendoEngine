# Crescendo SDK Third-Party Notices

Crescendo Engine and SDK first-party code is licensed under the MIT License in
`LICENSE` (installed as `Crescendo-LICENSE.txt`).

Crescendo includes or links the following third-party components. Their
licenses and notices are preserved and are not relicensed by Crescendo.

## Bundled components

- **Dear ImGui** - MIT License. Installed notice: `imgui-LICENSE.txt`
  (source: `deps/imgui/LICENSE.txt`).
- **ImGuizmo** - MIT License. See `THIRD_PARTY_LICENSES.md` and
  `deps/imgui/ImGuizmo.cpp`.
- **Dear ImGui embedded fonts** - ProggyClean (MIT) and ProggyVector-minimal
  (MIT, public domain, and Bitstream Vera License). See
  `THIRD_PARTY_LICENSES.md` and `deps/imgui/imgui_draw.cpp`.
- **Jolt Physics** - MIT License. Installed notice: `jolt-LICENSE.txt`
  (source: `build/_deps/joltphysics-src/LICENSE`).
- **ENet** - MIT License. Installed notice: `enet-LICENSE.txt`
  (source: `build/_deps/enet-src/LICENSE`).
- **Ozz Animation** - MIT License. Installed notice:
  `ozz-animation-LICENSE.md` (source: `deps/ozz-animation/LICENSE.md`).
- **Sol2** - MIT License. Installed notice: `sol-LICENSE.txt`
  (source: `deps/sol/LICENSE.txt`).
- **GLI** - Happy Bunny License (Modified MIT) or MIT License. Installed
  notice: `gli-LICENSE.md` (source: `deps/gli/manual.md`).
- **Vulkan Memory Allocator (`vk_mem_alloc.h`)** - MIT License. The license
  notice is retained at the top of the installed
  `include/crescendo/vendor/vk_mem_alloc.h`.
- **stb image/write** - Public-domain/MIT dual-license. License/notice retained
  in the original headers; compiled into the SDK runtime.
- **tinygltf** - MIT License. License/notice retained in the original headers;
  compiled into the SDK runtime.
- **nlohmann/json** - MIT License. License/notice retained in the original
  headers; compiled into the SDK runtime.
- **xatlas** - MIT License, including thekla_atlas and Fast-BVH components.
  See `THIRD_PARTY_LICENSES.md` and `deps/xatlas.cpp`.
- **OpenNL** (included in xatlas) - BSD 3-Clause License. See
  `THIRD_PARTY_LICENSES.md` and `deps/xatlas.cpp`.
- **TinyObjLoader** - MIT License. See `THIRD_PARTY_LICENSES.md` and
  `include/tiny_obj_loader.h`.
- **miniaudio** - Public-domain or MIT-0. License/notice retained in the
  original header; compiled into the SDK runtime.
- **toml++** - MIT License. License/notice retained in the original header;
  compiled into the SDK runtime.
- **portable-file-dialogs** - WTFPL v2. See `THIRD_PARTY_LICENSES.md` and the
  original header notice; compiled into the SDK runtime.

## Combined license texts

`THIRD_PARTY_LICENSES.md` contains additional bundled component license texts and
copyright notices alongside the separate component license files installed in
this directory.

## System-discovered native dependencies

The installed SDK discovers these dependencies through native package
configuration rather than bundling them:

- **SDL2** - zlib License.
- **Vulkan loader/headers** - Apache-2.0 and compatible Khronos licenses.
- **GLM** - MIT License.
- **Lua 5.4** - MIT License.
- **KTX-Software (`ktx`)** - Apache-2.0 License.
- **Threads/platform runtime** - system runtime libraries.

Consumers must comply with the licenses of any system packages they install.
No third-party component is relicensed under the Crescendo MIT License.
