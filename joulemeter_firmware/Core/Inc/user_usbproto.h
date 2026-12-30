/*
 * user_usbproto.h
 *
 *  USB protocol between the panel and the web app (AGENTS.md section 3). Pure C without
 *  HAL, so the host unit tests use the same code. All fields are little-endian.
 *  The web app has a TypeScript port, so a change here must be made there too.
 *
 *  Each packet is an 8-byte header and a payload. A reply has the request's type with
 *  USBPROTO_REPLY set, or the type USBPROTO_ERROR, and the request's ID.
 */

#ifndef INC_USER_USBPROTO_H_
#define INC_USER_USBPROTO_H_

#include <stdint.h>
#include <stdbool.h>
#include "user_logfmt.h"

#define USBPROTO_SYNC0					0x4AU		// 'J'
#define USBPROTO_SYNC1					0x4DU		// 'M'
#define USBPROTO_HEADER_SIZE			8U
#define USBPROTO_MAGIC					0x32564D4AU	// "JMV2" in byte order
#define USBPROTO_VERSION_MAJOR			1U
#define USBPROTO_VERSION_MINOR			1U			// 1: DBC file on the panel, panel name, mileage
#define USBPROTO_REPLY					0x80U

#define USBPROTO_NAME_MAX				31U			// File or panel name length, without the terminating NUL
#define USBPROTO_DBC_BLOCK_SIZE			512U
#define USBPROTO_DBC_MAX_SIZE			(1024U * 1024U)
#define USBPROTO_MAX_REQUEST_PAYLOAD	(4U + USBPROTO_DBC_BLOCK_SIZE)	// DBC_WRITE
#define USBPROTO_LIST_MAX_ENTRIES		12U
#define USBPROTO_READ_BLOCK_SIZE		512U
#define USBPROTO_READ_BLOCKS_PER_PACKET	8U
#define USBPROTO_READ_DATA_OFFSET		4U			// The u32 block index comes before the data
#define USBPROTO_MAX_PAYLOAD			(USBPROTO_READ_DATA_OFFSET + USBPROTO_READ_BLOCKS_PER_PACKET * USBPROTO_READ_BLOCK_SIZE)

// Payload sizes, so a sender can check for room before it writes
#define USBPROTO_LIST_ENTRY_SIZE		(USBPROTO_NAME_MAX + 1U + 15U)
#define USBPROTO_LIST_MAX_PAYLOAD		(1U + USBPROTO_LIST_MAX_ENTRIES * USBPROTO_LIST_ENTRY_SIZE)
#define USBPROTO_READ_END_SIZE			5U
#define USBPROTO_ERROR_SIZE				2U
#define USBPROTO_LIVE_SIZE				24U

#define USBPROTO_STREAM_CAN				0x01U
#define USBPROTO_STREAM_LIVE			0x02U

typedef enum {
	USBPROTO_HELLO = 0x01,
	USBPROTO_GET_STATUS = 0x02,
	USBPROTO_SET_TIME = 0x03,
	USBPROTO_LIST_FILES = 0x04,
	USBPROTO_READ_FILE = 0x05,
	USBPROTO_CANCEL = 0x06,
	USBPROTO_SYNC = 0x07,
	USBPROTO_STREAM = 0x08,
	USBPROTO_LOG_START = 0x09,
	USBPROTO_LOG_STOP = 0x0A,
	USBPROTO_DBC_INFO = 0x0B,
	USBPROTO_DBC_READ = 0x0C,
	USBPROTO_DBC_WRITE_START = 0x0D,
	USBPROTO_DBC_WRITE = 0x0E,
	USBPROTO_SET_NAME = 0x0F,
	USBPROTO_SET_MILEAGE = 0x10,
	USBPROTO_CAN_BATCH = 0x40,		// Stream messages, request ID 0
	USBPROTO_LIVE = 0x41,
	USBPROTO_ERROR = 0x7F,
} UsbProto_Type;

typedef enum {
	USBPROTO_ERR_UNKNOWN_TYPE = 1,
	USBPROTO_ERR_FRAMING,
	USBPROTO_ERR_BAD_REQUEST,		// Wrong payload length or value
	USBPROTO_ERR_BUSY,
	USBPROTO_ERR_NO_CARD,
	USBPROTO_ERR_NOT_FOUND,
	USBPROTO_ERR_IO,
	USBPROTO_ERR_RTC,
	USBPROTO_ERR_FRAGMENTED,		// READ_FILE needs a contiguous file, as the logger creates them
	USBPROTO_ERR_NO_SPACE,
	USBPROTO_ERR_TOO_LARGE,			// The DBC file on the card
} UsbProto_Error;

