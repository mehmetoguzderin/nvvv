# nvvv

`nvvv` is a Vulkan application that renders a **NanoVDB float grid** using a **task shader + mesh shader + fragment shader + ray query + dynamic rendering** pipeline.

![nvvv rendering a NanoVDB float grid sphere](screenshot.jpg)

### Research Context & Implementation

This repository is designed as a compact, readable reference implementation aligned with the **SIGGRAPH Asia 2025** submission: *Fast First-Hit Determination for Large and Composite Sparse Volumetric Data Structures with Mesh Shaders*.

However, please note the following distinctions:

* **Not a Full Implementation:** This is a minimal public guide for the task shader path. It is **not** the full research codebase, nor is it a production volume renderer or general-purpose NanoVDB viewer.
* **Technical Differences:** There are significant differences from the research paper, including the use of **Slang** for shading, **SDL3** for windowing, and the dynamic rendering pipeline.
* **Performance:** Performance characteristics may differ from the metrics presented in the paper.

### Platform Support & Contribution

This application is currently tested in the following environments:

* **Ubuntu 24.04:** llvmpipe (LLVM 20.1.2, 128 bits)
* **Windows 11:** NVIDIA GeForce RTX 4060 Laptop GPU

Additional testing, profiling, and optimizations for other platforms are encouraged. We welcome relevant feedback, issues, and contributions within the repository's guidelines to support further use cases.

---

## What the program does

At runtime, the application:

1. **Loads a NanoVDB grid**
   - If you provide a file path as the first positional argument, it loads that file.
   - If you provide no arguments, it builds a default NanoVDB **float** level-set grid at startup.
2. **Traverses the NanoVDB hierarchy without CPU-side node unpacking**
   - The application uploads the NanoVDB blob as a single Vulkan storage buffer.
   - The shaders access the grid through PNanoVDB and assume the grid starts at address zero in that uploaded blob.
3. **Renders internal-node proxy geometry with task and mesh shaders**
   - One **task shader workgroup per Upper internal node**.
   - The task shader scans the Upper node child mask, frustum-culls Lower node **axis-aligned bounding boxes (AABBs)**, and dispatches mesh workgroups only for visible Lower nodes.
   - The mesh shader emits **AABB cubes** (proxy geometry) for visible Lower internal nodes (eight cubes per mesh workgroup).
4. **Computes the real first-hit depth in the fragment shader**
   - The pipeline renders **back faces** of the cube proxy geometry (front faces are culled).
   - The fragment shader reconstructs an entry and exit interval through the node AABB, runs PNanoVDB HDDA zero-crossing traversal, discards on miss, and writes `SV_Depth` for the real volume hit.
5. **Builds acceleration structures for ray query shadows**
   - A **bottom-level acceleration structure (BLAS)** is built from a unit cube mesh.
   - A **TLAS** contains one cube instance per Lower internal node, scaled and translated to the node bounding box.
   - The fragment shader runs a Vulkan ray query for coarse shadowing.

---

## Technology stack

### Languages and build system

- C plus plus 20 (C++20)
- CMake 3.28 or newer
- Ninja (used by the provided CMake presets)

### Runtime and rendering

- Vulkan (requires Vulkan 1.2 or newer; uses Vulkan 1.3 features)
- SDL3 (window creation, Vulkan surface creation, input, gamepad)
- Dear ImGui (status and control user interface)

### Libraries and tooling

- volk (Vulkan function pointer loading with `VK_NO_PROTOTYPES`)
- GLM (math)
- Slang (`slangc`) for shader compilation to SPIR-V
- NanoVDB headers (from the `external/openvdb` submodule), including PNanoVDB traversal headers

Dependency management for packaged libraries is done through **vcpkg manifest mode** (`vcpkg.json`). The build also relies on Git submodules.

---

## Requirements

### Build requirements

You need the following installed on your system:

- Git (to fetch submodules)
- CMake 3.28 or newer
- Ninja
- A C plus plus 20 (C++20) compiler toolchain

This repository expects these submodules to exist under `external/`:

