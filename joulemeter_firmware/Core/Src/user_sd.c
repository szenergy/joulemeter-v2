/*
 * user_sd.c
 *
 *  SPI mode as in the SD Physical Layer Simplified Specification, chapter 7.
 */

#include <string.h>
#include "user_sd.h"
#include "main.h"

#define CMD0	0U		// GO_IDLE_STATE
#define CMD8	8U		// SEND_IF_COND
#define CMD9	9U		// SEND_CSD
#define CMD13	13U		// SEND_STATUS
#define CMD16	16U		// SET_BLOCKLEN
#define CMD17	17U		// READ_SINGLE_BLOCK
#define CMD24	24U		// WRITE_BLOCK
#define CMD55	55U		// APP_CMD
#define CMD58	58U		// READ_OCR
#define ACMD41	(0x80U | 41U)	// SD_SEND_OP_COND, sent after CMD55
#define APP_CMD_FLAG	0x80U

#define R1_READY			0x00U
#define R1_IDLE				0x01U
#define TOKEN_START_BLOCK	0xFEU
#define DATA_RESPONSE_MASK	0x1FU
#define DATA_ACCEPTED		0x05U
#define OCR_CCS				0x40U		// In the first OCR byte: SDHC/SDXC, addressed by sector
#define IF_COND_CHECK		0x1AAU		// 2.7-3.6 V, check pattern 0xAA
#define ACMD41_HCS			0x40000000U

#define INIT_TIMEOUT_MS		1000U
#define READ_TIMEOUT_MS		200U
#define WRITE_TIMEOUT_MS	500U
#define SPI_TIMEOUT_MS		10U
#define INIT_PRESCALER		SPI_BAUDRATEPRESCALER_64	// 250 kHz from 16 MHz, init must be at most 400 kHz

static bool ready;
static bool sector_addressing;
static uint32_t sector_count;
static uint32_t busy_since_ms;
static bool fast_prescaler_saved;
static uint32_t fast_prescaler;
static void (*wait_hook)();

static uint8_t Exchange(uint8_t tx) {
	uint8_t rx = 0xFF;
	HAL_SPI_TransmitReceive(&hspi1, &tx, &rx, 1, SPI_TIMEOUT_MS);
	return rx;
}

static void Transmit(const uint8_t *buf, uint16_t len) {
	HAL_SPI_Transmit(&hspi1, (uint8_t *)buf, len, SPI_TIMEOUT_MS);
}

// HAL_SPI_Receive sends the buffer's own contents, and the card expects MOSI high.
static void Receive(uint8_t *buf, uint16_t len) {
	memset(buf, 0xFF, len);
	HAL_SPI_Receive(&hspi1, buf, len, SPI_TIMEOUT_MS);
}

static void Select() {
	HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_RESET);
}

// The extra clock byte lets the card release MISO after CS goes high.
static void Deselect() {
	HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
	Exchange(0xFF);
}

static bool Fail() {
	Deselect();
	ready = false;
	return false;
}

static void Set_Prescaler(uint32_t prescaler) {
	hspi1.Init.BaudRatePrescaler = prescaler;
	HAL_SPI_Init(&hspi1);
}

static bool Wait_Byte(uint8_t wanted, uint32_t timeout_ms) {
	uint32_t start = HAL_GetTick();
	while (Exchange(0xFF) != wanted) {
		if (HAL_GetTick() - start >= timeout_ms) return false;
		if (wait_hook != NULL) wait_hook();
	}
	return true;
}

static uint8_t Send_Command(uint8_t cmd, uint32_t arg) {
	if (cmd & APP_CMD_FLAG) {
		uint8_t r1 = Send_Command(CMD55, 0);
		if (r1 > R1_IDLE) return r1;
		cmd &= (uint8_t)~APP_CMD_FLAG;
	}

	Deselect();
	Select();
	if (cmd != CMD0 && !Wait_Byte(0xFF, WRITE_TIMEOUT_MS)) return 0xFF;

	// The CRC is checked only for CMD0 and CMD8 in SPI mode.
	uint8_t crc = (cmd == CMD0) ? 0x95U : (cmd == CMD8) ? 0x87U : 0x01U;
	uint8_t frame[6] = {
		(uint8_t)(0x40U | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8), (uint8_t)arg, crc,
	};
	Transmit(frame, sizeof frame);

	uint8_t r1 = 0xFF;
	for (uint8_t i = 0; i < 10U && (r1 & 0x80U); i++) r1 = Exchange(0xFF);
	return r1;
}

static bool Receive_Data(uint8_t *buf, uint16_t len) {
	if (!Wait_Byte(TOKEN_START_BLOCK, READ_TIMEOUT_MS)) return false;
	Receive(buf, len);
	Exchange(0xFF);		// CRC, not checked
	Exchange(0xFF);
	return true;
}

static uint32_t Address(uint32_t sector) {
	return sector_addressing ? sector : sector * USER_SD_SECTOR_SIZE;
}

static uint32_t Csd_Sector_Count(const uint8_t *csd) {
	if ((csd[0] >> 6) == 1U) {
		uint32_t c_size = ((uint32_t)(csd[7] & 0x3FU) << 16) | ((uint32_t)csd[8] << 8) | csd[9];
		return (c_size + 1U) * 1024U;
	}
	uint32_t read_bl_len = csd[5] & 0x0FU;
	uint32_t c_size = ((uint32_t)(csd[6] & 0x03U) << 10) | ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
	uint32_t c_size_mult = ((uint32_t)(csd[9] & 0x03U) << 1) | (csd[10] >> 7);
	return ((c_size + 1U) << (c_size_mult + 2U)) << (read_bl_len - 9U);
}

