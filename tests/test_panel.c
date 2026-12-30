// Runs the firmware's SD, logger and USB code on a simulated panel (sim/).

#include <stdio.h>
#include <string.h>
#include "sim.h"
#include "fatfs.h"
#include "user_logfmt.h"
#include "user_files.h"
#include "user_panelfile.h"
#include "user_logger.h"
#include "user_mileage.h"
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
	uint8_t buf[USBPROTO_HEADER_SIZE + USBPROTO_MAX_REQUEST_PAYLOAD];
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
		snprintf(name, sizeof name, "log_20200101_%06u.jmlog", i);
		Make_File(name, 2048, 1000U + i, (uint16_t)i);
	}
	for (uint32_t i = 40; i < 140U; i++) {
		snprintf(name, sizeof name, "log_20200101_%06u.jmlog", i);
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
		if (sscanf(files[i].name, "log_20200101_%u.jmlog", &number) != 1) continue;
		CHECK(files[i].session_id == 1000U + number && files[i].chunk_index == number);
		found++;
	}
	CHECK(found == 200U);
	CHECK(reads < 8U * n);		// Without a directory search for every file
	printf("  listing %u files: %u block reads\n", n, reads);
	for (uint32_t i = 0; i < 300U; i++) {
		snprintf(name, sizeof name, "log_20200101_%06u.jmlog", i);
		f_unlink(name);
	}
}

// A new log needs room, and the file being downloaded is the oldest one.
static void Test_Delete_During_Download() {
	Make_File("log_20190101_000000.jmlog", 100U << 20, 77, 0);
	Make_File("log_20190102_000000.jmlog", 40U << 20, 78, 0);
	Make_File("log_20190103_000000.jmlog", 40U << 20, 79, 0);
	Make_File("log_20190104_000000.jmlog", 40U << 20, 80, 0);
	uint8_t id = Start_Download("log_20190101_000000.jmlog", 0xFFFFFFFFU);
	Download d = { 0 };
	Continue_Download(&d, id, 10);
	CHECK(!d.ended && d.blocks == 80U);
	sim_supply_volts = 48.0F;
	Continue_Download(&d, id, 0xFFFFFFFFU);
	CHECK(d.ended && d.end.result == USBPROTO_READ_FILE_DELETED && d.end.blocks_sent == d.blocks);
	CHECK(Download_File("log_20190101_000000.jmlog").error == USBPROTO_ERR_NOT_FOUND);
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
}

