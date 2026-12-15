# ciot_c Release

### Changes

**SYS reset reason and reset count: filled on nRF52, no RTC garbage on ESP32/ESP8266 (#130):**

* nRF52: `reset_reason` and `reset_count` were always 0. `ciot_sys_new` now reads `RESETREAS` and clears it (directly while the SoftDevice is disabled, through `sd_power_reset_reason_get`/`_clr` when it is enabled), so each boot reports only its own cause. The raw mask goes to `reset_reason` (`RESETPIN` 0x1, `DOG` 0x2, `SREQ` 0x4, `LOCKUP` 0x8, `OFF` 0x10000...); power-on and brownout leave it at 0. Read in `ciot_sys_new`, so the fields are filled even when the SYS interface has no config and is never started (`src/nrf/ciot_sys.c`).
* nRF52: `reset_count` counts every reset since power-on, software and pin resets included, in `ciot_sys_noinit` (`uint32_t` magic + `uint32_t` count, 8 bytes) placed with `CIOT_CONFIG_SYS_NOINIT_ATTR`, by default `__attribute__((section(".noinit")))`. It is zeroed when `RESETREAS` is 0 or the magic is invalid. The application linker script must provide a `.noinit` section outside the RAM the bootloader uses (the nRF5 SDK `nrf_common.ld` has none, and GNU ld then places it right after `.bss`, where a Secure DFU bootloader overwrites it); with the section in the wrong place the count stays at 1.
* ESP32 and ESP8266: the RTC counter was an `int` zeroed only on `ESP_RST_POWERON` and `ESP_RST_SW`, so a first boot reported as brownout (slow supply ramp) started from whatever the RTC RAM held (e.g. `reset_count` 563472228). It is now a `uint32_t` with a magic value, also in `RTC_NOINIT_ATTR`, and is zeroed when the magic is invalid, whatever the reset reason. Zeroing on `POWERON`/`SW` is unchanged (`src/esp32/ciot_sys.c`, `src/esp8266/ciot_sys.c`).
* Meaning per platform and the `.noinit` requirement documented in `include/ciot_sys.h`.

**ESP32 static IP: DNS `0.0.0.0` means no DNS, and a rejected Ethernet config no longer leaves the driver stopped (#134):**

* `ciot_tcp_set_ip_cfg` no longer calls `esp_netif_set_dns_info` when the configured DNS is `0.0.0.0`; it applies the IP, gateway and mask and logs `DNS 0.0.0.0: DNS not set` (WARN). ESP-IDF 5.x rejects an any DNS address with `ESP_ERR_ESP_NETIF_INVALID_PARAMS`, so a static IP config without DNS failed to start. Applies to Ethernet, WiFi STA and the DHCP server mode, which share the function (`src/esp32/ciot_tcp.c`). The code doesn't clear a DNS server set before (e.g. by a previous DHCP lease); on Ethernet, after the driver restart, names no longer resolved on the bench (`getaddrinfo() returns 202`).
* `ciot_eth_start` stopped the driver before applying the new config and returned on the first error, leaving the Ethernet stopped until a reboot. It now keeps a copy of the previous config: when the driver was running and the new config is rejected, it applies the previous one again and restarts the driver (`Config rejected (err N), restoring the previous one`; if that fails too, `Previous config failed too ... ethernet stopped`). The original error is still returned to the caller, and `get_data CONFIG` shows the config in use. On a first start (boot) or after a stop there is no running config to go back to, so the requested config stays stored, as before (`src/esp32/ciot_eth.c`).

**Event buffer per interface: an event of one task no longer overwrites the event another task is handling (#86):**

* `src/core/ciot_iface.c` had one file-scope `ciot_event_t` for every iface. `ciot_iface_send_event_type`, `ciot_iface_send_event_data` and `ciot_iface_process_data` wrote it and called the event handler from the caller's task, with no lock. An iface that delivers from its own task could have the bytes its handler was reading replaced by the event of another task.
* Seen on an ESP32 updating an nRF52840 coprocessor over UART with `ciot_dfu_nrf` while an HTTP client sent a request to the `ciot_http_server` about once a second. The HTTP server task wrote the request (12 bytes, a CIOT msg) over the bootloader response that the UART task was delivering to the DFU handler. The handler read the request as the response (`Invalid msg`), and the DFU ended in `CIOT_DFU_STATE_ERROR` + `CIOT_ERR_VALIDATION_FAILED`, with the coprocessor left in its bootloader. 4 of 4 transfers broke within seconds; without the requests, none.
* Added `event_buf` to `struct ciot_iface`: the buffer of the events the iface delivers; `NULL` (the default, e.g. from `calloc`) keeps the shared buffer. Set it with `ciot_iface_set_event_buf(iface, buf)`, or let the lib allocate it once with `ciot_iface_alloc_event_buf(iface)`; without memory the iface keeps the shared buffer (`include/ciot_iface.h`).
* The ifaces that deliver from their own task now get their own buffer: ESP32 UART with a decoder (allocated when its RX task is created), and the HTTP server and MQTT client on ESP32 and ESP8266 (allocated in `*_new`). Each costs one `ciot_event_t` (920 bytes on an ESP32 application with `CIOT_CONFIG_MSG_SIZE` 512). The other ifaces keep the shared buffer, as before (`src/esp32/ciot_uart.c`, `src/esp32/ciot_http_server.c`, `src/esp32/ciot_mqtt_client.c`, `src/esp8266/ciot_http_server.c`, `src/esp8266/ciot_mqtt_client.c`).
* Validated on the same ESP32 + nRF52840 device: 3 of 3 DFUs complete with an HTTP request every second during the transfer (each answered in 0.5 s or less), DFUs without requests still complete, and the MQTT client stays connected.
* Not covered yet: the nRF UART and USB deliver from interrupts and still use the shared buffer, and so do the status events of the ifaces without a buffer (e.g. `ciot_dfu_nrf` state events). An iface with its own buffer still shares it between its own task and the task that starts or stops it: on ESP32, `ciot_uart_start` sends `STARTED` from the caller while the RX task may be delivering a frame, as before with the shared buffer.
* Tests: an event delivered by another iface while a handler runs leaves that handler's bytes untouched; ifaces without a buffer share one; the buffer is allocated once (`tests/common/ciot_iface_event_buf_test.c`).

**Example NVS persistence:**

* Wired the existing NVS storage instance into CIOT Core in ESP32 and ESP8266 examples so save/load/delete configuration requests have storage.

**Core interface capacity and busy state:**

* Bound CIOT info/status interface arrays to generated capacity while preserving per-interface state for larger registered lists, and release request state on synchronous processing failures, with regression coverage.

**HTTP server endpoint reconfiguration:**

* Made reapplying the same HTTP endpoint idempotent and close the old listener before binding a changed endpoint.

**Linux and ESP8266 platform source selection:**

* Selected Linux and ESP8266 platform sources correctly and loaded ESP-IDF sdkconfig before target detection.

**ESP32-S3 Ethernet gating:**

* Restricted the classic ESP32 internal EMAC implementation to ESP32 targets so ESP32-S3 builds correctly use Wi-Fi without internal-EMAC code.

**Desktop device validation interfaces:**

* Added Modbus UART/client/TCP server, HTTP client, socket, and probe scaffolding to the desktop device validation example.

**Start: an interface that already started no longer replaces the ack of the one being started:**

* `ciot_start` brings the ifaces up one by one and waits in `receiver.event` for the ack of each, up to `CIOT_CONFIG_START_TIMEOUT_SECS` (5 s). Any event of any iface was written there while starting. An iface that already started can still send events on its own: on nRF52840, the USB sends one per step of the enumeration with the host. One of them replaced the `STARTED` of the BLE iface, sent from inside its start, and the start waited the whole 5 s for it; the core ignored every message until about 6.5 s of uptime. While starting, events of an iface other than the one being started now don't touch `receiver.event` (`src/core/ciot.c`). The starter never delivered them anyway.
* nRF USB (`src/nrf/ciot_usb.c`): driver events with no ciot meaning (reset, suspend, resume, started, state changed) are no longer sent to the core as `CIOT_EVENT_TYPE_UNKNOWN` events.
* Checked with a debugger on an nRF52840 (BLE, USB and UART ifaces): no start timeout, and the core starts at 2 s of uptime (before: 6 s, waiting for the BLE ack). On an ESP32 gateway, the start and the application handlers are unchanged.
* Tests: an iface that already started sends an `UNKNOWN` event and a `STARTED` while another one starts; the start goes on, and the application gets the `STARTED` of the iface being started once, with its iface and data (`tests/common/ciot_starter_test.c`).

**Decoder reset: a frame cut in the middle no longer takes the next frame:**

* Added `ciot_decoder_reset(decoder)` and the `reset` member of `struct ciot_decoder`: drops the frame being decoded, so the next byte is read as the start of a new frame. The `s` decoder (`{` + size + payload + `}`) and the SLIP decoder implement it; `ciot_decoder_slip_reset` stays (`include/ciot_decoder.h`, `src/common/ciot_decoder_s.c`, `src/common/ciot_decoder_slip.c`).
* The `s` decoder has no resync: after the first bytes of a frame (start char and size), it reads the next bytes as that frame's payload. When the other side resets in the middle of a frame (seen on an ESP32 + nRF52840 gateway when the nRF resets into its bootloader on `INIT_DFU`), the next valid frame was read as the rest of the cut one and lost. The application can call `ciot_decoder_reset` when it knows the stream restarted (e.g. after resetting the other device).
* ESP32: `UART_BREAK`, `UART_FRAME_ERR`, `UART_FIFO_OVF` and `UART_BUFFER_FULL` already flushed the input; they now also reset the iface decoder, whose partial frame lost its rest in the flush (`src/esp32/ciot_uart.c`).
* Added `ciot_uart_drop_rx_frame(uart)`: drops the frame the iface decoder is reading, in order with the received bytes, where they are decoded. ESP32: an event in the UART driver queue, handled by the UART task after the `UART_DATA` events already queued (nothing received is discarded, and no other task touches the decoder). nRF: a reset with the UART interrupt masked. Windows: a direct reset (bytes are decoded in `ciot_uart_task`). Linux, ESP8266 and default: `CIOT_ERR_NOT_IMPLEMENTED`, as their other UART functions (`include/ciot_uart.h`, `src/*/ciot_uart.c`). The application calls it after resetting the device on the other side.
* Tests: a cut frame takes the next frame without a reset; after `ciot_decoder_reset` the next frame decodes; the generic reset reaches the SLIP decoder; a NULL decoder returns `CIOT_ERR_NULL_ARG`, and a decoder without `reset` returns `CIOT_ERR_NOT_IMPLEMENTED` and keeps its frame.

**nRF DFU: new session on an open iface (#106):**

* Added `ciot_dfu_nrf_reset(self)`: ends the current session without closing the transport iface. It clears the session state (states, counters, CRC, current object, the ping retry, the SLIP decoder) and releases the iface event handler, so the next `ciot_dfu_nrf_start` begins a new session on the iface that is still open. `ciot_dfu_nrf_stop` now runs the same reset and then closes the iface, as before (`include/ciot_dfu_nrf.h`, `src/common/ciot_dfu_nrf.c`).
* Use it between sessions on the same link, e.g. after a ping-only session (`ciot_dfu_nrf_set_test_mode`), which ends in `COMPLETED` with the iface open. Until now the only way to start again was `ciot_dfu_nrf_stop`, which on ESP32 deletes the UART driver (`uart_driver_delete`); the next start installs it again. On an ESP32 with an nRF52840 bootloader on UART0, every session after a delete + reinstall got no bytes back (ping sent, 0 bytes received, `CIOT_ERR_TIMEOUT`), while sessions that kept the driver installed all got the ping response.
* `ciot_dfu_nrf_start_bootloader` now sets the SLIP decoder and opens the DFU iface before it sends `INIT_DFU`, so the line is idle when the bootloader starts. On ESP32, `uart_driver_delete` disables the TX output, and the DFU UART was only installed again 1.5 s after `INIT_DFU` (in `ciot_dfu_nrf_start`). The first session after the UART was closed (after `ciot_dfu_nrf_stop`, or at the end of a full DFU, where the lib calls it) got no bytes from a bootloader started on that undriven line. Sessions with the UART already open (first one after boot, with UART0 still driven by the console, or after `ciot_dfu_nrf_reset`) were not affected (`src/common/ciot_dfu_nrf.c`).
* When `INIT_DFU` goes over the DFU iface itself (one link shared with the application), `ciot_dfu_nrf_start_bootloader` doesn't touch it: the link keeps the application's handler, framing and config, and `INIT_DFU` goes out in the application's framing, as before. Only `ciot_dfu_nrf_start` switches it to SLIP.
* On nRF, `ciot_uart_start` on a UART that is already open now sends `STARTED` again, as the ESP32 and Windows UARTs do. `ciot_dfu_nrf_start` waits for this event before the ping. On an nRF host with the link opened by `ciot_dfu_nrf_start_bootloader`, the session would otherwise stay in `IDLE` forever (`src/nrf/ciot_uart.c`).
* `ciot_dfu_nrf_start_bootloader` releases a session handler left on the iface before opening it, so the `STARTED` of that open can't move a stale session to the ping. If the iface can't be opened yet, it logs a warning and still sends `INIT_DFU`; `ciot_dfu_nrf_start` opens it, as before.
* `ciot_dfu_nrf_start` resets the SLIP decoder and clears `status.code` and `status.image_written` of the previous session. With the link already open, bytes received before the session (e.g. while the device resets into the bootloader) were kept by the decoder and prefixed to the ping response.
* Validated on an ESP32 + nRF52840 gateway: ping-only sessions 3 in a row, a full DFU at boot followed by ping-only sessions without restarting the ESP32 (3 times), and full DFUs of 86884 and 92532 bytes.
* The first ping refused with `OP_CODE_NOT_SUPPORTED` is now retried once per session. `ping_refused` was never cleared, so the retry was allowed only once per `ciot_dfu_nrf_t`.
* Added `ciot_decoder_slip_reset(decoder)`: drops a partially decoded frame; it returns `CIOT_ERR_INVALID_TYPE` for a decoder that is not SLIP. The DFU reset uses it, so a frame cut at the end of a session no longer corrupts the first response of the next one (`include/ciot_decoder_slip.h`, `src/common/ciot_decoder_slip.c`).
* Tests: `tests/common/ciot_dfu_nrf_test.c` (link opened before `INIT_DFU`, bytes before the session dropped, `INIT_DFU` sent when the open fails, left-over handler released, shared link left alone, reset vs stop on a mock iface, ping retry per session, partial frame) and `test_ciot_decoder_slip_reset_drops_partial_frame`.
