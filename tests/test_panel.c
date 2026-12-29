// Runs the firmware's SD, logger and USB code on a simulated panel (sim/).

#include <stdio.h>
#include <string.h>
#include "sim.h"
#include "fatfs.h"
#include "user_logfmt.h"
#include "user_logger.h"
#include "user_sd.h"
#include "user_usb.h"
#include "user_usbproto.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

#define CARD_SECTORS (320U * 2048U)		// 320 MB

static uint8_t parser_buf[USBPROTO_HEADER_SIZE + USBPROTO_MAX_PAYLOAD];
static UsbProto_Parser parser;
static uint8_t next_id = 1;
static uint32_t live_count, can_frames_streamed;

static uint8_t Send(uint8_t type, const uint8_t *payload, uint16_t len) {
	uint8_t buf[128];
	uint8_t id = next_id;
	next_id = next_id == 255U ? 1U : (uint8_t)(next_id + 1U);
	UsbProto_PutHeader(buf, type, id, len);
	if (len > 0U) memcpy(buf + USBPROTO_HEADER_SIZE, payload, len);
	Sim_Usb_Send(buf, USBPROTO_HEADER_SIZE + len);
	return id;
}

// The next reply or error. Stream messages are counted.
static bool Receive(UsbProto_Packet *packet, uint32_t timeout_ms) {
	static uint8_t buf[1024];
	static uint32_t len, pos;
	for (uint32_t t = 0; t <= timeout_ms;) {
		if (pos == len) {
			pos = 0;
			len = Sim_Usb_Receive(buf, sizeof buf);
			if (len == 0U) { Sim_Run_Ms(1); t++; continue; }
		}
		uint16_t used;
		UsbProto_ParseResult r = UsbProto_Parse(&parser, buf + pos, (uint16_t)(len - pos), &used, packet);
		pos += used;
		CHECK(r != USBPROTO_PARSE_FRAMING_ERROR);
		if (r != USBPROTO_PARSE_PACKET) continue;
		if (packet->type == USBPROTO_LIVE) { live_count++; continue; }
		if (packet->type == USBPROTO_CAN_BATCH) {
			uint8_t block[LOGFMT_BLOCK_SIZE];
			CHECK(UsbProto_ParseCanBatch(packet, block));
			uint16_t p = 0;
			LogFmt_Record rec;
			while (LogFmt_NextRecord(block, &p, &rec)) if (rec.type == LOGFMT_REC_CAN_FRAME) can_frames_streamed++;
			continue;
		}
		return true;
	}
	return false;
}

static bool Request(uint8_t type, const uint8_t *payload, uint16_t len, UsbProto_Packet *reply) {
	uint8_t id = Send(type, payload, len);
	return Receive(reply, 3000) && reply->type == (type | USBPROTO_REPLY) && reply->request_id == id;
}

static UsbProto_Status Get_Status() {
	UsbProto_Packet reply;
	UsbProto_Status status = { 0 };
	CHECK(Request(USBPROTO_GET_STATUS, NULL, 0, &reply) && UsbProto_ParseStatus(&reply, &status));
	return status;
}

static uint32_t List(UsbProto_FileEntry *files, uint32_t max) {
	uint32_t total = 0;
	for (;;) {
		uint8_t payload[2], count = 0;
		UsbProto_Packet reply;
		UsbProto_FileEntry page[USBPROTO_LIST_MAX_ENTRIES];
		bool ok = Request(USBPROTO_LIST_FILES, payload, UsbProto_PutListRequest(payload, (uint16_t)total), &reply)
			&& UsbProto_ParseList(&reply, page, &count);
		CHECK(ok);
		if (!ok || count == 0U) return total;
		for (uint8_t i = 0; i < count && total < max; i++) files[total++] = page[i];
	}
}

typedef struct {
	bool ended;
	uint8_t error;
	UsbProto_ReadEnd end;
	uint32_t blocks;
	uint32_t bad_blocks;
	uint32_t frames;
	uint32_t ext_frames;
	uint32_t next_frame_number;
	uint32_t lost_frames;
} Download;

static uint8_t Start_Download(const char *name, uint32_t count) {
	UsbProto_ReadRequest request = { .first_block = 0, .block_count = count };
	strcpy(request.name, name);
	uint8_t payload[USBPROTO_MAX_REQUEST_PAYLOAD];
	return Send(USBPROTO_READ_FILE, payload, UsbProto_PutReadRequest(payload, &request));
}

