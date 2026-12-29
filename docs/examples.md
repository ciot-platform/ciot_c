# Examples

The firmware for automated tests has its own page: [testbench.md](testbench.md).

## Wi-Fi station settings

The `device`, `esp32`, `esp8266`, `mbus_client`, `mbus_server` and `platformio` examples read the network they join from `examples/common/wifi_settings.h`. That file only has placeholders, so the examples build without any setup but do not join a network.

To use your network, copy the template and edit the copy:

| Shell | Command, from the repository root |
|---|---|
| Linux, macOS, Git Bash | `cp examples/common/wifi_settings.local.example.h examples/common/wifi_settings.local.h` |
| PowerShell | `Copy-Item examples/common/wifi_settings.local.example.h examples/common/wifi_settings.local.h` |

Git ignores `wifi_settings.local.h`. Never write real network settings in a tracked file.

After you create or delete the local file, do a clean build of the example: the build system does not track a header that did not exist in the previous build. Later edits to the file are picked up by an incremental build.

The local file ends up in the firmware image in plain text, so do not publish an image built with it.

The access point name and password in the examples are demo values. Change them before you use the code in a product.
