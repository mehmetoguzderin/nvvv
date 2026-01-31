# Contributing

Thank you for contributing to `nvvv`.

By participating in this project, you agree to follow the Code of Conduct in `CODE_OF_CONDUCT.md`.

This repository is intentionally strict. Changes are expected to preserve security hardening, portability, and correctness.

## Project Overview

`nvvv` is a Vulkan application that renders a NanoVDB float grid using:

- Task and Mesh shaders (Slang compiled to SPIR-V)
- PNanoVDB hierarchical digital differential analyzer traversal for zero-crossing detection
- Vulkan ray queries against a top-level acceleration structure for coarse shadows
- SDL3 for windowing and input
- ImGui for a small status and controls user interface

## Before You Start

### 1. Get the source and submodules

This repository uses Git submodules. Ensure submodules are initialized and up to date:

- `external/vcpkg`
- `external/imgui`
- `external/openvdb`

If you are making a change that requires updating a submodule revision, open an issue first and explain why the update is needed.

### 2. Build prerequisites

You need:

- A C plus plus 20 compiler
- CMake 3.28 or later
- Ninja (recommended by `CMakePresets.json`)
- Vulkan loader and driver support for the required Vulkan features and extensions
- A working Git installation

## Building Locally

### Bootstrap vcpkg

On Windows:

- Run `external/vcpkg/bootstrap-vcpkg.bat`

On macOS or Linux:

- Run `external/vcpkg/bootstrap-vcpkg.sh`

### Configure and build

Use CMake presets:

- Development build:
  - `cmake --preset dev`
  - `cmake --build --preset dev`

- Release build:
  - `cmake --preset release`
  - `cmake --build --preset release`

- Sanitizer builds (best-effort):
  - `cmake --preset asan`
  - `cmake --build --preset asan`
  - `cmake --preset tsan`
  - `cmake --build --preset tsan`

Shader compilation is part of the default build via the `compile_shaders` target, and the build copies shader outputs next to the executable under a `shaders` directory.

## Running Locally

Run the executable from its build output directory so runtime shader assets are found:

- `./out/build/dev/nvvv`
- `./out/build/dev/nvvv path/to/volume.nvdb`

The first positional argument is treated as a NanoVDB file path. If no argument is provided, the program builds a default NanoVDB grid at startup.

The program requires a float NanoVDB grid. Non-float grids are rejected.

## Contribution Types

### Bug reports

Use the issue tracker for bugs. Provide:

- Operating system and version
- Graphics device and driver version
- Vulkan loader version
- Exact build preset used
- Exact error output from standard error
- Steps to reproduce
- If applicable, a minimal NanoVDB file that reproduces the problem, or clear instructions to generate it

Do not attach sensitive files. Treat NanoVDB inputs as untrusted.

### Feature requests

Open an issue describing:

- The goal and why it matters
- Expected behavior
- Any API or architecture impact
- Any expected portability constraints (Windows, macOS, Linux)

### Pull requests

We accept pull requests for:

- Correctness fixes
- Security hardening improvements
- Portability improvements
- Performance improvements with measured evidence
- Documentation improvements

## Development Standards

### Code style

- Format C plus plus changes using the repository’s `.clang-format`.
- Keep changes minimal and consistent with existing patterns.
- Avoid adding new global state or hidden dependencies.

### Static analysis

The repository includes strict `.clang-tidy` configuration and a CMake option to run clang-tidy during builds.

- Prefer the `dev` preset for development.
- Do not suppress warnings unless there is a clear, documented reason.

### Security and correctness expectations

- Preserve Vulkan synchronization correctness and image layout transitions.
- Preserve explicit frames-in-flight throttling behavior.
- Do not introduce undefined behavior or unchecked integer conversions in new code.
- Fail fast on unrecoverable errors, and keep error messages actionable.

### Shader and host synchronization

If you modify shader payload layouts or constants (for example, task payload sizing, mask sizing, or cubes per workgroup), you must update both:

- `src/main.cpp`
- `shaders/main.slang`

You must ensure the device-limit checks remain correct and the program fails fast with a clear message if a device cannot support the payload sizes.

## Commit Guidance

- Use clear, descriptive commit messages in the imperative mood.
- Keep commits focused. Separate refactors from behavior changes when possible.
- If a change affects behavior, document it in the pull request description.

## Review Process

A maintainer will review pull requests for:

- Correctness
- Security implications
- Portability impact
- Maintainability and clarity
- Documentation completeness

Maintainers may request changes before merging.

## Licensing

This repository is licensed under CC0 1.0 Universal as stated in `LICENSE`.

By contributing, you agree that your contributions are provided under the same license terms, and you waive and dedicate your contribution to the public domain to the extent allowed by law.
