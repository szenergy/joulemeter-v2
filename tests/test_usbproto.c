#include <stdio.h>
#include <string.h>
#include "user_usbproto.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

#define CAPACITY (USBPROTO_HEADER_SIZE + USBPROTO_MAX_PAYLOAD)

static uint8_t parser_buf[CAPACITY];
static UsbProto_Parser parser;

static uint16_t Make_Packet(uint8_t *buf, uint8_t type, uint8_t id, const uint8_t *payload, uint16_t len) {
	UsbProto_PutHeader(buf, type, id, len);
	memcpy(buf + USBPROTO_HEADER_SIZE, payload, len);
	return (uint16_t)(USBPROTO_HEADER_SIZE + len);
}

// Feeds all bytes and collects the results, like the firmware's main loop does.
typedef struct {
	int packets;
	int framing_errors;
	UsbProto_Packet last;
	uint8_t last_payload[CAPACITY];
} Feed_Result;

static Feed_Result Feed(const uint8_t *data, uint16_t len, uint16_t chunk) {
	Feed_Result r = { 0 };
	uint16_t pos = 0;
	while (pos < len) {
		uint16_t n = (uint16_t)(len - pos < chunk ? len - pos : chunk);
		uint16_t used;
		UsbProto_Packet packet;
		UsbProto_ParseResult result = UsbProto_Parse(&parser, data + pos, n, &used, &packet);
		CHECK(used <= n);
		CHECK(used > 0U || n == 0U);
		pos = (uint16_t)(pos + used);
		if (result == USBPROTO_PARSE_PACKET) {
			r.packets++;
			r.last = packet;
			memcpy(r.last_payload, packet.payload, packet.length);
			r.last.payload = r.last_payload;
		}
		if (result == USBPROTO_PARSE_FRAMING_ERROR) r.framing_errors++;
	}
	return r;
}

static void Test_Packet_In_Pieces() {
	const uint8_t payload[] = { 1, 2, 3, 4, 5 };
	uint8_t stream[64];
	uint16_t len = Make_Packet(stream, USBPROTO_GET_STATUS, 7, payload, sizeof payload);
	len = (uint16_t)(len + Make_Packet(stream + len, USBPROTO_SYNC, 8, NULL, 0));

	for (uint16_t chunk = 1; chunk <= len; chunk++) {
		UsbProto_ParserReset(&parser);
		Feed_Result r = Feed(stream, len, chunk);
		CHECK(r.packets == 2);
		CHECK(r.framing_errors == 0);
		CHECK(r.last.type == USBPROTO_SYNC && r.last.request_id == 8 && r.last.length == 0);
	}

	UsbProto_ParserReset(&parser);
	Feed_Result r = Feed(stream, (uint16_t)(USBPROTO_HEADER_SIZE + sizeof payload), 3);
	CHECK(r.packets == 1);
	CHECK(r.last.type == USBPROTO_GET_STATUS && r.last.request_id == 7);
	CHECK(r.last.length == sizeof payload && memcmp(r.last.payload, payload, sizeof payload) == 0);
}

static void Test_Resync_After_Garbage() {
	uint8_t stream[64];
	uint16_t len = 0;
	const uint8_t garbage[] = { 0x00, 'J', 0x12, 'J', 'M', 0xFF, 0xFF, 0x00, 0x00, 0x00 };
	memcpy(stream, garbage, sizeof garbage);
	len = sizeof garbage;
	len = (uint16_t)(len + Make_Packet(stream + len, USBPROTO_HELLO, 1, NULL, 0));

	for (uint16_t chunk = 1; chunk <= len; chunk++) {
		UsbProto_ParserReset(&parser);
		Feed_Result r = Feed(stream, len, chunk);
		CHECK(r.packets == 1);
		CHECK(r.framing_errors == 1);		// Reported once per resync
		CHECK(r.last.type == USBPROTO_HELLO && r.last.request_id == 1);
	}
}

