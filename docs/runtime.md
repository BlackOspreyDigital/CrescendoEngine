# Runtime and project integration

Projects own their manifests, scenes, assets, and optional C++ gameplay host. The SDK owns the runtime loop and active scene. Start with [Getting started](getting-started.md) for the launcher workflow or the [distribution guide](SDK_DISTRIBUTION.md#consume-the-installed-sdk) for the CMake contract.

## Project manifest and root

Keep `project.crescendo` at the project root. This minimal TOML manifest points to an authored scene:

```toml
[Project]
name = "My Game"
startup_scene = "scenes/main.json"
```

Use a relative scene path contained in the project for portability across launchers and hosts. The launcher can list a project with no startup scene, but **Launch Game** requires one. The root passed to `-project` is authoritative at startup. When opening a scene in the editor without an explicit root, the engine keeps the current root if the scene is inside it; otherwise it searches upward for `project.crescendo` and falls back to the scene's directory if none is found. The [Spectra guide](spectra.md) covers authoring and project rendering settings.

Sources: [launcher manifest inspection](../src/launcher/ProjectManifest.cpp), [runtime config](../src/IO/ConfigManager.cpp), [engine project transitions](../src/core/Engine.cpp), [root discovery](../src/IO/VirtualFileSystem.cpp).

## Launch modes

In SpectraLauncher:

| Action | Process launched or built |
| --- | --- |
| **Open Project** | For a project with `CMakeLists.txt`, opens its already-built host for the selected configuration. For a scene-only project, opens generic Spectra. |
| **Build and Open** | Configures and builds the selected project host, then opens it if the build succeeds. |
| **Open Scene Only** | Opens generic Spectra without a project C++ session, even if one has been built. |
| **Launch Game** | Runs the built project host in game mode using the manifest's startup scene. This is still a Spectra host. |

The launcher runs CMake asynchronously in separate project-owned `build/Debug` and `build/Release` directories and resolves the executable from generated launch metadata. It captures output and supports cancellation. A failed or interrupted launcher-managed build must be rebuilt before launch. On Linux, a surviving build tree retains its per-configuration lock after launcher death; manual CMake invocations are not protected by that lock. Opening a scene in generic Spectra never swaps executables or dynamically loads a C++ session.

To launch generic Spectra directly from a native source build, run without arguments for the neutral editor, or use one of the following from the checkout root with a project at `./my-game`:

```bash
project_dir="$PWD/my-game"
./build/bin/Spectra -project "$project_dir"
./build/bin/Spectra -project "$project_dir" -game "$project_dir/scenes/main.json"
```

Use an explicit project root for scenes in nested folders. For a project with a C++ session, pass the same flags to its built `RunSpectra` host instead. **File → Close Project** returns Spectra to a neutral scene.

### Standalone scene player

The current native source build and source install include `CrescendoPlayer`; the v0.1.0-alpha.1 binary archive does not. The player runs a loose project scene without Spectra's editor or HUD and does not load project-owned C++ sessions. Use a Spectra-based game host if your game needs a `ProjectSession`.

```bash
project_dir="$PWD/my-game"
./build/bin/CrescendoPlayer -project "$project_dir"
./build/bin/CrescendoPlayer -project "$project_dir" -game scenes/alternate.json
```

`-project` is required. The player uses `startup_scene` unless you supply `-game`, which accepts a project-relative path, a `project://` scene reference, or a filesystem path inside the project root. Press Escape or close the window to quit. The player does not provide archive-only startup or automatic PAK mounting; see [Asset pipeline](assets.md) for the current packaging contract.

Sources: [Spectra entry point](../src/main.cpp), [launcher actions](../src/launcher/LauncherApp.cpp), [build orchestration](../src/launcher/BuildOrchestrator.cpp), [native Player target](../CMakeLists.txt).

## External C++ gameplay sessions

Implement the public [`ProjectSession`](../include/crescendo/ProjectSession.hpp) interface in your own project and register a `ProjectSessionFactory` with [`RunSpectra`](../include/crescendo/SpectraHost.hpp). For example, this `main.cpp` uses a project-defined `GameSession`:

```cpp
#include <crescendo/SpectraHost.hpp>
#include "GameSession.hpp"

#include <memory>

namespace {
std::unique_ptr<Crescendo::ProjectSession> CreateSession(const Crescendo::Scene&) {
    return std::make_unique<GameSession>();
}
}

int main(int argc, char* argv[]) {
    Crescendo::SpectraHostOptions options;
    options.windowTitle = "My Game";
    return RunSpectra(argc, argv, &CreateSession, options);
}
```

A factory can return `nullptr` for scenes it does not handle. Implement `PolicyFor`, `Initialize`, `Update`, and `Shutdown`; input and native UI hooks are optional. `ProjectSessionContext` borrows the active scene, camera, renderer, physics, audio, and [Flux CPU VFX runtime](flux.md). Do not retain references to entities or resources after project teardown. See the [public Blank template](../templates/blank/) for a complete host example.

The engine invokes the factory after successfully opening a scene. It calls `PolicyFor` and `Initialize` on entry to Play, then calls `HandleInput` and `Update` while playing. The default simulation path runs physics, networking, and audio support and restores saved transforms on Stop; this is not a general snapshot of project state. A session using `ownsSimulation` takes responsibility for scene restoration and the simulation services it needs. Engine shuts down a successfully initialized active session on Stop or before replacing its scene or tearing down services. Failed initialization must leave no live session resources.

## Project replacement and resource ownership

Before replacing a project, Engine checks the scene path and project root, then preflights the scene and its project references. A preflight failure leaves the current project in place. After preflight succeeds, Engine stops the active session and scene audio (ambient, spatial emitters, vehicle loop and tire scrub), invalidates editor state, waits for outstanding GPU work, clears entities while their backing services are alive, releases project renderer resources, and unmounts the old archive. Only then does it enter the new resource context and deserialize the scene. If restore fails after teardown, it returns to the neutral editor scene rather than restoring the old project. See [Engine architecture](architecture.md) for service ownership and [Engineering and validation](engineering.md) for lifecycle coverage.

## Resource namespaces

| Namespace | Root and use |
| --- | --- |
| `engine://` | SDK-owned runtime files. By default this is the executable directory, with staged `shaders/` and `conf/`. An absolute `CRESCENDO_ENGINE_ROOT` overrides it. Treat it as read-only project policy, not a VFS write-permission boundary. |
| `project://` | The active project root, for scenes, assets, tags, and project configuration. No project lookup falls back to the process working directory. |
| `user://` | Local persistent settings under `$XDG_CONFIG_HOME/crescendo`, defaulting to `~/.config/crescendo` on Linux. |
| `cache://` | Disposable generated files under `$XDG_CACHE_HOME/crescendo`, defaulting to `~/.cache/crescendo` on Linux. |
| `package://` | Read-only byte access to entries in an explicitly mounted PAK. A missing entry does not fall back to a loose file. |

Bare relative asset paths are legacy project references, not working-directory lookups. Persist project assets as `project://` references where supported; do not serialize machine-local paths. External-file operations and CLI filesystem paths are separate from resource lookup. See the public [VFS interface](../include/crescendo/VirtualFileSystem.hpp), its [resolver](../src/IO/VirtualFileSystem.cpp), and [PAK handling](assets.md).
