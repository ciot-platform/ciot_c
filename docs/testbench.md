# Testbench firmware

`examples/testbench` is the firmware for automated tests. It registers the CIOT interfaces the target supports and leaves their configuration to the CIOT API, so one image serves every test. Do not use it as a base for a product: its API has no authentication and it accepts OTA images over plain HTTP.

## Targets

| Target | Project folder | Interfaces besides Core, SYS, UART and GPIO |
|---|---|---|
| Windows, Linux | `examples/testbench/host` | Wi-Fi station, HTTP server and client, MQTT client, NTP, socket, Modbus server |
| ESP32 | `examples/testbench/esp32` | the same, plus Wi-Fi access point, OTA and Ethernet |
| ESP32-S3 | `examples/testbench/esp32` | the same as ESP32, without Ethernet |
| ESP8266 | `examples/testbench/esp8266` | Wi-Fi station and access point, HTTP server, MQTT client, NTP, OTA |
| nRF52 PCA10040 | `examples/testbench/nrf/pca10040` | BLE, BLE scanner, BLE advertiser |
| nRF52840 dongle PCA10059 | `examples/testbench/nrf/pca10059` | the same, plus USB |

* `ciot_c` has no HTTP client and no socket driver for ESP8266, so its testbench has no Modbus server either. Its OTA interface is there, but has not been tested on a board.
* On Windows and Linux the Wi-Fi station and GPIO interfaces do not control hardware.
* The Modbus server only accepts a TCP configuration. An RTU configuration returns an error.
* The Ethernet pins and PHY are the defaults of `src/esp32/ciot_eth.c`.
* The PCA10040 image is only built, by CI: it has not been run on a board.

Interface IDs differ between targets. Read the interface list in the Core info and find each interface by its type.

## What starts by itself

| Target | Started at boot | How to reach it |
|---|---|---|
| Boards, except the dongle | UART 0, 115200 baud | the USB connection of the board |
| nRF52840 dongle | USB CDC port | the USB connection of the board |
| Windows, Linux | HTTP server | `http://127.0.0.1:5050/v1/device` |

Everything else waits for a configuration sent through the API. A saved configuration is loaded at the next boot, from the NVS on ESP32 and ESP8266 and from the current folder on Windows and Linux. nRF52 does not save configurations.

On ESP32-S3 boards with two USB connectors, use the one marked UART. The native USB port does not carry CIOT messages. If it is the only connection, use the network build below.

### Boards reached over Wi-Fi

`examples/testbench/esp32/sdkconfig.network` turns on `CONFIG_TESTBENCH_NETWORK_AT_BOOT`: the board also joins the network of `examples/common/wifi_settings.local.h` ([examples](examples.md)) and starts the HTTP server on port 5050, route `/v1/device`. From `examples/testbench/esp32`:

```text
idf.py -B build/network -D SDKCONFIG=build/network/sdkconfig -D SDKCONFIG_DEFAULTS=sdkconfig.network -D IDF_TARGET=esp32s3 build
```

* The log shows the address of the board, also on the native USB port. In this build a log line can split a CIOT frame on UART 0, so use the HTTP server.
* The image contains the network password, and anyone on that network can use the API. Do not share the image, and use a test network.
* A configuration saved in the board wins over the compiled one.

## Logs

Logs and CIOT frames share the UART. On ESP32 and ESP8266 each log line goes through the UART driver in one write, so it cannot split a frame; lines longer than 255 characters are cut, and `{`, which starts a frame, is printed as `(`. The boot messages of the ESP8266 ROM use 74880 baud and look like noise at 115200. On nRF52 the logs are sent as CIOT messages.

Do not capture the output of the Windows or Linux program in a pipe that nobody reads: when the pipe is full, the program stops at its next log line.

## Build

| Target | Command, from the project folder |
|---|---|
| Windows (MinGW) | `cmake -S . -B build -G "MinGW Makefiles"`, then `cmake --build build` |
| Linux | `cmake -S . -B build`, then `cmake --build build` |
| ESP32, ESP32-S3 | `idf.py set-target esp32` (or `esp32s3`), then `idf.py build` |
| ESP8266 | `python $IDF_PATH/tools/idf.py build`, with the ESP8266_RTOS_SDK of [ci](ci.md) and CMake 3 |
| nRF52 PCA10040 | in `pca10040/armgcc`: `make`, with the variables used in `.github/workflows/pipeline.yml` |
| nRF52840 dongle | in `pca10059/armgcc`: the same command |

The nRF52 builds reuse the makefile and `sdk_config.h` of `examples/nrf`.

## nRF52840 dongle

The dongle has no debug probe: the USB bootloader written at the factory is the only way to write it, so the image must never replace it.

| Flash area | Content |
|---|---|
| `0x00000` | MBR and SoftDevice S140 7.2.0 |
| `0x27000` | the testbench |
| `0xE0000` to the end | USB bootloader and its settings |

* The linker script ends the application at `0xE0000`, and the application does not write the UICR.
* The image needs SoftDevice S140 7.2.0 on the board. The build does not include it.
* The bootloader only starts after a pin reset: press RESET, or send the SYS `INIT_DFU` request. The testbench then drives P0.19, wired to the reset pin (`CIOT_CONFIG_SYS_DFU_RESET_PIN`).
* Write only the application, as a DFU package for hardware version 52: a package with a bootloader could leave the board without a way back.
* The UART interface starts with no configuration. The logs go out as CIOT messages on the USB port.

## Identity

The SYS info tells a test which image is running and on which board:

* `build_id` is the value given to the build: `-DCIOT_BUILD_ID=<id>` for `cmake` and `idf.py`, `CIOT_BUILD_ID=<id>` for `make`. Use up to 23 letters, digits, dots, dashes or underscores. It is empty when the build does not set it.
* `device_id` is the factory identifier of the chip: the base MAC address on ESP32 and ESP8266, `DEVICEID` on nRF52, and empty on Windows and Linux.
