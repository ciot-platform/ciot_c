# Examples

The firmware for automated tests has its own page: [testbench.md](testbench.md).

## Wi-Fi station settings

The `device`, `esp32`, `esp8266`, `mbus_client`, `mbus_server` and `platformio` examples read the network they join from `examples/common/wifi_settings.h`. It has no network by default: the examples build without any setup and start with the Wi-Fi station disabled.

To use your network, copy the template and edit the copy:

| Shell | Command, from the repository root |
|---|---|
| Linux, macOS, Git Bash | `cp examples/common/wifi_settings.local.example.h examples/common/wifi_settings.local.h` |
| PowerShell | `Copy-Item examples/common/wifi_settings.local.example.h examples/common/wifi_settings.local.h` |

Git ignores `wifi_settings.local.h`. Never write real network settings in a tracked file.

After you create or delete the local file, do a clean build of the example: the build system does not track a header that did not exist in the previous build. Later edits to the file are picked up by an incremental build.

Settings saved in the device win over the compiled ones. If the station was configured through the CIOT API and saved, the example keeps using that network after you flash an image with other settings. To go back to the compiled settings, delete the saved configuration through the API or erase the NVS partition (`idf.py erase-flash` erases the whole flash).

The local file ends up in the firmware image in plain text, so do not publish an image built with it.

The access point name and password in the examples are demo values. Change them before you use the code in a product.