static void Test_Cancel_And_Reconnect() {
	UsbProto_Packet packet;
	uint8_t id = Start_Download("log_20190102_000000.jmlog", 0xFFFFFFFFU);
	Download d = { 0 };
	Continue_Download(&d, id, 5);
	uint8_t payload[1];
	Send(USBPROTO_CANCEL, payload, UsbProto_PutByte(payload, id));
	Continue_Download(&d, id, 1000);
	CHECK(d.ended && d.end.result == USBPROTO_READ_CANCELLED && d.end.blocks_sent == d.blocks);

	// The port is opened again in the middle of a download.
	Start_Download("log_20190102_000000.jmlog", 0xFFFFFFFFU);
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

static uint8_t Dbc_Request(uint8_t type, const uint8_t *payload, uint16_t len, UsbProto_Packet *reply) {
	uint8_t id = Send(type, payload, len);
	uint8_t error = 0, request_type;
	if (!Receive(reply, 3000) || reply->request_id != id) return 255;
	return UsbProto_ParseError(reply, &error, &request_type) ? error : 0;
}

static uint8_t Dbc_Start(const char *name, uint32_t size) {
	uint8_t payload[USBPROTO_MAX_REQUEST_PAYLOAD];
	UsbProto_DbcInfo info = { .size = size };
	strcpy(info.name, name);
	UsbProto_Packet reply;
	return Dbc_Request(USBPROTO_DBC_WRITE_START, payload, UsbProto_PutDbcInfo(payload, &info), &reply);
}

static uint8_t Dbc_Write_Block(const uint8_t *data, uint32_t size, uint32_t index) {
	uint8_t payload[USBPROTO_MAX_REQUEST_PAYLOAD];
	uint32_t left = size - index * 512U;
	UsbProto_DbcBlock block = { index, (uint16_t)(left < 512U ? left : 512U), data + index * 512U };
	UsbProto_Packet reply;
	return Dbc_Request(USBPROTO_DBC_WRITE, payload, UsbProto_PutDbcBlock(payload, &block), &reply);
}

static void Dbc_Upload(const char *name, const uint8_t *data, uint32_t size) {
	uint32_t blocks = (size + 511U) / 512U;
	CHECK(Dbc_Start(name, size) == 0U);
	for (uint32_t i = 1; i <= blocks; i++) CHECK(Dbc_Write_Block(data, size, i % blocks) == 0U);
}

static uint8_t Dbc_Find(UsbProto_DbcInfo *info) {
	UsbProto_Packet reply;
	uint8_t error = Dbc_Request(USBPROTO_DBC_INFO, NULL, 0, &reply);
	if (error == 0U) CHECK(UsbProto_ParseDbcInfo(&reply, info));
	return error;
}

static uint8_t Dbc_Read_Block(uint32_t index, UsbProto_Packet *reply) {
	uint8_t payload[4];
	return Dbc_Request(USBPROTO_DBC_READ, payload, UsbProto_PutDbcReadRequest(payload, index), reply);
}

static void Check_Dbc(const char *name, const uint8_t *data, uint32_t size) {
	UsbProto_DbcInfo info = { 0 };
	CHECK(Dbc_Find(&info) == 0U && strcmp(info.name, name) == 0 && info.size == size);
	UsbProto_Packet reply;
	for (uint32_t i = 0; i * 512U < size; i++) {
		uint32_t left = size - i * 512U;
		CHECK(Dbc_Read_Block(i, &reply) == 0U);
		CHECK(reply.length == (left < 512U ? left : 512U) && memcmp(reply.payload, data + i * 512U, reply.length) == 0);
	}
	CHECK(Dbc_Read_Block((size + 511U) / 512U, &reply) == USBPROTO_ERR_BAD_REQUEST);
}

static uint32_t Count_Dbc_Files() {
	DIR dir;
	FILINFO info;
	uint32_t count = 0;
	CHECK(f_opendir(&dir, "") == FR_OK);
	while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != '\0') count += strstr(info.fname, ".dbc") != NULL || strstr(info.fname, ".DBC") != NULL;
	f_closedir(&dir);
	return count;
}

