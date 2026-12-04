# Native ASTC cubemap evidence, 4 December 2026

YourWorld2's compression study exercised the native cube loader on Pixel
Tablet (Tensor G2 / Mali-G710, Vulkan) and Pippa iPad Air 5 (M1, Metal).
The engine work is local: canonical commits dffa094, 56112db and 8832d07;
the consumer's equivalent tested pin is 2aba8cc, based on its older pin.
No engine release or remote publication is implied.

GETX IDs for ASTC 5×5, 6×6, 8×8, 10×10 and 12×12 append to the existing
values. Sokol backend format maps and capability checks support these square
footprints; row and surface sizing round every mip to whole 16-byte blocks.
The standalone dummy-backend pitch oracle passes 90 format/dimension cases,
including tiny mip tails and non-power-of-two dimensions. YourWorld2's
`make test` passed 460 engine suites and 145 app suites on the tested pin.
The existing engine encoder remains medium-effort 4×4; the research cooker
uses astcenc 5.3.0 to supply the other footprints.

The complete native matrix contains 13 candidates plus the packaged baseline
on each device. Candidate face sizes range from 2048 to 16384, including
6144 and 12288; native footprints include 4×4, 6×6, 8×8 and 12×12.
Each trial checks the answering build and asset hashes, actual GPU validity,
format, dimensions, mip count and compressed bytes, then exercises real
pan, zoom, carousel and Vatican-loupe rendering. A fallback, invalid resource,
stale build or unexpected format cannot count as a successful candidate.
5×5 and 10×10 are covered by the pitch oracle and backend maps, but were not
separately rendered on these physical devices. Unsupported hardware was not
available for a physical fallback test.

Pippa reports and successfully renders 12288- and 16384-pixel faces after
runtime GPU-family detection replaces the unconditional iOS 8192 cap. The
policy uses 16384 for Apple3-or-newer and Mac2, retaining 8192 for older
families. Pixel reports 32768; the common tested upper bound is 16384.
Pippa's 16384/8×8 trial holds about 60 FPS but reaches a 2056 MiB physical
high-water mark during loading; capability does not establish a safe game
memory policy. The selected 8192/8×8 research pack uses 128 MiB of compressed
GPU payload. Ten-minute loupe trials average 60.00 FPS on Pippa and 40.38
on Pixel. These are optimized instrumented Debug frame-loop measurements,
not compositor-presented or Release performance claims.

Evidence is retained in the sibling YourWorld2 repository:

- docs/cubemap-study-2026-12.json: curated numerical results, source recipe,
  environment, format and asset identities.
- docs/multiband-imagery.md: methodology, scope and remaining production work.
- build/reports/cubemap-study/report.html and evidence/: standalone report,
  raw emitted samples and captured comparisons (local generated artifacts).

The matrix completed in durable lab jobs 2944, 2945, 2950, 2952 and 2953;
ten-minute trials completed in 2946 and 2947. The application gate passed
in 2957. This evidence supports engine targets T214 and T215. It does not
approve the study's new color fit or ship a higher-resolution production pack.

The study also found that SessionHost clamps dt to 100 ms before perfTick,
onUpdate and frame-time recording. One non-headline short Pixel sample and
one soak window reach the ceiling, censoring the actual stall duration.
Baseline and balanced-pack short samples do not hit it. Raw timing telemetry
is a separate open target T216; these results explicitly retain that residue.

## Selected-pack GLES validation

Integrating the thorough production candidate exposed a native GLES capability
bug on A23. Its Adreno610 driver advertises
`GL_KHR_texture_compression_astc_ldr`, while the GLES extension scan matched
only WebGL's `compressed_texture_astc` name. The GLCORE scan already recognized
the native name. Canonical commit 4e1b272 (consumer equivalent dc0f17f) accepts
both names in the GLES scan; it does not force support without an extension.

The standing YourWorld2 `make cubemap-native` journey failed before this fix
(task2996) and passed all eight workflow steps afterward (task3007). Actual
GLES GPU status is valid4096/ASTC8,13mips and33554688 bytes across six faces,
including rounded mip tails. No tile renderer is allocated. The ordinary
optimized Debug build passes three input/zoom/carousel/loupe repeats and
captures six views with no final error logs. Median stationary/interaction/
loupe frame-loop rates are37.90/38.85/32.96FPS. Passing the journey verifies
the resource and rendering path; it does not certify a60Hz performance budget.
The low-RAM selection is32MiB rather than the balanced tier's128MiB.
The exact count is six times the sum of `ceil(edge/8)^2 * 16` for edges4096
down to1. Small mip tails account for the256 bytes above32MiB; use the
manifest or runtime value rather than rounding it into an attestation.
Android also bundles the existing ETC2 compatibility cube for genuinely
non-ASTC devices. Its six GETX chains were checked for encoding2,4096-pixel
faces,13mips and rounded16-byte blocks. No non-ASTC physical device was
available, so that presence/format check is not a native fallback performance
claim. A23's successful path is ASTC8 after the capability fix.

Desktop integration also needed existing upstream build fix1faa556, which
includes engine dependency files. Without it, the consumer kept a November12
Metal implementation object against the new ASTC enum and aborted before
its first frame. Its equivalent consumer commit2cb07b7 rebuilds that object;
the complete YourWorld2 local gate and both live fragment-loupe paths pass
in task3003, including rejection of the vertex-displacement negative control.
