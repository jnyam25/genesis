# Genesis ESP32 firmware

| Folder | Board | Job |
| --- | --- | --- |
| [`scanner-node/`](scanner-node/src/main.cpp) | ESP32 #1 (DevKit) | TCS34725 colour scanner. Maps yellow / green / blue to a configured recipe text in the barcode format; the PLC validates it unchanged. The same firmware can step a label applicator; this conveyor leaves that unwired |
| [`station-node/`](station-node/src/main.cpp) | ESP32 #2 (the MaxArm's controller) | Suction arm (lift a lid from the magazine and place it; the press cylinder seats it) + sort height sensor |
| [`lib/genesis_node/`](lib/genesis_node/src/genesis_node.h) | shared | Wi-Fi, Modbus TCP link to the PLC, PLC supervision, NVS settings, serial console, watchdog |

The Micro850 PLC makes every decision; the nodes execute its requests and report back. The protocol, settings, teach procedure and bench tests are in [docs/prototype/esp32.md](../docs/prototype/esp32.md).

## Build and flash

Install [PlatformIO](https://platformio.org/install) (free: the VS Code extension or `pip install platformio`), then:

```bash
cd firmware/scanner-node      # or station-node
pio run -t upload             # build and flash over USB
pio device monitor            # serial console, 115200 baud: type `help`
```

For clang-based editor diagnostics, generate PlatformIO's compile database from the repo root:

```bash
pio run --project-dir firmware/station-node -t compiledb
```

Use `firmware/scanner-node` instead for that project. The generated `compile_commands.json` is local to the project and ignored by git.

The first build downloads the ESP32 toolchain (a few minutes). If it fails with `HTTPClientError` and `CERTIFICATE_VERIFY_FAILED`, antivirus or a proxy is re-signing HTTPS: point `REQUESTS_CA_BUNDLE` at a PEM bundle that includes the Windows root certificates.

First boot: `set wifi_ssid …`, `set wifi_pass …`, `set plc_ip …` (and `set plc_port 5020` for the virtual PLC), then `reboot`. On the station node, check the servo-bus pins for your board (`bus_rx`, `bus_tx`, `bus_txen`, `bus_rxen`, `bus_echo`). The arm path ships with the defaults proven by the lid pick-up demo. Check it with `teach on`, `goto mag` and `path` before the first run (see [esp32.md](../docs/prototype/esp32.md) §4). A board flashed with an earlier build keeps its old pump, valve and bus pins in NVS; reset them as described there.

## Register map

`lib/genesis_node/src/genesis_registers.h` is generated from `twin/src/plc/tag-map.ts`. After changing the map, run `npm run tag-map` at the repo root and rebuild both nodes. `npm test` fails if the header is out of date.
