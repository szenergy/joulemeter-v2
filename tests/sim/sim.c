#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "sim.h"
#include "main.h"
#include "fatfs.h"
#include "usbd_cdc_if.h"
#include "user_logger.h"
#include "user_mileage.h"
#include "user_panelfile.h"
#include "user_rtc.h"
#include "user_sd.h"
#include "user_time.h"
#include "user_usb.h"

#define SECTOR 512U

Sim_Faults sim_faults;
Sim_Card_Stats sim_card;
bool sim_card_present = true;
float sim_supply_volts;
float sim_current;
float sim_energy;
void (*sim_tick)();
uint8_t *sim_disk;
bool sim_usb_host_reads = true;

static uint64_t now_us = 1000;
static uint32_t disk_sectors;

GPIO_TypeDef sim_gpioa;
SPI_HandleTypeDef hspi1;
CRC_HandleTypeDef hcrc;
RNG_HandleTypeDef hrng;
static CAN_TypeDef can1;
CAN_HandleTypeDef hcan1 = { &can1 };

// ---- Time. Reading it lets it pass, so loops that wait for something end.

uint32_t HAL_GetTick(void) { return (uint32_t)(++now_us / 1000U); }
uint64_t User_Time_Us() { return ++now_us; }
uint64_t Sim_Now_Us() { return now_us; }

// ---- CRC unit and RNG

static uint32_t Crc(const uint8_t *data, uint32_t len, uint32_t poly, uint32_t init, uint32_t bits) {
	uint32_t crc = init, top = 1U << (bits - 1U);
	for (uint32_t i = 0; i < len; i++) {
		crc ^= (uint32_t)data[i] << (bits - 8U);
		for (int b = 0; b < 8; b++) crc = (crc & top) ? (crc << 1) ^ poly : crc << 1;
	}
	return bits == 32U ? crc : crc & ((1U << bits) - 1U);
}

static CRC_InitTypeDef crc_unit;
HAL_StatusTypeDef HAL_CRC_Init(CRC_HandleTypeDef *h) { crc_unit = h->Init; return HAL_OK; }
uint32_t HAL_CRC_Calculate(CRC_HandleTypeDef *h, uint32_t *data, uint32_t len) {
	(void)h;
	bool own = crc_unit.DefaultPolynomialUse == DEFAULT_POLYNOMIAL_DISABLE;
	uint32_t init = crc_unit.DefaultInitValueUse == DEFAULT_INIT_VALUE_DISABLE ? crc_unit.InitValue : 0xFFFFFFFFU;
	return Crc((uint8_t *)data, len, own ? crc_unit.GeneratingPolynomial : 0x04C11DB7U, init,
			own && crc_unit.CRCLength == CRC_POLYLENGTH_16B ? 16U : 32U);
}

static uint32_t random_state = 12345;
void Sim_Seed(uint32_t seed) { random_state = seed; }
static uint32_t Random() {
	random_state = random_state * 1664525U + 1013904223U;
	return random_state ^ (random_state >> 13);
}
HAL_StatusTypeDef HAL_RNG_Init(RNG_HandleTypeDef *h) { (void)h; return HAL_OK; }
HAL_StatusTypeDef HAL_RNG_DeInit(RNG_HandleTypeDef *h) { (void)h; return HAL_OK; }
HAL_StatusTypeDef HAL_RNG_GenerateRandomNumber(RNG_HandleTypeDef *h, uint32_t *v) { (void)h; *v = Random(); return HAL_OK; }

uint32_t HAL_GetUIDw0(void) { return 0x11111111U; }
uint32_t HAL_GetUIDw1(void) { return 0x22222222U; }
uint32_t HAL_GetUIDw2(void) { return 0x33333333U; }
void HAL_NVIC_DisableIRQ(IRQn_Type irq) { (void)irq; }
void HAL_NVIC_EnableIRQ(IRQn_Type irq) { (void)irq; }

// ---- SD card (SDHC, SPI mode)

static bool spi_mode;			// Off until CMD0, and after the card had no power
static bool programming_error;
static bool cs_low, card_idle, card_crc_on, app_cmd;
static int acmd41_left;
static uint8_t cmd[6];
static int cmd_len;
static uint8_t out[1100];
static int out_len, out_pos;
static bool multi_read;
static uint32_t multi_sector;
static enum { W_NONE, W_TOKEN, W_DATA } write_state;
static uint8_t wbuf[SECTOR + 2U];
static uint32_t wpos, wsector;
static uint32_t busy_bytes;
static uint32_t n_cmd, n_read, n_write;

