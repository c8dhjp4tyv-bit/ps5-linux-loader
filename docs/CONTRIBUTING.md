# Contributing

This document explains how to contribute to this repository. AI coding agents follow [AGENTS.md](../AGENTS.md); the rules are the same.

## Project

This project is an independent fork of [ps5-linux-loader](https://github.com/ps5-linux/ps5-linux-loader), originally developed by [TheOfficialFloW](https://github.com/TheOfficialFloW) and its contributors.

The original copyright notices, licensing information and contributor attribution must be preserved.

The fork is independently maintained and focuses on Android and LineageOS integration, A/B boot support, recovery, rollback and an improved user experience.

Build the loader using [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) by running `make` in the repository root.

## AI tools

- You may use AI tools for any part of a contribution, including code written entirely by AI.
- There is no restriction on how much code may be written by AI, and you are not required to write code manually.
- AI attribution, including `Co-Authored-By` trailers, is optional.
- Contributions are evaluated based on technical correctness, code quality, reliability, security and test results, regardless of how they were produced.
- AI-generated code is held to the same technical standards as human-written code.

## Firmware support

- When adding firmware support, examine existing implementations for the closest firmware in the same family.
- Every firmware-specific offset must be obtained from the actual kernel of that firmware. Never guess offsets.
- Existing working firmware support must not be broken.
- When adding support to an existing firmware family, compare shellcode builds before and after the change. Existing firmware-specific blobs must remain byte-identical.
- WLAN firmware offsets and sizes must be verified against the corresponding kernel.
- Do not copy commits from unrelated, unmerged pull requests.

## Development

Refactoring, architectural changes, code cleanup, new features and improvements are permitted.

Changes may span multiple files, subsystems or firmware versions when technically justified.

Preserve compatibility with existing Linux distributions. When `android-ab.cfg` is absent, the loader must retain its existing non-Android boot behaviour.

This fork is an independent project. Upstream submission is not a development requirement.

## Building and testing

- Run `make` and ensure the project builds without introducing new compiler warnings.
- Firmware support must be tested on actual PS5 hardware before being declared working.
- Verify GPU, display, USB, Wi-Fi, Bluetooth, Ethernet and audio functionality where applicable.
- Document the console model, firmware version, loader output and relevant `dmesg` logs in the pull request.
- Clearly distinguish hardware-tested functionality from offline verification and experimental implementations.
- Never claim that an untested feature works.
- Report known failures and limitations accurately.

## Review

When a reviewer requests a change, make the change yourself or review the resulting change before pushing it.

Do not post AI-generated responses directly to review comments.

## Communication

- If important technical information is missing or uncertain, ask rather than making unsupported assumptions.
- Disagreements are welcome when they are supported by technical reasoning and evidence.
- All interactions on GitHub must comply with GitHub's Terms of Service and applicable platform policies.

## Repository management

Only maintainers push commits, create releases and merge changes.

Pull requests against the original ps5-linux-loader repository are not part of this project's workflow.