bool User_SD_IsPresent() {
	return HAL_GPIO_ReadPin(SD_DETECT_GPIO_Port, SD_DETECT_Pin) == GPIO_PIN_RESET;
}

static bool Init_Card() {
	// At least 74 clocks with CS and MOSI high put the card in its native mode, ready for CMD0.
	HAL_GPIO_WritePin(SD_CS_GPIO_Port, SD_CS_Pin, GPIO_PIN_SET);
	for (uint8_t i = 0; i < 10U; i++) Exchange(0xFF);

	uint8_t r1 = 0xFF;
	for (uint8_t i = 0; i < 10U && r1 != R1_IDLE; i++) r1 = Send_Command(CMD0, 0);
	if (r1 != R1_IDLE) return false;

	// Only version 2 cards answer CMD8. They can be SDHC/SDXC.
	bool version_2 = Send_Command(CMD8, IF_COND_CHECK) == R1_IDLE;
	if (version_2) {
		uint8_t r7[4];
		Receive(r7, sizeof r7);
		if ((r7[2] & 0x0FU) != 0x01U || r7[3] != 0xAAU) return false;
	}

	uint32_t start = HAL_GetTick();
	do {
		r1 = Send_Command(ACMD41, version_2 ? ACMD41_HCS : 0U);
	} while (r1 == R1_IDLE && HAL_GetTick() - start < INIT_TIMEOUT_MS);
	if (r1 != R1_READY) return false;

	sector_addressing = false;
	if (version_2) {
		uint8_t ocr[4];
		if (Send_Command(CMD58, 0) != R1_READY) return false;
		Receive(ocr, sizeof ocr);
		sector_addressing = (ocr[0] & OCR_CCS) != 0U;
	}
	if (!sector_addressing && Send_Command(CMD16, USER_SD_SECTOR_SIZE) != R1_READY) return false;

	uint8_t csd[16];
	if (Send_Command(CMD9, 0) != R1_READY || !Receive_Data(csd, sizeof csd)) return false;
	sector_count = Csd_Sector_Count(csd);
	return true;
}

bool User_SD_Init() {
	ready = false;
	if (!User_SD_IsPresent()) return false;

	if (!fast_prescaler_saved) {
		fast_prescaler = hspi1.Init.BaudRatePrescaler;
		fast_prescaler_saved = true;
	}
	Set_Prescaler(INIT_PRESCALER);
	bool ok = Init_Card();
	Deselect();
	Set_Prescaler(fast_prescaler);

	ready = ok;
	return ok;
}

bool User_SD_IsReady() {
	return ready;
}

uint32_t User_SD_SectorCount() {
	return sector_count;
}

bool User_SD_Read(uint8_t *buf, uint32_t sector, uint32_t count) {
	if (!ready) return false;

	for (; count > 0U; count--, sector++, buf += USER_SD_SECTOR_SIZE) {
		if (Send_Command(CMD17, Address(sector)) != R1_READY) return Fail();
		if (!Receive_Data(buf, USER_SD_SECTOR_SIZE)) return Fail();
	}
	Deselect();
	return true;
}

// The data response only says the card received the block. CMD13 reports whether programming it worked.
static bool Programming_Succeeded() {
	uint8_t r1 = Send_Command(CMD13, 0);
	uint8_t r2 = Exchange(0xFF);
	Deselect();
	return r1 == R1_READY && r2 == 0U;
}

bool User_SD_WriteStart(const uint8_t *buf, uint32_t sector) {
	if (!ready) return false;
	if (Send_Command(CMD24, Address(sector)) != R1_READY) return Fail();

	Exchange(0xFF);		// At least one byte gap before the data token
	Exchange(TOKEN_START_BLOCK);
	Transmit(buf, USER_SD_SECTOR_SIZE);
	Exchange(0xFF);		// CRC, not checked
	Exchange(0xFF);
	if ((Exchange(0xFF) & DATA_RESPONSE_MASK) != DATA_ACCEPTED) return Fail();

	busy_since_ms = HAL_GetTick();
	Deselect();			// The card keeps programming while it is deselected
	return true;
}

User_SD_WriteState User_SD_WritePoll() {
	if (!ready) return USER_SD_WRITE_ERROR;

	Select();
	bool busy = Exchange(0xFF) != 0xFFU;
	Deselect();
	if (busy) {
		if (HAL_GetTick() - busy_since_ms < WRITE_TIMEOUT_MS) return USER_SD_WRITE_BUSY;
		Fail();
		return USER_SD_WRITE_ERROR;
	}

	if (!Programming_Succeeded()) {
		Fail();
		return USER_SD_WRITE_ERROR;
	}
	return USER_SD_WRITE_DONE;
}

bool User_SD_Write(const uint8_t *buf, uint32_t sector, uint32_t count) {
	for (; count > 0U; count--, sector++, buf += USER_SD_SECTOR_SIZE) {
		if (!User_SD_WriteStart(buf, sector)) return false;

		Select();
		bool done = Wait_Byte(0xFF, WRITE_TIMEOUT_MS);
		Deselect();
		if (!done || !Programming_Succeeded()) return Fail();
	}
	return true;
}

bool User_SD_WaitReady() {
	if (!ready) return false;

	Select();
	bool done = Wait_Byte(0xFF, WRITE_TIMEOUT_MS);
	Deselect();
	return done || Fail();
}

void User_SD_SetWaitHook(void (*hook)()) {
	wait_hook = hook;
}