static void Take_Block(Download *d, const uint8_t *block, uint32_t index) {
	static uint32_t session_id;
	if (index == 0U) session_id = LogFmt_BlockSessionId(block);
	if (!LogFmt_BlockIsValid(block, session_id, index, LogFmt_Crc32Software)) { d->bad_blocks++; return; }
	uint16_t pos = 0;
	LogFmt_Record rec;
	while (LogFmt_NextRecord(block, &pos, &rec)) {
		uint32_t id;
		uint8_t dlc, data[8];
		if (!LogFmt_ParseCanFrame(&rec, &id, &dlc, data) || dlc != 8U) continue;
		uint32_t number;
		memcpy(&number, data, sizeof number);
		if (d->frames > 0U && number != d->next_frame_number) d->lost_frames++;
		d->next_frame_number = number + 1U;
		d->frames++;
		if (id == (0x151U | LOGFMT_ID_EXT)) d->ext_frames++;
	}
}

// Returns after the end packet, or after max_packets data packets.
static void Continue_Download(Download *d, uint8_t id, uint32_t max_packets) {
	UsbProto_Packet packet;
	for (uint32_t n = 0; n < max_packets; n++) {
		if (!Receive(&packet, 5000)) return;
		if (packet.type == USBPROTO_ERROR) {
			uint8_t type;
			UsbProto_ParseError(&packet, &d->error, &type);
			d->ended = true;
			return;
		}
		if (packet.request_id != id) continue;
		uint32_t first;
		uint8_t count;
		const uint8_t *data;
		if (UsbProto_ParseReadData(&packet, &first, &count, &data)) {
			CHECK(first == d->blocks);
			for (uint8_t i = 0; i < count; i++) Take_Block(d, data + i * LOGFMT_BLOCK_SIZE, first + i);
			d->blocks += count;
		} else if (UsbProto_ParseReadEnd(&packet, &d->end)) {
			d->ended = true;
			return;
		}
	}
}

static Download Download_File(const char *name) {
	Download d = { 0 };
	Continue_Download(&d, Start_Download(name, 0xFFFFFFFFU), 0xFFFFFFFFU);
	return d;
}

static uint32_t frame_number;
static uint32_t frames_pushed_ok;

// 600 frames/s, every third one an extended frame with an ID that would also fit a standard one.
static void Drive(uint32_t ms) {
	for (uint32_t i = 0; i < ms * 6U / 10U; i++) {
		uint8_t data[8] = { 0 };
		memcpy(data, &frame_number, sizeof frame_number);
		frame_number++;
		if (Sim_Push_Frame(i % 3U == 0U ? 0x151U | LOGFMT_ID_EXT : 0x151U, 8, data)) frames_pushed_ok++;
		if (i % 3U == 0U) Sim_Run_Ms(5);
	}
}

static void Check_Card_Use() {
	CHECK(sim_card.bus_violations == 0U);
	CHECK(sim_card.bad_commands == 0U);
}

static void Test_Usb_Power_Only() {
	sim_supply_volts = 0.0F;
	Drive(3000);
	UsbProto_Status s = Get_Status();
	CHECK(s.card_state == USBPROTO_CARD_READY && s.log_state == USBPROTO_LOG_IDLE && !s.car_supply);
	UsbProto_FileEntry files[4];
	CHECK(List(files, 4) == 0U);
}

static void Test_Car_Session() {
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	frame_number = 0;
	frames_pushed_ok = 0;
	Drive(10000);
	CHECK(frames_pushed_ok == frame_number);

	UsbProto_Status s = Get_Status();
	CHECK(s.car_supply && s.log_state == USBPROTO_LOG_CAR && s.file_blocks > 100U);
	UsbProto_FileEntry files[4];
	CHECK(List(files, 4) == 1U);
	CHECK(files[0].being_written && files[0].session_known && files[0].chunk_index == 0U);
	CHECK(strcmp(files[0].name, s.file_name) == 0);

	// After the reply to SYNC, everything so far can be read.
	UsbProto_Packet reply;
	CHECK(Request(USBPROTO_SYNC, NULL, 0, &reply));
	Download d = Download_File(s.file_name);
	CHECK(d.ended && d.error == 0U && d.end.result == USBPROTO_READ_COMPLETE && d.end.blocks_sent == d.blocks);
	CHECK(d.bad_blocks == 0U && d.lost_frames == 0U && d.frames == frame_number);
	CHECK(d.ext_frames == frame_number / 3U);

	// Download while logging
	uint8_t id = Start_Download(s.file_name, 0xFFFFFFFFU);
	Download busy = { 0 };
	for (int i = 0; i < 400 && !busy.ended; i++) {
		Drive(10);
		Continue_Download(&busy, id, 1);
	}
	CHECK(busy.ended && busy.end.result == USBPROTO_READ_COMPLETE && busy.bad_blocks == 0U && busy.lost_frames == 0U);

	// Requests that use FatFs while the logger is writing a block
	for (uint32_t i = 0; i < 400U; i++) {
		Drive(5U + i % 7U);
		CHECK(List(files, 4) == 1U);
	}

	// Car off with USB connected: the file is trimmed and closed.
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1000);
	s = Get_Status();
	CHECK(s.log_state == USBPROTO_LOG_IDLE && s.file_name[0] == '\0');
	CHECK(List(files, 4) == 1U && !files[0].being_written && files[0].size < 1000000U);
	d = Download_File(files[0].name);
	CHECK(d.bad_blocks == 0U && d.lost_frames == 0U && d.frames == frame_number && d.blocks == files[0].size / 512U);
}

