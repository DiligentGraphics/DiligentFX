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
Only selected images change. Keep existing images when updating a subset or
running several backends.

Find the native `manifest_<backend>.json` in `<assets>/GoldenImages` when
updating or `<assets>/GoldenImagesDifferences` when comparing only. When
adding tests, use unique names and capture paths, even on case-insensitive
file systems.

## Comparing CI captures again

After updating the references on the `radient` branch of DiligentTestData,
rerun **Compare golden images** for the affected configuration in the
original GitHub Actions run. This compares the existing captures with the
latest references. Rebuild only if the `RadientRenderImages-<configuration>`
artifact is missing or expired.

Download `RadientComparison-<configuration>-<attempt>` for `results.json`
and any difference images.

## Updating Radient golden images from CI

You need write access to DiligentFX to run this workflow. In **Actions**,
open **Update Radient golden images** and select **Run workflow**. Choose
`master` under **Use workflow from** to publish. Set **FX source** to select
which builds supply the captures. For another branch, use its commit SHA.

| FX source | Captures |
| --- | --- |
| Leave blank | Push builds for the selected branch tip at dispatch time |
| Commit SHA (at least seven characters) | Push builds for that exact FX commit |
| `#123` | Pull request builds for the current test merge of open FX PR #123 |

Use the PR number for contributions from forks. If the base branch has
advanced, use **Update branch** or rebase and push the PR branch. Wait for
fresh captures. Rerunning old jobs keeps their original revision.

One run covers all three platforms by default. Choose `Release`, `Debug`,
or `Skip` independently for each platform. Select at least one platform.

| Platform | Default capture configuration | References |
| --- | --- | --- |
| Windows | `Windows-x64-Release` | D3D11, D3D12, WebGPU |
| Linux | `Linux-Clang-Release` | Vulkan |
| Browser | `Chrome-Release` | Chrome WebGPU |

Failed comparisons are fine. Every selected backend must have successful
render tests and complete captures for the requested revision.

The default `failed` mode adds missing images and replaces failing references.
Choose `all` to include RGB differences within tolerance. **Dry run** is
enabled by default. A preview produces a report and stops without requesting
approval. For a PR, keep using its number as **FX source** because its merge
SHA does not identify a push build.

To review and publish in one run, clear **Dry run**. When preparation
finishes, review the source revision and counts in the job summary.
The `RadientUpdate-<short-sha>-<attempt>` artifact contains `update.json`
with the decision for each image, `update.md` and the changed PNGs.
Choose **Review deployments** and approve or reject `golden-images`.
If nothing changed, the workflow skips approval and publication.

**Publishing rewrites the tip of the `radient` branch in DiligentTestData.**
Each update adds a [record of the changed images](https://github.com/DiligentGraphics/DiligentTestData/tree/radient/GoldenImageUpdates).
If the reference branch changes after preparation, start a new run to
compare against the latest references. After publishing,
[rerun the comparison jobs](#comparing-ci-captures-again).

### Repository setup

The manual workflow must be on the default branch (`master`) to appear in
GitHub Actions. In DiligentFX, open **Settings → Environments** and create
`golden-images` before enabling publication.

- Restrict deployments to the `master` branch and configure required reviewers.
  Leave **Prevent self-review** off if a maintainer needs to approve their
  own updates.
- Store `UPDATE_GOLDEN_IMAGES_TOKEN` as an environment secret. Remove the
  old repository secret. Use a fine-grained token restricted to
  `DiligentGraphics/DiligentTestData` with **Contents** read and write access.
  The token owner must be allowed to force-push to `radient`.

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
