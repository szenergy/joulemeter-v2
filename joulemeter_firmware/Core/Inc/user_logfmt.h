/*
 * user_logfmt.h
 *
 *  SD log block and record format (AGENTS.md section 2). Pure C without HAL, so the
 *  host unit tests use the same code. All fields are little-endian.
 *  The web app and tools/jmlog_decode.py have their own decoders, so a change here must
 *  be made there too.
 */

#ifndef INC_USER_LOGFMT_H_
#define INC_USER_LOGFMT_H_

#include <stdint.h>
#include <stdbool.h>

#define LOGFMT_BLOCK_SIZE		512U
#define LOGFMT_ID_EXT			0x80000000U		// Set in the ID of an extended frame, the same as in DBC files
#define LOGFMT_HEADER_SIZE		24U
#define LOGFMT_CRC_OFFSET		(LOGFMT_BLOCK_SIZE - 4U)
#define LOGFMT_PAYLOAD_SIZE		(LOGFMT_CRC_OFFSET - LOGFMT_HEADER_SIZE)
#define LOGFMT_MAGIC			0x474C4D4AU		// "JMLG" in file byte order
#define LOGFMT_VERSION			1U

typedef enum {
	LOGFMT_REC_CAN_FRAME = 0x01,
	LOGFMT_REC_SESSION = 0x02,
	LOGFMT_REC_CAN_ERROR = 0x03,
	LOGFMT_REC_DROPPED = 0x04,
	LOGFMT_REC_TIME_SET = 0x05,
} LogFmt_RecordType;

typedef struct {
	uint16_t year;
	uint8_t month;
	uint8_t day;
	uint8_t hour;
	uint8_t minute;
	uint8_t second;
	uint16_t subsec_num;	// Fraction of the second is subsec_num / subsec_den
	uint16_t subsec_den;
} LogFmt_DateTime;

#define LOGFMT_DATETIME_SIZE	11U

// Also used by the USB protocol, so both store a date/time the same way.
void LogFmt_PutDateTime(uint8_t *p, const LogFmt_DateTime *dt);
void LogFmt_GetDateTime(const uint8_t *p, LogFmt_DateTime *dt);

typedef struct {
	uint32_t firmware_version;
	uint16_t chunk_index;
	bool rtc_valid;
	LogFmt_DateTime rtc;	// Read at the record's timestamp
	uint32_t uid[3];		// The MCU's unique ID, so a log shows which panel wrote it
} LogFmt_Session;

typedef struct {
	uint32_t esr;			// CAN_ESR: error counters, last error code, warning / passive / bus-off flags
	bool new_errors;		// Error events latched since the previous record
} LogFmt_CanError;

typedef struct {
	uint8_t type;
	uint64_t timestamp_us;
	uint8_t length;			// Of payload, which starts after the timestamp offset
	const uint8_t *payload;
} LogFmt_Record;

// CRC-32/MPEG-2: polynomial 0x04C11DB7, init 0xFFFFFFFF, not reflected, no final XOR.
// This is the reset configuration of the STM32 CRC unit.
typedef uint32_t (*LogFmt_CrcFn)(const uint8_t *data, uint32_t len);
uint32_t LogFmt_Crc32Software(const uint8_t *data, uint32_t len);

// Record timestamps are stored as a signed 32-bit offset from base_us (about +-35 min).
// The Add functions return false if the record does not fit; then start a new block.
void LogFmt_BlockInit(uint8_t *block, uint32_t session_id, uint64_t base_us);
bool LogFmt_BlockIsEmpty(const uint8_t *block);
bool LogFmt_AddCanFrame(uint8_t *block, uint64_t timestamp_us, uint32_t id, uint8_t dlc, const uint8_t *data);
bool LogFmt_AddSession(uint8_t *block, uint64_t timestamp_us, const LogFmt_Session *session);
bool LogFmt_AddDropped(uint8_t *block, uint64_t timestamp_us, uint32_t count);
bool LogFmt_AddCanError(uint8_t *block, uint64_t timestamp_us, const LogFmt_CanError *error);
bool LogFmt_AddTimeSet(uint8_t *block, uint64_t timestamp_us, const LogFmt_DateTime *new_time);
// The sequence number is the block's index in the file, known only when it is written.
void LogFmt_BlockSeal(uint8_t *block, uint32_t seq, LogFmt_CrcFn crc);

bool LogFmt_BlockIsValid(const uint8_t *block, uint32_t session_id, uint32_t seq, LogFmt_CrcFn crc);
uint32_t LogFmt_BlockSessionId(const uint8_t *block);
// Start with *pos = 0. Returns false after the last record or at a malformed one.
bool LogFmt_NextRecord(const uint8_t *block, uint16_t *pos, LogFmt_Record *rec);
bool LogFmt_ParseCanFrame(const LogFmt_Record *rec, uint32_t *id, uint8_t *dlc, uint8_t data[8]);
bool LogFmt_ParseSession(const LogFmt_Record *rec, LogFmt_Session *session);
bool LogFmt_ParseDropped(const LogFmt_Record *rec, uint32_t *count);
bool LogFmt_ParseCanError(const LogFmt_Record *rec, LogFmt_CanError *error);
bool LogFmt_ParseTimeSet(const LogFmt_Record *rec, LogFmt_DateTime *new_time);

#endif /* INC_USER_LOGFMT_H_ */