static void Test_Start_Stop() {
	UsbProto_Packet reply;
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	CHECK(Get_Status().log_state == USBPROTO_LOG_CAR);
	CHECK(Request(USBPROTO_LOG_STOP, NULL, 0, &reply));
	Sim_Run_Ms(1500);
	UsbProto_Status s = Get_Status();
	CHECK(s.log_state == USBPROTO_LOG_IDLE && s.car_session_blocked);
	CHECK(Request(USBPROTO_LOG_START, NULL, 0, &reply));
	Sim_Run_Ms(1500);
	CHECK(Get_Status().log_state == USBPROTO_LOG_MANUAL);
	CHECK(Request(USBPROTO_LOG_STOP, NULL, 0, &reply));
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1000);
	s = Get_Status();
	CHECK(s.log_state == USBPROTO_LOG_IDLE && !s.car_session_blocked);
}

// Damaged transfers in both directions must be repeated, without a new card initialisation.
static void Test_Bus_Errors() {
	Sim_Card_Stats before = sim_card;
	sim_faults = (Sim_Faults){ .flip_command_every = 37, .flip_read_every = 11, .flip_write_every = 7 };
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	frame_number = 0;
	Drive(10000);
	UsbProto_Status s = Get_Status();
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
	Download d = Download_File(s.file_name);
	sim_faults = (Sim_Faults){ 0 };

	CHECK(sim_card.command_crc_errors > before.command_crc_errors);
	CHECK(sim_card.write_crc_errors > before.write_crc_errors);
	CHECK(sim_card.damaged_reads > before.damaged_reads);
	CHECK(sim_card.inits == before.inits);
	CHECK(d.end.result == USBPROTO_READ_COMPLETE && d.bad_blocks == 0U && d.lost_frames == 0U && d.frames == frame_number);
	printf("  bus errors repaired: %u commands, %u written and %u read blocks\n",
			sim_card.command_crc_errors - before.command_crc_errors,
			sim_card.write_crc_errors - before.write_crc_errors, sim_card.damaged_reads - before.damaged_reads);
}

static void Make_File(const char *name, uint32_t bytes, uint32_t session_id, uint16_t chunk) {
	FIL f;
	CHECK(f_open(&f, name, FA_CREATE_NEW | FA_WRITE) == FR_OK);
	CHECK(f_expand(&f, bytes, 1) == FR_OK);
	uint32_t sector = USERFatFS.database + (f.obj.sclust - 2U) * USERFatFS.csize;
	CHECK(f_close(&f) == FR_OK);
	uint8_t block[LOGFMT_BLOCK_SIZE];
	LogFmt_Session session = { .chunk_index = chunk };
	LogFmt_BlockInit(block, session_id, 0);
	LogFmt_AddSession(block, 0, &session);
	LogFmt_BlockSeal(block, 0, LogFmt_Crc32Software);
	memcpy(sim_disk + (uint64_t)sector * 512U, block, sizeof block);
}

// Enough entries to cross sectors and clusters of the directory, with gaps from deleted files.
static void Test_Long_List() {
	char name[32];
	for (uint32_t i = 0; i < 300U; i++) {
		snprintf(name, sizeof name, "log_20200101_%06u.bin", i);
		Make_File(name, 2048, 1000U + i, (uint16_t)i);
	}
	for (uint32_t i = 40; i < 140U; i++) {
		snprintf(name, sizeof name, "log_20200101_%06u.bin", i);
		CHECK(f_unlink(name) == FR_OK);
	}
	static UsbProto_FileEntry files[400];
	uint32_t reads = sim_card.reads;
	uint32_t n = List(files, 400);
	reads = sim_card.reads - reads;
	uint32_t found = 0;
	for (uint32_t i = 0; i < n; i++) {
		unsigned number;
		CHECK(files[i].session_known);
		if (sscanf(files[i].name, "log_20200101_%u.bin", &number) != 1) continue;
		CHECK(files[i].session_id == 1000U + number && files[i].chunk_index == number);
		found++;
	}
	CHECK(found == 200U);
	CHECK(reads < 8U * n);		// Without a directory search for every file
	printf("  listing %u files: %u block reads\n", n, reads);
	for (uint32_t i = 0; i < 300U; i++) {
		snprintf(name, sizeof name, "log_20200101_%06u.bin", i);
		f_unlink(name);
	}
}