static bool Hit(uint32_t *counter, uint32_t every) {
	return every != 0U && ++*counter % every == 0U;
}
static void Out(uint8_t b) { out[out_len++] = b; }
static void Out_Clear() { out_len = 0; out_pos = 0; }

static void Card_Power_Off() {
	spi_mode = card_crc_on = app_cmd = multi_read = programming_error = false;
	write_state = W_NONE;
	cmd_len = 0;
	busy_bytes = 0;
	Out_Clear();
}

static bool Is_Unreadable(uint32_t sector) {
	return sim_faults.bad_sector != 0U && sector == sim_faults.bad_sector;
}

static void Out_Block(const uint8_t *data, uint32_t len) {
	uint16_t crc = (uint16_t)Crc(data, len, 0x1021U, 0, 16);
	for (uint32_t i = Random() % 4U; i > 0U; i--) Out(0xFF);
	Out(0xFE);
	int start = out_len;
	for (uint32_t i = 0; i < len; i++) Out(data[i]);
	Out((uint8_t)(crc >> 8));
	Out((uint8_t)crc);
	if (len == SECTOR) {
		sim_card.reads++;
		if (!multi_read && Hit(&n_read, sim_faults.flip_read_every)) {
			out[start + (int)(Random() % SECTOR)] ^= (uint8_t)(1U << (Random() % 8U));
			sim_card.damaged_reads++;
		}
	}
}

static void Execute() {
	uint8_t c = cmd[0] & 0x3FU;
	uint32_t arg = ((uint32_t)cmd[1] << 24) | ((uint32_t)cmd[2] << 16) | ((uint32_t)cmd[3] << 8) | cmd[4];
	bool acmd = app_cmd;
	app_cmd = false;

	if (c == 0U) spi_mode = true;
	if (!spi_mode) return;
	if (multi_read && c != 12U) { sim_card.bad_commands++; return; }
	Out_Clear();
	Out(0xFF);
	uint8_t idle = card_idle ? 0x01U : 0U;
	uint8_t crc7 = 0;
	for (int i = 0; i < 5; i++) {
		for (int b = 7; b >= 0; b--) {
			uint8_t in = (uint8_t)(((cmd[i] >> b) & 1U) ^ (crc7 >> 6));
			crc7 = (uint8_t)((crc7 << 1) & 0x7FU);
			if (in) crc7 ^= 0x09U;
		}
	}
	if ((card_crc_on || c == 0U || c == 8U) && cmd[5] != ((crc7 << 1) | 1U)) {
		sim_card.command_crc_errors++;
		Out(0x08U | idle);
		return;
	}
	if (card_idle && c != 0U && c != 8U && c != 55U && c != 41U && c != 58U && c != 59U) { Out(0x05); return; }
	switch (c) {
	case 0: card_idle = true; card_crc_on = false; acmd41_left = 3; sim_card.inits++; Out(0x01); break;
	case 8: Out(idle); Out(0); Out(0); Out(0x01); Out(0xAA); break;
	case 55: app_cmd = true; Out(idle); break;
	case 41:
		if (!acmd) { Out(0x04U | idle); break; }
		if (--acmd41_left <= 0) card_idle = false;
		Out(card_idle ? 0x01 : 0x00);
		break;
	case 58: Out(idle); Out(0xC0); Out(0xFF); Out(0x80); Out(0x00); break;
	case 59: card_crc_on = arg & 1U; Out(idle); break;
	case 13: Out(0x00); Out(programming_error ? 0x04 : 0x00); programming_error = false; break;
	case 9: {
		uint32_t c_size = disk_sectors / 1024U - 1U;
		uint8_t csd[16] = { 0x40, 0x0E, 0x00, 0x32, 0x5B, 0x59, 0x00, (uint8_t)(c_size >> 16), (uint8_t)(c_size >> 8), (uint8_t)c_size, 0x7F, 0x80, 0x0A, 0x40, 0x00, 0x01 };
		Out(0x00);
		Out_Block(csd, sizeof csd);
		break;
	}
	case 17:
		if (arg >= disk_sectors) { Out(0x40); break; }
		Out(0x00);
		if (!Is_Unreadable(arg)) Out_Block(sim_disk + (uint64_t)arg * SECTOR, SECTOR);
		else if (!sim_faults.bad_sector_silent) { Out(0xFF); Out(0x04); }
		break;
	case 18: Out(0x00); multi_read = true; multi_sector = arg; break;
	case 12:
		if (!multi_read) sim_card.bad_commands++;
		multi_read = false;
		Out_Clear();
		Out(0x5A);				// The end of the data, then the response
		Out(0xFF);
		Out(0x00);
		busy_bytes = 5;
		break;
	case 24:
		if (arg >= disk_sectors) { Out(0x40); break; }
		Out(0x00); write_state = W_TOKEN; wsector = arg; break;
	default: Out(0x04U | idle); sim_card.bad_commands++; break;
	}
}