static void Test_Bad_Length_Check_And_Oversize() {
	uint8_t stream[32];
	UsbProto_PutHeader(stream, USBPROTO_SYNC, 1, 0);
	stream[6] ^= 0x01U;		// Length complement does not match
	uint16_t len = USBPROTO_HEADER_SIZE;
	len = (uint16_t)(len + Make_Packet(stream + len, USBPROTO_SYNC, 2, NULL, 0));

	UsbProto_ParserReset(&parser);
	Feed_Result r = Feed(stream, len, 1);
	CHECK(r.packets == 1 && r.framing_errors == 1 && r.last.request_id == 2);

	// A payload larger than the buffer counts as a bad header, so it cannot block the parser.
	uint8_t small_buf[USBPROTO_HEADER_SIZE + 16];
	UsbProto_Parser small;
	UsbProto_ParserInit(&small, small_buf, sizeof small_buf);
	UsbProto_PutHeader(stream, USBPROTO_SYNC, 3, 17);
	uint16_t used;
	UsbProto_Packet packet;
	CHECK(UsbProto_Parse(&small, stream, USBPROTO_HEADER_SIZE, &used, &packet) == USBPROTO_PARSE_FRAMING_ERROR);
}

static void Test_Hello_And_Status_Round_Trip() {
	uint8_t buf[CAPACITY];
	UsbProto_Hello hello = { USBPROTO_MAGIC, 1, 2, 42, { 0x11111111U, 0x22222222U, 0x33333333U } };
	UsbProto_Packet packet = { USBPROTO_HELLO | USBPROTO_REPLY, 1, UsbProto_PutHello(buf, &hello), buf };
	UsbProto_Hello hello_out;
	CHECK(UsbProto_ParseHello(&packet, &hello_out));
	CHECK(hello_out.magic == USBPROTO_MAGIC && hello_out.version_major == 1 && hello_out.version_minor == 2);
	CHECK(hello_out.firmware_version == 42 && hello_out.uid[2] == 0x33333333U);
	packet.length--;
	CHECK(!UsbProto_ParseHello(&packet, &hello_out));

	UsbProto_Status status = {
		.rtc = { 2026, 12, 28, 10, 20, 30, 128, 256 },
		.rtc_valid = true,
		.time_us = 0x0102030405060708ULL,
		.car_supply = true,
		.card_state = USBPROTO_CARD_READY,
		.log_state = USBPROTO_LOG_MANUAL,
		.file_name = "log_20261228_102030.jmlog",
		.file_blocks = 1234,
		.panel_name = "a name with exactly 31 letters.",
		.mileage_m = 4000000000U,
		.mileage_state = USBPROTO_MILEAGE_READY,
		.card_free_bytes = 30000000000ULL,
		.card_total_bytes = 31000000000ULL,
		.can_esr = 0x00050015U,
		.car_session_blocked = true,
	};
	packet.length = UsbProto_PutStatus(buf, &status);
	UsbProto_Status out;
	memset(&out, 0xAA, sizeof out);
	CHECK(UsbProto_ParseStatus(&packet, &out));
	CHECK(out.rtc.year == 2026 && out.rtc.second == 30 && out.rtc.subsec_den == 256);
	CHECK(out.rtc_valid && out.time_us == status.time_us && out.car_supply);
	CHECK(out.card_state == USBPROTO_CARD_READY && out.log_state == USBPROTO_LOG_MANUAL);
	CHECK(strcmp(out.file_name, status.file_name) == 0 && out.file_blocks == 1234);
	CHECK(strcmp(out.panel_name, status.panel_name) == 0 && out.mileage_m == 4000000000U && out.mileage_state == USBPROTO_MILEAGE_READY);
	CHECK(out.card_free_bytes == status.card_free_bytes && out.card_total_bytes == status.card_total_bytes);
	CHECK(out.can_esr == status.can_esr && out.car_session_blocked);
}