static void Test_Dbc_File() {
	static uint8_t dbc[200000], other[1024];
	for (uint32_t i = 0; i < sizeof dbc; i++) dbc[i] = (uint8_t)('A' + (i * 7U + i / 512U) % 50U);
	memset(other, 'x', sizeof other);
	UsbProto_DbcInfo info;
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
	CHECK(Dbc_Start("car.txt", 100) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Start("a/b.dbc", 100) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Start(".dbc", 100) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Start("car.dbc", 0) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Start("car.dbc", USBPROTO_DBC_MAX_SIZE + 1U) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Count_Dbc_Files() == 1U);		// A refused upload leaves the old file

	Dbc_Upload("one block.dbc", dbc, 77);
	Check_Dbc("one block.dbc", dbc, 77);
	Dbc_Upload("exact.dbc", other, 1024);
	Check_Dbc("exact.dbc", other, 1024);

	// While logging, and with a damaged SPI bus: neither the log nor the DBC may lose anything.
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	frame_number = 0;
	sim_faults = (Sim_Faults){ .flip_command_every = 37, .flip_read_every = 11, .flip_write_every = 7 };
	CHECK(Dbc_Start("SZElectron_2027.dbc", sizeof dbc) == 0U);
	uint32_t blocks = (sizeof dbc + 511U) / 512U;
	for (uint32_t i = 1; i <= blocks; i++) {
		Drive(10);
		CHECK(Dbc_Write_Block(dbc, sizeof dbc, i % blocks) == 0U);
	}
	Check_Dbc("SZElectron_2027.dbc", dbc, sizeof dbc);
	sim_faults = (Sim_Faults){ 0 };
	CHECK(Count_Dbc_Files() == 1U);
	UsbProto_Status s = Get_Status();
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
	Download d = Download_File(s.file_name);
	CHECK(d.end.result == USBPROTO_READ_COMPLETE && d.bad_blocks == 0U && d.lost_frames == 0U && d.frames == frame_number);
	Check_Dbc("SZElectron_2027.dbc", dbc, sizeof dbc);

	// Blocks in the wrong order are refused, and an upload that stops before the last one leaves no usable file.
	CHECK(Dbc_Start("SZElectron_2027.dbc", 1024) == 0U);
	CHECK(Dbc_Write_Block(other, 1024, 0) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Write_Block(other, 1024, 1) == 0U);
	Sim_Usb_Open();
	UsbProto_ParserReset(&parser);
	CHECK(Dbc_Write_Block(other, 1024, 0) == USBPROTO_ERR_BAD_REQUEST);
	CHECK(Dbc_Find(&info) == USBPROTO_ERR_NOT_FOUND);

	// The card is taken out during an upload: the next block must not be written to the card that comes next.
	CHECK(Dbc_Start("car.dbc", 1024) == 0U);
	sim_card_present = false;
	Sim_Run_Ms(100);
	CHECK(Dbc_Write_Block(other, 1024, 1) == USBPROTO_ERR_NO_CARD);
	CHECK(Dbc_Find(&info) == USBPROTO_ERR_NO_CARD);
	sim_card_present = true;
	Sim_Run_Ms(3000);
	CHECK(Dbc_Write_Block(other, 1024, 1) == USBPROTO_ERR_BAD_REQUEST);

	// Copied with a card reader: next to the incomplete file, and with an upper case extension.
	FIL f;
	UINT written;
	CHECK(f_open(&f, "BY_HAND.DBC", FA_CREATE_NEW | FA_WRITE) == FR_OK && f_write(&f, dbc, 700, &written) == FR_OK && f_close(&f) == FR_OK);
	Check_Dbc("BY_HAND.DBC", dbc, 700);
	Dbc_Upload("new.dbc", other, 600);
	Check_Dbc("new.dbc", other, 600);
	CHECK(Count_Dbc_Files() == 1U);
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
}

static uint8_t speed_dbc[20000];

static uint32_t Load_Speed_Dbc() {
	FILE *f = fopen("fixtures/car.dbc", "rb");
	CHECK(f != NULL);
	uint32_t size = f == NULL ? 0U : (uint32_t)fread(speed_dbc, 1, sizeof speed_dbc, f);
	if (f != NULL) fclose(f);
	CHECK(size > 512U && size < sizeof speed_dbc);
	return size;
}

// 20 frames per second. 3600 * 0.01 is 36 km/h, or 10 m/s.
static void Drive_At(uint16_t raw_speed, uint32_t frames) {
	uint8_t data[4] = { (uint8_t)(raw_speed >> 8), (uint8_t)raw_speed };
	for (uint32_t i = 0; i < frames; i++) {
		Sim_Push_Frame(0x200, 4, data);
		Sim_Run_Ms(50);
	}
}

static void Set_Mileage(uint32_t metres) {
	uint8_t payload[4];
	UsbProto_Packet reply;
	CHECK(Request(USBPROTO_SET_MILEAGE, payload, UsbProto_PutMileage(payload, metres), &reply));
}

static bool Mileage_Is(uint32_t metres, uint32_t tolerance) {
	uint32_t m = Get_Status().mileage_m;
	if (m + tolerance >= metres && m <= metres + tolerance) return true;
	printf("  mileage %u m, expected %u m\n", m, metres);
	return false;
}

