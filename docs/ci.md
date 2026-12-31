# CI

`.github/workflows/pipeline.yml` runs on every pull request to, and push on, `develop`, `release` and `main`. There are no path filters.

## Supported versions

| Job | Builds | Toolchain |
|---|---|---|
| `Host / Linux` | root `CMakeLists.txt` + CTest | Ubuntu 24.04 runner, its GCC and CMake |
| `Host / Windows` | root `CMakeLists.txt` + CTest | Windows Server 2025 runner, its MinGW-w64 GCC and CMake |
| `Firmware / ESP32` | `examples/esp32`, and `examples/testbench/esp32` for ESP32 and ESP32-S3 | ESP-IDF v5.4.5 (Docker image pinned by digest) |
| `Firmware / ESP8266` | `examples/esp8266` and `examples/testbench/esp8266` | ESP8266_RTOS_SDK `release/v3.4` at `57350732`, xtensa-lx106-elf GCC 8.4.0 (esp-2020r3) |
| `Firmware / nRF52 PCA10040` | `examples/nrf/pca10040`, and `examples/testbench/nrf` for PCA10040 and the PCA10059 dongle | nRF5 SDK 17.1.0, GNU Arm Embedded 10.3-2021.10 |

* The host compilers follow the runner image; the versions used are printed by the `Configure` step.
* The ESP8266 SDK is not the `v3.4` tag: that tag lacks `nvs_handle_t` and `ESP_ERR_NVS_NEW_VERSION_FOUND`, used by `src/esp8266/ciot_storage_nvs.c`.
* The generated protobuf files are committed and used as they are.
* When a job fails, its logs are uploaded as the `logs-*` artifact.

## Running the host tests

```sh
make test
```

On Windows with MinGW, select the generator in a new build directory:

```sh
make test BUILD_DIR=build/mingw CMAKE_FLAGS='-G "MinGW Makefiles" -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++'
```

## Release

The `Release` job runs only on push and only after `Required checks / all` passes. It tags the pushed commit and creates the release (`develop`: alpha, `release`: beta, `main`: stable).

* A malformed `CIOT_VER` fails the job before any tag is created.
* A tag that already exists on another commit fails the job: bump `CIOT_VER`.
* A rerun on the same commit reuses the tag and creates the release only if it is missing.

## Branch rulesets

The shared `Protected branches` ruleset applies to `develop`, `release`, and `main`:

* requires a pull request (0 approvals while the repository has a single maintainer; raise it to 1 when there is a second reviewer);
* blocks direct pushes, force pushes, deletion, and non-fast-forward updates;
* allows merge, squash, or rebase methods;
* has no bypass actors, so it also applies to administrators.

The `Protected release checks` ruleset applies only to `release` and `main` and requires the status check `Required checks / all` before merge.

`develop` does not require `Required checks / all`. This allows documentation-only or process-only PRs to merge when no executable validation is necessary. The CI workflow can still report validation for PRs that contain executable changes.

The previous `develop up to date` ruleset was removed because strict status/up-to-date requirements can block documentation-only PRs and promotion merge commits, while not providing executable-change path filtering.

## Hotfixes on `main`

After a fix merged directly into `main`, open a PR that brings `main` back into `develop`, with a new `CIOT_VER`. Use a merge commit: squash and rebase do not record `main` as merged, and the next promotion conflicts.