static void Write_Done() {
	write_state = W_NONE;
	if (Hit(&n_write, sim_faults.flip_write_every)) wbuf[Random() % SECTOR] ^= (uint8_t)(1U << (Random() % 8U));
	Out_Clear();
	uint16_t crc = (uint16_t)(((uint32_t)wbuf[SECTOR] << 8) | wbuf[SECTOR + 1U]);
	if (card_crc_on && crc != Crc(wbuf, SECTOR, 0x1021U, 0, 16)) {
		sim_card.write_crc_errors++;
		Out(0xEB);
		return;
	}
	programming_error = sim_faults.fail_writes > 0U || (sim_faults.bad_write_sector != 0U && wsector == sim_faults.bad_write_sector);
	if (sim_faults.fail_writes > 0U) sim_faults.fail_writes--;
	if (!programming_error || sim_faults.failed_writes_are_stored) {
		memcpy(sim_disk + (uint64_t)wsector * SECTOR, wbuf, SECTOR);
		if (Is_Unreadable(wsector)) sim_faults.bad_sector = 0;
	}
	sim_card.writes++;
	Out(0xE5);
	busy_bytes = 20U + Random() % 200U;
}

static uint8_t Card_Exchange(uint8_t mosi) {
	now_us++;
	if (!sim_card_present) { Card_Power_Off(); return 0xFF; }
	if (!cs_low) {
		if (busy_bytes > 0U) busy_bytes--;
		return 0xFF;
	}
	uint8_t miso = 0xFF;
	if (out_pos < out_len) {
		miso = out[out_pos++];
	} else if (busy_bytes > 0U) {
		busy_bytes--;
		miso = 0x00;
	} else if (multi_read) {
		Out_Clear();
		if (Is_Unreadable(multi_sector)) Out(sim_faults.bad_sector_silent ? 0xFF : 0x04);
		else Out_Block(sim_disk + (uint64_t)multi_sector++ * SECTOR, SECTOR);
		miso = out[out_pos++];
	}

	if (write_state == W_TOKEN) {
		if (mosi == 0xFE) { write_state = W_DATA; wpos = 0; }
	} else if (write_state == W_DATA) {
		wbuf[wpos++] = mosi;
		if (wpos == sizeof wbuf) Write_Done();
	} else if (cmd_len > 0 || (mosi & 0xC0U) == 0x40U) {
		cmd[cmd_len++] = mosi;
		if (cmd_len == 6) {
			cmd_len = 0;
			if (Hit(&n_cmd, sim_faults.flip_command_every) && card_crc_on && (cmd[0] & 0x3FU) != 12U) cmd[1 + Random() % 4U] ^= (uint8_t)(1U << (Random() % 8U));
			Execute();
		}
	}
	return miso;
}

// ---- GPIO and SPI

static const uint8_t *dma_tx;
static uint8_t *dma_rx;
static uint16_t dma_len;
static uint64_t dma_done_us;

static void Dma_Finish() {
	for (uint16_t i = 0; i < dma_len; i++) {
		uint8_t rx = Card_Exchange(dma_tx[i]);
		now_us--;		// Counted already
		if (dma_rx != NULL) dma_rx[i] = rx;
	}
	dma_len = 0;
}

HAL_SPI_StateTypeDef HAL_SPI_GetState(const SPI_HandleTypeDef *h) {
	(void)h;
	if (dma_len == 0U) return HAL_SPI_STATE_READY;
	if (++now_us < dma_done_us) return HAL_SPI_STATE_BUSY;
	Dma_Finish();
	return HAL_SPI_STATE_READY;
}

static HAL_StatusTypeDef Start_Dma(const uint8_t *tx, uint8_t *rx, uint16_t len) {
	if (dma_len != 0U) { sim_card.bus_violations++; return HAL_BUSY; }
	dma_tx = tx; dma_rx = rx; dma_len = len;
	dma_done_us = now_us + len;
	return HAL_OK;
}
HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef *h, const uint8_t *tx, uint16_t len) { (void)h; return Start_Dma(tx, NULL, len); }
HAL_StatusTypeDef HAL_SPI_TransmitReceive_DMA(SPI_HandleTypeDef *h, const uint8_t *tx, uint8_t *rx, uint16_t len) { (void)h; return Start_Dma(tx, rx, len); }
HAL_StatusTypeDef HAL_SPI_Abort(SPI_HandleTypeDef *h) { (void)h; dma_len = 0; return HAL_OK; }
HAL_StatusTypeDef HAL_SPI_Init(SPI_HandleTypeDef *h) { (void)h; return HAL_OK; }