static void Test_List_Round_Trip() {
	uint8_t buf[CAPACITY];
	UsbProto_FileEntry entries[USBPROTO_LIST_MAX_ENTRIES];
	for (uint8_t i = 0; i < USBPROTO_LIST_MAX_ENTRIES; i++) {
		snprintf(entries[i].name, sizeof entries[i].name, "log_notime_%06u.jmlog", i);
		entries[i].size = 512U * i;
		entries[i].fat_date = (uint16_t)(0x5A00U + i);
		entries[i].fat_time = (uint16_t)(0x1200U + i);
		entries[i].being_written = i == 3U;
		entries[i].session_known = i != 4U;
		entries[i].session_id = 0xF0000000U + i;
		entries[i].chunk_index = (uint16_t)(500U + i);
	}
	UsbProto_Packet packet = { USBPROTO_LIST_FILES | USBPROTO_REPLY, 4, 0, buf };
	packet.length = UsbProto_PutList(buf, entries, USBPROTO_LIST_MAX_ENTRIES);
	CHECK(packet.length <= USBPROTO_MAX_PAYLOAD);

	UsbProto_FileEntry out[USBPROTO_LIST_MAX_ENTRIES];
	uint8_t count = 0;
	CHECK(UsbProto_ParseList(&packet, out, &count));
	CHECK(count == USBPROTO_LIST_MAX_ENTRIES);
	CHECK(strcmp(out[11].name, "log_notime_000011.jmlog") == 0 && out[11].size == 512U * 11U);
	CHECK(out[5].fat_date == 0x5A05U && out[5].fat_time == 0x1205U);
	CHECK(out[3].being_written && !out[4].being_written && out[3].session_known && !out[4].session_known);
	CHECK(out[11].session_id == 0xF000000BU && out[11].chunk_index == 511U);

	packet.length = UsbProto_PutList(buf, entries, 0);
	CHECK(UsbProto_ParseList(&packet, out, &count) && count == 0);
	packet.length = 2;		// Says 0 entries, so a longer payload is fine
	buf[0] = 1;
	CHECK(!UsbProto_ParseList(&packet, out, &count));

	uint16_t start = 0;
	packet.length = UsbProto_PutListRequest(buf, 300);
	CHECK(UsbProto_ParseListRequest(&packet, &start) && start == 300);
}

static void Test_Dbc_Messages() {
	uint8_t buf[CAPACITY];
	UsbProto_DbcInfo info = { "SZElectron_2027.dbc", 5538 }, info_out;
	UsbProto_Packet packet = { USBPROTO_DBC_WRITE_START, 9, UsbProto_PutDbcInfo(buf, &info), buf };
	CHECK(packet.length <= USBPROTO_MAX_REQUEST_PAYLOAD);
	CHECK(UsbProto_ParseDbcInfo(&packet, &info_out) && strcmp(info_out.name, info.name) == 0 && info_out.size == 5538);
	packet.length--;
	CHECK(!UsbProto_ParseDbcInfo(&packet, &info_out));

	uint32_t index = 0;
	packet.length = UsbProto_PutDbcReadRequest(buf, 70000);
	CHECK(UsbProto_ParseDbcReadRequest(&packet, &index) && index == 70000);

	uint8_t data[USBPROTO_DBC_BLOCK_SIZE];
	for (uint32_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 3U);
	UsbProto_DbcBlock block = { 5, sizeof data, data }, block_out;
	packet.length = UsbProto_PutDbcBlock(buf, &block);
	CHECK(packet.length == USBPROTO_MAX_REQUEST_PAYLOAD);
	CHECK(UsbProto_ParseDbcBlock(&packet, &block_out) && block_out.index == 5 && block_out.length == sizeof data);
	CHECK(memcmp(block_out.data, data, sizeof data) == 0);
	packet.length = 3;
	CHECK(!UsbProto_ParseDbcBlock(&packet, &block_out));
}

static void Test_Read_Messages() {
	uint8_t buf[CAPACITY];
	UsbProto_ReadRequest request = { "log_20261228_102030.jmlog", 17, 4096 };
	UsbProto_Packet packet = { USBPROTO_READ_FILE, 9, UsbProto_PutReadRequest(buf, &request), buf };
	CHECK(packet.length <= USBPROTO_MAX_REQUEST_PAYLOAD);
	UsbProto_ReadRequest out;
	CHECK(UsbProto_ParseReadRequest(&packet, &out));
	CHECK(strcmp(out.name, request.name) == 0 && out.first_block == 17 && out.block_count == 4096);

	buf[3] = '\0';		// A NUL inside the name
	CHECK(!UsbProto_ParseReadRequest(&packet, &out));
	buf[0] = 0;			// Empty name
	CHECK(!UsbProto_ParseReadRequest(&packet, &out));

	packet.type = USBPROTO_READ_FILE | USBPROTO_REPLY;
	packet.length = UsbProto_PutReadData(buf, 100, 3);
	for (uint16_t i = 0; i < 3U * USBPROTO_READ_BLOCK_SIZE; i++) buf[USBPROTO_READ_DATA_OFFSET + i] = (uint8_t)i;
	uint32_t first = 0;
	uint8_t count = 0;
	const uint8_t *data = NULL;
	CHECK(UsbProto_IsReadData(&packet));
	CHECK(UsbProto_ParseReadData(&packet, &first, &count, &data));
	CHECK(first == 100 && count == 3 && data == buf + USBPROTO_READ_DATA_OFFSET && data[513] == 1);
	UsbProto_ReadEnd end;
	CHECK(!UsbProto_ParseReadEnd(&packet, &end));
	packet.length--;		// Not whole blocks
	CHECK(!UsbProto_ParseReadData(&packet, &first, &count, &data));

	UsbProto_ReadEnd end_in = { USBPROTO_READ_CANCELLED, 77 };
	packet.length = UsbProto_PutReadEnd(buf, &end_in);
	CHECK(!UsbProto_IsReadData(&packet));
	CHECK(UsbProto_ParseReadEnd(&packet, &end) && end.result == USBPROTO_READ_CANCELLED && end.blocks_sent == 77);
}