// A new log needs room, and the file being downloaded is the oldest one.
static void Test_Delete_During_Download() {
	Make_File("log_20190101_000000.bin", 100U << 20, 77, 0);
	Make_File("log_20190102_000000.bin", 40U << 20, 78, 0);
	Make_File("log_20190103_000000.bin", 40U << 20, 79, 0);
	Make_File("log_20190104_000000.bin", 40U << 20, 80, 0);
	uint8_t id = Start_Download("log_20190101_000000.bin", 0xFFFFFFFFU);
	Download d = { 0 };
	Continue_Download(&d, id, 10);
	CHECK(!d.ended && d.blocks == 80U);
	sim_supply_volts = 48.0F;
	Continue_Download(&d, id, 0xFFFFFFFFU);
	CHECK(d.ended && d.end.result == USBPROTO_READ_FILE_DELETED && d.end.blocks_sent == d.blocks);
	CHECK(Download_File("log_20190101_000000.bin").error == USBPROTO_ERR_NOT_FOUND);
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
}

static void Test_Cancel_And_Reconnect() {
	UsbProto_Packet packet;
	uint8_t id = Start_Download("log_20190102_000000.bin", 0xFFFFFFFFU);
	Download d = { 0 };
	Continue_Download(&d, id, 5);
	uint8_t payload[1];
	Send(USBPROTO_CANCEL, payload, UsbProto_PutByte(payload, id));
	Continue_Download(&d, id, 1000);
	CHECK(d.ended && d.end.result == USBPROTO_READ_CANCELLED && d.end.blocks_sent == d.blocks);

	// The port is opened again in the middle of a download.
	Start_Download("log_20190102_000000.bin", 0xFFFFFFFFU);
	Sim_Run_Ms(50);
	Sim_Usb_Open();
	Sim_Run_Ms(50);
	static uint8_t old[1U << 20];
	while (Sim_Usb_Receive(old, sizeof old) > 0U) {}
	UsbProto_ParserReset(&parser);
	CHECK(Request(USBPROTO_HELLO, NULL, 0, &packet));

	// A host that stops reading must not stop the logger.
	payload[0] = USBPROTO_STREAM_CAN | USBPROTO_STREAM_LIVE;
	CHECK(Request(USBPROTO_STREAM, payload, 1, &packet));
	live_count = can_frames_streamed = 0;
	Drive(1000);
	CHECK(!Receive(&packet, 100) && live_count >= 19U && can_frames_streamed >= 590U);
	sim_usb_host_reads = false;
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	frame_number = 0;
	Drive(5000);
	sim_usb_host_reads = true;
	UsbProto_Status s = Get_Status();
	payload[0] = 0;
	CHECK(Request(USBPROTO_STREAM, payload, 1, &packet));
	CHECK(Request(USBPROTO_SYNC, NULL, 0, &packet));
	d = Download_File(s.file_name);
	CHECK(d.bad_blocks == 0U && d.lost_frames == 0U && d.frames == frame_number);

	Sim_Usb_Unplug();
	Sim_Run_Ms(100);
	Sim_Usb_Plug();
	Sim_Usb_Open();
	UsbProto_ParserReset(&parser);
	CHECK(Request(USBPROTO_HELLO, NULL, 0, &packet));
}

static void Test_Card_Removed() {
	sim_card_present = false;
	Sim_Run_Ms(100);
	UsbProto_Status s = Get_Status();
	CHECK(s.card_state == USBPROTO_CARD_NONE && s.log_state == USBPROTO_LOG_CAR && s.file_name[0] == '\0');
	sim_card_present = true;
	Sim_Run_Ms(3000);
	s = Get_Status();
	CHECK(s.card_state == USBPROTO_CARD_READY && s.file_name[0] != '\0');
}

int main() {
	UsbProto_ParserInit(&parser, parser_buf, sizeof parser_buf);
	Sim_Init(NULL, CARD_SECTORS);
	static uint8_t work[4096];
	if (f_mkfs("", FM_FAT32, 2048, work, sizeof work) != FR_OK) { printf("mkfs failed\n"); return 1; }

	User_Logger_Init();
	User_USB_Init();
	Sim_Usb_Plug();
	Sim_Usb_Open();

	Test_Usb_Power_Only();
	Test_Car_Session();
	Test_Start_Stop();
	Test_Bus_Errors();
	Check_Card_Use();
	Test_Long_List();
	Test_Delete_During_Download();
	Test_Cancel_And_Reconnect();
	Check_Card_Use();
	Test_Card_Removed();

	if (failures == 0) printf("All panel simulation tests passed\n");
	return failures == 0 ? 0 : 1;
}
