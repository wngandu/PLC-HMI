# PLC-HMI (Panlee ZX4D30NE01S-UR-4827)

ESP32-S3 firmware for a Panlee 480x272 HMI panel (no touch) that acts as a
**Modbus RTU master** over RS485, polling and commanding a separate PLC I/O
module (relay outputs K1-K4, analog inputs AI1-AI4, digital inputs DI0-DI3),
and displays everything on an LVGL dashboard titled "HMI-8Bit Curiosity".

This project is the **Modbus master** half of a two-board setup. The
**Modbus slave** it talks to is a PIC18F4550-based switch/relay I/O board -
its firmware lives in a separate repository:
[wngandu/PLC-PIC18F4550](https://github.com/wngandu/PLC-PIC18F4550). This
HMI is useless without that (or a protocol-compatible) slave on the other
end of the RS485 bus.

![PLC I/O board](img1.jpg)

## Hardware

- **MCU/board:** ESP32-S3 (QFN56, 8MB octal PSRAM, 16MB flash), Panlee
  `ZX4D30NE01S-UR-4827` panel (480x272 RGB LCD, **no touch controller**).
- **RS485 link to the PLC I/O module:** UART1, half-duplex, pins fixed by the
  board definition - TXD=GPIO0, RXD=GPIO39, RTS=GPIO38. 9600 baud, 8N1.
- **PLC slave (external module):** Modbus address `0x01`. Implements:
  - `0x03` Read Holding Registers - 5 registers: `[0-3]`=AI1-AI4,
    `[4]`=DI0-DI3 packed as bits 0-3 of one register. Its replies omit the
    trailing CRC (confirmed on real hardware - a slave-side quirk, not a bug
    in this master).
  - `0x01` Read Coils - `bit0`=K1 .. `bit3`=K4, reply *does* include a CRC.
  - `0x05` Write Single Coil - commands K1-K4 (addr `0x0000`-`0x0003`,
    value `0xFF00`=ON / `0x0000`=OFF); reply is the request echoed back
    verbatim.

## Requirements

- **ESP-IDF v5.3** (tested against commit `f0fc0e87`). Any 5.3.x patch
  release should work; other major versions are untested and the BSP's
  Kconfig has 5.0-era compatibility shims that may need revisiting.
- **Target chip:** `esp32s3`.
- **Toolchain:** whatever `idf.py` pulls in for that target (xtensa-esp-elf
  GCC 13.2.0 at last build) - installed automatically by the ESP-IDF
  installer/`install.ps1`, not something to install by hand.
- **Python:** the interpreter ESP-IDF's installer provisions for you (this
  checkout used `idf5.3_py3.13_env`). Don't point `idf.py` at a system
  Python.
- **QMSD-ESP32-BSP-master**, checked out as a **sibling directory** next to
  this project, i.e.:
  ```
  <some folder>/
    PLC-HMI/                  <- this repo
    QMSD-ESP32-BSP-master/    <- board support package (LVGL, screen/touch
                                  drivers, qmsd_utils, etc.)
  ```
  `CMakeLists.txt` resolves this path automatically via
  `${CMAKE_SOURCE_DIR}/../QMSD-ESP32-BSP-master` unless the environment
  variable `QMSD_8MS_PATH` overrides it.
- A serial port to the board's USB-Serial/JTAG interface (shows up as a
  `USB Serial Device`, e.g. `COM16` on Windows) for flashing/monitoring.

## Building and flashing

From a shell with the ESP-IDF environment loaded:

```powershell
# One-time per shell: load the ESP-IDF toolchain/env vars
& "$env:IDF_PATH\export.ps1"

# Build
idf.py -B build build

# Flash (replace COM16 with your port)
idf.py -B build -p COM16 flash

# Flash + open the serial console
idf.py -B build -p COM16 flash monitor
```

If `idf.py` isn't on `PATH` yet, source/dot-source `export.ps1` from your
ESP-IDF install first (on this machine: `C:\Espressif\frameworks\esp-idf`).
`idf.py set-target esp32s3` only needs to be run once if `sdkconfig` doesn't
already exist for this target (it does in this checkout).

## Code layout

```
main/
  main.c            app entry point: brings up the Modbus master, then the
                    QMSD board/GUI (qmsd_board_init -> gui_user_init).
  modbus_master.h   register/coil map, modbus_data_t snapshot struct, public API.
  modbus_master.c   Modbus RTU master: CRC16 (via qmsd_utils' crc16tablefast),
                    request framing, a 1s poll task, and modbus_write_coil().
  gui_dashboard.h
  gui_dashboard.c   LVGL v8 dashboard: K1-K4 relay LEDs, DI0-DI3 lamps,
                    AI1-AI4 bars, RS-485 link-status label. Refreshed by an
                    lv_timer every 500ms from modbus_master_get_data().
components/
  lvgl_widgets_demo/  stock LVGL demo widgets (lv_demo_widgets) - vendored,
                      unused by the current UI, kept for reference/testing.
```

### `modbus_master.c/.h`

- `modbus_master_init()` - configures UART1 for RS485 half-duplex at the
  pins/baud above and starts the polling task. No-ops with a logged error if
  the selected board has no RS485 pins defined.
- Polling task (every `MB_POLL_PERIOD_MS` = 1000ms):
  1. Reads all 5 holding registers (`0x03`) -> `ai[4]`, unpacks `di[4]`
     from the bitmask register.
  2. Reads coil status (`0x01`) -> `coil[4]` (real K1-K4 state).
  3. Publishes the result into `modbus_data_t` under a mutex, along with
     `link_ok` (false if either read failed/timed out).
