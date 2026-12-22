# CPU shader tests

`DiligentFXShaderTest` calls production shader functions from GoogleTest without
creating a graphics device. It requires CMake 3.21 or newer, `slangc` and the
matching Slang C++ headers. CMake looks in the Vulkan SDK and on `PATH`.

Run these commands from the root of a DiligentEngine checkout on Linux.

```sh
cmake -S . -B build -DDILIGENT_BUILD_FX_TESTS=ON -DDILIGENT_BUILD_FX_SHADER_TESTS=ON
cmake --build build --target DiligentFXShaderTest
build/DiligentFX/Tests/DiligentFXShaderTest/DiligentFXShaderTest
```

For a multi-configuration generator, pass `--config Debug` to the build and
look for the executable in the `Debug` subdirectory.

To add coverage, include the production shader headers in a small `.slang` file
and expose the functions to test with `export __extern_cpp`. Register each set
of compile-time defines with `add_cpu_shader` in `DiligentFXShaderTest/CMakeLists.txt`.
Include `ShaderTest.hpp` in the C++ test, then include each generated `.inc` in
its own namespace. Pass material and lighting values directly from the test.

The PBR tests use constant textures to control BRDF lookup values and environment
radiance. The lighting tests also run the production BRDF precomputation and
compare it with direct lighting integrated over the hemisphere. The transmission
tests use a texture that returns the requested UV coordinates and mip level in RGB.
Keep checks for texture filtering, derivatives and backend-specific shader
compilation in the GPU suites.

# Radient render tests

Run `RadientRenderTest` with the glTF Sample Assets checkout and the `radient`
branch of DiligentTestData. To capture a fresh set of images for Vulkan, run

```sh
RadientRenderTest --mode=vk --models=glTF-Sample-Assets --assets=DiligentTestData --golden_image_mode=update
```

The native and [browser](../Radient/bindings/javascript/README.md) runners
support the same three values for `--golden_image_mode`.

| Mode | Compare existing images | Write golden images | Missing or mismatched reference |
| --- | --- | --- | --- |
| `compare` (default) | Yes | No | Fail |
| `update` | No | Yes | Ignore |
| `compare_update` | Yes | Yes | Fail and replace |

In `update` mode, `--width` and `--height` set the capture size (default 512 x 512).
The runner writes only the selected images. A CI job collecting fresh captures
can clear its disposable `GoldenImages` directory once before the first backend.
Keep the directory between backends and when updating a subset locally.

Before rendering, the native suite writes `manifest_<backend>.json` to
`<assets>/GoldenImages` when updating or `<assets>/GoldenImagesDifferences` when
only comparing. The version 1 manifest lists the expected `images` for the
current GoogleTest filter and shard, including animation timestamps, debug
views, and post-processing tests. Each entry records its `path` relative to
`GoldenImages` and its effective `maxChannelError` and `maxBadPixelRatio`.
glTF test names must be unique within the `RadientRender` suite. Expanded
capture paths must be unique even on case-insensitive file systems.

## Comparing CI captures again

Windows, Linux, and Emscripten builds run in `update` mode with only the
environment maps checked out from DiligentTestData. Each configuration uploads
its PNGs and manifests together as `RadientRenderImages-<configuration>`.
The comparison job can start as soon as that configuration's build finishes,
even while other builds in the matrix are still running.

After updating golden images on the `radient` branch of DiligentTestData,
rerun **Compare golden images** for the affected configuration in the original
GitHub Actions run. The job reuses the capture artifact and checks out the
latest references. Each attempt uploads `results.json` and any difference
images as `RadientComparison-<configuration>-<attempt>`. If the capture
artifact has expired, the build must run again.

# Radient native suites in Chrome

`RadientTest` runs CPU tests without a graphics device. `RadientGPUTest` runs GPU
tests with WebGPU and SwiftShader. Both use the shared browser harness from Core,
which runs the selected suite in one Chrome session and streams each test's
output. These complement the JavaScript bindings and golden-image tests under
`Radient/bindings/javascript/tests`.

Configure an Emscripten build with `DILIGENT_BUILD_FX_TESTS=ON`, then build the
`RadientTest` and `RadientGPUTest` targets. Enable
`DILIGENT_EMSCRIPTEN_STRIP_DEBUG_INFO=ON` for browser execution: large embedded
DWARF sections can exceed Chrome's Wasm module-size limit in Debug builds.
The executables enable JSPI and preload four pthread workers per logical CPU.

From an engine checkout, run the CPU suite with:

```sh
python DiligentFX/Tests/RadientTest/browser/run_tests.py \
    --module build/Emscripten/DiligentFX/Tests/RadientTest/RadientTest.js \
    --output RadientCPUBrowserTestResults
```

Use `Tests/RadientGPUTest/browser/run_tests.py` and the `RadientGPUTest.js` module
for GPU tests. The `run-radient-cpu-browser-tests` and
`run-radient-gpu-browser-tests` actions in `DiligentGraphics/github-action` supply
the platform-specific Chrome arguments and upload logs and Google Test XML even
after failures. CPU tests run on Linux, Windows, and macOS; GPU tests run on Linux
and Windows. The actions run already-built executables.

Each suite keeps its browser exclusions in `browser/exclude.txt`. Excluded tests
currently require C++ exception recovery, which the Web build does not support.
New tests run by default. `--filter` selects tests, `--no-exclusions` disables the
exclusion list, and `--browser` overrides automatic Chrome discovery.