typedef enum {
	USBPROTO_CARD_NONE,
	USBPROTO_CARD_ERROR,			// Present, but not mounted (yet)
	USBPROTO_CARD_READY,
} UsbProto_CardState;

typedef enum {
	USBPROTO_LOG_IDLE,
	USBPROTO_LOG_CAR,				// Started by the car supply
	USBPROTO_LOG_MANUAL,			// Started by LOG_START
} UsbProto_LogState;

typedef enum {
	USBPROTO_MILEAGE_NO_DBC,
	USBPROTO_MILEAGE_READY,
	USBPROTO_MILEAGE_NOT_MARKED,	// The DBC marks no speed signal
	USBPROTO_MILEAGE_UNSUPPORTED,	// The marked signal cannot be used
	USBPROTO_MILEAGE_DBC_UNUSABLE,	// There is a DBC file, but the panel cannot read it
	USBPROTO_MILEAGE_NO_CARD,		// No usable card to keep it on
} UsbProto_MileageState;

typedef enum {
	USBPROTO_READ_COMPLETE,
	USBPROTO_READ_CANCELLED,
	USBPROTO_READ_IO_ERROR,
	USBPROTO_READ_FILE_DELETED,		// Deleted by the logger to make room for a new file
} UsbProto_ReadResult;

typedef struct {
	uint8_t type;
	uint8_t request_id;
	uint16_t length;
	const uint8_t *payload;
} UsbProto_Packet;

typedef struct {
	uint32_t magic;
	uint8_t version_major;
	uint8_t version_minor;
	uint32_t firmware_version;
	uint32_t uid[3];
} UsbProto_Hello;

typedef struct {
	LogFmt_DateTime rtc;
	bool rtc_valid;
	uint64_t time_us;				// User_Time_Us when the RTC was read
	bool car_supply;
	uint8_t card_state;				// UsbProto_CardState
	uint8_t log_state;				// UsbProto_LogState
	char file_name[USBPROTO_NAME_MAX + 1U];	// The file being written, empty if none
	uint32_t file_blocks;			// Blocks written to it so far
	uint64_t card_free_bytes;
	uint64_t card_total_bytes;
	uint32_t can_esr;
	bool car_session_blocked;		// LOG_STOP: no logging until the car supply goes away and comes back
	char panel_name[USBPROTO_NAME_MAX + 1U];	// UTF-8, empty if not set
	uint32_t mileage_m;
	uint8_t mileage_state;			// UsbProto_MileageState
} UsbProto_Status;

typedef struct {
	char name[USBPROTO_NAME_MAX + 1U];
	uint32_t size;					// Bytes. For the file being written, the part written so far
	uint16_t fat_date;
	uint16_t fat_time;
	bool being_written;
	bool session_known;				// False if the file's first block is not valid
	uint32_t session_id;			// The files of one session have the same ID
	uint16_t chunk_index;
} UsbProto_FileEntry;

typedef struct {
	char name[USBPROTO_NAME_MAX + 1U];
	uint32_t first_block;
	uint32_t block_count;
} UsbProto_ReadRequest;

typedef struct {
	uint8_t result;					// UsbProto_ReadResult
	uint32_t blocks_sent;
} UsbProto_ReadEnd;

typedef struct {
	char name[USBPROTO_NAME_MAX + 1U];
	uint32_t size;					// Bytes
} UsbProto_DbcInfo;

typedef struct {
	uint32_t index;
	uint16_t length;				// Bytes in data
	const uint8_t *data;
} UsbProto_DbcBlock;

typedef struct {
	uint64_t time_us;
	float voltage;					// V
	float current;					// A
	float power;					// W
	float energy;					// J
} UsbProto_Live;

typedef struct {
	uint8_t *buf;
	uint16_t capacity;
	uint16_t fill;
	bool complete;
	bool resyncing;
} UsbProto_Parser;

typedef enum {
	USBPROTO_PARSE_MORE,			// All bytes used, no complete packet yet
	USBPROTO_PARSE_PACKET,
	USBPROTO_PARSE_FRAMING_ERROR,	// Reported once, then bytes are skipped until the next good header
} UsbProto_ParseResult;

// capacity is USBPROTO_HEADER_SIZE + the largest payload expected. A header with a longer payload counts as bad.
void UsbProto_ParserInit(UsbProto_Parser *parser, uint8_t *buf, uint16_t capacity);
void UsbProto_ParserReset(UsbProto_Parser *parser);
// Uses bytes from data until a packet is complete or a framing error is found, and sets *used.
// The packet points into the parser's buffer and stays valid until the next call.
UsbProto_ParseResult UsbProto_Parse(UsbProto_Parser *parser, const uint8_t *data, uint16_t len, uint16_t *used, UsbProto_Packet *packet);

