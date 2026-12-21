# Contributing to Crescendo documentation

Update documentation in the same change as the public behavior it describes. [The documentation index](index.md) is the entry point; the repository [engineering guidance](../AGENTS.md) governs code changes.

## Update the page that owns the behavior

| Change | Update |
| --- | --- |
| First-run flow or supported platform | [Getting started](getting-started.md) and the [SDK requirements](SDK_DISTRIBUTION.md#requirements), each for its part of the workflow. |
| Public headers, build exports, staging, or install layout | [SDK distribution](SDK_DISTRIBUTION.md); mention ownership changes in [Engine architecture](architecture.md). |
| Scene authority, service lifetimes, or subsystem responsibilities | [Engine architecture](architecture.md). |
| Manifest, launch mode, session policy, or VFS namespace | [Runtime and project integration](runtime.md). |
| GPU pass, shading contract, backend limit, or synchronization | [Rendering](rendering.md). |
| Editor controls, authoring or persistence workflows | [Spectra editor](spectra.md). |
| Import rules, texture cooking, tag format, or package behavior | [Asset pipeline](assets.md). |
| Test registration, status, or validation evidence | [Engineering and validation](engineering.md). Record release-specific evidence separately so it does not become a rolling claim. |

Put the procedure in one canonical location. Link to it from other pages rather than copying commands. Keep the [README](../README.md) at overview and quick-start level. Preserve historical records as snapshots; fix omissions or publication risks without turning them into live manuals.

## Write portable, reproducible pages

- Use standard Markdown, one top-level heading, descriptive section headings, fenced examples with language labels, and relative links to repository pages and source files. Cite the relevant header, implementation, build rule, shader, or test. Avoid line-number anchors that will churn as code changes.
- Use Mermaid for architecture, flow, or dependencies where it clarifies relationships. Keep the surrounding prose understandable on renderers that display Mermaid as code.
- State where to run a command, required tools and platform, configuration, and expected artifact or behavior. Use public templates, temporary directories, or generic paths and variables. Do not assume a particular workstation, checkout location, package manager, or docs host.
- Trace the behavior to code that is actually called or built. A declaration, shader file, setting, linked dependency, or roadmap note does not by itself establish a feature. Qualify results by revision, configuration, OS, and test scope. Use the four [capability classifications](engineering.md#capability-inventory); distinguish recorded results from new runs and skips.

## Before publishing

1. Check relative links, section anchors, and repository references. Render any diagrams that changed and verify shell examples against current tools and CMake rules.
2. Cross-check changed claims against implementation and the relevant tests. Record what ran, what was only inspected, and what remains unverified. Never infer a pass from a test registration.
3. Review the full documentation diff, including new files, for private project names, paths, assets, screenshots, scenes, command output, and proprietary gameplay. Use only public SDK examples and synthetic fixtures. Leave first-party [MIT terms](../LICENSE) and separate [third-party licensing and notices](../cmake/THIRD_PARTY_NOTICES.md) intact.

## Future documentation website

Keep these Markdown files as the source of truth. When adding a site, first map the navigation from [the index](index.md), add a Mermaid renderer with a readable fallback, and check links to repository files outside `docs/`. Publish tagged SDK docs separately from current development docs; make the selected version visible, especially for build and platform guidance. Add link and anchor checks before deployment. Keep the installed `SDK_DISTRIBUTION.md` entry point usable from a release archive; site navigation is not a prerequisite for using the SDK.
