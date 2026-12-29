/*
 * user_logfmt.c
 */

#include <string.h>
#include "user_logfmt.h"

#define OFS_MAGIC		0U
#define OFS_VERSION		4U
#define OFS_FLAGS		5U
#define OFS_USED		6U
#define OFS_SESSION		8U
#define OFS_SEQ			12U
#define OFS_BASE		16U

#define RECORD_HEAD_SIZE	2U		// Type and length
#define TIMESTAMP_SIZE		4U
#define CAN_FRAME_FIXED		(TIMESTAMP_SIZE + 4U + 1U)
#define SESSION_SIZE		(TIMESTAMP_SIZE + 4U + 2U + 1U + LOGFMT_DATETIME_SIZE + 12U)
#define DROPPED_SIZE		(TIMESTAMP_SIZE + 4U)
#define CAN_ERROR_SIZE		(TIMESTAMP_SIZE + 4U + 1U)
#define TIME_SET_SIZE		(TIMESTAMP_SIZE + LOGFMT_DATETIME_SIZE)

#define SESSION_FLAG_RTC_VALID	0x01U
#define CAN_ERROR_FLAG_NEW		0x01U

static void Put16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void Put32(uint8_t *p, uint32_t v) {
	Put16(p, (uint16_t)v);
	Put16(p + 2, (uint16_t)(v >> 16));
}

static void Put64(uint8_t *p, uint64_t v) {
	Put32(p, (uint32_t)v);
	Put32(p + 4, (uint32_t)(v >> 32));
}

