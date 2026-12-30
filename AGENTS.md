# AGENTS.md

Guide and TODO checklist for anyone (human or AI agent) working on this repository.
Read [`README.md`](README.md) first for the project vision and the hardware overview.

## Ground rules

- The `.ioc` file is the source of truth for pins, clocks, peripherals, DMA and NVIC. Make these changes in CubeMX and regenerate the code.
  Do not hand-edit generated init code outside the `USER CODE BEGIN/END` blocks, because regeneration overwrites it.
- Avoid writing in generated files unless necessary.
- Put application code in `Core/Src/user_*.c` / `Core/Inc/user_*.h`. Use the `User_` prefix for public functions.
- `INA229/` is a third-party driver. Keep changes to it small and clearly commented.
- The schematics and datasheets are PDF files in the project root. They are only kept locally: git ignores them, and they must not be published.
- Nothing about the real car's CAN messages may be committed (DBC files, logs, exports, message layouts). Real files for trying things out go into `tests/samples/`, which git ignores. The tests use the made-up car in `tests/fixtures/car.dbc`.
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

### Interrupt priorities

Set in the `.ioc` (NVIC, 4 bits of preemption priority, so they nest):

| Priority | Interrupt | Deadline                                                                                                                                  |
| -------- | --------- | ----------------------------------------------------------------------------------------------------------------------------------------- |
| 0        | TIM6      | About 50 ms (one timer period). Its handler takes a few µs, so it delays CAN very little. `User_Time_Us()` also copes with an uncounted overflow |
| 1        | CAN1 RX0  | About 0.3 ms. The hardware FIFO holds 3 frames, and a frame takes 100–260 µs at 500 kbit/s. Frames lost here cannot be recovered       |
| 2        | USB       | None for data: until the handler runs, the hardware NAKs the host, which retries. The ST USB handler is the longest one, so the others can interrupt it |
| 3        | DMA1 ch 2 / 3 (SPI1 RX / TX) | None for data: a late completion only delays the next SD transfer a little                                |
| 15       | SysTick   | `HAL_GetTick()` is only used from the main loop                                                                                           |

The handlers share no data with each other. Each ring buffer has one interrupt writing and the main loop reading.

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
- [x] **[P1]** Mileage from the speed signal marked in the DBC (see "Mileage"). **Not tested on hardware** yet.
- [ ] **[P1]** Check on the board that the mileage and the panel name survive power cuts, also during a write, and compare the mileage with a known distance.

### Mileage

The panel counts the total distance driven from the car's speed signal. It finds the signal in the DBC file on its SD card (see "DBC on the panel" in section 3).

- **The mark:** the DBC has a signal attribute `JoulemeterValue`, an enum. The signal whose value is `VehicleSpeed` is the vehicle speed. Other values can be added to the enum later.
  Only an explicit `BA_ "JoulemeterValue" SG_ …` line counts. The attribute's default value is ignored, because it applies to every signal without such a line.
- **Usable signals:** exactly one marked signal, not multiplexed, at most 32 bits (integer or float), with the unit `km/h`, `kmh`, `kph`, `m/s` or `mph`. Otherwise nothing is counted, and the status says so.
- `user_dbcsignal.c` (pure C, host tests) reads the DBC line by line in two passes, because the mark comes after the signal's definition. The web app's `dbc.ts` is a separate, complete parser.
- `user_mileage.c` reads one sector per main loop pass, after each mount and after an upload. The signal stays in RAM, so counting goes on without a card, but not after a power-up without one. It waits while a download runs.
- Distance = average of two speeds × the time between their frames. Driving backwards counts too. A gap of more than 1 s between two speed frames is not counted.
- It counts whenever speed frames arrive, also when nothing is logged.

### Name and mileage on the card

The panel's name and mileage are in `panel.dat` on the SD card, next to the DBC file, so all three move with the card. `user_panelfile.c` reads and writes it.

- The file is 64 KB and contiguous. It is reserved once and then written as raw sectors, so saving never touches the FAT. Log cleanup never deletes it.
- It holds two copies, 32 KB apart, each one sector with a sequence number, the name, the mileage and a CRC-32. They are written in turn, so a power cut can only damage the older one, and the newest valid copy is loaded.
- The mileage is saved every 10 s while driving and 1 s after the last movement, so a power cut loses at most about 10 s of driving. That is about 360 writes per hour, against about 3600 or more for the logs. The name and a mileage set by the web app are saved before the reply.
- The write is non-blocking, like the logger's. While it runs, the logger, the downloads and the DBC reader wait.
- An unreadable copy counts as an invalid one, and the next save writes it again. If a copy cannot be written twice in a row, the file is given up until the card is removed, so a worn-out card does not stop the logs.
- A save that is reported as failed can be on the card anyway. After the next mount, its distance is then not added again.
- Without a usable card, the distance is counted in RAM and added to the next card's mileage. The name and mileage cannot be set then, and the status says so.

## 2. CAN datalogger (SD card)

### Requirements

- Bus load: at most about 30 messages at 20 Hz, so about **600 frames/s**, about **12 KB/s** of log data (about 45 MB per hour).
- The card normally **stays in the panel** and is read over USB with the web app. It is still a normal **FAT32** card, so it can be read in a PC when needed.
  No PC disk check ever runs, so the metadata writes are kept few and in a fail-safe order (see "Metadata safety" below).
  SDXC cards (64 GB and larger) come formatted as exFAT and must be reformatted to FAT32.
- At a power cut, losing up to **1 s** of the newest data is acceptable.
- Logged: received frames, the panel's own energy frames, CAN error events, dropped-frame counts and time-set markers.
- When the card is full, the **oldest logs are deleted**.
- With no valid RTC time, logging still runs. The session is marked "time unknown".
- The joulemeter must keep working whatever the card does. A missing, full or broken card is never a fatal `User_Error`.

### Design

**No FAT writes while logging.** FAT metadata (the FAT tables and directory entries) is where a power cut does real damage. It is written only at the start of a log file:

1. `f_open`, then `f_expand(fp, chunk size, 1)` reserves one contiguous run of clusters, then `f_sync` writes the directory entry with the full size.
2. From then on, data is written as raw sectors into that run (start sector = `fs->database + (fp->obj.sclust − 2) × fs->csize`). FatFs is not called again until the next file.

