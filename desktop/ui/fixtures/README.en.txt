English · Русский: README.txt

The archived panel and the current settings window use these GLSL framebuffer
readbacks of a fixed scene at 100% intensity, rendered with Mac CGL.
Run sh desktop/scripts/export-samples.sh from the repository root to export
the original and all five presets in three shapes as lossless WebP files in
desktop/tray-assets/samples. Only the export step requires cwebp.

Reproduce the source images with:
LUMATAPE_SHADER_OUTPUT=artifacts/macos-ux-validation/regression sh scripts/validate-shaders-macos.sh

polish-<preset>-<shape>.png maps to <preset>-<shape>.png here; original.png comes
from vhs-tape-native-original.png. CRT Classic and Soft TV were refreshed for
scale-aware Full rendering. Subtle CRT and both VHS presets/shapes remain
byte-identical to the earlier fixtures. Local provenance and A/B comparisons:
artifacts/macos-ux-validation/summary.json and demo-fixture-updates.json. No preset
control values changed. These local artifacts are not part of the public package.