HAL_StatusTypeDef HAL_SPI_TransmitReceive(SPI_HandleTypeDef *h, const uint8_t *tx, uint8_t *rx, uint16_t len, uint32_t timeout) {
	(void)h; (void)timeout;
	if (dma_len != 0U) { sim_card.bus_violations++; return HAL_BUSY; }
	for (uint16_t i = 0; i < len; i++) {
		uint8_t b = Card_Exchange(tx != NULL ? tx[i] : 0xFFU);
		if (rx != NULL) rx[i] = b;
	}
	return HAL_OK;
}
HAL_StatusTypeDef HAL_SPI_Transmit(SPI_HandleTypeDef *h, const uint8_t *tx, uint16_t len, uint32_t t) { return HAL_SPI_TransmitReceive(h, tx, NULL, len, t); }
HAL_StatusTypeDef HAL_SPI_Receive(SPI_HandleTypeDef *h, uint8_t *rx, uint16_t len, uint32_t t) { return HAL_SPI_TransmitReceive(h, NULL, rx, len, t); }

void HAL_GPIO_WritePin(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState level) {
	(void)port;
	if (pin != SD_CS_Pin) return;
	if (dma_len != 0U) sim_card.bus_violations++;
	cs_low = level == GPIO_PIN_RESET;
	if (!cs_low) {
		if (multi_read) sim_card.bad_commands++;	// Deselected without CMD12
		cmd_len = 0;
		Out_Clear();
		write_state = W_NONE;
	}
}
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *port, uint16_t pin) {
	(void)port;
	if (!sim_card_present) Card_Power_Off();
	return pin == SD_DETECT_Pin && sim_card_present ? GPIO_PIN_RESET : GPIO_PIN_SET;
}

// ---- RTC and CAN

RTC_HandleTypeDef hrtc;

static bool rtc_valid = true;
static int64_t rtc_offset_us = 1798452000LL * 1000000;	// 2026-12-28 10:00 at time 0

void Sim_Set_Rtc(int64_t epoch_s, bool valid) {
	rtc_offset_us = epoch_s * 1000000 - (int64_t)now_us;
	rtc_valid = valid;
}
bool User_RTC_IsValid() { return rtc_valid; }
void User_RTC_Get(User_RTC_DateTime *dt) {
	int64_t us = rtc_offset_us + (int64_t)now_us;
	time_t s = (time_t)(us / 1000000);
	struct tm tm;
	gmtime_r(&s, &tm);
	*dt = (User_RTC_DateTime){ (uint16_t)(tm.tm_year + 1900), (uint8_t)(tm.tm_mon + 1), (uint8_t)tm.tm_mday,
		(uint8_t)tm.tm_hour, (uint8_t)tm.tm_min, (uint8_t)tm.tm_sec, (uint16_t)(us % 1000000 * 256 / 1000000), 256 };
}
HAL_StatusTypeDef User_RTC_Set(RTC_TimeTypeDef *time, RTC_DateTypeDef *date) {
	struct tm tm = { .tm_year = date->Year + 100, .tm_mon = date->Month - 1, .tm_mday = date->Date,
		.tm_hour = time->Hours, .tm_min = time->Minutes, .tm_sec = time->Seconds };
	Sim_Set_Rtc(timegm(&tm), true);
	User_Logger_LogTimeSet();
	return HAL_OK;
}

static User_CAN_Frame ring[USER_CAN_RX_BUFFER_LEN];
static uint32_t ring_head, ring_tail;
static User_CAN_Stats can_stats;
bool Sim_Push_Frame(uint32_t id, uint8_t dlc, const uint8_t *data) {
	if (ring_head - ring_tail >= USER_CAN_RX_BUFFER_LEN) { can_stats.dropped_buffer_full++; return false; }
	User_CAN_Frame *f = &ring[ring_head++ % USER_CAN_RX_BUFFER_LEN];
	f->timestamp_us = now_us;
	f->id = id;
	f->dlc = dlc;
	memcpy(f->data, data, dlc);
	return true;
}
bool User_CAN_Pop(User_CAN_Frame *f) {
	if (ring_tail == ring_head) return false;
	*f = ring[ring_tail++ % USER_CAN_RX_BUFFER_LEN];
	return true;
}
User_CAN_Stats User_CAN_GetStats() { return can_stats; }
bool User_CAN_TakeErrorStatus(uint32_t *esr) { *esr = 0; return false; }