The file always has its full reserved size, and the unused tail is not erased (it can hold old deleted data). The block format below is what tells the decoder where the real log ends.

**Block format.** The file is a sequence of 512-byte blocks (one SD sector each):

| Offset | Size | Field                                                               |
| ------ | ---- | ------------------------------------------------------------------- |
| 0      | 4    | Magic `"JMLG"`                                                      |
| 4      | 1    | Format version                                                      |
| 5      | 1    | Flags                                                               |
| 6      | 2    | Payload bytes used                                                  |
| 8      | 4    | Session ID (32-bit random from the RNG at power-up)                 |
| 12     | 4    | Block sequence number (= block index in the file)                   |
| 16     | 8    | Base timestamp, µs since power-up (`User_Time_Us`)                  |
| 24     | 484  | Records                                                             |
| 508    | 4    | CRC-32/MPEG-2 of bytes 0–507 (the hardware CRC unit at reset settings) |

A block is valid only if the magic, the session ID, the sequence number and the CRC all match. The panel writes the blocks in order, so the valid blocks are a prefix of the file. A block in the middle can still be damaged later, so decoders skip and count bad blocks before the last valid one.
The random session ID rejects old data from deleted files, even when the backup domain (and so any counter) has been lost.

**Records** are type + length + payload, so new types can be added without breaking old decoders. Every payload starts with the timestamp as an `i32` µs offset from the block's base timestamp. It is signed because frames from the RX ring buffer can be older than a record already in the block.
The exact byte layout is in `user_logfmt.c`.

| Type | Record              | Payload                                                                                          |
| ---- | ------------------- | ------------------------------------------------------------------------------------------------ |
| 0x01 | CAN frame           | offset, ID `u32`, DLC, data[DLC]. Bit 31 of the ID is set for extended frames, the same as in DBC files, because an extended ID can be small enough to look like a standard one. The network sends no RTR frames, so they are not marked |
| 0x02 | Session header      | The only record in block 0 of each file: offset (when the RTC was read), firmware version, chunk index, RTC valid flag, RTC date/time with sub-seconds, MCU unique ID (which panel wrote the log) |
| 0x03 | CAN error event     | offset, `CAN_ESR` (TEC, REC, last error code, warning / passive / bus-off flags), "new errors" flag. Logged when error events were latched, and when the error state changes |
| 0x04 | Frames dropped      | offset, number of frames lost since the previous record                                          |
| 0x05 | Time set            | offset, the new RTC date/time                                                                    |

A CAN frame is at most 19 bytes, so a block holds about 25 frames, about 24 blocks per second at 600 frames/s.

**Write timing.** Records are encoded into a RAM pool of 32 blocks (16 KB, about 1.4 s). Once per second, the current block is closed, even if it is not full, and all the full blocks are written. So a power cut loses at most about 1 s plus one torn block.
The SD driver writes one block, then polls the card's busy state from the main loop instead of waiting. A card can stay busy for up to 250 ms, and the 20 Hz energy frames must not stall.
While the driver is busy, the main loop does not enter WFI (otherwise it would only poll at 20 Hz on a quiet bus). That costs energy only during the write window.

**Files.** All files are in the root directory (no subdirectories).
- With a valid RTC: `log_YYYYMMDD_HHmmss.jmlog`, the same naming as the existing logs. If the name already exists (two power-ups in the same second), `_2`, `_3`, … is added.
- Without a valid RTC: `log_notime_NNNNNN.jmlog`, where `NNNNNN` is one more than the highest number already on the card.
- These names need long file name support (`_USE_LFN`).
- Each file is one **chunk of at most 64 MB** (about 1.5 h). A longer session continues in a new file, named with the time that chunk starts. The session header record holds the session ID and chunk index, so the decoder can join the chunks.
  Small chunks also make `f_expand` succeed on a fragmented card, and they keep the metadata changes small.
- FAT date and time are set from the RTC (`get_fattime`).
- Card full: before a chunk is created, the oldest files are deleted until there is room for two chunks. If `f_expand` still fails (for example because of fragmentation), one more file is deleted and it is tried again. The dated names sort by time, so the oldest is the lowest name.
  `log_notime_*` files are deleted last, lowest number first.

**Power-up and card handling.** The logger is a state machine in the main loop. It starts after the joulemeter is running.
A session starts only while the car supply is present, or when it is started from the web app (see section 3, "Logging and the power source").
The blocking FatFs steps (mount, cleanup, create) delay the 20 Hz frames once. Energy is not affected, because the interval is measured. Received frames still reach the block pool: the CAN ring buffer only holds 256 frames (about 0.4 s), so the SD driver keeps draining it into the pool while it waits for the card.

- No card (`SD_CD` high) → wait. Card inserted → initialise and mount.
- Create the chunk file, write the session header block, then log.
- Card removed or write error → abandon the file (what was written stays readable), re-initialise, start a new chunk.
  `Mount()` calls `User_SD_Init()` itself, because ST's `disk_initialize()` calls the driver only once per power-up.
- Unreadable sector (a power cut during a write can leave one): the card reports it with an error token. The read fails, but the card stays ready and logging goes on.
  Some cards stay silent instead. That counts as a card error, so the files that are read again after every mount (`panel.dat`, the DBC) are given up after a few failures, until the card is removed or a new DBC is uploaded.
- Trim, once per power-up and after each card insertion, before the first file is created: every log file still at the full chunk size is checked.
  The valid blocks are a prefix, so the end is found by binary search on raw sectors (one read for a full chunk, about 17 otherwise), and `f_truncate` cuts the file there.
  For an unreadable block, the blocks after it tell if the data goes on. If 8 in a row are unreadable, the file is left alone.
  A file without a valid session block is deleted.

**CAN errors** are polled, not interrupt-driven. The error-state interrupt sources are enabled in `CAN_IER`, but `CAN_IT_ERROR` is not, so the hardware only latches events in `MSR.ERRI` and no interrupt fires.
Every 50 ms the logger reads and clears the latch and writes a record if it was set or the error state changed. A broken bus cannot flood the CPU this way.
After each record the last error code is set to 7 ("set by software"), so the next record shows only new bus errors.