static void Test_Small_Messages() {
	uint8_t buf[CAPACITY];
	UsbProto_Packet packet = { USBPROTO_ERROR, 5, UsbProto_PutError(buf, USBPROTO_ERR_NO_CARD, USBPROTO_LIST_FILES), buf };
	uint8_t code = 0, type = 0;
	CHECK(UsbProto_ParseError(&packet, &code, &type) && code == USBPROTO_ERR_NO_CARD && type == USBPROTO_LIST_FILES);

	uint8_t value = 0;
	packet.length = UsbProto_PutByte(buf, USBPROTO_STREAM_CAN | USBPROTO_STREAM_LIVE);
	CHECK(UsbProto_ParseByte(&packet, &value) && value == 3);
	packet.length = 0;
	CHECK(!UsbProto_ParseByte(&packet, &value));

	LogFmt_DateTime dt = { 2027, 1, 2, 3, 4, 5, 0, 1 };
	LogFmt_DateTime dt_out;
	packet.length = UsbProto_PutDateTime(buf, &dt);
	CHECK(UsbProto_ParseDateTime(&packet, &dt_out) && dt_out.year == 2027 && dt_out.minute == 4);

	UsbProto_Live live = { 123456789ULL, 48.25F, -1.5F, -72.375F, 250000.5F };
	UsbProto_Live live_out;
	packet.length = UsbProto_PutLive(buf, &live);
	CHECK(UsbProto_ParseLive(&packet, &live_out));
	CHECK(live_out.time_us == live.time_us && live_out.voltage == live.voltage && live_out.current == live.current);
	CHECK(live_out.power == live.power && live_out.energy == live.energy);
}

static void Test_Can_Batch_Round_Trip() {
	uint8_t block[LOGFMT_BLOCK_SIZE];
	const uint8_t data[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	LogFmt_BlockInit(block, 0, 5000000);
	CHECK(LogFmt_AddCanFrame(block, 5000100, 0x350, 8, data));
	CHECK(LogFmt_AddDropped(block, 5000200, 4));

	uint8_t buf[CAPACITY];
	UsbProto_Packet packet = { USBPROTO_CAN_BATCH, 0, UsbProto_PutCanBatch(buf, block), buf };
	CHECK(packet.length < LOGFMT_BLOCK_SIZE);

	uint8_t out[LOGFMT_BLOCK_SIZE];
	CHECK(UsbProto_ParseCanBatch(&packet, out));
	uint16_t pos = 0;
	LogFmt_Record rec;
	uint32_t id = 0;
	uint8_t dlc = 0, frame[8];
	CHECK(LogFmt_NextRecord(out, &pos, &rec) && rec.timestamp_us == 5000100);
	CHECK(LogFmt_ParseCanFrame(&rec, &id, &dlc, frame) && id == 0x350 && dlc == 8 && frame[7] == 8);
	uint32_t dropped = 0;
	CHECK(LogFmt_NextRecord(out, &pos, &rec) && LogFmt_ParseDropped(&rec, &dropped) && dropped == 4);
	CHECK(!LogFmt_NextRecord(out, &pos, &rec));

	packet.length--;
	CHECK(!UsbProto_ParseCanBatch(&packet, out));
}

int main() {
	UsbProto_ParserInit(&parser, parser_buf, sizeof parser_buf);

	Test_Packet_In_Pieces();
	Test_Resync_After_Garbage();
	Test_Bad_Length_Check_And_Oversize();
	Test_Hello_And_Status_Round_Trip();
	Test_List_Round_Trip();
	Test_Dbc_Messages();
	Test_Read_Messages();
	Test_Small_Messages();
	Test_Can_Batch_Round_Trip();

	if (failures == 0) printf("All usbproto tests passed\n");
	return failures == 0 ? 0 : 1;
}
