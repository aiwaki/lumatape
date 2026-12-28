#!/bin/sh
# Developer-only export. The source PNGs are full-resolution GLSL framebuffer
# readbacks, documented in desktop/ui/fixtures. Release builds use the checked-in
# WebP files and need neither the macOS shader harness nor a WebP encoder.
set -eu
cd "$(dirname "$0")/.."
mkdir -p tray-assets/samples
export_image() {
    cwebp -quiet -lossless -z 6 "ui/fixtures/$1.png" -o "tray-assets/samples/$1.webp"
}
export_image original
for preset in subtle crt-classic soft-tv vhs-light vhs-tape; do
    for shape in flat rounded convex; do
        export_image "$preset-$shape"
    done
done
