#!/bin/bash
set -e

sdk_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cmake -S "$sdk_dir" -B "$sdk_dir/build"
cmake --build "$sdk_dir/build" --parallel "$(nproc)"

exec "$sdk_dir/build/bin/Spectra" "$@"