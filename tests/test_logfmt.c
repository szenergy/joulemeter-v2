#include <stdio.h>
#include <string.h>
#include "user_logfmt.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

#define SESSION_ID 0xA5A5F00DU

// Not memcmp: the struct has a padding byte.
static int Same_DateTime(const LogFmt_DateTime *a, const LogFmt_DateTime *b) {
	return a->year == b->year && a->month == b->month && a->day == b->day && a->hour == b->hour
		&& a->minute == b->minute && a->second == b->second
		&& a->subsec_num == b->subsec_num && a->subsec_den == b->subsec_den;
}

static void Test_Crc_Check_Value() {
	CHECK(LogFmt_Crc32Software((const uint8_t *)"123456789", 9) == 0x0376E6E7U);
}

static void Test_Empty_Block() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	LogFmt_BlockInit(block, SESSION_ID, 1000);
	CHECK(LogFmt_BlockIsEmpty(block));

	uint16_t pos = 0;
	LogFmt_Record rec;
	CHECK(!LogFmt_NextRecord(block, &pos, &rec));
}

static void Test_Can_Frame_Round_Trip() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	LogFmt_BlockInit(block, SESSION_ID, 5000000);

	CHECK(LogFmt_AddCanFrame(block, 5000123, 0x123, 8, data));
	CHECK(LogFmt_AddCanFrame(block, 4999000, 0x1ABCDEF, 3, data));	// Before the base
	CHECK(LogFmt_AddCanFrame(block, 5000200, 0x350, 0, data));
	CHECK(LogFmt_AddCanFrame(block, 5000300, 0x7FF, 12, data));						// DLC clamped to 8
	CHECK(!LogFmt_BlockIsEmpty(block));

	uint16_t pos = 0;
	LogFmt_Record rec;
	uint32_t id;
	uint8_t dlc, out[8];

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(rec.type == LOGFMT_REC_CAN_FRAME && rec.timestamp_us == 5000123);
	CHECK(LogFmt_ParseCanFrame(&rec, &id, &dlc, out));
	CHECK(id == 0x123 && dlc == 8 && memcmp(out, data, 8) == 0);

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(rec.timestamp_us == 4999000);
	CHECK(LogFmt_ParseCanFrame(&rec, &id, &dlc, out));
	CHECK(id == 0x1ABCDEF && dlc == 3 && memcmp(out, data, 3) == 0);

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(LogFmt_ParseCanFrame(&rec, &id, &dlc, out));
	CHECK(id == 0x350 && dlc == 0);

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(LogFmt_ParseCanFrame(&rec, &id, &dlc, out));
	CHECK(dlc == 8);

	CHECK(!LogFmt_NextRecord(block, &pos, &rec));
}

static void Test_Session_And_Dropped_Round_Trip() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	LogFmt_Session in = {
		.firmware_version = 7,
		.chunk_index = 3,
		.rtc_valid = true,
		.rtc = { .year = 2026, .month = 12, .day = 16, .hour = 14, .minute = 30, .second = 5,
				 .subsec_num = 100, .subsec_den = 256 },
		.uid = { 1, 2, 0xFFFFFFFFU },
	};
	LogFmt_BlockInit(block, SESSION_ID, 0);
	CHECK(LogFmt_AddSession(block, 42, &in));
	CHECK(LogFmt_AddDropped(block, 43, 17));

	uint16_t pos = 0;
	LogFmt_Record rec;
	LogFmt_Session out;
	uint32_t count;

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(rec.timestamp_us == 42);
	uint32_t id;
	uint8_t dlc, data[8];
	CHECK(!LogFmt_ParseCanFrame(&rec, &id, &dlc, data));
	CHECK(LogFmt_ParseSession(&rec, &out));
	CHECK(out.firmware_version == 7 && out.chunk_index == 3 && out.rtc_valid);
	CHECK(Same_DateTime(&out.rtc, &in.rtc));

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(LogFmt_ParseDropped(&rec, &count) && count == 17);
}

static void Test_Can_Error_And_Time_Set_Round_Trip() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	LogFmt_CanError error_in = { .esr = 0x80FF0075U, .new_errors = true };
	LogFmt_DateTime time_in = { .year = 2027, .month = 1, .day = 2, .hour = 3, .minute = 4, .second = 5,
								.subsec_num = 6, .subsec_den = 256 };
	LogFmt_BlockInit(block, SESSION_ID, 100);
	CHECK(LogFmt_AddCanError(block, 90, &error_in));
	CHECK(LogFmt_AddTimeSet(block, 110, &time_in));

	uint16_t pos = 0;
	LogFmt_Record rec;
	LogFmt_CanError error_out;
	LogFmt_DateTime time_out;

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(rec.type == LOGFMT_REC_CAN_ERROR && rec.timestamp_us == 90);
	CHECK(!LogFmt_ParseTimeSet(&rec, &time_out));
	CHECK(LogFmt_ParseCanError(&rec, &error_out));
	CHECK(error_out.esr == error_in.esr && error_out.new_errors);

	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	CHECK(rec.type == LOGFMT_REC_TIME_SET && rec.timestamp_us == 110);
	CHECK(LogFmt_ParseTimeSet(&rec, &time_out));
	CHECK(Same_DateTime(&time_out, &time_in));
	CHECK(!LogFmt_NextRecord(block, &pos, &rec));
}

