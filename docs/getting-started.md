# Getting started

Use the binary preview to create a project without an engine checkout, or start from source if you are working on the SDK itself. These steps target native Linux x86-64; see [requirements and compatibility](SDK_DISTRIBUTION.md#requirements) before building or running.

## Install the binary preview

Download the SDK `.tar.gz` archive and its matching `.sha256` file from [v0.1.0-alpha.1](https://github.com/BlackOspreyDigital/CrescendoEngine/releases/tag/v0.1.0-alpha.1). Run this from the download directory. Keep the files together under their original names.

```bash
archive=Crescendo-SDK-v0.1.0-alpha.1-linux-x86_64.tar.gz
sha256sum -c "$archive.sha256" &&
  sdk_prefix="$(mktemp -d "$HOME/crescendo-sdk.XXXXXXXX")" &&
  tar -xzf "$archive" -C "$sdk_prefix" &&
  "$sdk_prefix/bin/SpectraLauncher"
```

Keep the extracted layout intact. If the machine can run Spectra but cannot build a generated C++ host, check the **installed SDK consumer** dependencies in the [distribution guide](SDK_DISTRIBUTION.md#requirements). The launcher and generic Spectra can also open projects without a C++ host.

## Build from source

From the checkout root, after installing the [source build dependencies](SDK_DISTRIBUTION.md#requirements):

```bash
git submodule update --init --recursive
./dev.sh
```

[`dev.sh`](../dev.sh) configures a new `build/` directory as Debug by default, builds the SDK, and stages a development install in `build/dev-sdk/<Config>` before opening SpectraLauncher. It uses the configuration of an existing cache; the launcher workflow requires Debug or Release. Use `./dev.sh --editor` to build and open generic Spectra directly. See the [distribution guide](SDK_DISTRIBUTION.md#install-from-source) to install to a separate prefix.

## Create and open a project

1. In SpectraLauncher, choose **New Project**, then pick **Blank** for a minimal project or a controller template for a public gameplay example. Choose a new project location outside the SDK installation. The wizard writes project files; it does not compile or run them.
2. Select **Debug** and choose **Build and Open** to build a generated C++ project and open its host. Use **Open Scene Only** to edit the same content in generic Spectra without its C++ session.
3. Use the [Spectra guide](spectra.md) to edit a scene, save it, and try Play. Rebuild the host after changing C++ code; saving a scene does not rebuild the executable.

See [launcher actions and launch modes](runtime.md#launch-modes) for reopening projects or running without the editor, and [CMake integration](SDK_DISTRIBUTION.md#consume-the-installed-sdk) for a host you write yourself.
