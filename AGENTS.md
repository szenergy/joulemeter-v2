# AGENTS.md

Guide and TODO checklist for anyone (human or AI agent) working on this repository.
Read [`README.md`](README.md) first for the project vision and the hardware overview.

## Ground rules

- The `.ioc` file is the source of truth for pins, clocks, peripherals, DMA and NVIC. Make these changes in CubeMX and regenerate the code.
  Do not hand-edit generated init code outside the `USER CODE BEGIN/END` blocks, because regeneration overwrites it.
- Avoid writing in generated files unless necessary.
- Put application code in `Core/Src/user_*.c` / `Core/Inc/user_*.h`. Use the `User_` prefix for public functions.
- `INA229/` is a third-party driver. Keep changes to it small and clearly commented.
- The schematics and datasheets are available in the project root in PDF form.
- Prefer code that can be checked off-target (pure C modules for record encoding and the USB protocol, with host-side unit tests).
- The panel can lose power at any time without warning. Every design decision in the logger must assume this.
- Energy efficiency is a primary concern.
- Only put comments where an explanation is needed, otherwise try to write self explanatory code.

### For AI agents

- You should not edit the IOC directly.
- When you need to check something in a PDF, make a subagent do it and have it give you a summary since PDF reads are token expensive.

---

Legend: **[P0]** must work for first bring-up and testing · **[P1]** needed for real use in the car · **[P2]** nice to have.

### Pin map does not match the PCB

The schematic's SPI net names (SPI1/SPI2/SPI3) do **not** match the MCU's SPI peripheral numbers.
The `.ioc` pin placement for the three SPI buses is correct. The firmware uses them for the wrong devices.

| Function                         | Schematic                                                                                      | Firmware before 2026-12-08                                     |
| -------------------------------- | ---------------------------------------------------------------------------------------------- | -------------------------------------------------------------- |
| U1, INA229 high side (Sys+)      | **hw SPI2** (PB10/PB14/PB15), CS **PB11**, ALERT **PA8**                                       | `INA_Low` on `hspi2` (name only: this is the high-side sensor) |
| U2, INA229 low side (Sys−)       | **hw SPI3** (PB3/PB4/PB5), CS **PB6**, ALERT **PA15**                                          | not used (SPI3 was meant for the SD card)                      |
| SD card                          | **hw SPI1** (PA1/PA6/PA7), CS **PA2**, card detect **PA3** (47 kΩ pull-up, low = card present) | `INA_High` on `hspi1`                                          |
| LED1 / LED2 (green) / LED3 (red) | **PB1 / PB0 / PB2**                                                                            | PB7 / PB8 / PB9                                                |
| CAN, STB/SHDN, USB, crystals     | PB12/PB13, PA9/PA10, PA11/PA12, PH0/PH1, PC14/PC15                                             | match                                                          |

- [x] **[P0] (.ioc)** Move LED1–3 to PB1/PB0/PB2. Move ALERT1 to PA8 and ALERT2 to PA15 (these are open-drain, active-low, with 10 kΩ pull-ups on the board). Configure PA3 as the SD_CD input. Rename the CS labels to match the devices (for example `INA_HI_CS` = PB11, `INA_LO_CS` = PB6, `SD_CS` = PA2).
- [x] **[P0]** In `user_ina229.c`, the high-side sensor is `hspi2` and the low-side sensor is `hspi3`. The SD card driver must use `hspi1`.

### Confirmed bugs

- [x] **[P0] (.ioc) SPI frame size is 4 bits.** `MX_SPIx_Init` uses `SPI_DATASIZE_4BIT` (the CubeMX default for L4). The `.ioc` already has SPI1 at 16 bits, which was never regenerated.
      The INA229 and the SD card both need **8-bit** frames. Set all three SPIs to 8 bits.
- [x] **[P0] (.ioc) Wrong SPI mode for the INA229.** The datasheet (§7.5.1) says MOSI is sampled on the **falling** edge and MISO is shifted out on the **rising** edge, with SCLK idle low. That is **CPOL = 0, CPHA = 1 (mode 1)**.
      The INA SPI buses (hw SPI2, hw SPI3) use `SPI_PHASE_1EDGE` (mode 0). The SD card stays at mode 0.
- [x] **[P0] Wrong INA229 ADC mode.** `INA229_SetMode(0x9)` is "continuous bus voltage only" (datasheet Table 7-6). CURRENT is calculated only after a shunt conversion, so it never updates.
      The comment says "shunt and bus", which is `0xB`. `0xF` (the reset default) also adds die temperature.
- [x] **[P0] Wrong shunt value.** The board has **5 mΩ** shunts (RS1 high side, RS2 low side; RS3/RS4 are in a disabled block). The code assumes 0.4 mΩ, so the current reads **12.5× too high**.
      45 A full scale is also impossible with 5 mΩ: ±40.96 mV range (ADCRANGE = 1) gives **8.19 A** max, and ±163.84 mV (ADCRANGE = 0) gives **32.8 A** max. Choose the range from the car's peak current. **Chosen: ADCRANGE = 0 (32.8 A)**, see `USER_INA229_*` in `user_ina229.h`.
      `INA229_Init()` is called with 100 A for one sensor and 45 A for the other. This has no effect, because `INA229_SetMaxCurrentShunt()` overwrites it, but make the values consistent.
