#!/bin/bash
set -e

editor=false
case "${1-}" in
    --editor)
        editor=true
        shift
        ;;
    --help|-h)
        printf '%s\n' \
            'Usage: ./dev.sh [launcher arguments...]' \
            '       ./dev.sh --editor [editor arguments...]' \
            '       ./dev.sh --help' \
            '' \
            'Default: build, install the development SDK (Debug or Release), and launch SpectraLauncher.' \
            '  --editor  Build and run Spectra directly, e.g. --editor -project "/path/to/project".' \
            '  --help    Show this help without building.' \
            'Other arguments are forwarded to the selected application.'
        exit 0
        ;;
esac

sdk_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
build_dir="$sdk_dir/build"

# Default new builds to an installable configuration; leave existing caches alone.
CMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE-Debug}" cmake -S "$sdk_dir" -B "$build_dir"
if "$editor"; then
    cmake --build "$build_dir" --parallel "$(nproc)"
    exec "$build_dir/bin/Spectra" "$@"
fi

config="$(sed -n 's/^CMAKE_BUILD_TYPE:[^=]*=//p' "$build_dir/CMakeCache.txt")"
case "$config" in
    Debug|Release) ;;
    *)
        printf 'Launcher SDK needs a Debug or Release build. Configure %s with -DCMAKE_BUILD_TYPE=Debug or use --editor.\n' "$build_dir" >&2
        exit 1
        ;;
esac

cmake --build "$build_dir" --parallel "$(nproc)"
# Separate configurations so discovery cannot pick up libraries from an older build of the other configuration.
dev_sdk="$build_dir/dev-sdk/$config"
DESTDIR= cmake --install "$build_dir" --prefix "$dev_sdk" --config "$config"

exec "$build_dir/bin/SpectraLauncher" --sdk-prefix "$dev_sdk" "$@"