- `modbus_write_coil(coil_index, on)` - sends `0x05` for K1-K4 (`coil_index`
  0-3) and verifies the exact-echo reply. Poll task's next Read Coils cycle
  confirms/corrects the resulting state - this function does not
  optimistically set local state itself.
- `modbus_master_get_data()` - takes a mutex-protected snapshot for readers
  (used by the GUI's refresh timer).
- A second mutex serializes all RS485 bus transactions (poll task and any
  future `modbus_write_coil()` caller) since the link is half-duplex and
  single-master.

### `gui_dashboard.c/.h`

- `gui_dashboard_create()` builds the screen once, from `gui_user_init()`
  (called by the QMSD BSP before its own GUI update task starts, so no
  locking is needed here).
- An `lv_timer` (500ms) is the only thing that touches the widgets
  afterwards; it runs inside the BSP's own `lv_task_handler()` call, which
  already holds `qmsd_gui`'s LVGL mutex, so no additional locking is
  needed in the callback either.
- Layout (480x272): title + link-status label at top, then three rows of
  4 columns each - relay LEDs (K1-K4), DI lamps (DI0-DI3), AI bars
  (AI1-AI4, scaled 0-255 to match observed live values; adjust
  `AI_BAR_MAX` if the vendor documents a different actual full-scale).

## Testing the slave directly from a terminal

You don't need this HMI's firmware running to exercise the protocol - a
terminal that can send raw hex over a serial port (e.g.
[RealTerm](https://sourceforge.net/projects/realterm/), "Send Numbers"
mode with `$`-prefixed hex bytes) wired to the RS485 bus at **9600 8N1**
talks to the slave ([wngandu/PLC-PIC18F4550](https://github.com/wngandu/PLC-PIC18F4550))
the same way this master does. All commands below are addressed to slave
`0x01` and were captured against the real board - note that this slave's
`0x03` replies omit the trailing CRC (a firmware quirk, not a spec
deviation on the request side), while its `0x05` and `0x01` replies do
include one.

### Write Single Coil (`0x05`) - control K1-K4

| Action | Send | Expect back |
|---|---|---|
| K1 ON  | `$01 $05 $00 $00 $FF $00 $8C $3A` | same 8 bytes, echoed verbatim |
| K1 OFF | `$01 $05 $00 $00 $00 $00 $CD $CA` | same 8 bytes, echoed verbatim |
| K2 ON  | `$01 $05 $00 $01 $FF $00 $DD $FA` | same 8 bytes, echoed verbatim |
| K2 OFF | `$01 $05 $00 $01 $00 $00 $9C $0A` | same 8 bytes, echoed verbatim |
| K3 ON  | `$01 $05 $00 $02 $FF $00 $2D $FA` | same 8 bytes, echoed verbatim |
| K3 OFF | `$01 $05 $00 $02 $00 $00 $6C $0A` | same 8 bytes, echoed verbatim |
| K4 ON  | `$01 $05 $00 $03 $FF $00 $7C $3A` | same 8 bytes, echoed verbatim |
| K4 OFF | `$01 $05 $00 $03 $00 $00 $3D $CA` | same 8 bytes, echoed verbatim |

### Read Coils (`0x01`) - real K1-K4 relay status

| Read | Send | Expect back |
|---|---|---|
| K1-K4 status | `$01 $01 $00 $00 $00 $04 $3D $C9` | `01 01 01 [coilByte] [CRC_lo] [CRC_hi]` - 6 bytes. `coilByte` bit0=K1, bit1=K2, bit2=K3, bit3=K4 (e.g. K2+K4 ON -> `0x0A`) |

### Read Holding Registers (`0x03`) - AI1-AI4 + DI0-DI3

**No trailing CRC on the reply** - the byte count tells you where the frame actually ends.

| Read | Send | Expect back |
|---|---|---|
| All (AI1-4 + DI-bits) | `$01 $03 $00 $00 $00 $05 $85 $C9` | `01 03 0A [AI1_hi][AI1_lo][AI2_hi][AI2_lo][AI3_hi][AI3_lo][AI4_hi][AI4_lo][DI_hi][DI_lo]` - 13 bytes, no CRC |
| AI1 only | `$01 $03 $00 $00 $00 $01 $84 $0A` | `01 03 02 [AI1_hi][AI1_lo]` - 5 bytes, no CRC |
| AI2 only | `$01 $03 $00 $01 $00 $01 $D5 $CA` | `01 03 02 [AI2_hi][AI2_lo]` - 5 bytes, no CRC |
| AI3 only | `$01 $03 $00 $02 $00 $01 $25 $CA` | `01 03 02 [AI3_hi][AI3_lo]` - 5 bytes, no CRC |
| AI4 only | `$01 $03 $00 $03 $00 $01 $74 $0A` | `01 03 02 [AI4_hi][AI4_lo]` - 5 bytes, no CRC |
| DI bitmask only | `$01 $03 $00 $04 $00 $01 $C5 $CB` | `01 03 02 [DI_hi][DI_lo]` - 5 bytes, no CRC. `DI` bit0=DI0 .. bit3=DI3 |

## Known limitations / assumptions

- **No touch input.** The panel has no touch controller, so the dashboard
  is currently read/visualize-only - nothing in the UI calls
  `modbus_write_coil()` yet. Wire a physical button to a spare GPIO (or
  another trigger) and call it to add real control.
- **Baud rate (9600) and AI full-scale (0-255)** were inferred from testing
  against the real slave, not from a vendor datasheet - re-verify if the
  PLC I/O module firmware changes.
- Register/coil addressing and the missing-CRC-on-0x03 behavior are specific
  to this particular slave's firmware; a different PLC I/O module may not
  share these quirks.