**Metadata safety.** Metadata is written only at power-up and at chunk changes, a few sectors each time. FatFs writes in an order that fails safely for the operations used:
- Create (`f_open`, `f_expand`, `f_sync`): the FAT chain is written before the directory entry gets its start cluster and size. A cut in between leaves lost clusters (wasted space, no damage).
- Delete (`f_unlink`): the directory entry is removed before the FAT chain is freed. A cut in between also leaves only lost clusters.
- Trim (`f_truncate`): the FAT is changed first. The new last cluster is marked end-of-chain, then the rest is freed in chain order, so the freed clusters are never reachable. The size in the directory entry is written last.
  A cut in between leaves a directory size larger than the chain. FatFs follows the chain, not the size, so no other file is affected. The file is still at the full chunk size, so the next trim pass sees it again and sets the right size.
- FSINFO's free-cluster count can be wrong after a cut. It is only used to estimate the cleanup, and a failed `f_expand` triggers more cleanup anyway (see "Card full").

**Remaining risk (accepted):**
- A torn write of a directory sector can damage up to 16 neighbouring directory entries.
- Each interrupted create, delete or trim leaks up to one chunk (64 MB) of lost clusters, which nothing reclaims.

Both need a power cut in a window of a few tens of milliseconds at power-up or at a chunk change (about once per 1.5 h). The journal below (P2) removes both.

The card's flash itself is a separate risk. Cheap cards can damage *other* sectors of the same flash block when power is lost during a write. Use an **industrial card with power-loss protection** (pSLC), for example from Swissbit, Kingston Industrial or SanDisk Industrial.

**Journal (P2, not planned for now).** Every FatFs operation that changes metadata (create + expand, delete, trim) is one atomic transaction. It is done in the disk I/O layer, below FatFs, so FatFs itself is not changed.

1. Begin: from now on, `disk_write` does not write in place. Each sector is written to the next free slot in `journal.sys`, and a RAM table records target sector → slot. `disk_read` of a sector in the table reads the slot instead, because FatFs re-reads sectors it has written.
2. FatFs runs the operation and syncs (`f_sync`, `f_close`, or the sync inside `f_unlink`).
3. Commit: write the journal header: magic, transaction number, entry count, and for each entry the target sector and the CRC-32 of its data, then the CRC-32 of the whole header.
   The header can span several sectors. Its first sector, which holds the magic and the CRC, is written last, so a torn header is never seen as committed.
4. Apply: write every sector to its real place.
5. Done: write the header again, marked as applied.

At power-up, before the filesystem is mounted, the journal header is checked:
- no valid committed header, or already applied: nothing to do. A cut before step 3 changed nothing in place.
- committed but not applied: repeat step 4 and step 5. Writing the same sectors again is harmless, so a cut during the repair is also safe.

Details:
- Size: `journal.sys` is a contiguous preallocated file of **1 MB**: 8 header sectors (up to about 500 entries) and the slots.
  Creating a 64 MB chunk with 32 KB clusters touches about 38 sectors: 2 × 17 FAT sectors (both FAT copies), 1–2 directory sectors and FSINFO.
  When the root directory is full, FatFs adds a cluster to it and zero-fills it, which adds one cluster of sectors (64 with 32 KB clusters). Even with 4 KB clusters, a transaction stays under about 300 sectors.
  Deleting or trimming a chunk touches about as many sectors as creating one. Cleanup deletes one file per transaction.
- Before mounting, `journal.sys` is found through the root directory, and its start sector is cached in an RTC backup register.
  The only case this does not cover: a torn write of the directory sector that holds `journal.sys`'s own entry, at the same time as a lost backup domain (flat coin cell).
- Creating `journal.sys` on a new card is the one unjournaled write. Do the first power-up of a new card on the bench.
- Order of writes: this relies on the card finishing each write before the busy signal ends. SD cards keep their write cache off unless it is enabled on purpose, and this driver never enables it.

Estimated cost: about 400 lines plus host tests, about 3 KB flash and 4–5 KB RAM, and 50–100 ms more at power-up. No cost while logging.

### Checklist

The ticked items are written and build, but are **not tested on hardware** yet. `make` in `tests/` runs the log format tests and an end-to-end decoder test.

- [x] **[P0] (.ioc)** FatFs: `_FS_MINIMIZE = 0` (needed for `f_unlink`, `f_readdir`, `f_getfree`, `f_truncate`), `_USE_EXPAND = 1`, `_USE_LFN = 1` (static buffer) for the `log_…` names, and `_CODE_PAGE = 850`, because code page 1 (ASCII) works only without LFN.
- [x] **[P0] (.ioc)** Enable RNG (for the session ID) and CRC (hardware CRC-32).
- [x] **[P0]** SD card SPI driver `user_sd.c` on `hspi1`, CS PA2, card detect PA3:
      init at ≤ 400 kHz (CMD0, CMD8, ACMD41, CMD58; SDHC/SDXC, SDSC optional), then full speed. Blocking single-block read and write (for FatFs), and the non-blocking block write with busy polling (for the logger).
- [x] **[P1]** CRC checking between the MCU and the card: CMD59 makes the card check commands (CRC-7) and written blocks (CRC-16), and the driver checks single-sector reads. A damaged transfer is repeated up to 2 times.
      This also protects the FAT and directory sectors, which FatFs reads, changes and writes back. Multi-block reads (downloads) are not checked by the driver, because every log block has its own CRC-32, which the web app checks.
      The CRC-16 comes from the CRC unit (borrowed from the log block CRC). The CRC in the SPI peripheral is **not** used, so leave it off in the `.ioc`: the HAL would add a CRC after every transfer, also after single command bytes, and with DMA it sends its own CRC on MOSI after a read, which the card can take for a command.
