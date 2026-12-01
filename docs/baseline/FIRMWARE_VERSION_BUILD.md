# Firmware Version and Build

## Version source

Repository file `firmware-version.txt` contains `15` at audit HEAD. The workflow reads the current integer, increments it, commits the reservation to `main`, and uses the reserved value for the application build and artifacts.

## Current version 15 evidence

- Workflow: Build ChatAI TPIOS firmware.
- Run number: #53.
- Run ID: `46613235905`.
- Source commit dispatched: `57db02071583a2410234a2c9ea735d9d13fd6740`.
- Automatic reservation commit / current HEAD: `3424758914a813127acbfadd0893cb4461343398`.
- Build: ESP-IDF v6.1, target ESP32-S3, successful.
- Artifact: `chatai-tpios-15`, 2,473,176 bytes.
- SHA-256: `3a07a0273d79b4ebaef24fa2b648d7a18f780c9726bfdcec0504b0dd8e2f3c16`.
- Release ZIP packaging and publish steps succeeded.

The workflow reserves the next version before build. A failed build can therefore leave the counter incremented; this is intentional reservation behavior and must not be misread as a successfully installed release.

## Workflow contract

- Manual dispatch only (`workflow_dispatch`).
- Checks out `main`.
- Reserves/commits next integer version.
- Fetches pinned XiaoZhi source and applies overlay.
- Builds with ESP-IDF 6.1.
- Copies application `xiaozhi.bin` to versioned BIN.
- Creates ZIP containing exactly that one BIN.
- Uploads Actions artifact and publishes GitHub Release.

## Version terminology

- Git commit SHA identifies source.
- Firmware version identifies release/build metadata.
- Artifact name identifies downloadable package.
- Device JSON identifies the firmware actually running.
These values are related but not interchangeable. Record all four when validating a release.