static uint16_t Get16(const uint8_t *p) {
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t Get32(const uint8_t *p) {
	return Get16(p) | ((uint32_t)Get16(p + 2) << 16);
}

static uint64_t Get64(const uint8_t *p) {
	return Get32(p) | ((uint64_t)Get32(p + 4) << 32);
}

uint32_t LogFmt_Crc32Software(const uint8_t *data, uint32_t len) {
	uint32_t crc = 0xFFFFFFFFU;
	for (uint32_t i = 0; i < len; i++) {
		crc ^= (uint32_t)data[i] << 24;
		for (uint8_t bit = 0; bit < 8U; bit++) {
			crc = (crc & 0x80000000U) ? (crc << 1) ^ 0x04C11DB7U : crc << 1;
		}
	}
	return crc;
}

void LogFmt_BlockInit(uint8_t *block, uint32_t session_id, uint64_t base_us) {
	memset(block, 0, LOGFMT_BLOCK_SIZE);
	Put32(block + OFS_MAGIC, LOGFMT_MAGIC);
	block[OFS_VERSION] = LOGFMT_VERSION;
	Put32(block + OFS_SESSION, session_id);
	Put64(block + OFS_BASE, base_us);
}

bool LogFmt_BlockIsEmpty(const uint8_t *block) {
	return Get16(block + OFS_USED) == 0U;
}

// Returns the record's payload area, with the timestamp offset already written.
static uint8_t *Reserve_Record(uint8_t *block, uint8_t type, uint8_t length, uint64_t timestamp_us) {
	uint16_t used = Get16(block + OFS_USED);
	if (used + RECORD_HEAD_SIZE + length > LOGFMT_PAYLOAD_SIZE) return NULL;

	int64_t offset = (int64_t)(timestamp_us - Get64(block + OFS_BASE));
	if (offset > INT32_MAX || offset < INT32_MIN) return NULL;

	uint8_t *rec = block + LOGFMT_HEADER_SIZE + used;
	rec[0] = type;
	rec[1] = length;
	Put32(rec + RECORD_HEAD_SIZE, (uint32_t)(int32_t)offset);
	Put16(block + OFS_USED, (uint16_t)(used + RECORD_HEAD_SIZE + length));
	return rec + RECORD_HEAD_SIZE + TIMESTAMP_SIZE;
}

bool LogFmt_AddCanFrame(uint8_t *block, uint64_t timestamp_us, uint32_t id, uint8_t dlc, const uint8_t *data) {
	if (dlc > 8U) dlc = 8U;
	uint8_t *p = Reserve_Record(block, LOGFMT_REC_CAN_FRAME, (uint8_t)(CAN_FRAME_FIXED + dlc), timestamp_us);
	if (p == NULL) return false;

	Put32(p, id);
	p[4] = dlc;
	memcpy(p + 5, data, dlc);
	return true;
}

void LogFmt_PutDateTime(uint8_t *p, const LogFmt_DateTime *dt) {
	Put16(p, dt->year);
	p[2] = dt->month;
	p[3] = dt->day;
	p[4] = dt->hour;
	p[5] = dt->minute;
	p[6] = dt->second;
	Put16(p + 7, dt->subsec_num);
	Put16(p + 9, dt->subsec_den);
}

void LogFmt_GetDateTime(const uint8_t *p, LogFmt_DateTime *dt) {
	dt->year = Get16(p);
	dt->month = p[2];
	dt->day = p[3];
	dt->hour = p[4];
	dt->minute = p[5];
	dt->second = p[6];
	dt->subsec_num = Get16(p + 7);
	dt->subsec_den = Get16(p + 9);
}

bool LogFmt_AddSession(uint8_t *block, uint64_t timestamp_us, const LogFmt_Session *session) {
	uint8_t *p = Reserve_Record(block, LOGFMT_REC_SESSION, SESSION_SIZE, timestamp_us);
	if (p == NULL) return false;

	Put32(p, session->firmware_version);
	Put16(p + 4, session->chunk_index);
	p[6] = session->rtc_valid ? SESSION_FLAG_RTC_VALID : 0U;
	LogFmt_PutDateTime(p + 7, &session->rtc);
	for (uint8_t i = 0; i < 3U; i++) Put32(p + 7 + LOGFMT_DATETIME_SIZE + 4U * i, session->uid[i]);
	return true;
}

bool LogFmt_AddDropped(uint8_t *block, uint64_t timestamp_us, uint32_t count) {
	uint8_t *p = Reserve_Record(block, LOGFMT_REC_DROPPED, DROPPED_SIZE, timestamp_us);
	if (p == NULL) return false;

	Put32(p, count);
	return true;
}

bool LogFmt_AddCanError(uint8_t *block, uint64_t timestamp_us, const LogFmt_CanError *error) {
	uint8_t *p = Reserve_Record(block, LOGFMT_REC_CAN_ERROR, CAN_ERROR_SIZE, timestamp_us);
	if (p == NULL) return false;

	Put32(p, error->esr);
	p[4] = error->new_errors ? CAN_ERROR_FLAG_NEW : 0U;
	return true;
}

bool LogFmt_AddTimeSet(uint8_t *block, uint64_t timestamp_us, const LogFmt_DateTime *new_time) {
	uint8_t *p = Reserve_Record(block, LOGFMT_REC_TIME_SET, TIME_SET_SIZE, timestamp_us);
	if (p == NULL) return false;

	LogFmt_PutDateTime(p, new_time);
	return true;
}

void LogFmt_BlockSeal(uint8_t *block, uint32_t seq, LogFmt_CrcFn crc) {
	Put32(block + OFS_SEQ, seq);
	Put32(block + LOGFMT_CRC_OFFSET, crc(block, LOGFMT_CRC_OFFSET));
}

bool LogFmt_BlockIsValid(const uint8_t *block, uint32_t session_id, uint32_t seq, LogFmt_CrcFn crc) {
	return Get32(block + OFS_MAGIC) == LOGFMT_MAGIC
		&& Get32(block + OFS_SESSION) == session_id
		&& Get32(block + OFS_SEQ) == seq
		&& Get16(block + OFS_USED) <= LOGFMT_PAYLOAD_SIZE
		&& Get32(block + LOGFMT_CRC_OFFSET) == crc(block, LOGFMT_CRC_OFFSET);
}

uint32_t LogFmt_BlockSessionId(const uint8_t *block) {
	return Get32(block + OFS_SESSION);
}

bool LogFmt_NextRecord(const uint8_t *block, uint16_t *pos, LogFmt_Record *rec) {
	uint16_t used = Get16(block + OFS_USED);
	if (used > LOGFMT_PAYLOAD_SIZE || *pos + RECORD_HEAD_SIZE > used) return false;

	const uint8_t *p = block + LOGFMT_HEADER_SIZE + *pos;
	uint8_t length = p[1];
	if (length < TIMESTAMP_SIZE || *pos + RECORD_HEAD_SIZE + length > used) return false;

	rec->type = p[0];
	rec->timestamp_us = Get64(block + OFS_BASE) + (int64_t)(int32_t)Get32(p + RECORD_HEAD_SIZE);
	rec->length = (uint8_t)(length - TIMESTAMP_SIZE);
	rec->payload = p + RECORD_HEAD_SIZE + TIMESTAMP_SIZE;
	*pos = (uint16_t)(*pos + RECORD_HEAD_SIZE + length);
	return true;
}

bool LogFmt_ParseCanFrame(const LogFmt_Record *rec, uint32_t *id, uint8_t *dlc, uint8_t data[8]) {
	if (rec->type != LOGFMT_REC_CAN_FRAME || rec->length < CAN_FRAME_FIXED - TIMESTAMP_SIZE) return false;

	uint8_t n = rec->payload[4];
	if (n > 8U || rec->length != CAN_FRAME_FIXED - TIMESTAMP_SIZE + n) return false;

	*id = Get32(rec->payload);
	*dlc = n;
	memcpy(data, rec->payload + 5, n);
	return true;
}

bool LogFmt_ParseSession(const LogFmt_Record *rec, LogFmt_Session *session) {
	if (rec->type != LOGFMT_REC_SESSION || rec->length < SESSION_SIZE - TIMESTAMP_SIZE) return false;

	session->firmware_version = Get32(rec->payload);
	session->chunk_index = Get16(rec->payload + 4);
	session->rtc_valid = (rec->payload[6] & SESSION_FLAG_RTC_VALID) != 0U;
	LogFmt_GetDateTime(rec->payload + 7, &session->rtc);
	for (uint8_t i = 0; i < 3U; i++) session->uid[i] = Get32(rec->payload + 7 + LOGFMT_DATETIME_SIZE + 4U * i);
	return true;
}

bool LogFmt_ParseDropped(const LogFmt_Record *rec, uint32_t *count) {
	if (rec->type != LOGFMT_REC_DROPPED || rec->length < DROPPED_SIZE - TIMESTAMP_SIZE) return false;

	*count = Get32(rec->payload);
	return true;
}

bool LogFmt_ParseCanError(const LogFmt_Record *rec, LogFmt_CanError *error) {
	if (rec->type != LOGFMT_REC_CAN_ERROR || rec->length < CAN_ERROR_SIZE - TIMESTAMP_SIZE) return false;

	error->esr = Get32(rec->payload);
	error->new_errors = (rec->payload[4] & CAN_ERROR_FLAG_NEW) != 0U;
	return true;
}

bool LogFmt_ParseTimeSet(const LogFmt_Record *rec, LogFmt_DateTime *new_time) {
	if (rec->type != LOGFMT_REC_TIME_SET || rec->length < TIME_SET_SIZE - TIMESTAMP_SIZE) return false;

	LogFmt_GetDateTime(rec->payload, new_time);
	return true;
}
