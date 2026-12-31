# ciot_c Release

### Changes

**nRF52840 dongle: testbench over USB (#176):**

* New `examples/testbench/nrf/pca10059`, with SoftDevice S140, the API on the USB CDC port, and a memory layout that keeps the USB bootloader of the board (`docs/testbench.md`).
* Optional `CIOT_CONFIG_SYS_DFU_RESET_PIN`: `INIT_DFU` drives this pin low instead of using `GPREGRET`, for boards whose bootloader only starts after a pin reset and have a pin wired to it. Without it nothing changes (`src/nrf/ciot_sys.c`).
* The nRF makefile takes the board, chip, SoftDevice and linker script from variables. The PCA10040 image does not change (`examples/nrf/pca10040/armgcc/Makefile`).
* The pipeline builds the new target (`.github/workflows/pipeline.yml`, `docs/ci.md`).

**UART driver and testbench for ESP8266 (#164):**

* The UART interface works on ESP8266: start, stop, send, receive, status and line errors. Before, every operation returned `ERR_NOT_IMPLEMENTED` (`src/esp8266/ciot_uart.c`).
* The pins are fixed by the chip, and any other value is answered with `ERR_INVALID_ARG`: UART 0 on 1/3 or, swapped, 15/13; UART 1 only sends, on GPIO 2. Flow control only works on UART 0 with its default pins, and RS-485 is not supported.
* The testbench also builds for ESP8266 (`examples/testbench/esp8266`, `docs/testbench.md`), and the pipeline builds it (`.github/workflows/pipeline.yml`, `docs/ci.md`).
* CMake builds report the ESP8266 hardware type in the SYS info. Before, they reported ESP32 (`include/ciot.h`, `src/common/ciot_sys_base.c`).

**SYS info: a restart by software is reported as such on ESP8266 (#175):**

* The chip reports it as a reset by the RST pin. The SYS interface now marks its own restarts in RTC memory, so they appear as a software reset and no longer count as abnormal (`src/esp8266/ciot_sys.c`). The restart after an OTA update is not marked yet.

**HTTP server on ESP8266: a message the Core does not take is answered at once (#173):**

* The answer is `503` with `Retry-After` when the Core is busy, `400` for a message that does not decode and `500` for any other error, as on ESP32. Before, the client got `408` after 15 s, and the requests behind it waited too (`src/esp8266/ciot_http_server.c`).
* A response larger than the response buffer is truncated, as on ESP32. Before, it was written past the end of the buffer (`src/esp8266/ciot_http_server.c`).

**HTTP server: the status follows the server on ESP32 and ESP8266 (#167):**

* The status is `STARTED` after a start, `STOPPED` after a stop and `ERROR` after a start that failed, as on Mongoose. A failure is answered with `ERR_FAIL`, not with an ESP-IDF code that the protocol does not have. Before, it was always `STOPPED`. When a server is already running and a new configuration is rejected, it keeps running, and the status and the configuration stay the ones in use (`src/esp32/ciot_http_server.c`, `src/esp8266/ciot_http_server.c`).
* A stop sends the `STOPPED` event, so the request is answered, and a stopped server can be started again or stopped twice. Before, the event was missing and the old handle was kept (`src/esp32/ciot_http_server.c`, `src/esp8266/ciot_http_server.c`).
* A stop request to a server that is already stopped is answered, also on Mongoose (`src/mg/ciot_http_server.c`, `tests/common/ciot_http_server_test.c`).

**Core: an MQTT configuration request is always answered without an application handler (#169):**

* When the application sets no event handler on the Core, `INTERNAL`, `DATA` and `CUSTOM` (without proxy) events now end at the Core. Before, they took the receiver, and one that arrived before the next `ciot_task()` replaced the event that answers a pending request: the requester of an MQTT configuration got no answer when `SUBSCRIBED` came right after `STARTED`. Applications with a handler are not affected (`src/core/ciot.c`, `tests/common/ciot_busy_test.c`).

**SYS info: build and device identifiers (#150):**

* New `build_id` and `device_id` fields in the SYS info, so a client can confirm which build is running and tell two equal boards apart. Older clients ignore them, and an empty field is not sent. They need the matching `ciot_protos` change (`src/protos/ciot/proto/v2/sys.pb.*`, `scripts/ciot/proto/v2/sys_pb2.py`).
* `build_id` comes from the optional `CIOT_CONFIG_BUILD_ID`. The CMake projects and the nRF makefile set it from `CIOT_BUILD_ID` (`common/Common.cmake`, `examples/nrf/pca10040/armgcc/Makefile`).
* `device_id` is the base MAC address on ESP32 and ESP8266, `DEVICEID` on nRF52, and empty on Windows and Linux (`src/*/ciot_sys.c`).
* `ciot_sys_get_info` returns the same content as an info request; before, it left `has_features` unset (`src/common/ciot_sys_base.c`).

**Testbench firmware for automated tests (#149):**

* New `examples/testbench` for Windows, Linux, ESP32, ESP32-S3 and nRF52 PCA10040. It registers the interfaces of the target, starts only the UART behind the USB connection (a local HTTP server on Windows and Linux), and leaves every other configuration to the CIOT API (`docs/testbench.md`).
* On ESP32 the log lines go through the UART driver, so they do not split the CIOT frames sent on the same UART (`examples/testbench/main.c`).
* ESP32 and ESP32-S3: the optional `sdkconfig.network` build joins the Wi-Fi network and starts the HTTP server at boot, for boards whose UART 0 is not reachable. The default build does not change (`examples/testbench/esp32`, `examples/testbench/main.c`, `docs/testbench.md`, `.github/workflows/pipeline.yml`).
* The interface logger cuts a tag or message that does not fit in the log message. A tag of 16 characters or more wrote past its field (`src/common/ciot_logger.c`).
* The nRF makefile accepts `EXAMPLE_DIR` and `APP_DIR`, so another example can reuse it. Its own build does not change (`examples/nrf/pca10040/armgcc/Makefile`).
* The pipeline builds the testbench for every target it supports (`.github/workflows/pipeline.yml`, `docs/ci.md`).
* nRF52: `ciot_timer_millis` was missing, so an application that calls `ciot_gpio_task` did not link. It has a resolution of 125 ms (`src/nrf/ciot_timer.c`).

**Examples: Wi-Fi station settings out of the tracked sources (#151):**

* The `device`, `esp32`, `esp8266`, `mbus_client`, `mbus_server` and `platformio` examples read the network they join from `examples/common/wifi_settings.h`, which has no network by default. Real values go in `examples/common/wifi_settings.local.h`, ignored by Git, copied from `examples/common/wifi_settings.local.example.h` (`docs/examples.md`).
* The examples build without the local file, with the Wi-Fi station disabled, and no longer join a network until it is created. Settings saved in the device still win over the compiled ones (`docs/examples.md`). The `mbus_client` and `mbus_server` examples no longer join the demo access point by default.

**CI: builds and tests required before merge and release (#142, #51):**

* Pull requests to and pushes on `develop`, `release` and `main` build the desktop targets on Linux and Windows, run the CTest suite on both, and compile the ESP32, ESP8266 and nRF52 PCA10040 examples with pinned SDKs. `Required checks / all` aggregates the results (`.github/workflows/pipeline.yml`, `docs/ci.md`).
* The tag and the release are created only after that check passes on the pushed commit. A rerun does not duplicate them, and a tag that exists on another commit or a malformed `CIOT_VER` fails the job (`.github/workflows/pipeline.yml`).
* The desktop build works on Linux: `CMakelists.txt` files renamed to `CMakeLists.txt`, and `mbus_server` has a Linux target (`examples/mbus_server/main/CMakeLists.txt`, `examples/mbus_server/main/target.h`).
* The `proxy` and `sparkplugb` examples link again: they enable Modbus, which needs `CIOT_CONFIG_FEATURE_SOCKET` (`examples/proxy/ciot_custom_config.h`, `examples/sparkplugb/ciot_custom_config.h`).
* CTest finds `ciot_tests` from the root build, and `make test` no longer uses absolute Windows paths (`CMakeLists.txt`, `Makefile`).
* The branch must be up to date before merge only on `develop`, so promotions to `release` and `main` are not blocked by their own merge commits. How to bring a hotfix back from `main` is documented (`docs/ci.md`).

**SYS reset reason and reset count: filled on nRF52, no RTC garbage on ESP32/ESP8266 (#130, also in `v0.28.0.10`):**

* nRF52: `reset_reason` and `reset_count` were always 0. `ciot_sys_new` now reads `RESETREAS` and clears it (directly while the SoftDevice is disabled, through `sd_power_reset_reason_get`/`_clr` when it is enabled), so each boot reports only its own cause. The raw mask goes to `reset_reason` (`RESETPIN` 0x1, `DOG` 0x2, `SREQ` 0x4, `LOCKUP` 0x8, `OFF` 0x10000...); power-on and brownout leave it at 0. Read in `ciot_sys_new`, so the fields are filled even when the SYS interface has no config and is never started (`src/nrf/ciot_sys.c`).
* nRF52: `reset_count` counts every reset since power-on, software and pin resets included, in `ciot_sys_noinit` (`uint32_t` magic + `uint32_t` count, 8 bytes) placed with `CIOT_CONFIG_SYS_NOINIT_ATTR`, by default `__attribute__((section(".noinit")))`. It is zeroed when `RESETREAS` is 0 or the magic is invalid. The application linker script must provide a `.noinit` section outside the RAM the bootloader uses (the nRF5 SDK `nrf_common.ld` has none, and GNU ld then places it right after `.bss`, where a Secure DFU bootloader overwrites it); with the section in the wrong place the count stays at 1.
* ESP32 and ESP8266: the RTC counter was an `int` zeroed only on `ESP_RST_POWERON` and `ESP_RST_SW`, so a first boot reported as brownout (slow supply ramp) started from whatever the RTC RAM held (e.g. `reset_count` 563472228). It is now a `uint32_t` with a magic value, also in `RTC_NOINIT_ATTR`, and is zeroed when the magic is invalid, whatever the reset reason. Zeroing on `POWERON`/`SW` is unchanged (`src/esp32/ciot_sys.c`, `src/esp8266/ciot_sys.c`).
* Meaning per platform and the `.noinit` requirement documented in `include/ciot_sys.h`.

**MQTT client (ESP32): optional network timeout, default unchanged (#128):**

* New opt-in `CIOT_CONFIG_MQTT_CLIENT_NETWORK_TIMEOUT_MS`. When the application defines it, the ESP-IDF client sets `.network.timeout_ms` to it. When it is not defined (the default), the library does not set it and esp-mqtt's default of 10 s applies, as before. A value of 0 or less is a build error, because ESP-IDF would replace it with its 10 s default (`include/ciot_mqtt_client.h`, `src/esp32/ciot_mqtt_client.c`).
* What the timeout does, with any value (default included): a QoS 0 publish writes in the caller's task, so when the broker stops acking without a reset (link loss, blackhole, broker host gone) the send buffer fills and a publish waits until a write times out. Then esp-mqtt aborts the connection (`MQTT_EVENT_DISCONNECTED`, then reconnect) and later publishes fail fast with `CIOT_ERR_INVALID_STATE` until it reconnects. When the connection makes no progress, a publish blocks for about 1–2× the timeout (waiting for the MQTT task, then its own write): up to about 20 s with the 10 s default, so the caller's task watchdog must be longer than that (itc_pd_fw uses 30 s). The timeout applies to each socket write, not to the whole publish: esp-mqtt keeps writing while each write sends some bytes, so on a slow link that is still alive a publish can take longer. A publish that does not block is tracked in #137.
* The same timeout bounds the connect, but not the DNS lookup of the broker host (`getaddrinfo` uses the lwIP DNS timeouts). With a TLS broker it bounds the TCP connect and each wait for the broker during the handshake, not the whole handshake: esp-mqtt runs the handshake on a blocking socket (`esp_tls_conn_new_sync`), so the crypto time is not counted. Example, PD gateway (ESP32-S3 at 160 MHz) with an app that sets 2000 ms: a TLS connect to an ECDSA broker took 3.5 to 4.1 s from start to `MQTT_EVENT_CONNECTED` and worked. Set a value larger than the longest time the broker can take to answer one handshake step.
* Stack: on ESP-IDF the write that times out aborts the connection from the caller's task, so the `MQTT_EVENT_DISCONNECTED` handling and the CIoT event chain run on the task that called `ciot_mqtt_client_publish()`, not on the MQTT task. This holds for any timeout; a task watchdog shorter than the block above fires first and hides it. Give that task enough stack: on the PD gateway (app timeout 2000 ms) it peaked at 3.69 KB on this path (abort during the PD's 10 s `/state` publish, its deepest caller; about 2.96 KB in normal use) and overflowed a 3584-byte main task stack; itc_pd_fw raised it to 6144 bytes (`include/ciot_mqtt_client.h`).
* Memory after an abort, with any timeout: the socket is closed with unsent data, so lwIP keeps its PCB (FIN_WAIT_1) and the queued data, up to `CONFIG_LWIP_TCP_SND_BUF_DEFAULT`, until it stops retransmitting (`CONFIG_LWIP_TCP_MAXRTX`). Example, PD gateway with an app that sets 2000 ms (send buffer 5760, MAXRTX 12, `CONFIG_LWIP_MAX_ACTIVE_TCP` 16): each abort held about 4.7 KB for 22 to 29 min; 14 aborts in 10 min took free heap from 200.8 KB to 131.9 KB and every reconnect still worked. Each abort also holds one of the active TCP PCBs for that time; when they are all in use, lwIP frees the oldest FIN_WAIT_1 PCB for a new connection, so the limit on a link that drops faster than lwIP frees them is heap, not PCBs (`include/ciot_mqtt_client.h`).

**HTTP client: same `error`/`http_status` on Mongoose and ESP-IDF (#126):**

* `http_status` is 0 whenever no status line was received. ESP-IDF reported 65535 after a timeout or a dropped connection, because `esp_http_client` sets the status to -1 before reading the headers (`src/esp32/ciot_http_client.c`).
* A connection closed or reset before the status line is `CIOT_ERR_CONNECTION` on ESP-IDF too: `ESP_ERR_HTTP_FETCH_HEADER` (no status line) and `ESP_ERR_HTTP_WRITE_DATA` (write failed: closed/reset, or the send timed out) fell through to `CIOT_ERR_TRANSPORT`. A failure after the status line (body closed early or stalled) is `CIOT_ERR_INVALID_RESPONSE` with the received status (`src/esp32/ciot_http_client.c`).
* Mongoose: a deadline reached before the connection completes (DNS, Windows SYN retries on a refused port) is `CIOT_ERR_CONNECTION` instead of `CIOT_ERR_TIMEOUT`, and a body that stalls or ends early after the headers keeps the received status with `CIOT_ERR_INVALID_RESPONSE` instead of `CIOT_ERR_TIMEOUT`/0 (`src/mg/ciot_http_client.c`). These cases now end in `CIOT_HTTP_CLIENT_STATE_ERROR` instead of `CIOT_HTTP_CLIENT_STATE_TIMEOUT` (a stalled body, a refused port on Windows, a DNS deadline).
* ESP-IDF: redirects are no longer followed (`disable_auto_redirect`), so a 3xx ends with `DONE` and its status, as on Mongoose. Before, `esp_http_client` sent the request again to the `Location` host, and a 3xx without `Location` was an error. A 401 stays an exception, because `esp_http_client` handles it itself: an unsupported scheme, no `WWW-Authenticate` or Basic/Digest disabled is `CIOT_ERR_TRANSPORT`/401 before the body; Basic/Digest without valid credentials is retried until the limit (10), then `CIOT_ERR_TRANSPORT`/401; with valid credentials it is the result of the authenticated retry. Each retry starts the response body over, so it no longer holds the 401 bodies read before it (`src/esp32/ciot_http_client.c`, `docs/http-client.md`).
* ESP-IDF: a body without `Content-Length` nor `Transfer-Encoding` that ends with a clean close is a full response (`DONE`), as on Mongoose. `esp_http_client` reads it as chunked and returned `ESP_ERR_HTTP_INCOMPLETE_DATA`, so it was `CIOT_ERR_INVALID_RESPONSE` (`src/esp32/ciot_http_client.c`).
* ESP-IDF: such a body that stalls is `CIOT_ERR_INVALID_RESPONSE` with its status, no longer `DONE` with a partial body. On a read timeout `esp_http_client` passes zero bytes to its parser, which ends the body, and `perform()` returned `ESP_OK`. A success without `Content-Length` nor `Transfer-Encoding` is now taken as that stall; 1xx, 204 and 304 stay `DONE` (`src/esp32/ciot_http_client.c`).
* ESP-IDF: a connection reset or closed while the request body is written is `CIOT_ERR_CONNECTION`, not `CIOT_ERR_TRANSPORT`. `esp_http_client_send_post_data()` returns the negative transport result there (`ESP_FAIL`) instead of `ESP_ERR_HTTP_WRITE_DATA`. A negative result after the request headers were sent and before any response is classified so; a 401 handled by `esp_http_client` keeps its result (`src/esp32/ciot_http_client.c`).
* Documented: on both backends the status counts as received only with the whole header block, so a response that stops inside its headers is `CIOT_ERR_TIMEOUT` or `CIOT_ERR_CONNECTION` with `http_status` 0. On ESP-IDF, `timeout` bounds each read and write, not the request: a body that trickles in keeps the request (and `CIOT_ERR_BUSY`) going (`docs/http-client.md`).
* Tests: a close-delimited body that stalls, headers cut before their end (stall and close), and a reset while the request body is sent (`tests/common/ciot_http_client_test.c`).
* The contract is documented in an "Errors and status" table (`docs/http-client.md`). Tests: refused, DNS failure, FIN and RST before the response, short `Content-Length`, mid-body stall, `503`, close-delimited body, and `http_status` asserts on timeout and truncation (`tests/common/ciot_http_client_test.c`).

**Core: ack events no longer block requests; HTTP servers answer rejected messages (#124):**

* An ack event (`STARTED`, `STOPPED`, `DONE`, `ERROR`) of an iface with no request pending on it waits in its own slot and reaches the application from the next `ciot_task()`. It no longer takes the receiver, so the Core does not go busy for it: a request arriving meanwhile (e.g. from the HTTP server) is taken instead of dropped, and the ack is not dropped while the Core is busy. While the slot is in use, the next ack takes the receiver as before. New option `CIOT_CONFIG_EVENT_SLOT` (one `ciot_event_t` of RAM), on by default and off on nRF (`include/ciot.h`, `src/core/ciot.c`).
* The ESP32 and Mongoose HTTP servers answer a message the Core did not take right away: `503` with `Retry-After: 1` when busy, `400` when it does not decode, `500` otherwise. Before, the ESP32 server waited `CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS` (30 s) for a response that never came, blocking every request behind it, and Mongoose sent none (`src/esp32/ciot_http_server.c`, `src/mg/ciot_http_server.c`).
* Tests: ack without pending request, request after an ack, ack while busy, slot in use, and a `503` from the Mongoose server (`tests/common/ciot_busy_test.c`, `tests/common/ciot_http_server_test.c`).
* Review fixes: the sender publishes the slot's `ready` flag with a release store (`ciot_flag_set`) instead of the acquire-only test-and-set, so on the GCC/Clang path the event copied before it is visible to `ciot_task` (`src/core/ciot.c`). The Mongoose rejection clears `is_resp` after the response, so the connection takes the next request and honors `Connection: close` (`src/mg/ciot_http_server.c`). Test: two pipelined requests to a busy Core both get a `503`.

**ESP32 static IP: DNS `0.0.0.0` means no DNS, and a rejected Ethernet config no longer leaves the driver stopped (#134, also in `v0.28.0.9`):**

* `ciot_tcp_set_ip_cfg` no longer calls `esp_netif_set_dns_info` when the configured DNS is `0.0.0.0`; it applies the IP, gateway and mask and logs `DNS 0.0.0.0: DNS not set` (WARN). ESP-IDF 5.x rejects an any DNS address with `ESP_ERR_ESP_NETIF_INVALID_PARAMS`, so a static IP config without DNS failed to start. Applies to Ethernet, WiFi STA and the DHCP server mode, which share the function (`src/esp32/ciot_tcp.c`). The code doesn't clear a DNS server set before (e.g. by a previous DHCP lease); on Ethernet, after the driver restart, names no longer resolved on the bench (`getaddrinfo() returns 202`).
* `ciot_eth_start` stopped the driver before applying the new config and returned on the first error, leaving the Ethernet stopped until a reboot. It now keeps a copy of the previous config: when the driver was running and the new config is rejected, it applies the previous one again and restarts the driver (`Config rejected (err N), restoring the previous one`; if that fails too, `Previous config failed too ... ethernet stopped`). The original error is still returned to the caller, and `get_data CONFIG` shows the config in use. On a first start (boot) or after a stop there is no running config to go back to, so the requested config stays stored, as before (`src/esp32/ciot_eth.c`).

**HTTP client: portable bounded requests and complete response metadata (#109):**

* Added one asynchronous request/response contract for Mongoose and ESP-IDF. Requests support GET, POST, PUT, PATCH and DELETE with complete URL, timeout, binary/text body, custom Content-Type and additional headers; `Content-Length` is sent explicitly (`include/ciot_http_client.h`, `src/common/ciot_http_client_base.c`, `src/mg/ciot_http_client.c`, `src/esp32/ciot_http_client.c`).
* Request, response and header buffers are compile-time configurable and independent from `CIOT_CONFIG_MSG_SIZE`. Oversized data is rejected before copy/send, and request contents are copied before the API returns.
* Responses expose HTTP status, received/advertised size, completeness and truncation. Complete non-2xx responses use `DONE`; timeout, transport/protocol errors and truncation use `ERROR`; each accepted request has one terminal event. Cancel/stop uses a generation token to reject stale backend callbacks.
* Implemented `process_req()` for both `HttpClientReqSend` and public header configuration, and extended `HttpClientStatus` with response metadata while keeping existing protobuf tags (`ciot_protos/ciot/proto/v2/http_client.proto`, `src/protos/ciot/proto/v2/http_client.pb.*`).
* Added host Mongoose integration tests for POST headers/body, explicit `Content-Length`, non-2xx responses, timeout, truncation, reuse and bounds, plus ESP-IDF compile validation (`tests/common/ciot_http_client_test.c`, `docs/http-client.md`).
* Review fixes: the URL and the Content-Type are checked for CR/LF (and the URL for spaces and control characters) before copy, so they cannot inject headers or a second request (`src/common/ciot_http_client_base.c`). Status metadata is reset with each new request and on `stop()`. Through CIoT Core, `SET_HEADER` and an idle `STOP` are answered right away. New `ciot_http_client_get_request_id()` lets an application tell its own completion from a later request on the same client (`include/ciot_http_client.h`).
* Mongoose: the connection is published on `MG_EV_OPEN`, so a synchronous `CONNECT` is no longer dropped; every terminal path drops the stored connection before Mongoose frees it (no use after free on `stop()` after a timeout); `expected_size` stays zero without `Content-Length`; the response capacity is enforced while the body arrives, so a large or chunked response is never buffered whole (`src/mg/ciot_http_client.c`).
* ESP-IDF: `stop()` no longer calls `esp_http_client_cancel_request()` from another task. It flags the cancellation under a lock; the worker owns the handle and checks the flag before any transport work, and a new request returns `CIOT_ERR_BUSY` before touching the buffers a cancelled worker still reads (`src/esp32/ciot_http_client.c`).
* Regenerated the Python bindings `scripts/ciot/proto/v2/http_client_pb2.py`/`.pyi` with the new `HttpClientCfg.content_type` and `HttpClientStatus` fields. Tests: CR/LF injection, chunked response and chunked overflow, status reset, Core synchronous replies, `stop()` after timeout.
