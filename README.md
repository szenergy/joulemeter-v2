# Joulemeter v2

Custom joulemeter and CAN bus datalogger panel for the **SZEnergy Team** Shell Eco-marathon cars. It is a core part of the team's testing stack, used on both cars.

## Features

This project consists of three main parts.

### 1. Joulemeter

The panel measures **voltage and current** with the two onboard **TI INA229** power monitors.
It calculates **power**, integrates **energy**, and sends the results to the car's **CAN bus**.

### 2. CAN bus data logger

The PCB has a **micro-SD card slot**. The panel stores **every CAN message** seen on the bus on the card.

- When the car powers up, the logger creates a **new file named with a timestamp from the RTC**.
- Every stored message also gets a timestamp.
- Logging must be **fault tolerant**. The board can lose power at any moment when the car is switched off.
  For this reason, data is stored in a **raw (binary) format** that survives an unexpected power cut, with at most the last few
  milliseconds lost and no corruption of earlier data.

### 3. USB access & web app

The board's **USB-C port** gives easy access to the recorded data and enables **real-time CAN monitoring**.

The client is a **web app (PWA)**, so anyone on the team can use it without installing anything:
**https://szenergy.github.io/joulemeter-v2/**

The web app:

- communicates with the Joulemeter over USB (Web Serial, desktop Chrome or Edge),
- lists, downloads and saves log files from the SD card, also while the car is logging,
- shows live CAN traffic, decoded with the car's DBC file, and live joulemeter values,
- exports logs as decoded CSV or xlsx, raw CSV / candump, or the original binary file,
- sets the panel's RTC from the computer's clock,
- works offline once it has been opened, with no time limit. Wait for "Ready for offline use" at the bottom of the page on the first visit.
  On computers used at the track, install it from the browser's address bar, so the browser is less likely to delete it when the disk is nearly full.

---

## Hardware

The schematic and the datasheets are not in this repository.

- **MCU:** STM32L452CEU6 with a 16MHz HSE crystal
- **Power:** TPSM365 buck for 48V operation + LP38690 LDO for USB 5 V
- **CAN bus:** TCAN334 transceiver
- **Measurement:** 2 × INA229 sensors, one on the high side and one on the low side, each with a 5 mΩ 4-terminal shunt (RS1, RS2)
- **Debug:** Tag-Connect TC2030 SWD + 3 LEDs

## Repository layout

```
joulemeter_firmware/          STM32CubeIDE project
├── joulemeter_firmware.ioc   CubeMX configuration (source of truth for pins/clocks/peripherals)
├── Core/Src/main.c           CubeMX-generated init; calls User_Init() / User_Loop()
├── Core/Src/user_main.c      Application: 20 Hz scheduler, CAN setup, energy CAN frame, error handling
├── Core/Src/user_ina229.c    Configuration and reading of the two INA229s, power/energy integration
├── Core/Src/user_can.c       CAN RX interrupt and timestamped ring buffer, CAN TX
├── Core/Src/user_logger.c    SD card logger: sessions, block pool, file creation, raw sector writes
├── Core/Src/user_logfmt.c    Log block and record format (pure C, reference for the decoders)
├── Core/Src/user_sd.c        SD card SPI driver (DMA, multi-block reads)
├── Core/Src/user_usb.c       USB link: requests, live streams, file downloads
├── Core/Src/user_usbproto.c  USB packet format (pure C, ported to TypeScript in the web app)
├── INA229/                   Third-party INA229 SPI driver (github.com/neuphil/INA229_driver)
├── FATFS/                    Filesystem glue library
├── USB_DEVICE/               USB CDC (virtual COM port) device stack
└── Middlewares/, Drivers/    ST HAL, USB device library, FatFs
tests/                        Host tests (`make`): pure C modules, decoder, and the SD / logger / USB code on a simulated panel
webapp/                       Web app (TypeScript, React, Vite, bun)
tools/jmlog_decode.py         SD log → candump text or CSV (Python 3, standard library only)
```

