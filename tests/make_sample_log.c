// Writes a small log file like the firmware does, for the decoder test.

#include <stdio.h>
#include <string.h>
#include "user_logfmt.h"

#define SESSION_ID 0x1234ABCDU
#define POWER_UP_TO_SESSION_US 2000000U

static void Write_Block(FILE *f, uint8_t *block, uint32_t seq, uint32_t session_id) {
	(void)session_id;
	LogFmt_BlockSeal(block, seq, LogFmt_Crc32Software);
	fwrite(block, 1, LOGFMT_BLOCK_SIZE, f);
}

int main(int argc, char **argv) {
	if (argc != 2) return 2;
	FILE *f = fopen(argv[1], "wb");
	if (f == NULL) return 1;

	uint8_t block[LOGFMT_BLOCK_SIZE];
	LogFmt_Session session = {
		.firmware_version = 1, .chunk_index = 0, .rtc_valid = true,
		.rtc = { .year = 2026, .month = 12, .day = 16, .hour = 14, .minute = 30, .second = 5, .subsec_num = 128, .subsec_den = 256 },
		.uid = { 0x0029003AU, 0x33385105U, 0x36343938U },
	};
	LogFmt_BlockInit(block, SESSION_ID, POWER_UP_TO_SESSION_US);
	LogFmt_AddSession(block, POWER_UP_TO_SESSION_US, &session);
	Write_Block(f, block, 0, SESSION_ID);

	const uint8_t data[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04 };
	LogFmt_CanError error = { .esr = 0x00050015U, .new_errors = true };
	LogFmt_DateTime new_time = { .year = 2026, .month = 12, .day = 16, .hour = 15, .minute = 0, .second = 0, .subsec_den = 256 };

	LogFmt_BlockInit(block, SESSION_ID, 2100000);
	LogFmt_AddCanFrame(block, 2100000, 0x123, 4, data);
	LogFmt_AddCanFrame(block, 2050000, 0x18FF50E5U | LOGFMT_ID_EXT, 8, data);	// Older than the frame before
	LogFmt_AddCanFrame(block, 2150000, 0x350U, 8, data);
	LogFmt_AddCanFrame(block, 2160000, 0x7DFU, 0, data);
	LogFmt_AddCanFrame(block, 2165000, 0x151U, 2, data);
	LogFmt_AddCanFrame(block, 2166000, 0x151U | LOGFMT_ID_EXT, 2, data);	// Not the same message
	LogFmt_AddDropped(block, 2170000, 3);
	LogFmt_AddCanError(block, 2180000, &error);
	Write_Block(f, block, 1, SESSION_ID);

	LogFmt_BlockInit(block, SESSION_ID, 3000000);
	LogFmt_AddTimeSet(block, 3000000, &new_time);
	LogFmt_AddCanFrame(block, 3500000, 0x100, 1, data);
	Write_Block(f, block, 2, SESSION_ID);

	// A damaged block: must be skipped, but the blocks after it are good.
	LogFmt_BlockInit(block, SESSION_ID, 4000000);
	LogFmt_AddCanFrame(block, 4000000, 0x101, 1, data);
	LogFmt_BlockSeal(block, 3, LogFmt_Crc32Software);
	block[40] ^= 0x10U;
	fwrite(block, 1, LOGFMT_BLOCK_SIZE, f);

	// The clock is set back: the order must not change. The timestamps no longer fit in 32 bits.
	new_time.hour = 14;
	LogFmt_BlockInit(block, SESSION_ID, 5000000000ULL);
	LogFmt_AddCanFrame(block, 5000000000ULL, 0x102, 1, data);
	LogFmt_AddTimeSet(block, 5000500000ULL, &new_time);
	LogFmt_AddCanFrame(block, 5001000000ULL, 0x103, 1, data);
	Write_Block(f, block, 4, SESSION_ID);

	// Left over from an older session: must not be decoded.
	LogFmt_BlockInit(block, SESSION_ID + 1U, 0);
	LogFmt_AddCanFrame(block, 0, 0x666, 1, data);
	Write_Block(f, block, 5, SESSION_ID + 1U);

	fclose(f);
	return 0;
}