static uint8_t *Panel_File_Copy(uint32_t copy) {
	User_File_Location location = { 0 };
	CHECK(User_File_Locate("panel.dat", &location) == 0U && location.size == 65536U);
	return sim_disk + ((size_t)location.start_sector + copy * 64U) * 512U;
}

static uint32_t Panel_File_Sequence() {
	uint32_t sequence[2];
	for (uint32_t i = 0; i < 2U; i++) memcpy(&sequence[i], Panel_File_Copy(i) + 4, 4);
	return sequence[0] > sequence[1] ? sequence[0] : sequence[1];
}

// Everything in RAM is lost, and what is on the card is loaded again.
static void Restart_Panel_File() {
	User_PanelFile_Init();
	User_Mileage_Init();
	Sim_Run_Ms(500);
}

static void Test_Mileage() {
	uint32_t size = Load_Speed_Dbc();
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_NOT_MARKED);
	Drive_At(3600, 40);
	CHECK(Mileage_Is(0, 0));
	Dbc_Upload("SZElectron_2027.dbc", speed_dbc, size);
	Sim_Run_Ms(500);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);

	Drive_At(3600, 401);		// 20 s at 10 m/s, while logging
	CHECK(Mileage_Is(200, 1));
	Drive_At(0, 100);
	CHECK(Mileage_Is(200, 1));
	Set_Mileage(1000);
	Drive_At(3600, 21);
	Sim_Run_Ms(5000);			// No frames: the distance is not known
	Drive_At(3600, 21);
	CHECK(Mileage_Is(1020, 1));

	Sim_Run_Ms(1500);			// Saved soon after the last movement
	Restart_Panel_File();
	CHECK(Mileage_Is(1020, 1));
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);

	// While driving it is saved every 10 s, so a power cut loses at most that.
	uint32_t saves = Panel_File_Sequence();
	Drive_At(3600, 601);
	saves = Panel_File_Sequence() - saves;
	CHECK(saves >= 2U && saves <= 4U);
	Restart_Panel_File();
	uint32_t metres = Get_Status().mileage_m;
	CHECK(metres >= 1219U && metres <= 1321U);

	// The newest copy is damaged, as after a power cut while it was written: the one before it is used.
	Set_Mileage(1010);
	Set_Mileage(1020);
	Panel_File_Copy(Panel_File_Sequence() % 2U == 1U ? 0U : 1U)[100] ^= 0xFFU;
	Restart_Panel_File();
	CHECK(Mileage_Is(1010, 0));
	Set_Mileage(1020);
	Restart_Panel_File();
	CHECK(Mileage_Is(1020, 0));

	// The card comes back: the file is read again. Without a card, the last signal stays in use.
	sim_card_present = false;
	Sim_Run_Ms(200);
	sim_card_present = true;
	Sim_Run_Ms(3000);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);
	sim_card_present = false;
	Sim_Run_Ms(200);
	Drive_At(3600, 101);
	CHECK(Mileage_Is(1070, 1));
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_NO_CARD);
	uint8_t mileage[4];
	UsbProto_Packet error_reply;
	CHECK(Dbc_Request(USBPROTO_SET_MILEAGE, mileage, UsbProto_PutMileage(mileage, 1), &error_reply) == USBPROTO_ERR_NO_CARD);
	sim_card_present = true;
	Sim_Run_Ms(3000);
	Restart_Panel_File();		// What was driven without the card was added to it
	CHECK(Mileage_Is(1070, 1));

	// During an upload there is no file. An interrupted one leaves none.
	CHECK(Dbc_Start("new.dbc", size) == 0U);
	Sim_Run_Ms(500);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_NO_DBC);
	for (uint32_t i = 1; i <= (size + 511U) / 512U; i++) CHECK(Dbc_Write_Block(speed_dbc, size, i % ((size + 511U) / 512U)) == 0U);
	Sim_Run_Ms(500);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);
	Check_Dbc("new.dbc", speed_dbc, size);

	Set_Mileage(4000000000U);	// More than 32 bits of micrometres
	Restart_Panel_File();
	CHECK(User_PanelFile_GetMileage() == 4000000000000000ULL && Mileage_Is(4000000000U, 0));
	uint8_t payload[4] = { 0 };
	UsbProto_Packet reply;
	CHECK(Dbc_Request(USBPROTO_SET_MILEAGE, payload, 3, &reply) == USBPROTO_ERR_BAD_REQUEST);
}

