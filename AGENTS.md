# Agent Guide

This repository builds a Vulkan application named `nvvv` that renders a NanoVDB float grid using Task and Mesh shaders, PNanoVDB hierarchical digital differential analyzer traversal, and ray query shadows. It is intentionally strict, security-focused, and portability-conscious.

This file provides instructions for automated coding agents and for maintainers using automation.

## Non-Negotiable Rules

1. Do not weaken safety, correctness, or portability checks.
2. Do not introduce network access, telemetry, automatic downloads, or self-updating behavior.
3. Do not introduce new runtime dependencies without a clear, reviewed need.
4. Do not add hidden build steps. Prefer explicit CMake targets and CMake presets.
5. Do not change shader constants or payload layouts without updating both the host code and shader code, and validating device limits.
6. Prefer small, reviewable changes with clear reasoning and measurable outcomes.

## Repository Map

- `src/main.cpp`: Entire application (windowing, Vulkan setup, render loop, user interface).
- `shaders/main.slang`: Slang shader source compiled to SPIR-V (task, mesh, fragment entries).
- `CMakeLists.txt`: Build system, dependencies, and shader compilation rules.
- `CMakePresets.json`: Standard configure and build presets.
- `vcpkg.json`: vcpkg manifest with runtime and build dependencies.
- `.clang-format` and `.clang-tidy`: Formatting and static analysis configuration.

External dependencies are tracked as Git submodules:

- `external/vcpkg`
- `external/imgui`
- `external/openvdb` (NanoVDB headers used for PNanoVDB)

## How To Build

### Prerequisites

- A C plus plus 20 compiler.
- CMake 3.28 or later.
- Ninja (recommended by the presets).
- Vulkan loader and a Vulkan driver that supports the required features and extensions.
- Git, with submodules initialized.

### Bootstrap vcpkg (once per machine)

On Windows:

- Run `external/vcpkg/bootstrap-vcpkg.bat`

On macOS or Linux:

- Run `external/vcpkg/bootstrap-vcpkg.sh`

### Configure and build with presets

Development build (Debug, strict warnings, clang-tidy enabled if available):

- `cmake --preset dev`
- `cmake --build --preset dev`

Release build:

- `cmake --preset release`
- `cmake --build --preset release`

Sanitizer builds (best-effort):

- `cmake --preset asan`
- `cmake --build --preset asan`

- `cmake --preset tsan`
- `cmake --build --preset tsan`

Notes:

- The presets configure the vcpkg toolchain file and enable compile commands output.
- The build compiles shaders as part of the default build via the `compile_shaders` target.

## How To Run

Run the built executable from its build directory so it can find the `shaders` folder that is copied next to the executable.

Examples:

- `./out/build/dev/nvvv`
- `./out/build/dev/nvvv path/to/volume.nvdb`

On Windows, use the `.exe` path in PowerShell:

- `.\out\build\dev\Debug\nvvv.exe`
- `.\out\build\dev\Debug\nvvv.exe path\to\volume.nvdb`

Runtime behavior:

- If a file path is provided as the first positional argument, the program loads that NanoVDB file.
- If no path is provided, the program builds a default NanoVDB grid at startup.
- The program requires a float grid type. Non-float grids are rejected.

## Rendering Architecture Notes (Important When Editing)

- The program dispatches one Task workgroup per Upper internal node.
- The Task shader scans child masks, frustum-culls Lower internal node axis-aligned bounding boxes, and dispatches Mesh workgroups for visible nodes.
- The Mesh shader emits axis-aligned bounding box cube proxy geometry for Lower nodes.
- The Fragment shader uses the back-face proxy to obtain the exit point, reconstructs entry and exit intervals against the axis-aligned bounding box, runs PNanoVDB traversal, discards on miss, and writes correct hit depth on hit.
- Shadows use Vulkan ray queries against a top-level acceleration structure built from cube instances corresponding to Lower nodes.

## Shader and Host Constant Synchronization

If you change any of the following, you must update both `src/main.cpp` and `shaders/main.slang`:

- Upper table dimensions and mask sizing
- Task payload layout
- Cubes per workgroup
- Any assumptions about payload size and shared memory usage

The host code explicitly checks device limits for:

- `maxTaskPayloadSize`
- `maxTaskPayloadAndSharedMemorySize`

Any payload size regression that exceeds device limits must be treated as a functional bug.

## Coding Style and Static Analysis

- Follow `.clang-format`. Apply it to edited files.
- Do not expand the static analysis suppression scope.
- Prefer safe standard library facilities over manual memory management.
- Keep error handling consistent: log to standard error and fail fast for unrecoverable conditions.

## Performance and Correctness Expectations

When an agent changes code, it must preserve:

- Correct Vulkan synchronization and layout transitions.
- Deterministic resource lifetime and cleanup.
- The explicit frames-in-flight throttle behavior.
- Swapchain rebuild behavior on resize and fullscreen toggles.

Avoid introducing:

- Per-frame allocations in hot paths unless unavoidable.
- Unbounded growth of containers over time.
- Additional Vulkan objects created per frame.

## Changes That Require Extra Care

### Anything involving Vulkan feature chains

The device feature query and enablement chain is carefully ordered. If you add features or extensions:

- Query support first.
- Enable only when supported.
- Keep the chain ordering correct and validated.

### Acceleration structure and ray query changes

- Buffer device addresses must be non-zero and properly aligned.
- Scratch addresses must satisfy `minAccelerationStructureScratchOffsetAlignment`.
- When changing geometry or instance data, validate build sizes and barriers.

## Agent Workflow Checklist

Before proposing a change:

1. Identify the exact file and section.
2. State the risk (correctness, portability, performance, security).
3. Prefer minimal diffs.

Before finishing a change:

1. Build with `cmake --build --preset dev`.
2. Ensure shaders compile and are copied next to the executable.
3. If you touched memory safety, prefer `asan` preset validation.
4. Confirm there are no new warnings in the modified code paths.

## Documentation Changes

When modifying documentation:

- Do not include placeholders.
- Keep instructions exact and reproducible.
- Prefer explicit file paths and command lines.
- Keep language security-conscious and clear about trust boundaries (for example, opening untrusted NanoVDB files).