- `external/vcpkg`
- `external/imgui`
- `external/openvdb` (used for NanoVDB headers only)

### Runtime requirements

You need a working Vulkan loader and a Vulkan-capable device. At startup the application **queries and validates** required capabilities and exits with an error message if they are missing.

Required Vulkan device extensions:

- `VK_KHR_swapchain`
- `VK_EXT_mesh_shader`
- `VK_KHR_acceleration_structure`
- `VK_KHR_ray_query`
- `VK_KHR_deferred_host_operations`

Required Vulkan features (the program checks these explicitly):

- Vulkan 1.3 features:
  - `dynamicRendering`
  - `synchronization2`
- Vulkan 1.2 features:
  - `bufferDeviceAddress`
- Core device feature:
  - `shaderInt64` (required by the PNanoVDB shader path)
- Extension features:
  - `VK_EXT_mesh_shader`: `taskShader` and `meshShader`
  - `VK_KHR_acceleration_structure`: `accelerationStructure`
  - `VK_KHR_ray_query`: `rayQuery`

Optional extensions may be enabled when present (not required):

- `VK_EXT_memory_priority`
- `VK_EXT_pageable_device_local_memory`

---

## Quick start

All commands below are intended to be run from the repository root.

### 1) Initialize submodules

```bash
git submodule update --init --recursive
```

### 2) Bootstrap vcpkg

Windows (PowerShell):

```powershell
.\external\vcpkg\bootstrap-vcpkg.bat
```

Linux or macOS:

```bash
./external/vcpkg/bootstrap-vcpkg.sh
```

### 3) Configure and build with a CMake preset

Development build (Debug, strict warnings, clang-tidy enabled when available):

```bash
cmake --preset dev
cmake --build --preset dev
```

Release build:

```bash
cmake --preset release
cmake --build --preset release
```

Sanitizer builds (best-effort):

```bash
cmake --preset asan
cmake --build --preset asan

cmake --preset tsan
cmake --build --preset tsan
```

Notes about the build:

- CMake presets configure the vcpkg toolchain file: `external/vcpkg/scripts/buildsystems/vcpkg.cmake`
- Shader compilation is part of the default build via the `compile_shaders` target.
- The build produces these SPIR-V files:
  - `main.task.spv` (entry: `taskMain`)
  - `main.mesh.spv` (entry: `meshMain`)
  - `main.frag.spv` (entry: `fragmentMain`)
- After building, CMake copies the compiled shaders and the source shader file into a `shaders/` folder next to the executable.

---

## Running

### Where the program looks for shaders

At startup, the application determines the executable directory and sets:

- `shader_dir = <executable directory>/shaders`

The program reads these files at runtime:

- `shaders/main.task.spv`
- `shaders/main.mesh.spv`
- `shaders/main.frag.spv`

The build system places them next to the executable automatically. If you move the executable, move the `shaders/` directory with it.

### Run the default volume (no input file)

Linux or macOS:

```bash
./out/build/dev/nvvv
```

Windows (PowerShell):

```powershell
.\out\build\dev\Debug\nvvv.exe
```

### Load a NanoVDB file

The command line interface is intentionally minimal:

- The **first positional argument** is treated as a NanoVDB file path.
- The program requires a **float** grid type and exits if the grid is not float.

Linux or macOS:

```bash
./out/build/dev/nvvv ./volume.nvdb
```

Windows (PowerShell):

```powershell
.\out\build\dev\Debug\nvvv.exe .\volume.nvdb
```

Input safety:

- Treat NanoVDB files as untrusted input. A malformed file can trigger crashes in dependency libraries or in graphics driver paths.

---

## Controls

The application displays an on-screen window titled **“NVVV”** that lists current settings and input mappings.

Global:

- F11: toggle fullscreen
- Escape: quit

Mouse:

- Left mouse button drag: orbit
- Shift plus left mouse button drag: pan
- Middle mouse button drag: pan
- Mouse wheel: zoom
- Shift plus mouse wheel: pan

Touch:

- One finger: orbit
- Two fingers: pan and pinch zoom

Keyboard:

- W, A, S, D: pan in the view plane
- Q, E: vertical pan
- Arrow keys: orbit
- Plus and minus: zoom
- Shift: faster movement
- Control: slower movement

Gamepad:

- Left stick: pan
- Right stick: orbit
- Triggers: zoom

User interface toggles:

- VSync checkbox: changes swapchain present mode selection and triggers a swapchain rebuild
- Auto-rotate camera checkbox: enables or disables gradual camera yaw rotation when idle

---

## Repository layout

Primary project code:

- `src/main.cpp`  
  Window setup, Vulkan initialization, GPU capability checks, NanoVDB loading, acceleration structure build, render loop, and ImGui user interface.

- `shaders/main.slang`  
  Slang shader source defining `taskMain`, `meshMain`, and `fragmentMain`, compiled to SPIR-V during the build.

Build and configuration:

- `CMakeLists.txt`  
  Build rules, dependency wiring, shader compilation steps (Slang to SPIR-V), and post-build shader copying.

- `CMakePresets.json`  
  Standard configure and build presets: `dev`, `release`, `asan`, `tsan`.

- `vcpkg.json`  
  vcpkg manifest for packaged dependencies:
  - `sdl3` (with Vulkan support; plus Wayland and X11 features on Linux)
  - `shader-slang`
  - `volk`
  - `glm`

Tooling and policy:

- `.clang-format`, `.clang-tidy`, `.clangd`
- `AGENTS.md` (automation and maintenance rules)
- `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `SECURITY.md`, `SUPPORT.md`
- `CITATION.bib`
- `LICENSE` (CC0 1.0 Universal)

Git submodules (required for a complete checkout):

- `external/vcpkg`
- `external/imgui`
- `external/openvdb`

---

## Troubleshooting

### Shader files not found at runtime

If you see an error similar to:

- `Failed to open SPIR-V file: .../shaders/main.task.spv`

Fixes:

1. Build the project so shader compilation and copying run.
2. Ensure the `shaders/` directory is next to the executable.
3. Avoid running an executable that was copied without its runtime `shaders/` directory.

### slangc not found during configuration

CMake config fails with:

- `slangc not found. Ensure vcpkg dependency 'shader-slang' is installed and try again.`

Fixes:

1. Bootstrap vcpkg (`external/vcpkg/bootstrap-vcpkg.*`).
2. Configure using a preset from `CMakePresets.json` so the vcpkg toolchain is active.
3. If you are not using presets, configure with the vcpkg toolchain file explicitly:

   ```bash
   cmake -S . -B out/build/manual -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE=external/vcpkg/scripts/buildsystems/vcpkg.cmake
   ```

### Device capability errors at startup

The program will exit with explicit messages when the selected device does not support required Vulkan features. Common examples include:

- Missing mesh shaders (`VK_EXT_mesh_shader`)
- Missing ray query or acceleration structures
- Missing `dynamicRendering` or `synchronization2`
- Missing `shaderInt64`
- Task payload size limits too small for the task shader payload used by this sample

Fixes:

- Update your graphics driver.
- Run on a device that supports the required Vulkan extensions and features.

### Validation layers

In non-release builds the program attempts to enable the `VK_LAYER_KHRONOS_validation` layer when it is available. If it is not installed, the program continues without validation.

---

## Security notes

- NanoVDB files should be treated as untrusted input.
- Graphics drivers and shader compilation toolchains are large attack surfaces. Prefer running the program in a development environment when experimenting with unknown inputs.
- See `SECURITY.md` for vulnerability reporting guidance.

---

## Contributing and support

- Contributing guide: `CONTRIBUTING.md`
- Code of conduct: `CODE_OF_CONDUCT.md`
- Support policy: `SUPPORT.md`
- Automation and maintenance rules: `AGENTS.md`

---

## Citation

If you reference this repository in an academic or technical context, use the citation in `CITATION.bib`.

---

## License

This repository is licensed under **CC0 1.0 Universal**. See `LICENSE`.