static void Test_Name() {
	static const char *const names[] = { "SZElektron", "a name with exactly 31 letters.", "Aut\xC3\xB3 1", "" };
	uint8_t payload[USBPROTO_NAME_MAX + 1U];
	UsbProto_Packet reply;
	CHECK(Get_Status().panel_name[0] == '\0');
	Set_Mileage(5000);
	for (uint32_t i = 0; i < sizeof names / sizeof names[0]; i++) {
		CHECK(Request(USBPROTO_SET_NAME, payload, UsbProto_PutName(payload, names[i]), &reply));
		Restart_Panel_File();
		CHECK(strcmp(Get_Status().panel_name, names[i]) == 0);
	}
	CHECK(Mileage_Is(5000, 0));

	// A file that was reserved but never filled, after a power cut or a new card.
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
	CHECK(f_unlink("panel.dat") == FR_OK);
	FIL f;
	CHECK(f_open(&f, "panel.dat", FA_CREATE_NEW | FA_WRITE) == FR_OK && f_close(&f) == FR_OK);
	Restart_Panel_File();
	CHECK(User_PanelFile_IsLoaded() && Mileage_Is(0, 0) && Get_Status().panel_name[0] == '\0');
	Set_Mileage(7);
	Restart_Panel_File();
	CHECK(Mileage_Is(7, 0));
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
	CHECK(Dbc_Request(USBPROTO_SET_NAME, payload, 5, &reply) == USBPROTO_ERR_BAD_REQUEST);
}

static uint32_t First_Sector(const char *name) {
	User_File_Location location = { 0 };
	CHECK(User_File_Locate(name, &location) == 0U);
	return location.start_sector;
}

static uint32_t Count_Logs() {
	static UsbProto_FileEntry files[300];
	return List(files, 300);
}

static void Reinsert_Card() {
	sim_card_present = false;
	Sim_Run_Ms(200);
	sim_card_present = true;
	Sim_Run_Ms(3000);
}

static bool Is_Recording() {
	uint32_t before = Get_Status().file_blocks;
	Drive_At(3600, 40);
	UsbProto_Status s = Get_Status();
	return s.card_state == USBPROTO_CARD_READY && s.file_name[0] != '\0' && s.file_blocks > before;
}

static void Test_Failed_Write() {
	CHECK(Is_Recording());
	uint32_t inits = sim_card.inits;
	sim_faults.fail_writes = 1;
	Drive_At(3600, 100);
	CHECK(sim_card.inits > inits);
	CHECK(Is_Recording());
}

// The save of the mileage fails, and the data is or is not on the card anyway.
static void Test_Failed_Mileage_Save(bool stored) {
	sim_supply_volts = 0.0F;		// Without a log, the next write is the one of the mileage
	Sim_Run_Ms(1500);
	Set_Mileage(1000);
	sim_faults.failed_writes_are_stored = stored;
	sim_faults.fail_writes = 1;
	Drive_At(3600, 101);
	Sim_Run_Ms(6000);
	CHECK(sim_faults.fail_writes == 0U);
	CHECK(Mileage_Is(1050, 1));
	Restart_Panel_File();
	CHECK(Mileage_Is(1050, 1));
	sim_faults.failed_writes_are_stored = false;
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
}