- [x] **[P0]** FatFs glue: `user_diskio.c` (USER CODE blocks) calls `user_sd.c`. `get_fattime` reads the RTC.
- [x] **[P0]** Log format module `user_logfmt.c`: pure C, no HAL. Block header, CRC (callback, so a software CRC can be used on the host), record encoders. Host unit tests.
- [x] **[P0]** Logger state machine `user_logger.c`: mount, create the chunk file, raw block writes, 1 s flush, chunk change, card removal and write errors.
- [x] **[P0]** Connect the inputs: the logger drains the CAN RX ring buffer. `Send_Energy_CAN` logs its own frame. Dropped-frame records come from `User_CAN_GetStats`.
- [x] **[P1]** CAN error events: polled from `MSR.ERRI` and `CAN_ESR` (see "CAN errors" above). The `.ioc` does not need the CAN1 SCE interrupt.
- [x] **[P1]** Time-set record from `User_RTC_Set`.
- [x] **[P1]** Card-full cleanup (delete oldest, retry when `f_expand` fails).
- [x] **[P1]** Trim at power-up and after card insertion, so short sessions do not keep 64 MB each.
- [x] **[P1]** Host decoder `tools/jmlog_decode.py` (Python 3, standard library only): log → candump text or CSV (`--csv`), sorted by the time since power-up.
      It reimplements the format, so a format change must be made in both `user_logfmt.c` and the decoder. `make` in `tests/` checks that they agree.
      The web app has its own TypeScript decoder, checked against the same expected output (section 3).
- [x] **[P1]** Panel simulation `tests/test_panel.c` with `tests/sim/`: runs the real `user_sd.c`, `user_logger.c`, `user_usb.c` and FatFs on a PC, with a simulated SD card (byte by byte, checks CRCs, loses its state when it is removed, can damage transfers, fail writes and have unreadable sectors) and USB host. Part of `make` in `tests/`.
      It does not cover the HAL, the interrupts, real timing or the behaviour of real cards.
- [ ] **[P1]** Power-cut test on the bench: switch the supply off at random times (relay, 100+ cycles). Then check that every file decodes, that the data loss is ≤ 1 s, and that a PC disk check finds no errors other than lost clusters.
- [ ] **[P1]** Buy and test an industrial SD card with power-loss protection, and use it for the power-cut test.
- [ ] **[P2]** LED status: card missing or error, logging.
- [ ] **[P2]** Journal `user_journal.c`: begin / commit / apply, redirected reads, and replay at power-up. Pure C over a sector read/write interface, so it can be tested on the host with a simulated disk that "loses power" after every possible write.
- [ ] **[P2]** Multi-block writes (CMD25), if the card's busy time turns out to be a problem. Multi-block reads and DMA are planned for downloads (section 3).
- [ ] **[P2]** Check in the schematic whether the card's supply can be switched off (for energy saving when no card is present).

## 3. USB link and web app

### Requirements

- Clients: desktop **Chrome, Edge or Opera** on Windows, macOS and Linux, through the Web Serial API. No phones (Web Serial is desktop only).
  The panel stays a USB CDC serial port, so it needs no driver and can also be opened with a normal terminal.
- Logs are downloaded both **with the car on** (logging keeps running during the download) and **on the bench** with USB power only.
  USB alone powers the whole board (U4 LDO → U5 TPS2117 power mux, the car buck has priority), including the CAN transceiver, both INA229s and the SD card. There is no VBUS sense pin.
- The web app must work **offline** at the track after it was opened once (PWA).
- Features: list, download and save logs; live CAN traffic and live joulemeter values; set the panel's RTC; export logs as decoded CSV / xlsx (from the car's DBC file), as raw CSV / candump, or as the original `.jmlog`.
  Each car has its own DBC. Exports contain **DBC signals only**: the derived columns of the old LabVIEW export (lap and race times, distances, joules, efficiency, …) are calculated afterwards in other tools.
- The web app is a **standalone app**, separate from the team's log analyser (SZenergy Pro Analyser). It uses the same UI tools (React, Vite, bun), but not the analyser's Rust core.
- The log format (`user_logfmt.c`) and the USB protocol (`user_usbproto.c`) are pure C, and are ported to TypeScript in the web app. Shared test data written by the C code keeps the two in step (see "Web app").
  `tools/jmlog_decode.py` is only a debugging aid until the web app exists.

### USB protocol

**Transport.** USB CDC (virtual COM port). Packets have a small header with the payload length, so file data can go from the SD card into the USB buffer by DMA without the CPU touching the bytes.
There is no CRC in the packets: USB bulk transfers are CRC-checked and retried by the hardware, and the firmware never drops received bytes (see "Flow control"). Log data has the CRC-32 of each block, which also covers the way from the card to the MCU.

**Packet** (little-endian):

| Offset | Size | Field                                                                        |
| ------ | ---- | ---------------------------------------------------------------------------- |
| 0      | 2    | Sync word `"JM"`                                                             |
| 2      | 1    | Message type                                                                 |
| 3      | 1    | Request ID, chosen by the host and copied into the reply. 0 = stream message |
| 4      | 2    | Payload length, at most 4100 (a `READ_FILE` data packet)                     |
| 6      | 2    | Bitwise complement of the payload length                                     |
| 8      | n    | Payload                                                                      |

**Starting clean.** The web app opens the port, sets DTR (`setSignals({ dataTerminalReady: true })`) and sends `HELLO`. On the rising edge of DTR, the panel clears its RX ring, its TX queue and its parser, so each connection starts at a packet boundary.
If either side sees a bad header (wrong sync word, or the length check does not match), it skips bytes until the next sync word. The panel then replies `ERROR` "framing".
Requests are at most 516 bytes of payload (a `DBC_WRITE` block), and most are under 64 bytes. Only the panel sends larger packets.

A reply has the request's type with bit 7 set, or the type `ERROR` with an error code. Unknown types get `ERROR` "unknown type", so old firmware and new web apps can find out what the other side supports.
`HELLO` returns a protocol version. The web app refuses to work with a different major version.

**Requests** (host → panel):

