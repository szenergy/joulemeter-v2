// Writes every USB message with its expected values as JSON, for the web app's tests.

#include <stdio.h>
#include <string.h>
#include "user_usbproto.h"

#define REPLY(type) ((uint8_t)((type) | USBPROTO_REPLY))

static uint8_t payload[USBPROTO_MAX_PAYLOAD];
static bool first = true;

static void Packet(const char *name, uint8_t type, uint8_t id, uint16_t len, const char *fields) {
	uint8_t header[USBPROTO_HEADER_SIZE];
	UsbProto_PutHeader(header, type, id, len);
	printf("%s\n    { \"name\": \"%s\", \"type\": %u, \"requestId\": %u, \"hex\": \"", first ? "" : ",", name, type, id);
	first = false;
	for (uint32_t i = 0; i < sizeof header; i++) printf("%02x", header[i]);
	for (uint32_t i = 0; i < len; i++) printf("%02x", payload[i]);
	printf("\",\n      \"fields\": %s }", fields);
}

int main() {
	printf("{\n  \"constants\": {\n");
#define CONSTANT(x) printf("    \"%s\": %u,\n", #x, (unsigned)(x))
	CONSTANT(USBPROTO_MAGIC); CONSTANT(USBPROTO_VERSION_MAJOR); CONSTANT(USBPROTO_VERSION_MINOR); CONSTANT(USBPROTO_REPLY);
	CONSTANT(USBPROTO_NAME_MAX); CONSTANT(USBPROTO_MAX_REQUEST_PAYLOAD); CONSTANT(USBPROTO_MAX_PAYLOAD);
	CONSTANT(USBPROTO_LIST_MAX_ENTRIES); CONSTANT(USBPROTO_READ_BLOCKS_PER_PACKET);
	CONSTANT(USBPROTO_DBC_BLOCK_SIZE); CONSTANT(USBPROTO_DBC_MAX_SIZE);
	CONSTANT(USBPROTO_STREAM_CAN); CONSTANT(USBPROTO_STREAM_LIVE);
	CONSTANT(USBPROTO_HELLO); CONSTANT(USBPROTO_GET_STATUS); CONSTANT(USBPROTO_SET_TIME); CONSTANT(USBPROTO_LIST_FILES);
	CONSTANT(USBPROTO_READ_FILE); CONSTANT(USBPROTO_CANCEL); CONSTANT(USBPROTO_SYNC); CONSTANT(USBPROTO_STREAM);
	CONSTANT(USBPROTO_LOG_START); CONSTANT(USBPROTO_LOG_STOP); CONSTANT(USBPROTO_DBC_INFO); CONSTANT(USBPROTO_DBC_READ);
	CONSTANT(USBPROTO_DBC_WRITE_START); CONSTANT(USBPROTO_DBC_WRITE); CONSTANT(USBPROTO_SET_NAME); CONSTANT(USBPROTO_SET_MILEAGE);
	CONSTANT(USBPROTO_CAN_BATCH); CONSTANT(USBPROTO_LIVE); CONSTANT(USBPROTO_ERROR);
	CONSTANT(USBPROTO_ERR_UNKNOWN_TYPE); CONSTANT(USBPROTO_ERR_FRAMING); CONSTANT(USBPROTO_ERR_BAD_REQUEST); CONSTANT(USBPROTO_ERR_BUSY);
	CONSTANT(USBPROTO_ERR_NO_CARD); CONSTANT(USBPROTO_ERR_NOT_FOUND); CONSTANT(USBPROTO_ERR_IO); CONSTANT(USBPROTO_ERR_RTC); CONSTANT(USBPROTO_ERR_FRAGMENTED); CONSTANT(USBPROTO_ERR_NO_SPACE); CONSTANT(USBPROTO_ERR_TOO_LARGE);
	CONSTANT(USBPROTO_CARD_NONE); CONSTANT(USBPROTO_CARD_ERROR); CONSTANT(USBPROTO_CARD_READY);
	CONSTANT(USBPROTO_LOG_IDLE); CONSTANT(USBPROTO_LOG_CAR); CONSTANT(USBPROTO_LOG_MANUAL);
	CONSTANT(USBPROTO_MILEAGE_NO_DBC); CONSTANT(USBPROTO_MILEAGE_READY); CONSTANT(USBPROTO_MILEAGE_NOT_MARKED); CONSTANT(USBPROTO_MILEAGE_UNSUPPORTED); CONSTANT(USBPROTO_MILEAGE_DBC_UNUSABLE); CONSTANT(USBPROTO_MILEAGE_NO_CARD);
	CONSTANT(USBPROTO_READ_COMPLETE); CONSTANT(USBPROTO_READ_CANCELLED); CONSTANT(USBPROTO_READ_IO_ERROR); CONSTANT(USBPROTO_READ_FILE_DELETED);
	CONSTANT(LOGFMT_BLOCK_SIZE); CONSTANT(LOGFMT_VERSION); CONSTANT(LOGFMT_ID_EXT);
	CONSTANT(LOGFMT_REC_CAN_FRAME); CONSTANT(LOGFMT_REC_SESSION); CONSTANT(LOGFMT_REC_CAN_ERROR); CONSTANT(LOGFMT_REC_DROPPED);
	printf("    \"LOGFMT_REC_TIME_SET\": %u\n  },\n  \"packets\": [", (unsigned)LOGFMT_REC_TIME_SET);

	// Requests
	Packet("hello", USBPROTO_HELLO, 1, 0, "{}");
	Packet("getStatus", USBPROTO_GET_STATUS, 2, 0, "{}");
	LogFmt_DateTime dt = { 2027, 1, 31, 23, 59, 58, 64, 256 };
	Packet("setTime", USBPROTO_SET_TIME, 3, UsbProto_PutDateTime(payload, &dt),
		"{ \"year\": 2027, \"month\": 1, \"day\": 31, \"hour\": 23, \"minute\": 59, \"second\": 58, \"subsecNum\": 64, \"subsecDen\": 256 }");
	Packet("listFiles", USBPROTO_LIST_FILES, 4, UsbProto_PutListRequest(payload, 300), "{ \"startIndex\": 300 }");
	UsbProto_ReadRequest read = { "log_20261228_102030.jmlog", 17, 4000000000U };
	Packet("readFile", USBPROTO_READ_FILE, 5, UsbProto_PutReadRequest(payload, &read),
		"{ \"name\": \"log_20261228_102030.jmlog\", \"firstBlock\": 17, \"blockCount\": 4000000000 }");
	Packet("cancel", USBPROTO_CANCEL, 6, UsbProto_PutByte(payload, 5), "{ \"value\": 5 }");
	Packet("sync", USBPROTO_SYNC, 7, 0, "{}");
	Packet("stream", USBPROTO_STREAM, 8, UsbProto_PutByte(payload, USBPROTO_STREAM_CAN | USBPROTO_STREAM_LIVE), "{ \"value\": 3 }");
	Packet("logStart", USBPROTO_LOG_START, 9, 0, "{}");
	Packet("logStop", USBPROTO_LOG_STOP, 255, 0, "{}");
	UsbProto_DbcInfo dbc = { "SZElectron_2027.dbc", 70000 };
	const uint8_t dbc_data[5] = { 86, 69, 82, 0, 255 };
	UsbProto_DbcBlock dbc_block = { 136, sizeof dbc_data, dbc_data };
	Packet("dbcInfo", USBPROTO_DBC_INFO, 10, 0, "{}");
	Packet("dbcRead", USBPROTO_DBC_READ, 11, UsbProto_PutDbcReadRequest(payload, 136), "{ \"block\": 136 }");
	Packet("dbcWriteStart", USBPROTO_DBC_WRITE_START, 12, UsbProto_PutDbcInfo(payload, &dbc), "{ \"name\": \"SZElectron_2027.dbc\", \"size\": 70000 }");
	Packet("dbcWrite", USBPROTO_DBC_WRITE, 13, UsbProto_PutDbcBlock(payload, &dbc_block), "{ \"block\": 136, \"data\": [86, 69, 82, 0, 255] }");
	Packet("setName", USBPROTO_SET_NAME, 14, UsbProto_PutName(payload, "Autó 1"), "{ \"name\": \"Autó 1\" }");
	Packet("setMileage", USBPROTO_SET_MILEAGE, 15, UsbProto_PutMileage(payload, 1234567), "{ \"metres\": 1234567 }");

	// Replies
	UsbProto_Hello hello = { USBPROTO_MAGIC, 1, 2, 42, { 0x0029003AU, 0x33385105U, 0xF6343938U } };
	Packet("helloReply", REPLY(USBPROTO_HELLO), 1, UsbProto_PutHello(payload, &hello),
		"{ \"magic\": 844516682, \"versionMajor\": 1, \"versionMinor\": 2, \"firmwareVersion\": 42, \"panelId\": \"0029003A33385105F6343938\" }");
	UsbProto_Status status = {
		.rtc = { 2026, 12, 28, 10, 20, 30, 128, 256 }, .rtc_valid = true, .time_us = 1234567890123ULL, .car_supply = true,
		.card_state = USBPROTO_CARD_READY, .log_state = USBPROTO_LOG_MANUAL, .file_name = "log_20261228_102030.jmlog", .file_blocks = 131071,
		.card_free_bytes = 30000000000ULL, .card_total_bytes = 31000000000ULL, .can_esr = 0x80050015U, .car_session_blocked = true,
		.panel_name = "Autó 1", .mileage_m = 1234567, .mileage_state = USBPROTO_MILEAGE_NOT_MARKED,
	};
	Packet("statusReply", REPLY(USBPROTO_GET_STATUS), 2, UsbProto_PutStatus(payload, &status),
		"{ \"rtc\": { \"year\": 2026, \"month\": 12, \"day\": 28, \"hour\": 10, \"minute\": 20, \"second\": 30, \"subsecNum\": 128, \"subsecDen\": 256 }, "
		"\"rtcValid\": true, \"timeUs\": 1234567890123, \"carSupply\": true, \"cardState\": 2, \"logState\": 2, \"fileName\": \"log_20261228_102030.jmlog\", "
		"\"fileBlocks\": 131071, \"cardFreeBytes\": 30000000000, \"cardTotalBytes\": 31000000000, \"canEsr\": 2147811349, \"carSessionBlocked\": true, "
		"\"panelName\": \"Autó 1\", \"mileageM\": 1234567, \"mileageState\": 2 }");
	UsbProto_FileEntry files[2] = {
		{ "log_20261228_102030.jmlog", 67108864, 0x5D9C, 0x528F, true, true, 0xF0000001U, 3 },
		{ "log_notime_000012.jmlog", 512, 0x0021, 0, false, false, 0, 0 },
	};
	Packet("listReply", REPLY(USBPROTO_LIST_FILES), 4, UsbProto_PutList(payload, files, 2),
		"[ { \"name\": \"log_20261228_102030.jmlog\", \"size\": 67108864, \"fatDate\": 23964, \"fatTime\": 21135, \"beingWritten\": true, \"session\": { \"id\": 4026531841, \"chunkIndex\": 3 } }, "
		"{ \"name\": \"log_notime_000012.jmlog\", \"size\": 512, \"fatDate\": 33, \"fatTime\": 0, \"beingWritten\": false, \"session\": null } ]");
	for (uint32_t i = 0; i < 2U * USBPROTO_READ_BLOCK_SIZE; i++) payload[USBPROTO_READ_DATA_OFFSET + i] = (uint8_t)(i * 7U);
	Packet("readData", REPLY(USBPROTO_READ_FILE), 5, UsbProto_PutReadData(payload, 17, 2), "{ \"firstBlock\": 17, \"blockCount\": 2 }");
	UsbProto_ReadEnd end = { USBPROTO_READ_FILE_DELETED, 70000 };
	Packet("readEnd", REPLY(USBPROTO_READ_FILE), 5, UsbProto_PutReadEnd(payload, &end), "{ \"result\": 3, \"blocksSent\": 70000 }");
	Packet("dbcInfoReply", REPLY(USBPROTO_DBC_INFO), 10, UsbProto_PutDbcInfo(payload, &dbc), "{ \"name\": \"SZElectron_2027.dbc\", \"size\": 70000 }");
	Packet("emptyReply", REPLY(USBPROTO_SYNC), 7, 0, "{}");
	Packet("error", USBPROTO_ERROR, 9, UsbProto_PutError(payload, USBPROTO_ERR_NO_CARD, USBPROTO_LIST_FILES), "{ \"code\": 5, \"requestType\": 4 }");

	// Stream messages
	UsbProto_Live live = { 5000000000ULL, 48.25F, -1.5F, -72.375F, 250000.5F };
	Packet("live", USBPROTO_LIVE, 0, UsbProto_PutLive(payload, &live),
		"{ \"timeUs\": 5000000000, \"voltage\": 48.25, \"current\": -1.5, \"power\": -72.375, \"energy\": 250000.5 }");
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[8] = { 1, 2, 3, 4, 5, 6, 7, 255 };
	LogFmt_CanError error = { 0x80050015U, true };
	LogFmt_BlockInit(block, 0, 5000000000ULL);
	LogFmt_AddCanFrame(block, 5000000100ULL, 0x151U | LOGFMT_ID_EXT, 8, data);
	LogFmt_AddCanFrame(block, 4999999900ULL, 0x151U, 0, data);
	LogFmt_AddDropped(block, 5000000200ULL, 4);
	LogFmt_AddCanError(block, 5000000300ULL, &error);
	Packet("canBatch", USBPROTO_CAN_BATCH, 0, UsbProto_PutCanBatch(payload, block),
		"[ { \"kind\": \"frame\", \"timeUs\": 5000000100, \"id\": 2147483985, \"data\": [1, 2, 3, 4, 5, 6, 7, 255] }, "
		"{ \"kind\": \"frame\", \"timeUs\": 4999999900, \"id\": 337, \"data\": [] }, "
		"{ \"kind\": \"dropped\", \"timeUs\": 5000000200, \"count\": 4 }, "
		"{ \"kind\": \"canError\", \"timeUs\": 5000000300, \"esr\": 2147811349, \"newErrors\": true } ]");
	printf("\n  ]\n}\n");
	return 0;
}