static void Test_Block_Fills_Up() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[8] = { 0 };
	LogFmt_BlockInit(block, SESSION_ID, 0);

	int frames = 0;
	while (LogFmt_AddCanFrame(block, (uint64_t)frames, 0x100, 8, data)) frames++;
	CHECK(frames == LOGFMT_PAYLOAD_SIZE / 19);

	uint16_t pos = 0;
	LogFmt_Record rec;
	int read = 0;
	while (LogFmt_NextRecord(block, &pos, &rec)) read++;
	CHECK(read == frames);
}

static void Test_Offset_Out_Of_Range() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[1] = { 0 };
	LogFmt_BlockInit(block, SESSION_ID, 1ULL << 33);

	CHECK(LogFmt_AddCanFrame(block, (1ULL << 33) + INT32_MAX, 1, 1, data));
	CHECK(!LogFmt_AddCanFrame(block, (1ULL << 33) + INT32_MAX + 1ULL, 1, 1, data));
	CHECK(!LogFmt_AddCanFrame(block, (1ULL << 33) + INT32_MIN - 1LL, 1, 1, data));
}

static void Test_Validity() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[2] = { 0xAB, 0xCD };
	LogFmt_BlockInit(block, SESSION_ID, 0);
	LogFmt_AddCanFrame(block, 1, 0x10, 2, data);
	LogFmt_BlockSeal(block, 12, LogFmt_Crc32Software);

	CHECK(LogFmt_BlockSessionId(block) == SESSION_ID);
	CHECK(LogFmt_BlockIsValid(block, SESSION_ID, 12, LogFmt_Crc32Software));
	CHECK(!LogFmt_BlockIsValid(block, SESSION_ID, 13, LogFmt_Crc32Software));
	CHECK(!LogFmt_BlockIsValid(block, SESSION_ID + 1, 12, LogFmt_Crc32Software));

	block[200] ^= 0x01;
	CHECK(!LogFmt_BlockIsValid(block, SESSION_ID, 12, LogFmt_Crc32Software));
	block[200] ^= 0x01;

	uint8_t erased[LOGFMT_BLOCK_SIZE];
	memset(erased, 0xFF, sizeof erased);
	CHECK(!LogFmt_BlockIsValid(erased, SESSION_ID, 12, LogFmt_Crc32Software));
	memset(erased, 0x00, sizeof erased);
	CHECK(!LogFmt_BlockIsValid(erased, SESSION_ID, 12, LogFmt_Crc32Software));
}

static void Test_Malformed_Records_Stop_Reading() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[8] = { 0 };
	LogFmt_BlockInit(block, SESSION_ID, 0);
	LogFmt_AddCanFrame(block, 1, 0x10, 8, data);

	uint16_t pos = 0;
	LogFmt_Record rec;
	block[LOGFMT_HEADER_SIZE + 1] = 200;	// Length past the used bytes
	CHECK(!LogFmt_NextRecord(block, &pos, &rec));

	pos = 0;
	block[LOGFMT_HEADER_SIZE + 1] = 2;		// Shorter than the timestamp
	CHECK(!LogFmt_NextRecord(block, &pos, &rec));

	pos = 0;
	block[LOGFMT_HEADER_SIZE + 1] = 17;
	block[LOGFMT_HEADER_SIZE + 2 + 4 + 4] = 9;	// DLC above 8
	CHECK(LogFmt_NextRecord(block, &pos, &rec));
	uint32_t id;
	uint8_t dlc, out[8];
	CHECK(!LogFmt_ParseCanFrame(&rec, &id, &dlc, out));
}

int main() {
	Test_Crc_Check_Value();
	Test_Empty_Block();
	Test_Can_Frame_Round_Trip();
	Test_Session_And_Dropped_Round_Trip();
	Test_Can_Error_And_Time_Set_Round_Trip();
	Test_Block_Fills_Up();
	Test_Offset_Out_Of_Range();
	Test_Validity();
	Test_Malformed_Records_Stop_Reading();

	if (failures == 0) printf("All logfmt tests passed\n");
	return failures == 0 ? 0 : 1;
}