| Type | Request    | Request payload                    | Reply payload                                                                                     |
| ---- | ---------- | ---------------------------------- | ------------------------------------------------------------------------------------------------- |
| 0x01 | HELLO      | none                               | Magic, protocol version, firmware version, MCU unique ID                                          |
| 0x02 | GET_STATUS | none                               | RTC date/time and `User_Time_Us` read at the same moment, RTC valid flag, car supply present, card state, logger state (idle, logging started by the car supply, logging started by `LOG_START`), current file name and blocks written, card free / total bytes (cached, because `f_getfree` can take seconds), CAN error state, "car session blocked" flag (the car supply is present, but `LOG_STOP` ended the session), panel name, mileage in metres and why it is not counting |
| 0x03 | SET_TIME   | date/time                          | none. Calls `User_RTC_Set`, which also writes the time-set record                                 |
| 0x04 | LIST_FILES | start index                        | Up to N entries: name, size, FAT date/time, "being written" flag, session ID and chunk index from the file's first block (with a flag that says if they could be read). In directory order. The host repeats with a higher index until it gets no entries |
| 0x05 | READ_FILE  | name, first block, block count     | A stream of data packets, then an end packet (see "Downloads")                                    |
| 0x06 | CANCEL     | request ID                         | none. Stops a running `READ_FILE` after the packet in flight. This reply comes before the end packet, and a new `READ_FILE` is refused ("busy") until the end packet |
| 0x07 | SYNC       | none                               | none. Closes the open log block now. The reply comes when it is on the card, so a read after the reply gets everything up to this moment |
| 0x08 | STREAM     | bit mask (CAN frames, live values) | none. Streams stop when DTR goes low or the USB is suspended                                      |
| 0x09 | LOG_START  | none                               | none. Starts a session now, also without the car supply (see "Logging and the power source")     |
| 0x0A | LOG_STOP   | none                               | none. Ends the current session: flush, trim, close                                                |
| 0x0B | DBC_INFO   | none                               | Name and size of the DBC file on the card. Error "not found" if there is none                     |
| 0x0C | DBC_READ   | block index                        | The block's data: 512 bytes, or less for the last block. Needs a `DBC_INFO` first                 |
| 0x0D | DBC_WRITE_START | name, size                    | none. Deletes the `.dbc` files on the card and reserves room for the new one                      |
| 0x0E | DBC_WRITE  | block index, data                  | none, when the block is on the card. The blocks come in order, but block 0 comes last             |
| 0x0F | SET_NAME   | name (UTF-8, at most 31 bytes)     | none. An empty name removes it                                                                    |
| 0x10 | SET_MILEAGE | metres                            | none                                                                                              |

**Stream messages** (panel → host, request ID 0):

| Type | Message    | Payload                                                                                                                  |
| ---- | ---------- | ------------------------------------------------------------------------------------------------------------------------ |
| 0x40 | CAN_BATCH  | The used part of a log block: the 24-byte block header and the records (CAN frames, CAN errors, frames dropped), without the CRC. Sent at least every 50 ms. The web app parses them with the same `logfmt.ts` code as the logs |
| 0x41 | LIVE       | `u64` time since power-up, then voltage, current, power, energy (`float`), sent on every joulemeter tick (20 Hz)                                         |

At 600 frames/s, the CAN stream is about 12 KB/s, far below the link speed. Stream packets are sent between the data packets of a download.

**Flow control.** `CDC_Receive_FS` (USER CODE block) copies the packet into an RX ring and arms the endpoint for the next packet only if the ring still has room for one more. Otherwise the main loop arms it after it has processed some data.
Until then the hardware NAKs the host, which waits. The firmware sends one buffer at a time with `CDC_Transmit_FS`, and `CDC_TransmitCplt_FS` starts the next one. In the other direction, the panel only reads more of the card when a USB buffer is free, so a slow host slows the download down and nothing is lost.
If the host stops reading, the TX queue fills up. Stream messages are then dropped and counted (and the count is sent as a dropped record when there is room again), and the main loop never waits for USB.
The web app opens the port with a large `bufferSize` (1 MiB). The default of 255 bytes would limit the download speed.

### Downloads

**Pipeline.** `READ_FILE` streams the requested blocks without a round trip per packet:

1. The panel checks the name, finds the file's start sector (log files are contiguous, `f_expand`), and limits the range to the blocks that exist. For the file being written, that is the blocks written so far.
2. It starts a **multi-block read** (CMD18) at the first sector. The card then sends one sector after the other, and its access delay is paid only once.
3. Each sector's 512 data bytes go by **DMA** straight into a USB buffer, after the 8-byte packet header and a `u32` block index. One data packet holds 8 blocks (4 KB).
4. There are **two such buffers**: while one is sent over USB, the other fills from the card. When neither is free, the panel waits before it reads the next sector.
   The card only sends while the MCU clocks SPI1, so it simply waits too, with CS held low (nothing else uses SPI1). Ending the read with CMD12 instead would pay the access delay again for every pause.
5. At the end of the range, or on `CANCEL`, the read is stopped with CMD12, and an end packet gives the result: complete, cancelled, read error, or "file deleted" (the logger needed room for a new file).

The CPU only polls for each sector's start token and starts the DMA. FatFs is not called during the download. Reading raw sectors also works when a directory size is larger than the chain after an interrupted trim.

