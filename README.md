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

The client is a **web app (WASM + PWA)**, so anyone on the team can use it without installing anything.
The web app:

- communicates with the Joulemeter over USB (Web Serial, desktop Chrome or Edge),
- lists, downloads and saves log files from the SD card, also while the car is logging,
- shows live CAN traffic, decoded with the car's DBC file, and live joulemeter values,
- exports logs as decoded CSV or xlsx, raw CSV / candump, or the original binary file,
- sets the panel's RTC from the computer's clock,
- works offline once it has been opened.

---

## Hardware

Schematic: [`joulmeter_v2_pcb.pdf`](joulmeter_v2_pcb.pdf).

- **MCU:** STM32L452CEU6 with a 16MHz HSE crystal
- **Power:** TPSM365 buck for 48V operation + LP38690 LDO for USB 5 V
- **CAN bus:** TCAN334 transceiver
- **Measurement:** 2 × INA229 sensors, one on the high side and one on the low side, each with a 5 mΩ 4-terminal shunt (RS1, RS2)
- **Debug:** Tag-Connect TC2030 SWD + 3 LEDs

## Repository layout

```
joulmeter_v2_pcb.pdf          Schematic
joulemeter_firmware/          STM32CubeIDE project
├── joulemeter_firmware.ioc   CubeMX configuration (source of truth for pins/clocks/peripherals)
├── Core/Src/main.c           CubeMX-generated init; calls User_Init() / User_Loop()
├── Core/Src/user_main.c      Application: 20 Hz scheduler, CAN setup, energy CAN frame, error handling
├── Core/Src/user_ina229.c    Configuration and reading of the two INA229s, power/energy integration
├── Core/Src/user_can.c       CAN RX interrupt and timestamped ring buffer, CAN TX
├── Core/Src/user_logger.c    SD card logger: sessions, block pool, file creation, raw sector writes
├── Core/Src/user_logfmt.c    Log block and record format (pure C, shared with host tools)
├── Core/Src/user_sd.c        SD card SPI driver (DMA, multi-block reads)
├── Core/Src/user_usb.c       USB link: requests, live streams, file downloads
├── Core/Src/user_usbproto.c  USB packet format (pure C, shared with the web app)
├── INA229/                   Third-party INA229 SPI driver (github.com/neuphil/INA229_driver)
├── FATFS/                    Filesystem glue library
├── USB_DEVICE/               USB CDC (virtual COM port) device stack
└── Middlewares/, Drivers/    ST HAL, USB device library, FatFs
tests/                        Host unit tests for the pure C modules (`make`)
tools/jmlog_decode.py         SD log → candump text or CSV (Python 3, standard library only)
```

The web app does not exist yet. It will live in its own top-level folder (for example `webapp/`).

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
- The logger writes every received frame, and the panel's own energy frames, to the SD card. Each power-up creates `log_YYYYMMDD_HHmmss.bin`
  (or `log_notime_NNNNNN.bin` without a valid RTC) in 64 MB chunks. Data reaches the card at least once per second, so a power cut loses at most about 1 s.
  Short sessions are trimmed at the next power-up, and the oldest logs are deleted when the card is full. CAN error states are logged too.
  Decode a log with `python3 tools/jmlog_decode.py [--csv] log_….bin`. The format and the design are described in AGENTS.md section 2. Not tested on hardware yet.
- The RTC runs from the 32.768 kHz crystal and is kept on VBAT. It is only set to the default date if it was never set with `User_RTC_Set()` (a backup register marks it valid).
- USB enumerates as a CDC virtual COM port, but no protocol is implemented.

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
