# Third-Party License Texts and Notices

This file supplements the component-specific license files installed in this directory.
Crescendo Engine and SDK first-party code is licensed under the MIT License in
`Crescendo-LICENSE.txt`. Third-party components remain under their own licenses.

## MIT License (applies to listed components)

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software and associated documentation files (the "Software"), to deal in the Software
without restriction, including without limitation the rights to use, copy, modify,
merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice shall be included in all copies
or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Copyright notices for MIT-licensed bundled components covered by this text or by the
installed component license files:

- Vulkan Memory Allocator (`vulkan-memory-allocator`): Copyright (c) 2017-2025
  Advanced Micro Devices, Inc. All rights reserved.
- xatlas: Copyright (c) 2018-2020 Jonathan Young.
- tinygltf: Copyright (c) 2015-present Syoyo Fujita, Aurelien Chatelain and
  contributors.
- JSON for Modern C++ (nlohmann/json): Copyright (c) 2013-2026 Niels Lohmann.
- toml++ v3.4.0: MIT License; Copyright Mark Gillard and contributors.
- GLI: Happy Bunny License (Modified MIT) or MIT License; Copyright (c) 2010-2020
  G-Truc Creation. The complete license text is installed as `gli-LICENSE.md`.
- Dear ImGui / ImGuizmo: see `imgui-LICENSE.txt`.
- Jolt Physics: see `jolt-LICENSE.txt`.
- ENet: see `enet-LICENSE.txt`.
- Ozz Animation: see `ozz-animation-LICENSE.md`.
- Sol2: see `sol-LICENSE.txt`.

## Public-domain / permissive image and audio headers

- `stb_image.h` and `stb_image_write.h`: public domain / MIT dual-license options,
  Copyright Sean Barrett and contributors; see the license statements in the original
  `stb` headers.
- `miniaudio.h` v0.11.24: choice of public domain or MIT-0; Copyright David Reid
  (mackron@gmail.com), https://miniaud.io. The public-domain dedication applies where
  selected; the MIT-0 permission grant is reproduced below:

```
MIT No Attribution

Copyright David Reid

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software and associated documentation files (the "Software"), to deal in the Software
without restriction, including without limitation the rights to use, copy, modify,
merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Portable File Dialogs

Portable File Dialogs, Copyright (c) 2018-2022 Sam Hocevar <sam@hocevar.net>.
Distributed under the Do What The Fuck You Want To Public License, Version 2
(WTFPL v2):

```
DO WHAT THE FUCK YOU WANT TO PUBLIC LICENSE
Version 2, December 2004

Copyright (C) 2004 Sam Hocevar <sam@hocevar.net>

Everyone is permitted to copy and distribute verbatim or modified copies of this
license document, and changing it is allowed as long as the name is changed.

DO WHAT THE FUCK YOU WANT TO PUBLIC LICENSE
TERMS AND CONDITIONS FOR COPYING, DISTRIBUTION AND MODIFICATION

0. You just DO WHAT THE FUCK YOU WANT TO.
```

## System-discovered dependencies

The installed Crescendo SDK discovers SDL2, Vulkan, GLM, Lua 5.4, and KTX from the
consumer's system or compatible CMake package installations. Those dependencies are
not vendored or relicensed by Crescendo; consumers must comply with the license terms
of the installed system packages. No third-party component is relicensed under the
Crescendo MIT License.