**With the logger running:** downloads are usually done on the bench on USB power, where the logger is idle (see "Logging and the power source"). This path must be correct, but it does not need to be fast.
- The logger has priority on the card. When it has a block to write, the read is stopped with CMD12 at the next sector boundary, the block is written, and the read continues with a new CMD18.
  That happens about 24 times per second at full bus load, and each costs a few ms (the card's write busy time and one access delay), so a download is about 5–10% slower while logging.
- The read runs in the main loop as a small state machine, so the 20 Hz energy frames, the CAN ring and the logger keep their timing. The main loop does not enter WFI while a download runs.
- `LIST_FILES` reports the size written so far for the file being written, instead of its 64 MB reservation. `SYNC` makes the last second available at once.

**Speed.** SPI1 runs at 8 Mbit/s, the fastest with the 16 MHz clock (1 MB/s on the wire). USB full speed also gives about 1 MB/s for CDC in practice. With the pipeline, expect about 0.8–0.9 MB/s:
a full 64 MB chunk in about 75 s, and a 20-minute session (about 15 MB) in about 20 s.
A faster system clock would raise the SPI limit, but it costs energy the whole time the car runs, and the USB limit stays. It is only a fallback if the measured speed is far below this.

### DBC on the panel

One DBC file can be stored on the SD card, so that anyone who connects to the car gets the right version without asking. The panel only stores it, the web app decodes with it.

- It is a normal file in the root directory with its own name, so it can also be copied there with a card reader. The first complete `.dbc` file counts. Log cleanup never deletes it.
  A file that is fragmented, too large or unreadable is not used. The status then says that the DBC cannot be used, and the app stops using its own copy of the old one.
- An upload replaces **all** `.dbc` files on the card. The name must be plain ASCII and at most 31 characters (the web app changes it if needed), and the size at most 1 MB.
- `user_dbc.c` reserves the file with `f_expand` and then writes raw sectors, the same as the logger, so FatFs has no file open between two requests (`_FS_LOCK` is 1).
- **Interrupted upload:** the old file is deleted first, and the first block of the new one holds zeros until all the other blocks are written. A file that starts with a zero byte is never used, so after a power cut there is no DBC on the panel, but never half of one. It has to be uploaded again.
- The blocks are read and written one request at a time with the CRC-checked single-sector functions, so this also works while logging. `READ_FILE` is not used, because its data is only checked by the log blocks' own CRC.
- When the card is not mounted any more, an upload in progress is dropped, so nothing is written to the next card.

### Logging and the power source

The panel logs only while the **car supply is present**, or when a session was **started from the web app**. Plugging in USB on the bench does not start a log.

- Car supply present: the system voltage (45–51 V in the car) is above 30 V for 200 ms. It is gone when it is below 20 V for 200 ms.
  It is measured on U1's VBUS input (Sys+, the same node that powers the panel from the car). This is not the INA229's own 3.3 V supply pin (VS), which is also powered from USB.
  The hysteresis and the delays stop a noisy or slowly rising supply from starting many short sessions, and a single failed sensor read (0 V) from ending one.
  The thresholds are far above 0 V, so a session ends soon after the car is switched off, even when capacitors on Sys+ drain slowly. A 12 V or 24 V bench supply does not start a session: use `LOG_START`.
  The firmware uses the load voltage, which is within 0.3 V of U1's VBUS even at full current.
  At power-up the records are kept for up to 500 ms, until the car supply is confirmed. So a car session starts with the first frames after power-up, and a USB-only power-up logs nothing.
- A session starts when the car supply appears, or on `LOG_START`. Each session gets a new random session ID and starts a new chunk file.
- A session started by the car supply ends when the supply goes away while USB keeps the board running. The logger flushes the pool, trims the file at once and waits. So switching the car off with a laptop connected is a clean stop instead of a power cut.
- A session started by `LOG_START` runs until `LOG_STOP` or until the panel loses power. If the car supply appears during it, the session just continues.
- `LOG_STOP` also ends a session started by the car supply. The next session then starts only when the car supply goes away and comes back, or on `LOG_START`.
- With no car supply and no USB host, the board has no power, so these rules only matter on USB power.

### Web app

- **Stack:** TypeScript only: React, Vite and bun, with `vite-plugin-pwa` for offline use. No Rust and no WASM, so **bun is the only build tool**.
  Hosted as a static site on GitHub Pages (Web Serial needs HTTPS), deployed with a `build.sh` like the analyser's.
  The USB link (Web Serial) runs in the main thread. Log decoding and exports run in a web worker, so large files do not freeze the UI.
- **Core modules** (`webapp/src/core/`): plain TypeScript with no React and no browser UI, so `bun test` can run them without a browser:
  `logfmt.ts` (reads log blocks and records), `usbproto.ts` (writes requests, reads replies and stream messages), `dbc.ts`, and the export writers.
  `u64` timestamps and sizes are read as normal numbers, which are exact up to 2^53 (285 years in µs).
- **Keeping the C and TypeScript code in step:** the log format and the USB protocol exist in both languages. The C code in the firmware is the reference, and it writes the test data (`tests/fixtures/`, committed):
  a sample log, one packet of every USB message type with its expected field values, and the numbers of all enums (message types, error codes, states, results).
  - `bun test` must decode all of it to the expected values, and encode every request to exactly the same bytes.
  - `make` in `tests/` writes the test data again and fails if it differs from the committed files. So building the web app needs no C compiler. This only works if both are run, so a GitHub Actions job runs both on every push.
  - Expected values for decoded DBC signals and exports come from `cantools` (`uv run tests/make_dbc_fixtures.py` and `make_table_fixtures.py`, the results are committed), not from our own code. A small synthetic DBC covers what the test DBC does not have: float signals, offsets, signals over 32 bits.
- **Connection:**
  - `navigator.serial.requestPort` with the panel's USB IDs as the filter, then `HELLO` to check that it is really a joulemeter and that the protocol version matches. A panel that was allowed before is found with `getPorts()` and the `connect` event, without a new dialog.
  - Before `HELLO`, DTR is set to false and then to true, because it can already be on after a crashed tab, and only a rising edge resets the panel. The end of an old packet (up to about 4 KB) can still arrive: the parser skips it without an error message.
  - The states are connecting, ready, not answering, and lost. The panel can be busy for a few seconds after power-up (mounting the card, trimming, counting free space), so `HELLO` is repeated for up to 10 s. Other requests time out after 5 s, and a download after 5 s without data.
  - Request IDs are not reused while an old reply can still arrive, and replies with unknown IDs are ignored.
  - When a laptop sleeps, the panel ends the streams and the download **without an end packet**. So after a timeout, a lost port or a wake-up, the app connects again, switches the streams back on, and continues a download from the last good block.
  - If the port cannot be opened, the app says why this usually happens: another tab or program uses it, or on Linux the user has no access.
- **Linux:** the serial port needs access rights (usually the `dialout` group), and ModemManager can hold the port for a few seconds after plugging in. `webapp/` has a udev rule for both (`uaccess` and `ID_MM_DEVICE_IGNORE`), and the "cannot open" message links to it. Windows and macOS need nothing.
- **Status page:** RTC time compared with the PC's clock, card state, free space, car supply, logging state (and whether the car or the web app started it) with Start / Stop buttons, current file and when the recording started (from the name of its first file), CAN error state, live joulemeter values.
  "Recording" is shown only when there is a current file and its block count grows. Otherwise the page says **"not recording"** and why: no card, card error, no car supply, or stopped with `LOG_STOP` until the car is switched off and on. The logger state alone is not enough: it also says "started by the car supply" when there is no card.
  The clock can be set with one button, and optionally automatically on connect when it is off by more than 2 s. The RTC holds the PC's **local** time, the same as the old log names. `SET_TIME` has no sub-seconds, so it is sent at the start of a PC second.
  The panel's name and mileage are also shown and set here. The name is in the header of every page, next to the app's title.
- **Files page:** the list of logs, grouped by session ID and sorted by chunk index. A session can have a `log_notime_…` first chunk and dated later ones, so the names are not used for this.
  Files can come and go between two list pages while logging, so the app removes duplicates.
  - The user picks the target first (the browser only opens the dialog right after a click): one file, or a folder for a session with several chunks. The browser does not allow the Downloads, Documents and Desktop folders themselves, only folders inside them, so the app says that.
  - The original `.jmlog` is written to disk as it arrives. Every block is checked (magic, session ID, sequence number, CRC). A bad block is requested again up to 2 times, then it is kept and reported.
  - The browser puts the data in the real file only when it is closed. So after a cancel or a lost connection, the app closes the partial file and says that it is incomplete.
  - A log on the panel is exported in two steps: download, then export from the downloaded file.
  - `.jmlog` files from a card reader can be opened directly.
- **Live page:** one row per CAN ID with the message name from the DBC, last data, rate and count, and below it a card for each message with its decoded signals (value tables shown as text). It can be paused.
  The button with the name of the active DBC opens a dialog with the loaded DBC files. The export form uses the same one.
- **DBC:** read by a small parser of our own, which uses only the messages, signals, value tables and signal types and skips everything else. Decoding supports Intel and Motorola byte order, signed and unsigned, factor, offset, unit, value tables (`VAL_`) and float signals (`SIG_VALTYPE_`). Extended IDs have bit 31 set in the DBC, the same as in the log, so the IDs are compared as they are.
  It must cope with CRLF, Windows-1252 text (`°C`), comments over several lines, the `VECTOR__INDEPENDENT_SIG_MSG` pseudo-message, frames shorter than the DBC says (their missing signals stay empty), and signals with factor 0 such as `RESERVED` (skipped).
  Multiplexed signals are not decoded yet, so the app warns if a DBC has them instead of showing wrong values.
  The user loads a DBC from disk, and the app keeps the loaded DBCs (IndexedDB), so each car's file is chosen once. Nothing is bundled with the app.
  **The DBC on the panel is the default.** The app reads it when the panel connects or its card comes back, and keeps a copy for each panel ID, so logs of that panel can be exported without the panel. "Save to panel" in the DBC dialog stores a loaded file on the card.
  The user can still choose another file or none. That choice is dropped when the file on the panel is not the same as last time, so everybody gets the new version.
  The choice is remembered for each panel ID (from `HELLO`, or from the log's session record). Panels and cards can move between cars, so the live page and the export dialog always show the active DBC and let the user change it.
  `tests/fixtures/car.dbc` is the test DBC, of a made-up car. It also defines the panel's own `JouleMeter` frame (0x350), and it matches `Send_Energy_CAN`.
- **Time:**
  - Records are ordered and chunks are joined only by the time since power-up. It is one continuous timeline, and setting the clock does not change it. `Time_[s]` starts at the earliest record of the session, which can be older than the session record.
  - The last valid clock reading of the session (session or time-set record) gives `Date_Time` for **all** rows, also for those before the clock was set. Without a valid reading, `Date_Time` is empty.
  - The RTC time is a plain local time without a time zone. In JavaScript it is only handled with `Date.UTC` and the `getUTC…` functions, so the time zone of the PC never changes it.
  - Records are only slightly out of order (frames wait in the RX ring), so they are sorted in a small window, not all in RAM.
- **Exports** (chunks of one session are joined in chunk order). If a chunk is missing, the export shows the gap: old values are not held across it, and it is listed as an event. The first chunks of a long session are the first to be deleted from a full card.
  After an export, the app says what is not in the table: frames whose ID the DBC does not have, missing parts, damaged blocks, and frames that the panel lost. A CSV has no place for events, so only the xlsx lists them.
  - **Decoded CSV / xlsx**, two layouts the user picks:
    - **Fixed rate** (default 20 Hz, selectable): one row per time step, each column holding the last received value. Empty until the message is first received (the old export has zeros there).
    - **Per frame:** one row per received frame, with that message's signals filled in.
  - Columns: `Time_[s]` (since the session start), `Date_Time`, then one column per DBC signal, built like in the old export: `x<ID in hex>_<signal>_[<unit>]`, for example `x350_JouleMeter_Voltage_[V]`. The signal names come from the DBC, so they are not the same as the old ones.
    Values are rounded to the decimals of the signal's factor, otherwise JavaScript writes 0.30000000000000004.
  - CSV has two formats: standard (comma, decimal point, the default) and **Hungarian Excel** (semicolon, decimal comma, UTF-8 with BOM), which opens there with a double click. The app remembers the choice.
  - xlsx: written by a small writer of our own. An xlsx file is a zip of XML files, so the rows are written as XML, compressed with the browser's `CompressionStream` and saved to disk as they are made.
    A 1.5 h chunk at 20 Hz is about 100 000 rows. With 40 signals that is 4 million cells, too much to hold in RAM. `Date_Time` gets a real date format. A file over 4 GB is refused with a clear message. A separate sheet lists the events (CAN errors, dropped frames, time set).
    Excel allows at most 1 048 576 rows, so the per-frame layout is split over several sheets when it is longer (a full chunk at 600 frames/s is about 3.2 million rows). The app suggests CSV for such logs.
  - **Raw CSV / candump**: the undecoded frames, the same output as `tools/jmlog_decode.py`, so both are checked against `tests/expected_decode.txt`.
  - **Original `.jmlog`**, unchanged.
- **Offline use and updates:** all files including the HTML are stored at the first visit, and the app shows when it is ready for offline use, and its version. A new version is installed only when the user agrees (`registerType: 'prompt'`), and never during a transfer.
  The stored app does not expire. Browsers may delete stored data when the disk is nearly full, so the app asks for persistent storage at every start. The browser decides, and an installed app has the best chance.
  Do not copy the analyser's PWA settings: they do not store the HTML, and they reload open tabs on an update. Both apps can share one `github.io` origin, so the database and cache names start with `joulemeter-`.
- **Working without a PCB:** the serial port is behind a small interface with two other implementations:
  - the **simulated panel**: the program in `tests/sim/`, which runs the real firmware code, connected to the app through a small WebSocket bridge (`bun run sim`). The whole app can be built and tried with it.
  - a **fake panel** in TypeScript for `bun test`, for the bad cases: split packets, no answer, lost connection, bad blocks, late replies.

### Checklist

Firmware (the ticked code items are written and build, but are **not tested on hardware** yet):
- [x] **[P0] (.ioc)** USB device strings: manufacturer "SZEnergy", product "Joulemeter v2". Keep ST's VID/PID (0x0483 / 0x5740), and `HELLO` tells the panel apart from other ST serial devices. The serial number string is already the MCU's unique ID.
      Self-powered: disabled, because the board can run from USB alone. `USBD_MAX_POWER` (100 mA by default) is set in a USER CODE block of `usbd_conf.h` after the current is measured.
- [x] **[P0] (.ioc)** DMA for SPI1 (RX on DMA1 channel 2, TX on channel 3, byte width, normal mode), interrupts at priority 3.
- [x] **[P0]** `user_usbproto.c`: pure C, no HAL. Packet header encode / parse with resync on the sync word, message encoders and parsers. Host unit tests.
- [x] **[P0]** `user_sd.c`: the 512-byte data phase of reads and writes by DMA (reads send a constant `0xFF` block from flash). Multi-block read: start (CMD18), next sector into a buffer, stop (CMD12).
      The logger's non-blocking write starts the DMA and returns, so the CPU can sleep while the block is sent.
      Any other SD call first ends a running multi-block read or finishes a running write, so the USB requests can use FatFs at any time.
- [x] **[P0]** `user_usb.c`: RX ring with flow control and TX queue (USER CODE blocks in `usbd_cdc_if.c` call into it), DTR from `CDC_Control_FS` (reset on the rising edge), the request handlers.
- [x] **[P0]** `HELLO`, `GET_STATUS`, `SET_TIME`, `LIST_FILES`, `SYNC`. Logger additions: status, current file and blocks written, `Sync`, and a way to tell the reader that a write is waiting.
- [x] **[P0]** `READ_FILE` / `CANCEL`: the double-buffered pipeline (see "Downloads"). Files that are not contiguous are refused (error "fragmented").
- [ ] **[P0]** Measure the download speed on USB power. With the logger running, check that the download and the log are both complete.
- [ ] **[P0]** Check with several cards that pausing a multi-block read between sectors works (see "Downloads", step 4).
- [x] **[P0]** `STREAM`: the logger passes each frame and event to the USB stream as well as to the block pool. `LIVE` from `User_INA229_Read`.
- [x] **[P1]** `user_dbc.c`: one DBC file on the card, `DBC_INFO` / `DBC_READ` / `DBC_WRITE_START` / `DBC_WRITE` (see "DBC on the panel").
- [x] **[P1]** Logging only while the car supply is present, `LOG_START` / `LOG_STOP`, trim at the end of a session (see "Logging and the power source").
- [ ] **[P2]** `RESET_ENERGY` (the section 1 item), `DELETE_FILE` (refused for the file being written).
- [ ] **[P2]** Firmware update from the web app: a request writes a magic value to a backup register and resets, and early boot jumps to the STM32's system bootloader, which speaks USB DFU (WebUSB).

Web app (`webapp/`):
- [x] **[P0]** Project setup: React, Vite, TypeScript, bun, PWA. Works offline after one visit (checked in a Chromium browser).
- [x] **[P0]** Web worker for decoding and exports (`worker.ts`).
- [x] **[P1]** First deployment with `webapp/build.sh`: https://szenergy.github.io/joulemeter-v2/ (GitHub Pages, `pages` branch).
- [x] **[P0]** Simulated panel as a program: `tests/sim/sim_panel.c`, with stdin/stdout as the USB link, a disk image file, and a made-up CAN bus with the messages of the test DBC. `bun run sim` in `webapp/` connects it to the app over a WebSocket (`webapp/dev/`).
- [x] **[P0]** Test data in `tests/fixtures/`: the sample log from `tests/make_sample_log.c`, and every USB message with its expected values from `tests/make_usb_packets.c`. `make` checks that the committed files are up to date, `make fixtures` writes them again.
- [x] **[P0]** `logfmt.ts` and `usbproto.ts` with `bun test`: the sample log must match `tests/expected_decode.txt`, and the USB packets must match in both directions.
- [x] **[P0]** Connection (states, timeouts, reconnect, see "Connection"), tested with the fake panel. Status page with "not recording" reasons, set clock, start / stop logging.
      Web Serial itself (`serial-port.ts`) is not tested, it needs a real panel.
- [x] **[P0]** Files page: list and download `.jmlog` (with block checks, progress, cancel, resume, and the file being written), open local `.jmlog` files. Port opened with `bufferSize` 1 MiB.
- [x] **[P0]** Raw CSV / candump export.
- [x] **[P0]** Live page with raw frames. (The live joulemeter values are on the status page.)
- [x] **[P1]** DBC parser (`dbc.ts`) and loading, signal decoding, per-car DBC selection, decoded live view.
- [x] **[P1]** The panel's DBC as the default (`panel-dbc.ts`), and "Save to panel".
- [x] **[P1]** Decoded exports (`tableexport.ts`, `xlsx.ts`, `zip.ts`): CSV and xlsx, both layouts, both CSV formats, chunk joining and gaps. Checked against tables made in Python with `cantools` from a log of the simulated panel (`uv run tests/make_table_fixtures.py`, the result is committed).
      A full 64 MB chunk takes about 15–30 s and under 100 MB of RAM. The xlsx files open in openpyxl and in OnlyOffice's converter.
- [ ] **[P1]** Open an exported xlsx in Excel and LibreOffice, and a Hungarian CSV in a Hungarian Excel.
- [ ] **[P1]** GitHub Actions: `make` in `tests/` and `bun test`. The udev rule for Linux.
- [ ] **[P0]** When a PCB is ready, before anything else: connect, status, list and one checked download on the real panel, on Windows and Linux.
- [ ] **[P2]** Plots, live and from logs.
- [ ] **[P2]** DBC multiplexed signals (`m` / `M`), if a car's DBC uses them.
