# Public beta release

- Version: v0.1
- Firmware identity: FM-1_773100
- USB-only build
- Project licence: MPL-2.0

## Build

    python3 ~/proyectos/base/tools/build.py app --no-ble

The GitHub release tag records the version. Do not use
--release for v0.1 because the resulting identity exceeds
The Firmware Hub's accepted length.

See SOURCE.md for the pinned dependencies and THIRD_PARTY.md
for third-party components and licensing information.

## Distribution

Include the firmware package, SHA-256 checksum, licence
texts, notices, credits and source information.

The JieLi toolchain is a build dependency and is not
redistributed with this release.

## Hardware validation

The application recognizes flash IDs 856014 and B36014.
Physical validation of the newer hardware revision remains
pending unless independently confirmed.

Validate installation, persistent storage and recovery
before public distribution. Back up existing user data
before switching firmwares.