- [x] **[P0] Voltage is averaged with the low-side sensor.** U2's VBUS is on Sys− (near ground, only the shunt drop), so `(VBUS_U1 + VBUS_U2) / 2` reports about **half** the real voltage.
      Use U1's VBUS (Sys+ input side). For the true load voltage, subtract the shunt drops (`VBUS_U1 − VSHUNT_U1 − VBUS_U2`). This is a 0.3 V correction at 30 A.
      Averaging the two currents is fine: both sensors are wired so that load current reads positive.
- [x] **[P0] The CAN RX interrupt has no handler.** `CAN_IT_RX_FIFO0_MSG_PENDING` is enabled, but `HAL_CAN_RxFifo0MsgPendingCallback` is the empty weak default. `HAL_CAN_IRQHandler` calls it while `RF0R.FMP0 != 0`, and only reading the FIFO clears FMP0.
      So after the first received frame, the interrupt fires again immediately and blocks the main loop. Implement the callback (`HAL_CAN_GetRxMessage` → timestamp → ring buffer).
      Until the logger exists, at least read and drop the frame.
- [x] **[P0] `Error_Handler()` does not blink.** It calls `__disable_irq()` and then `User_Error()`, which uses `HAL_Delay()`. `HAL_Delay()` depends on the SysTick interrupt, so it hangs after the first toggle.
      Use a busy-wait delay (DWT cycle counter or a loop) in the fatal path.
- [x] **[P0] The RTC is reset to 2000-01-01 on every boot.** `MX_RTC_Init` always calls `SetTime` / `SetDate`.
      In the `USER CODE BEGIN Check_RTC_BKUP` block, return early if a backup register holds a magic value. Write that value when the time is set (for example from the web app).
- [x] **[P1] (.ioc) The RTC runs from LSI**, which stops when the board loses power. X2 (32.768 kHz, ABS07, C29/C30 5.6 pF) is fitted on PC14/PC15, and BT1 connects directly to VBAT.
      Enable LSE in the RCC configuration and select it as the RTC clock source.
      LSE drive is set to `MEDIUMLOW`. A rough AN2867 estimate for the ABS07 gives a gm_crit of about 0.6 µA/V, above the 0.5 µA/V limit for `LOW`. Check that the LSE starts on the real board.
- [x] **[P1] (.ioc) CAN bus-off recovery is disabled** (`AutoBusOff = DISABLE`). After a bus-off, the node stays silent until reset. Enable it.

### Minor / robustness

- [ ] **[P2]** CS is held low permanently. The datasheet allows this (p.7, footnote on tFRM_DLY). But if one SCLK edge is ever lost, the frame alignment is lost for good. Toggling CS around each transaction lets the device resynchronize, and it costs nothing.
- [x] **[P2]** `INA229_Reset()` is only called for the first sensor. Reset both, and wait about 300 µs (TPOR) before configuring.
- [x] **[P2]** `HAL_CAN_Init()` is called a second time in `User_Init()`. This is harmless before `HAL_CAN_Start()`, but redundant. Remove it.

## 1. Joulemeter

- [x] **[P0]** Read the INA229 **device ID** (`INA229_GetID`) at startup and raise an error if a sensor does not respond. This is a quick bring-up check.
- [x] **[P0]** Measure the real tick interval (from a µs timer) instead of the hard-coded `0.05F`.
- [x] **[P1]** Decide how energy is integrated. **Chosen: software integration into an `int64_t` in nJ** (`energy_nj += power_mW × interval_us`).
  The hardware ENERGY register is unsigned, so regenerative energy would be added instead of subtracted. A `float` total rounds away small steps once it is large (at 500 kJ a step under 0.31 W is lost completely), and `double` has no FPU support on the L4.
  The accumulator is private to `user_ina229.c`. The exported `float energy` is overwritten from it on every tick (through `int32_t` mJ), so it is rounded only once and the error does not build up.
  Do not convert between float and `int64_t` directly: libgcc does this with library calls, `f2ulz` with software double math.
- [x] **[P1]** Decide whether energy resets at power-up, or persists (backup registers or flash) until it is reset by CAN or USB.
      - Energy should always start from 0 when the board powers up.
- [ ] **[P2]** Zero-current offset calibration. `zero_current_offset` is always 0. Add a calibration (at boot with no load, or by a command), and store it in flash.
- [ ] **[P2]** Add an **energy reset command** (CAN and USB). It calls `User_INA229_ResetEnergy()`.
- [ ] **[P2]** Use the INA229 ALERT pins (PA8 = U1, PA15 = U2) as conversion-ready or over-current interrupts.
- [ ] **[P2]** Send die temperature and diagnostic flags (`DIAG_ALRT`) on CAN.

## 2. CAN datalogger (SD card)

- [ ] Plan

## 3. USB link and web app

- [ ] Plan
