# Security Policy

This document explains how to report security issues for this repository and how maintainers handle them.

GitHub supports repository security policies and private vulnerability reporting workflows that allow maintainers and reporters to coordinate fixes before public disclosure.

## Supported Versions

This project is provided as source code with no guaranteed maintenance window.

Security fixes are provided on a best-effort basis for the latest commit on the default branch. Older commits and forks may not receive backported fixes.

## Security Boundaries and Threat Model

This repository builds a local graphical application that:

- Loads NanoVDB files from disk.
- Uses Vulkan and graphics drivers provided by the operating system and hardware vendor.
- Uses third-party dependencies (for example, SDL3, ImGui, volk, GLM, NanoVDB headers).

Security implications to keep in mind:

- NanoVDB files should be treated as untrusted inputs. A malformed file may trigger crashes or undefined behavior in parsing code inside dependency libraries or in driver code paths.
- Graphics drivers are large and complex. Some issues may be driver bugs rather than application bugs.
- Build tooling fetches dependencies through vcpkg. Supply chain integrity matters.

## How to Report a Vulnerability

### Preferred: Private report using GitHub security features

If the repository host provides private vulnerability reporting:

1. Go to the repository’s Security page.
2. Use the “Report a vulnerability” flow to submit a private report.

GitHub describes how private vulnerability reporting works and how it creates a draft security advisory when accepted by maintainers.

### If private reporting is not available

If private vulnerability reporting is not enabled or not available:

1. Open a public issue titled “Security report: request private channel”.
2. Include only:
   - A high-level summary (one or two sentences).
   - The affected area (for example, NanoVDB file loading, shader compilation step, Vulkan initialization).
   - A request for a private channel.
3. Do not include exploit code, proof-of-concept attachments, or step-by-step instructions in the public issue.

A maintainer will respond and arrange an appropriate private channel.

## What to Include in a Report

Please include as much of the following as you can:

- A clear description of the vulnerability and its impact.
- The affected commit identifier or the approximate date range when you observed the issue.
- Platform details:
  - Operating system and version
  - Graphics device and driver version
  - Vulkan loader version
- Reproduction steps that are safe and do not cause harm.
- A minimal proof of concept, shared privately if it includes exploit technique details.
- Any suggested mitigation or patch, if you have one.

## Response and Disclosure Process

We aim to follow coordinated disclosure principles:

- We will acknowledge receipt of a report as soon as reasonably possible.
- We will work with the reporter to validate the issue and assess severity.
- We will develop and test a fix.
- We will coordinate a public disclosure after a fix is available, when possible.

If a GitHub security advisory is used, maintainers may publish the advisory after a fix is ready, and GitHub provides guidance on writing advisories in standard formats that improve downstream consumption.

### Target timelines (best effort)

- Initial acknowledgement: within 7 calendar days.
- Initial assessment and triage: within 14 calendar days after acknowledgement.
- Fix and disclosure: as soon as practical, depending on severity and complexity.

These timelines are goals, not guarantees.

## Safe Harbor

We support good-faith security research intended to improve the security of this project.

If you:

- Make a good-faith effort to avoid privacy violations, data destruction, and service disruption
- Report the issue promptly and privately when possible
- Avoid social engineering, phishing, and physical attacks
- Do not publicly disclose exploit details before a fix is available

Then we will treat your research as authorized and will not pursue legal action against you for that research.

## Public Security Issues

Please do not open public issues that include:

- Working exploit code
- Detailed exploitation steps
- Sensitive crash inputs designed to trigger memory corruption
- Private information

If such content is posted publicly, maintainers may edit, hide, or remove it to protect users.

## Acknowledgements

If you would like credit for your report, tell us in your submission. When using GitHub private vulnerability reporting, GitHub can automatically credit the reporter on the advisory workflow.
