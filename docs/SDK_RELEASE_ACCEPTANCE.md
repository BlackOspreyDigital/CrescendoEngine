# SDK Preview release acceptance

This historical report records the acceptance of [Crescendo SDK v0.1.0-alpha.1](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1), the first public Linux x86-64 preview. Results and limitations apply to that release artifact only. See [Engineering and validation](engineering.md) for the current coverage inventory and the [distribution guide](SDK_DISTRIBUTION.md) for installation and development.

## What changed since the audit

- **Public SDK boundary:** Canonical headers, exported CMake targets, Debug and Release static libraries, and staged runtime resources let external projects build without an engine checkout.
- **Scene and gameplay ownership:** Engine owns the active scene and project lifecycle. Games supply their own statically linked hosts. The legacy in-tree gameplay bridge and SymbolServer were retired. An editor-free standalone Player was not part of this release.
- **Resource ownership:** The VFS separates engine resources, project content, user state, and cache data. Engine and project lookups do not fall back to the working directory.
- **Launcher isolation:** SpectraLauncher is independent of CrescendoCore, Vulkan, and Jolt. It can generate and build Blank, First Person, Third Person, Top Down, RTS, and Vehicle Sandbox projects.

## Findings addressed before publication

The distribution audit found incomplete third-party notices and an install cleanup step that could affect unrelated files in staged or shared prefixes. The release includes the corrected notices, and packaging now excludes unwanted upstream install rules rather than deleting their outputs afterward.

The launcher audit found that an interrupted build could leave stale output eligible for launch, and that launcher death could release the build lock before workers exited. The launcher now invalidates launch readiness before configuring and requires a successful rebuild after interruption. On Linux, a supervisor retains the per-configuration directory lock until the build process tree exits, even after launcher death. Debug and Release remain independently buildable.

## Release evidence

| Check | Result |
| --- | --- |
| Complete CTest suite | 6/6 tests passed in each configuration, including staged install and relocated consumer tests |
| Regression assertions | 434 per configuration: 396 baseline, 12 earlier audit corrections, 26 crash-recovery assertions |
| Template builds | 24 passed: six templates × Debug and Release × original and relocated SDKs. Unchanged rebuilds did not relink. |
| Runtime | All six Debug hosts passed editor Play/Stop; all six Release game hosts started and shut down cleanly. Primary controller input was checked where applicable. Neutral Spectra also started and shut down cleanly. |
| Vulkan validation | No validation errors logged across 13 validated engine runs |
| Distribution archive | Extracted payload matched the validated SDK byte-for-byte; Debug and Release consumers built from the extracted archive in isolation. The archive downloaded from GitHub matched the published SHA-256 checksum. |

The crash tests terminated disposable launcher processes during configure and compilation. They verified that a surviving worker blocked a competing write, interrupted output could not be launched, and a retry succeeded after the build tree exited without changing unrelated project files. Relocated template builds ran with the checkout and original SDK unavailable. The SDK artifact passed targeted scans for private content markers and workstation paths.

## Limits

Arch Linux x86-64 is the validated environment. Windows is not supported by this release, and cross-distribution ABI compatibility is not guaranteed. Public APIs and ABI may change during alpha. Build ownership protection applies to launcher-managed builds, not manual CMake invocations. Runtime acceptance covered primary controller inputs, not exhaustive gameplay.