// ---- USB

static USBD_CDC_HandleTypeDef cdc;
USBD_HandleTypeDef hUsbDeviceFS;
static uint8_t to_host[1U << 22];
static uint32_t to_host_len;
static uint64_t tx_done_us;
static uint8_t to_panel[4096];
static uint32_t to_panel_len, to_panel_pos;
static bool rx_armed;

uint8_t CDC_Transmit_FS(uint8_t *buf, uint16_t len) {
	if (cdc.TxState != 0U) return USBD_BUSY;
	cdc.TxState = 1;
	tx_done_us = now_us + len;
	if (to_host_len + len > sizeof to_host) { printf("sim: USB buffer full\n"); exit(1); }
	memcpy(to_host + to_host_len, buf, len);
	to_host_len += len;
	return USBD_OK;
}
uint8_t USBD_CDC_ReceivePacket(USBD_HandleTypeDef *dev) { (void)dev; rx_armed = true; return USBD_OK; }

static void Usb_Step() {
	if (cdc.TxState != 0U && sim_usb_host_reads && now_us >= tx_done_us) cdc.TxState = 0;
	if (hUsbDeviceFS.dev_state == USBD_STATE_CONFIGURED && rx_armed && to_panel_pos < to_panel_len) {
		uint32_t n = to_panel_len - to_panel_pos;
		if (n > CDC_DATA_FS_MAX_PACKET_SIZE) n = CDC_DATA_FS_MAX_PACKET_SIZE;
		rx_armed = User_USB_OnReceive(to_panel + to_panel_pos, n);
		to_panel_pos += n;
	}
}

void Sim_Usb_Plug() {
	hUsbDeviceFS.pClassData = &cdc;
	cdc.TxState = 0;
	rx_armed = true;
	User_USB_OnConnect();
	hUsbDeviceFS.dev_state = USBD_STATE_CONFIGURED;
}
void Sim_Usb_Unplug() {
	hUsbDeviceFS.dev_state = 1;
	User_USB_OnLineState(0);
}
void Sim_Usb_Close() {
	User_USB_OnLineState(0);
}
void Sim_Usb_Open() {
	User_USB_OnLineState(0);
	User_USB_OnLineState(1);
}
void Sim_Usb_Send(const uint8_t *data, uint32_t len) {
	if (to_panel_pos == to_panel_len) to_panel_pos = to_panel_len = 0;
	memcpy(to_panel + to_panel_len, data, len);
	to_panel_len += len;
}
uint32_t Sim_Usb_Receive(uint8_t *data, uint32_t max) {
	uint32_t n = to_host_len < max ? to_host_len : max;
	memcpy(data, to_host, n);
	memmove(to_host, to_host + n, to_host_len - n);
	to_host_len -= n;
	return n;
}

// ---- Main loop, like User_Loop()

bool Sim_Init(const char *disk_path, uint32_t sectors) {
	bool is_new = true;
	int fd = -1;
	int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
	if (disk_path != NULL) {
		struct stat st;
		fd = open(disk_path, O_RDWR | O_CREAT, 0644);
		if (fd < 0 || fstat(fd, &st) != 0) { perror(disk_path); exit(1); }
		is_new = st.st_size == 0;
		if (!is_new) sectors = (uint32_t)(st.st_size / SECTOR);
		else if (ftruncate(fd, (off_t)sectors * SECTOR) != 0) { perror(disk_path); exit(1); }
		flags = MAP_SHARED;
	}
	disk_sectors = sectors;
	sim_disk = mmap(NULL, (size_t)sectors * SECTOR, PROT_READ | PROT_WRITE, flags, fd, 0);
	if (sim_disk == MAP_FAILED) { perror("mmap"); exit(1); }
	if (fd >= 0) close(fd);
	MX_FATFS_Init();
	return is_new;
}

void Sim_Run_Ms(uint32_t ms) {
	static uint64_t last_tick_us;
	uint64_t end = now_us + (uint64_t)ms * 1000U;
	while (now_us < end) {
		User_Logger_Poll();
		User_USB_Poll();
		User_PanelFile_Poll();
		User_Mileage_Poll();
		if (now_us - last_tick_us >= 50000U) {
			last_tick_us = now_us;
			User_Logger_SetSupplyVoltage(sim_supply_volts);
			User_USB_StreamLive(now_us, sim_supply_volts, sim_current, sim_supply_volts * sim_current, sim_energy);
			if (sim_tick != NULL) sim_tick();
		}
		Usb_Step();
		now_us += 5U;
	}
}
