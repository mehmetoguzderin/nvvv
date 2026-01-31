# Support

This repository is maintained on a best-effort basis.

This document explains how to get help, what information to provide, and which channels to use.

GitHub recommends providing clear contribution and support guidance through repository community health files.

## Where to Ask for Help

### Bug reports

Use the issue tracker for bugs.

Include:

- Operating system and version
- Graphics device and driver version
- Vulkan loader version
- Build preset used (for example, `dev`, `release`, `asan`, `tsan`)
- Full standard error output
- Steps to reproduce
- If the bug depends on an input NanoVDB file, provide:
  - A minimal reproducing file, or
  - Clear instructions to generate one

If you cannot share the input file safely, describe its source and properties and provide a safe reproduction strategy.

### Usage questions

If your question is about building or running the program and you are not sure whether it is a bug:

- Open an issue with the label “question” if labels are available.
- Title the issue clearly, describing what you are trying to do and what you expected.

### Feature requests

Open an issue and describe:

- The use case
- Expected behavior
- Any relevant portability constraints (Windows, macOS, Linux)
- Any expected impact on shader payload sizing or Vulkan feature requirements

### Security issues

Do not report security issues through public issues unless you are only requesting a private channel.

See `SECURITY.md` for the correct reporting process. GitHub provides guidance for private vulnerability reporting and security advisories.

## What Maintainers Can Help With

- Build failures using the provided CMake presets
- Shader compilation issues related to Slang invocation in `CMakeLists.txt`
- Reproducible rendering correctness bugs
- Portability issues across supported platforms
- Documentation improvements

## What Maintainers Cannot Guarantee

- Debugging graphics driver bugs in vendor-specific drivers
- Support for devices that do not implement the required Vulkan features
- Immediate responses or fixed response times

## Support Checklist for Faster Triage

Before opening an issue, please confirm:

1. Submodules are initialized and up to date.
2. vcpkg is bootstrapped.
3. You configured and built using a CMake preset from `CMakePresets.json`.
4. You are running the executable from its build directory so the `shaders` folder is found.
5. You captured standard error output from a failing run.

## Community Expectations

All support interactions must follow `CODE_OF_CONDUCT.md`.

If a discussion becomes heated or unproductive, maintainers may pause the thread and request that participants return with additional objective information (logs, reproduction steps, minimal input).