// The Put functions write the payload and return its length. Write the header in front of it.
// The Parse functions check the length, and accept longer payloads (fields added in a minor version).
void UsbProto_PutHeader(uint8_t *buf, uint8_t type, uint8_t request_id, uint16_t length);

uint16_t UsbProto_PutHello(uint8_t *payload, const UsbProto_Hello *hello);
bool UsbProto_ParseHello(const UsbProto_Packet *packet, UsbProto_Hello *hello);
uint16_t UsbProto_PutStatus(uint8_t *payload, const UsbProto_Status *status);
bool UsbProto_ParseStatus(const UsbProto_Packet *packet, UsbProto_Status *status);
uint16_t UsbProto_PutDateTime(uint8_t *payload, const LogFmt_DateTime *dt);
bool UsbProto_ParseDateTime(const UsbProto_Packet *packet, LogFmt_DateTime *dt);

uint16_t UsbProto_PutListRequest(uint8_t *payload, uint16_t start_index);
bool UsbProto_ParseListRequest(const UsbProto_Packet *packet, uint16_t *start_index);
uint16_t UsbProto_PutList(uint8_t *payload, const UsbProto_FileEntry *entries, uint8_t count);
// entries has room for USBPROTO_LIST_MAX_ENTRIES
bool UsbProto_ParseList(const UsbProto_Packet *packet, UsbProto_FileEntry *entries, uint8_t *count);

uint16_t UsbProto_PutReadRequest(uint8_t *payload, const UsbProto_ReadRequest *request);
bool UsbProto_ParseReadRequest(const UsbProto_Packet *packet, UsbProto_ReadRequest *request);
// A data packet's payload is the u32 block index and then whole blocks. The data is filled in by
// the caller (by DMA in the firmware), so this only writes the index.
uint16_t UsbProto_PutReadData(uint8_t *payload, uint32_t first_block, uint8_t block_count);
bool UsbProto_IsReadData(const UsbProto_Packet *packet);
bool UsbProto_ParseReadData(const UsbProto_Packet *packet, uint32_t *first_block, uint8_t *block_count, const uint8_t **data);
uint16_t UsbProto_PutReadEnd(uint8_t *payload, const UsbProto_ReadEnd *end);
bool UsbProto_ParseReadEnd(const UsbProto_Packet *packet, UsbProto_ReadEnd *end);

uint16_t UsbProto_PutDbcInfo(uint8_t *payload, const UsbProto_DbcInfo *info);		// DBC_INFO reply, DBC_WRITE_START
bool UsbProto_ParseDbcInfo(const UsbProto_Packet *packet, UsbProto_DbcInfo *info);
uint16_t UsbProto_PutDbcReadRequest(uint8_t *payload, uint32_t block_index);			// The reply is the block's data
bool UsbProto_ParseDbcReadRequest(const UsbProto_Packet *packet, uint32_t *block_index);
uint16_t UsbProto_PutDbcBlock(uint8_t *payload, const UsbProto_DbcBlock *block);
bool UsbProto_ParseDbcBlock(const UsbProto_Packet *packet, UsbProto_DbcBlock *block);

uint16_t UsbProto_PutName(uint8_t *payload, const char *name);		// SET_NAME
bool UsbProto_ParseName(const UsbProto_Packet *packet, char name[USBPROTO_NAME_MAX + 1U]);
uint16_t UsbProto_PutMileage(uint8_t *payload, uint32_t metres);	// SET_MILEAGE
bool UsbProto_ParseMileage(const UsbProto_Packet *packet, uint32_t *metres);

uint16_t UsbProto_PutByte(uint8_t *payload, uint8_t value);		// CANCEL (request ID), STREAM (mask)
bool UsbProto_ParseByte(const UsbProto_Packet *packet, uint8_t *value);
uint16_t UsbProto_PutError(uint8_t *payload, uint8_t code, uint8_t request_type);
bool UsbProto_ParseError(const UsbProto_Packet *packet, uint8_t *code, uint8_t *request_type);

uint16_t UsbProto_PutLive(uint8_t *payload, const UsbProto_Live *live);
bool UsbProto_ParseLive(const UsbProto_Packet *packet, UsbProto_Live *live);
// The payload is the used part of a log block (header and records, no CRC).
uint16_t UsbProto_PutCanBatch(uint8_t *payload, const uint8_t *block);
// Copies it into a whole block, so LogFmt_NextRecord can read the records.
bool UsbProto_ParseCanBatch(const UsbProto_Packet *packet, uint8_t block[LOGFMT_BLOCK_SIZE]);

#endif /* INC_USER_USBPROTO_H_ */