### Working on the web app

It needs [bun](https://bun.sh), and gcc and make for the simulated panel. In `webapp/`:

- `bun install`, then `bun run dev` starts the app in development mode.
- `bun run sim` starts the **simulated panel**: the real firmware code on the PC, with a simulated SD card and car. "Connect simulated panel" in the app connects to it.
  Commands such as `off` (car supply), `card out` and `unplug` can be typed while it runs.
- `bun test` and `bun run typecheck` check the code, and `./build.sh` publishes it to GitHub Pages.

The app shows the panel's status and live values, sets its clock, starts and stops logging, shows the live CAN traffic (decoded with a DBC file), downloads logs and exports them as decoded CSV or xlsx, or as raw CSV or candump.
A DBC file can be saved on the panel's SD card. The app then uses it by default for everyone who connects to that panel.
The panel also counts the car's mileage from the speed signal in that file. Mark the signal with the attribute `JoulemeterValue` = `VehicleSpeed`.
Each panel can have a name, which the app shows next to its title. The name and the mileage are also kept on the SD card.

## Firmware behaviour

- Core clock 16 MHz from HSE. TIM6 makes a 20 Hz tick, and the main loop sleeps (WFI) between ticks.
  TIM6 also provides a 1 µs timebase (`User_Time_Us()`).
- At startup, both INA229s are reset and their manufacturer and device IDs are checked (fatal error 6 or 7 if a sensor does not answer).
  They run in continuous shunt + bus mode with the ±163.84 mV range, which gives 32.8 A full scale with the 5 mΩ shunts.
- On every tick, both INA229s are read. Current is the average of the two sensors.
  Voltage is the high-side input voltage minus both shunt drops, which is the voltage at the load.
  Power is `V × I`, and energy is integrated as a 64-bit integer in nJ over the measured time since the previous tick, so regenerative energy is subtracted.
- A CAN frame is sent on every tick (see below).
- CAN1 accepts all messages. Every received frame is timestamped (µs) and put in a 256-frame ring buffer.
- The logger writes every received frame, and the panel's own energy frames, to the SD card while the car supply is present, or when it is started from the web app. Each session creates `log_YYYYMMDD_HHmmss.jmlog`
  (or `log_notime_NNNNNN.jmlog` without a valid RTC) in 64 MB chunks. Data reaches the card at least once per second, so a power cut loses at most about 1 s.
  Transfers to and from the card are CRC-checked and repeated on an error. Short sessions are trimmed when they end, or at the next power-up after a power cut, and the oldest logs are deleted when the card is full. CAN error states are logged too.
  Decode a log with `python3 tools/jmlog_decode.py [--csv] log_….jmlog`. The format and the design are described in AGENTS.md section 2. Not tested on hardware yet.
- The RTC runs from the 32.768 kHz crystal and is kept on VBAT. It is only set to the default date if it was never set with `User_RTC_Set()` (a backup register marks it valid).
- USB is a CDC virtual COM port with a binary protocol for the web app: status, clock, file list, downloads, live CAN frames and joulemeter values, start / stop logging (AGENTS.md section 3). Not tested on hardware yet.

### CAN output

`0x350`, Standard ID, DLC 8, 20 Hz, big-endian (Motorola) byte order.

| Bytes | Signal  | Type     | Factor | Unit |
| ----- | ------- | -------- | ------ | ---- |
| 0–2   | Energy  | Signed   | 0.1    | J    |
| 3–4   | Voltage | Unsigned | 0.001  | V    |
| 5–7   | Current | Signed   | 0.001  | A    |

### LED error codes

- **LED3 blinking N times, then a pause:** a fatal error with code N (see `USER_ERROR` in `user_main.h`).
- **LED3 on continuously:** a non-fatal warning, for example a failed CAN transmission.

---

Created by **SZEnergy Team** for Shell Eco Marathon

- **Váradi Marcell** (varma02@GitHub)

This project is licensed under the [MIT License](LICENSE).