static void Test_Unreadable_Panel_File(bool silent) {
	sim_faults.bad_sector_silent = silent;
	for (uint32_t newest = 0; newest < 2U; newest++) {
		Reinsert_Card();
		Set_Mileage(2000);
		Set_Mileage(2010);
		uint32_t sequence = Panel_File_Sequence(), copy0;
		memcpy(&copy0, Panel_File_Copy(0) + 4, 4);
		uint32_t newest_copy = copy0 == sequence ? 0U : 1U;
		uint32_t bad_copy = newest ? newest_copy : 1U - newest_copy;
		sim_faults.bad_sector = First_Sector("panel.dat") + bad_copy * 64U;
		Reinsert_Card();
		Sim_Run_Ms(10000);
		CHECK(Mileage_Is(newest ? 2000 : 2010, 0));
		uint32_t logs = Count_Logs();
		CHECK(Is_Recording());
		Drive_At(3600, 400);
		CHECK(sim_faults.bad_sector == 0U);		// Written again by a save
		CHECK(Is_Recording() && Count_Logs() == logs);
	}
	sim_faults.bad_sector_silent = false;
}

// A worn-out card: after a few attempts the mileage is given up, but the logs go on.
static void Test_Unwritable_Panel_File() {
	Reinsert_Card();
	sim_faults.bad_write_sector = First_Sector("panel.dat");
	Drive_At(3600, 1000);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_NO_CARD);
	uint32_t logs = Count_Logs();
	Drive_At(3600, 600);
	CHECK(Is_Recording() && Count_Logs() == logs);
	sim_faults.bad_write_sector = 0;
	Reinsert_Card();
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);
}

static void Test_Unreadable_Dbc(bool silent) {
	uint32_t size = Load_Speed_Dbc();
	Dbc_Upload("speed.dbc", speed_dbc, size);
	sim_faults.bad_sector_silent = silent;
	sim_faults.bad_sector = First_Sector("speed.dbc") + 3U;
	Reinsert_Card();
	Sim_Run_Ms(20000);
	// Longer when the logger has to delete old logs before it can create a file.
	for (int i = 0; i < 40 && Get_Status().mileage_state != USBPROTO_MILEAGE_DBC_UNUSABLE; i++) Sim_Run_Ms(1000);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_DBC_UNUSABLE);
	uint32_t logs = Count_Logs();
	Drive_At(3600, 400);
	CHECK(Is_Recording() && Count_Logs() == logs);
	UsbProto_DbcInfo info;
	CHECK(Dbc_Find(&info) == USBPROTO_ERR_IO);

	sim_faults.bad_sector = 0;
	sim_faults.bad_sector_silent = false;
	Dbc_Upload("speed.dbc", speed_dbc, size);
	Sim_Run_Ms(500);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);
}

static void Test_Unusable_Dbc() {
	FIL f;
	UsbProto_DbcInfo info;
	CHECK(f_unlink("speed.dbc") == FR_OK);
	CHECK(f_open(&f, "large.dbc", FA_CREATE_NEW | FA_WRITE) == FR_OK && f_expand(&f, 2U << 20, 1) == FR_OK && f_close(&f) == FR_OK);
	Reinsert_Card();
	CHECK(Dbc_Find(&info) == USBPROTO_ERR_TOO_LARGE);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_DBC_UNUSABLE);
	Dbc_Upload("speed.dbc", speed_dbc, Load_Speed_Dbc());
	Sim_Run_Ms(500);
	CHECK(Get_Status().mileage_state == USBPROTO_MILEAGE_READY);
}

// 300 valid blocks in a file of the full size, as after a power cut, with one unreadable sector.
static void Test_Trim_Unreadable(uint32_t bad_block, uint32_t expected_blocks) {
	const char *name = "log_20180101_000000.jmlog";
	sim_supply_volts = 0.0F;
	Sim_Run_Ms(1500);
	Make_File(name, 64U << 20, 4242, 0);
	uint32_t start = First_Sector(name);
	for (uint32_t i = 1; i < 300U; i++) {
		uint8_t *block = sim_disk + (size_t)(start + i) * 512U;
		LogFmt_BlockInit(block, 4242, i);
		LogFmt_BlockSeal(block, i, LogFmt_Crc32Software);
	}
	memset(sim_disk + (size_t)(start + 300U) * 512U, 0, 512);
	sim_faults.bad_sector = start + bad_block;
	Reinsert_Card();
	sim_faults.bad_sector = 0;
	FILINFO info;
	CHECK(f_stat(name, &info) == FR_OK);
	if (info.fsize != expected_blocks * 512U) printf("  trimmed to %u blocks, expected %u\n", (unsigned)(info.fsize / 512U), expected_blocks);
	CHECK(info.fsize == expected_blocks * 512U);
	CHECK(f_unlink(name) == FR_OK);
	sim_supply_volts = 48.0F;
	Sim_Run_Ms(1500);
}

// With a large DBC, the download must not wait until it has been read.
static void Test_Download_While_Reading_Dbc() {
	static uint8_t dbc[1U << 20];
	memset(dbc, '\n', sizeof dbc);
	static UsbProto_FileEntry files[300];
	CHECK(List(files, 300) > 0U && !files[0].being_written);
	Dbc_Upload("big.dbc", dbc, sizeof dbc);
	uint8_t id = Start_Download(files[0].name, 8);
	uint64_t start = Sim_Now_Us();
	UsbProto_Packet reply;
	CHECK(Receive(&reply, 3000) && reply.request_id == id && reply.type == (USBPROTO_READ_FILE | USBPROTO_REPLY));
	CHECK(Sim_Now_Us() - start < 500000U);
	Download d = { 0 };
	Continue_Download(&d, id, 100);
	Dbc_Upload("speed.dbc", speed_dbc, Load_Speed_Dbc());
	Sim_Run_Ms(500);
}

int main() {
	UsbProto_ParserInit(&parser, parser_buf, sizeof parser_buf);
	Sim_Init(NULL, CARD_SECTORS);
	static uint8_t work[4096];
	if (f_mkfs("", FM_FAT32, 2048, work, sizeof work) != FR_OK) { printf("mkfs failed\n"); return 1; }

	User_PanelFile_Init();
	User_Mileage_Init();
	User_Logger_Init();
	User_USB_Init();
	Sim_Usb_Plug();
	Sim_Usb_Open();

	Test_Usb_Power_Only();
	UsbProto_DbcInfo info;
	UsbProto_Packet reply;
	CHECK(Dbc_Find(&info) == USBPROTO_ERR_NOT_FOUND);
	CHECK(Dbc_Read_Block(0, &reply) == USBPROTO_ERR_BAD_REQUEST);
	static uint8_t early_dbc[1500];
	memset(early_dbc, 'e', sizeof early_dbc);
	Dbc_Upload("early.dbc", early_dbc, sizeof early_dbc);
	Test_Car_Session();
	Test_Start_Stop();
	Test_Bus_Errors();
	Check_Card_Use();
	Test_Long_List();
	Test_Delete_During_Download();
	Check_Dbc("early.dbc", early_dbc, sizeof early_dbc);		// Making room deletes only logs
	Test_Cancel_And_Reconnect();
	Test_Dbc_File();
	Test_Mileage();
	Test_Name();
	Check_Card_Use();
	Test_Card_Removed();
	Test_Failed_Write();
	Test_Failed_Mileage_Save(false);
	Test_Failed_Mileage_Save(true);
	Test_Unreadable_Panel_File(false);
	Test_Unreadable_Panel_File(true);
	Test_Unwritable_Panel_File();
	Test_Unreadable_Dbc(false);
	Test_Unreadable_Dbc(true);
	Test_Unusable_Dbc();
	Test_Trim_Unreadable(299, 299);
	Test_Trim_Unreadable(300, 300);
	Test_Trim_Unreadable(256, 300);		// Checked by the binary search, with valid blocks after it
	Test_Download_While_Reading_Dbc();
	Check_Card_Use();

	if (failures == 0) printf("All panel simulation tests passed\n");
	return failures == 0 ? 0 : 1;
}
