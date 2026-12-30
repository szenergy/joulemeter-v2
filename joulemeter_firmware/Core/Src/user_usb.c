/*
 * user_usb.c
 *
 *  Received bytes go from the USB interrupt into a ring buffer. Everything else runs in
 *  the main loop: one request per pass, the stream batching, the download pipeline and
 *  the transmit queue. Only one USB transfer is in flight at a time.
 *
 *  Small packets (replies and streams) are collected in one of two buffers, so one can
 *  be filled while the other is sent. A download uses two more buffers, filled from the
 *  card by DMA (AGENTS.md section 3, "Downloads").
 */

#include <string.h>
#include "user_usb.h"
#include "user_usbproto.h"
#include "user_logger.h"
#include "user_dbc.h"
#include "user_mileage.h"
#include "user_panelfile.h"
#include "user_files.h"
#include "user_rtc.h"
#include "user_sd.h"
#include "user_time.h"
#include "user_main.h"
#include "usbd_cdc_if.h"
#include "fatfs.h"

#define RX_RING_SIZE		256U
#define RX_PACKET_SIZE		CDC_DATA_FS_MAX_PACKET_SIZE
#define PARSER_CAPACITY		(USBPROTO_HEADER_SIZE + USBPROTO_MAX_REQUEST_PAYLOAD)
#define SMALL_BUF_SIZE		1536U
#define READ_BUF_SIZE		(USBPROTO_HEADER_SIZE + USBPROTO_MAX_PAYLOAD)
#define READ_DATA_START		(USBPROTO_HEADER_SIZE + USBPROTO_READ_DATA_OFFSET)
#define CAN_BATCH_INTERVAL_US	50000U
#define LINE_STATE_DTR		0x01U
#define DIR_ENTRY_SIZE		32U

extern USBD_HandleTypeDef hUsbDeviceFS;		// usb_device.c

_Static_assert((RX_RING_SIZE & (RX_RING_SIZE - 1U)) == 0U, "The ring indexes wrap around, so its size must be a power of two");
// A request is taken only when its largest reply fits. Stream packets leave that room free,
// because they are also added while a request waits for the card (the SD wait hook).
#define REPLY_RESERVE		(USBPROTO_HEADER_SIZE + USBPROTO_LIST_MAX_PAYLOAD)
#define CAN_BATCH_MAX		(USBPROTO_HEADER_SIZE + LOGFMT_BLOCK_SIZE)
_Static_assert(REPLY_RESERVE >= USBPROTO_HEADER_SIZE + USBPROTO_DBC_BLOCK_SIZE, "A DBC block must fit");
_Static_assert(SMALL_BUF_SIZE >= REPLY_RESERVE + CAN_BATCH_MAX, "A CAN batch and the largest reply must fit");

typedef enum {
	TX_NONE,
	TX_SMALL,
	TX_READ,
} Tx_Kind;

typedef enum {
	BUF_FREE,
	BUF_FILLING,
	BUF_READY,
	BUF_SENDING,
} Buf_State;

typedef struct {
	uint8_t data[READ_BUF_SIZE];
	Buf_State state;
	uint8_t blocks;
	uint16_t length;		// Of the whole packet
	uint32_t first_block;
} Read_Buf;

typedef struct {
	bool active;
	bool ending;			// Only the end packet is left, once the data packets are sent
	bool sector_pending;
	uint8_t result;
	uint8_t request_id;
	uint8_t fill_next;		// The buffers are filled and sent in turn
	uint8_t send_next;
	uint32_t start_sector;
	uint32_t next_block;
	uint32_t end_block;
	uint32_t blocks_sent;
	char name[USBPROTO_NAME_MAX + 1U];
} Reader;

typedef bool (*Stream_Add_Fn)(uint8_t *block, uint64_t timestamp_us, const void *arg);

static uint8_t rx_ring[RX_RING_SIZE];
static volatile uint32_t rx_head;		// Written by the USB interrupt
static volatile uint32_t rx_tail;
static volatile bool rx_armed;
static volatile bool line_dtr;
// A new connection: bytes before rx_reset_at belong to the old one.
static volatile uint32_t rx_reset_at;
static volatile uint32_t rx_reset_count;
static uint32_t rx_reset_seen;

static uint8_t parser_buf[PARSER_CAPACITY];
static UsbProto_Parser parser;

static uint8_t small_buf[2][SMALL_BUF_SIZE];
static uint16_t small_fill[2];
static uint8_t small_append;

static Read_Buf read_bufs[2];
static Reader reader;
static FIL read_file;

static bool sync_waiting;
static uint8_t sync_request_id;

static Tx_Kind tx_kind;
static uint8_t tx_index;
static bool last_tx_was_small;
static bool was_ready;

static uint8_t streams;
static uint8_t can_block[LOGFMT_BLOCK_SIZE];
static bool can_block_started;
static uint64_t can_block_since_us;
static uint32_t can_block_records;
static uint32_t can_dropped;

static bool Usb_Ready() {
	return hUsbDeviceFS.dev_state == USBD_STATE_CONFIGURED && hUsbDeviceFS.pClassData != NULL;
}

static bool Tx_Busy() {
	return ((USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassData)->TxState != 0U;
}

// The USB interrupt also changes the endpoint state, so it is masked while the main loop does.
static bool Start_Transmit(uint8_t *buf, uint16_t len) {
	HAL_NVIC_DisableIRQ(USB_IRQn);
	bool ok = CDC_Transmit_FS(buf, len) == USBD_OK;
	HAL_NVIC_EnableIRQ(USB_IRQn);
	return ok;
}

static void Rearm_Rx() {
	if (rx_armed || RX_RING_SIZE - (rx_head - rx_tail) < RX_PACKET_SIZE) return;
	HAL_NVIC_DisableIRQ(USB_IRQn);
	rx_armed = true;
	USBD_CDC_ReceivePacket(&hUsbDeviceFS);
	HAL_NVIC_EnableIRQ(USB_IRQn);
}

static bool Small_Has_Room(uint16_t payload_len) {
	return SMALL_BUF_SIZE - small_fill[small_append] >= USBPROTO_HEADER_SIZE + payload_len;
}

static bool Small_Has_Stream_Room(uint16_t payload_len) {
	return Small_Has_Room((uint16_t)(payload_len + REPLY_RESERVE));
}

static uint8_t *Small_Payload() {
	return small_buf[small_append] + small_fill[small_append] + USBPROTO_HEADER_SIZE;
}

static void Small_Commit(uint8_t type, uint8_t request_id, uint16_t payload_len) {
	UsbProto_PutHeader(small_buf[small_append] + small_fill[small_append], type, request_id, payload_len);
	small_fill[small_append] = (uint16_t)(small_fill[small_append] + USBPROTO_HEADER_SIZE + payload_len);
}

static void Reply(const UsbProto_Packet *request, uint16_t payload_len) {
	Small_Commit(request->type | USBPROTO_REPLY, request->request_id, payload_len);
}

static void Reply_Error(uint8_t request_type, uint8_t request_id, uint8_t code) {
	if (!Small_Has_Room(USBPROTO_ERROR_SIZE)) return;
	Small_Commit(USBPROTO_ERROR, request_id, UsbProto_PutError(Small_Payload(), code, request_type));
}

static void Can_Stream_Flush() {
	if (!can_block_started) return;
	can_block_started = false;

	if (!Small_Has_Stream_Room(LOGFMT_BLOCK_SIZE)) {
		can_dropped += can_block_records;
		return;
	}
	Small_Commit(USBPROTO_CAN_BATCH, 0, UsbProto_PutCanBatch(Small_Payload(), can_block));
}

static bool Can_Stream_Append(Stream_Add_Fn add, uint64_t timestamp_us, const void *arg) {
	if (!can_block_started) {
		LogFmt_BlockInit(can_block, 0, timestamp_us);
		can_block_started = true;
		can_block_since_us = User_Time_Us();
		can_block_records = 0;
	}
	if (can_dropped > 0U) {
		if (!LogFmt_AddDropped(can_block, timestamp_us, can_dropped)) return false;
		can_dropped = 0;
	}
	if (!add(can_block, timestamp_us, arg)) return false;
	can_block_records++;
	return true;
}

static void Can_Stream_Add(Stream_Add_Fn add, uint64_t timestamp_us, const void *arg) {
	if (!(streams & USBPROTO_STREAM_CAN)) return;
	if (Can_Stream_Append(add, timestamp_us, arg)) return;
	Can_Stream_Flush();
	if (!Can_Stream_Append(add, timestamp_us, arg)) can_dropped++;
}

static void Set_Streams(uint8_t mask) {
	streams = mask & (USBPROTO_STREAM_CAN | USBPROTO_STREAM_LIVE);
	if (!(streams & USBPROTO_STREAM_CAN)) {
		can_block_started = false;
		can_dropped = 0;
	}
}

static void Seal_Read_Buf(Read_Buf *buf) {
	uint16_t payload_len = UsbProto_PutReadData(buf->data + USBPROTO_HEADER_SIZE, buf->first_block, buf->blocks);
	UsbProto_PutHeader(buf->data, USBPROTO_READ_FILE | USBPROTO_REPLY, reader.request_id, payload_len);
	buf->length = (uint16_t)(USBPROTO_HEADER_SIZE + payload_len);
	buf->state = BUF_READY;
}

// After a cancel or an error, data packets that were not sent yet are dropped.
static void Reader_Finish(uint8_t result) {
	User_SD_ReadMultiStop();
	reader.sector_pending = false;
	if (result != USBPROTO_READ_COMPLETE) {
		for (uint8_t i = 0; i < 2U; i++) {
			if (read_bufs[i].state != BUF_SENDING) read_bufs[i].state = BUF_FREE;
		}
	}
	reader.ending = true;
	reader.result = result;
}

static void Reader_Abort() {
	if (reader.active) User_SD_ReadMultiStop();
	memset(&reader, 0, sizeof reader);
	for (uint8_t i = 0; i < 2U; i++) {
		if (read_bufs[i].state != BUF_SENDING) read_bufs[i].state = BUF_FREE;
	}
}

static void Reader_Send_End() {
	if (read_bufs[0].state != BUF_FREE || read_bufs[1].state != BUF_FREE || !Small_Has_Room(USBPROTO_READ_END_SIZE)) return;
	UsbProto_ReadEnd end = { reader.result, reader.blocks_sent };
	Small_Commit(USBPROTO_READ_FILE | USBPROTO_REPLY, reader.request_id, UsbProto_PutReadEnd(Small_Payload(), &end));
	reader.active = false;
}

static void Reader_Step() {
	if (!reader.active) return;
	if (reader.ending) {
		Reader_Send_End();
		return;
	}
	if (!User_Logger_IsMounted()) {
		Reader_Finish(USBPROTO_READ_IO_ERROR);
		return;
	}
	// The logger and the panel file go first. A sector being received is lost and read again.
	if (User_Logger_IsBusy() || User_PanelFile_IsWriting()) {
		User_SD_ReadMultiStop();
		reader.sector_pending = false;
		return;
	}

	Read_Buf *buf = &read_bufs[reader.fill_next];
	if (reader.sector_pending) {
		if (!User_SD_IsMultiReadActive()) {
			reader.sector_pending = false;		// Ended by another SD call
		} else {
			User_SD_State result = User_SD_ReadMultiPoll();
			if (result == USER_SD_BUSY) return;
			reader.sector_pending = false;
			if (result == USER_SD_ERROR) {
				Reader_Finish(USBPROTO_READ_IO_ERROR);
				return;
			}
			buf->blocks++;
			reader.next_block++;
			if (buf->blocks == USBPROTO_READ_BLOCKS_PER_PACKET || reader.next_block == reader.end_block) {
				Seal_Read_Buf(buf);
				reader.fill_next ^= 1U;
			}
		}
	}
	if (reader.next_block >= reader.end_block) {
		Reader_Finish(USBPROTO_READ_COMPLETE);
		return;
	}

	buf = &read_bufs[reader.fill_next];
	if (buf->state == BUF_FREE) {
		buf->state = BUF_FILLING;
		buf->blocks = 0;
		buf->first_block = reader.next_block;
	}
	if (buf->state != BUF_FILLING) return;		// Both buffers wait for USB, and the card waits too

	if (!User_SD_IsMultiReadActive() && !User_SD_ReadMultiStart(reader.start_sector + reader.next_block)) {
		Reader_Finish(USBPROTO_READ_IO_ERROR);
		return;
	}
	User_SD_ReadMultiNext(buf->data + READ_DATA_START + buf->blocks * USBPROTO_READ_BLOCK_SIZE);
	reader.sector_pending = true;
}

// Small packets and download data take turns, so neither blocks the other.
static void Tx_Step() {
	if (tx_kind != TX_NONE) {
		if (Tx_Busy()) return;
		if (tx_kind == TX_SMALL) {
			small_fill[tx_index] = 0;
		} else {
			read_bufs[tx_index].state = BUF_FREE;
			reader.blocks_sent += read_bufs[tx_index].blocks;
		}
		tx_kind = TX_NONE;
	}

	bool small_waiting = small_fill[small_append] > 0U;
	Read_Buf *next_read = &read_bufs[reader.send_next];
	bool read_waiting = next_read->state == BUF_READY;

	if (small_waiting && !(read_waiting && last_tx_was_small)) {
		uint8_t i = small_append;
		if (!Start_Transmit(small_buf[i], small_fill[i])) return;
		tx_kind = TX_SMALL;
		tx_index = i;
		small_append ^= 1U;		// The other buffer is empty: only one transfer is in flight
		last_tx_was_small = true;
	} else if (read_waiting) {
		if (!Start_Transmit(next_read->data, next_read->length)) return;
		next_read->state = BUF_SENDING;
		tx_kind = TX_READ;
		tx_index = reader.send_next;
		reader.send_next ^= 1U;
		last_tx_was_small = false;
	}
}

static void Reset_Connection() {
	UsbProto_ParserReset(&parser);
	Reader_Abort();
	User_DBC_Reset();
	Set_Streams(0);
	sync_waiting = false;
	for (uint8_t i = 0; i < 2U; i++) {
		if (!(tx_kind == TX_SMALL && tx_index == i)) small_fill[i] = 0;
	}
	if (tx_kind == TX_SMALL) small_append = tx_index ^ 1U;
}

// The CDC class starts again from scratch after the host configures the device again.
static void Disconnect() {
	tx_kind = TX_NONE;
	for (uint8_t i = 0; i < 2U; i++) read_bufs[i].state = BUF_FREE;
	Reset_Connection();
	small_fill[0] = 0;
	small_fill[1] = 0;
}

static void To_LogFmt_DateTime(const User_RTC_DateTime *in, LogFmt_DateTime *out) {
	out->year = in->year;
	out->month = in->month;
	out->day = in->day;
	out->hour = in->hour;
	out->minute = in->minute;
	out->second = in->second;
	out->subsec_num = in->subsec_num;
	out->subsec_den = in->subsec_den;
}

static void Handle_Hello(const UsbProto_Packet *request) {
	UsbProto_Hello hello = {
		.magic = USBPROTO_MAGIC,
		.version_major = USBPROTO_VERSION_MAJOR,
		.version_minor = USBPROTO_VERSION_MINOR,
		.firmware_version = USER_FIRMWARE_VERSION,
		.uid = { HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2() },
	};
	Reply(request, UsbProto_PutHello(Small_Payload(), &hello));
}

static uint8_t Mileage_State() {
	if (!User_PanelFile_IsLoaded()) return USBPROTO_MILEAGE_NO_CARD;
	switch (User_Mileage_GetState()) {
	case USER_MILEAGE_READY:		return USBPROTO_MILEAGE_READY;
	case USER_MILEAGE_NOT_MARKED:	return USBPROTO_MILEAGE_NOT_MARKED;
	case USER_MILEAGE_UNSUPPORTED:	return USBPROTO_MILEAGE_UNSUPPORTED;
	case USER_MILEAGE_DBC_UNUSABLE:	return USBPROTO_MILEAGE_DBC_UNUSABLE;
	default:						return USBPROTO_MILEAGE_NO_DBC;
	}
}

static void Handle_Status(const UsbProto_Packet *request) {
	UsbProto_Status status = { 0 };
	User_RTC_DateTime dt;
	User_RTC_Get(&dt);
	status.time_us = User_Time_Us();
	To_LogFmt_DateTime(&dt, &status.rtc);
	status.rtc_valid = User_RTC_IsValid();

	User_Logger_Status logger;
	User_Logger_GetStatus(&logger);
	status.car_supply = logger.car_supply;
	status.card_state = !logger.card_present ? USBPROTO_CARD_NONE : logger.card_mounted ? USBPROTO_CARD_READY : USBPROTO_CARD_ERROR;
	status.log_state = logger.session == USER_LOGGER_CAR ? USBPROTO_LOG_CAR
		: logger.session == USER_LOGGER_MANUAL ? USBPROTO_LOG_MANUAL : USBPROTO_LOG_IDLE;
	strncpy(status.file_name, logger.file_name, USBPROTO_NAME_MAX);
	status.file_blocks = logger.file_blocks;
	status.card_free_bytes = logger.free_bytes;
	status.card_total_bytes = logger.total_bytes;
	status.can_esr = hcan1.Instance->ESR;
	status.car_session_blocked = logger.car_session_blocked;
	strncpy(status.panel_name, User_PanelFile_GetName(), USBPROTO_NAME_MAX);
	status.mileage_m = (uint32_t)(User_PanelFile_GetMileage() / 1000000U);
	status.mileage_state = Mileage_State();
	Reply(request, UsbProto_PutStatus(Small_Payload(), &status));
}

static uint8_t Days_In_Month(uint16_t year, uint8_t month) {
	static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return (month == 2U && year % 4U == 0U) ? 29U : days[month - 1U];	// Exact for 2000-2099
}

// RTC_WEEKDAY_MONDAY is 1, RTC_WEEKDAY_SUNDAY is 7.
static uint8_t Week_Day(uint16_t year, uint8_t month, uint8_t day) {
	static const uint8_t offsets[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
	uint32_t y = month < 3U ? year - 1U : year;
	uint8_t from_sunday = (uint8_t)((y + y / 4U - y / 100U + y / 400U + offsets[month - 1U] + day) % 7U);
	return from_sunday == 0U ? 7U : from_sunday;
}

static bool Is_Valid_Date_Time(const LogFmt_DateTime *dt) {
	return dt->year >= 2000U && dt->year <= 2099U && dt->month >= 1U && dt->month <= 12U
		&& dt->day >= 1U && dt->day <= Days_In_Month(dt->year, dt->month)
		&& dt->hour < 24U && dt->minute < 60U && dt->second < 60U;
}

static void Handle_Set_Time(const UsbProto_Packet *request) {
	LogFmt_DateTime dt;
	if (!UsbProto_ParseDateTime(request, &dt) || !Is_Valid_Date_Time(&dt)) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_BAD_REQUEST);
		return;
	}
	RTC_TimeTypeDef time = { .Hours = dt.hour, .Minutes = dt.minute, .Seconds = dt.second };
	RTC_DateTypeDef date = {
		.WeekDay = Week_Day(dt.year, dt.month, dt.day),
		.Month = dt.month,
		.Date = dt.day,
		.Year = (uint8_t)(dt.year - 2000U),
	};
	if (User_RTC_Set(&time, &date) != HAL_OK) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_RTC);
		return;
	}
	Reply(request, 0);
}

// The start cluster from the directory entry that f_readdir just returned, or 0 if it is not certain.
// FatFs does not give it, and f_open searches the whole directory again for every file.
static uint32_t Start_Cluster_From_Entry(const DIR *before, const DIR *after, const FILINFO *info) {
	const FATFS *fs = &USERFatFS;
	uint32_t cluster_bytes = fs->csize * USER_SD_SECTOR_SIZE;
	// f_readdir already moved to the next entry, unless this was the last one (sect is 0 then).
	uint32_t offset = after->sect != 0U ? after->dptr - DIR_ENTRY_SIZE : after->dptr;
	uint32_t cluster;
	if (offset / cluster_bytes == after->dptr / cluster_bytes) cluster = after->clust;
	else if (offset / cluster_bytes == before->dptr / cluster_bytes) cluster = before->clust;
	else return 0;
	if (cluster < 2U) return 0;

	static uint8_t sector_buf[USER_SD_SECTOR_SIZE];
	uint32_t sector = User_File_ClusterToSector(cluster) + offset % cluster_bytes / USER_SD_SECTOR_SIZE;
	const uint8_t *data = fs->win;
	if (fs->winsect != sector) {
		if (!User_SD_Read(sector_buf, sector, 1)) return 0;
		data = sector_buf;
	}
	const uint8_t *entry = data + offset % USER_SD_SECTOR_SIZE;
	uint32_t size, time_and_date;
	memcpy(&size, entry + 28, sizeof size);
	memcpy(&time_and_date, entry + 22, sizeof time_and_date);
	if (size != info->fsize || time_and_date != (((uint32_t)info->fdate << 16) | info->ftime)) return 0;
	return ((uint32_t)entry[21] << 24) | ((uint32_t)entry[20] << 16) | ((uint32_t)entry[27] << 8) | entry[26];
}

static uint32_t Start_Cluster(const DIR *before, const DIR *after, const FILINFO *info) {
	uint32_t cluster = Start_Cluster_From_Entry(before, after, info);
	if (cluster == 0U && info->fsize > 0U && f_open(&read_file, info->fname, FA_READ) == FR_OK) {
		cluster = read_file.obj.sclust;
		f_close(&read_file);
	}
	return cluster;
}

static void Handle_List(const UsbProto_Packet *request) {
	uint16_t start;
	if (!UsbProto_ParseListRequest(request, &start)) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_BAD_REQUEST);
		return;
	}
	DIR dir;
	if (!User_Logger_IsMounted() || f_opendir(&dir, "") != FR_OK) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_NO_CARD);
		return;
	}

	UsbProto_FileEntry entries[USBPROTO_LIST_MAX_ENTRIES];
	uint8_t count = 0;
	uint16_t index = 0;
	FILINFO info;
	while (count < USBPROTO_LIST_MAX_ENTRIES) {
		DIR before = dir;
		if (f_readdir(&dir, &info) != FR_OK || info.fname[0] == '\0') break;
		if ((info.fattrib & AM_DIR) || !User_Logger_IsLogName(info.fname) || strlen(info.fname) > USBPROTO_NAME_MAX) continue;
		if (index++ < start) continue;

		UsbProto_FileEntry *e = &entries[count++];
		strcpy(e->name, info.fname);
		e->size = (uint32_t)info.fsize;
		e->fat_date = info.fdate;
		e->fat_time = info.ftime;
		uint32_t written;
		e->being_written = User_Logger_IsCurrentFile(info.fname, &written);
		if (e->being_written) e->size = written * USER_SD_SECTOR_SIZE;

		uint32_t cluster = Start_Cluster(&before, &dir, &info);
		e->session_known = cluster >= 2U && User_Logger_ReadSession(User_File_ClusterToSector(cluster), &e->session_id, &e->chunk_index);
		if (!e->session_known) {
			e->session_id = 0;
			e->chunk_index = 0;
		}
	}
	f_closedir(&dir);
	Reply(request, UsbProto_PutList(Small_Payload(), entries, count));
}

static uint8_t Find_File(const char *name, uint32_t *start_sector, uint32_t *blocks) {
	User_File_Location location;
	uint8_t error = User_File_Locate(name, &location);
	if (error != 0U) return error;
	*start_sector = location.start_sector;
	*blocks = location.size / USER_SD_SECTOR_SIZE;

	uint32_t written;
	if (User_Logger_IsCurrentFile(name, &written) && written < *blocks) *blocks = written;
	return 0;
}

static void Handle_Read(const UsbProto_Packet *request) {
	UsbProto_ReadRequest read;
	uint8_t error = 0;
	uint32_t start_sector = 0;
	uint32_t total = 0;
	if (!UsbProto_ParseReadRequest(request, &read) || !User_Logger_IsLogName(read.name)) error = USBPROTO_ERR_BAD_REQUEST;
	// A data packet of an aborted read can still be on its way out.
	else if (reader.active || read_bufs[0].state != BUF_FREE || read_bufs[1].state != BUF_FREE) error = USBPROTO_ERR_BUSY;
	else if (!User_Logger_IsMounted()) error = USBPROTO_ERR_NO_CARD;
	else error = Find_File(read.name, &start_sector, &total);
	if (error != 0U) {
		Reply_Error(request->type, request->request_id, error);
		return;
	}

	uint32_t first = read.first_block < total ? read.first_block : total;
	uint32_t end = read.block_count < total - first ? first + read.block_count : total;
	Reader_Abort();
	reader.active = true;
	reader.request_id = request->request_id;
	reader.start_sector = start_sector;
	reader.next_block = first;
	reader.end_block = end;
	strcpy(reader.name, read.name);
	if (first == end) {
		reader.ending = true;
		reader.result = USBPROTO_READ_COMPLETE;
	}
}

static void Handle_Cancel(const UsbProto_Packet *request) {
	uint8_t id;
	if (!UsbProto_ParseByte(request, &id)) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_BAD_REQUEST);
		return;
	}
	if (reader.active && !reader.ending && reader.request_id == id) Reader_Finish(USBPROTO_READ_CANCELLED);
	Reply(request, 0);
}

static void Handle_Stream(const UsbProto_Packet *request) {
	uint8_t mask;
	if (!UsbProto_ParseByte(request, &mask)) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_BAD_REQUEST);
		return;
	}
	Set_Streams(mask);
	Reply(request, 0);
}

// The reply comes when everything is on the card, so a read after it gets all of it.
static void Handle_Sync(const UsbProto_Packet *request) {
	if (sync_waiting) {
		Reply_Error(request->type, request->request_id, USBPROTO_ERR_BUSY);
		return;
	}
	User_Logger_Sync();
	sync_waiting = true;
	sync_request_id = request->request_id;
}

static void Sync_Step() {
	if (!sync_waiting || User_Logger_IsBusy() || !Small_Has_Room(0)) return;
	Small_Commit(USBPROTO_SYNC | USBPROTO_REPLY, sync_request_id, 0);
	sync_waiting = false;
}

static void Handle_Dbc_Info(const UsbProto_Packet *request) {
	UsbProto_DbcInfo info;
	uint8_t error = User_Logger_IsMounted() ? User_DBC_Find(&info) : USBPROTO_ERR_NO_CARD;
	if (error != 0U) Reply_Error(request->type, request->request_id, error);
	else Reply(request, UsbProto_PutDbcInfo(Small_Payload(), &info));
}

static void Handle_Dbc_Read(const UsbProto_Packet *request) {
	uint32_t block;
	uint16_t len = 0;
	uint8_t data[USBPROTO_DBC_BLOCK_SIZE];
	uint8_t error;
	if (!UsbProto_ParseDbcReadRequest(request, &block)) error = USBPROTO_ERR_BAD_REQUEST;
	else if (!User_Logger_IsMounted()) error = USBPROTO_ERR_NO_CARD;
	else error = User_DBC_Read(block, data, &len);
	if (error != 0U) {
		Reply_Error(request->type, request->request_id, error);
		return;
	}
	// Not read straight into the packet: live values can be added to the buffer while the card is read.
	memcpy(Small_Payload(), data, len);
	Reply(request, len);
}

static void Handle_Dbc_Write_Start(const UsbProto_Packet *request) {
	UsbProto_DbcInfo info;
	uint8_t error;
	if (!UsbProto_ParseDbcInfo(request, &info)) error = USBPROTO_ERR_BAD_REQUEST;
	else error = User_Logger_IsMounted() ? User_DBC_WriteStart(&info) : USBPROTO_ERR_NO_CARD;
	if (error != 0U) Reply_Error(request->type, request->request_id, error);
	else Reply(request, 0);
}

static void Handle_Dbc_Write(const UsbProto_Packet *request) {
	UsbProto_DbcBlock block;
	uint8_t error;
	if (!UsbProto_ParseDbcBlock(request, &block)) error = USBPROTO_ERR_BAD_REQUEST;
	else error = User_Logger_IsMounted() ? User_DBC_Write(&block) : USBPROTO_ERR_NO_CARD;
	if (error != 0U) Reply_Error(request->type, request->request_id, error);
	else Reply(request, 0);
}

static void Handle_Set_Name(const UsbProto_Packet *request) {
	char name[USBPROTO_NAME_MAX + 1U];
	uint8_t error = UsbProto_ParseName(request, name) ? User_PanelFile_SetName(name) : USBPROTO_ERR_BAD_REQUEST;
	if (error != 0U) Reply_Error(request->type, request->request_id, error);
	else Reply(request, 0);
}

static void Handle_Set_Mileage(const UsbProto_Packet *request) {
	uint32_t metres;
	uint8_t error = UsbProto_ParseMileage(request, &metres) ? User_PanelFile_SetMileage((uint64_t)metres * 1000000U) : USBPROTO_ERR_BAD_REQUEST;
	if (error != 0U) Reply_Error(request->type, request->request_id, error);
	else Reply(request, 0);
}

static void Handle_Request(const UsbProto_Packet *request) {
	switch (request->type) {
	case USBPROTO_HELLO:		Handle_Hello(request); break;
	case USBPROTO_GET_STATUS:	Handle_Status(request); break;
	case USBPROTO_SET_TIME:		Handle_Set_Time(request); break;
	case USBPROTO_LIST_FILES:	Handle_List(request); break;
	case USBPROTO_READ_FILE:	Handle_Read(request); break;
	case USBPROTO_CANCEL:		Handle_Cancel(request); break;
	case USBPROTO_STREAM:		Handle_Stream(request); break;
	case USBPROTO_SYNC:			Handle_Sync(request); break;
	case USBPROTO_LOG_START:	User_Logger_Start(); Reply(request, 0); break;
	case USBPROTO_LOG_STOP:		User_Logger_Stop(); Reply(request, 0); break;
	case USBPROTO_DBC_INFO:		Handle_Dbc_Info(request); break;
	case USBPROTO_DBC_READ:		Handle_Dbc_Read(request); break;
	case USBPROTO_DBC_WRITE_START:	Handle_Dbc_Write_Start(request); break;
	case USBPROTO_DBC_WRITE:	Handle_Dbc_Write(request); break;
	case USBPROTO_SET_NAME:		Handle_Set_Name(request); break;
	case USBPROTO_SET_MILEAGE:	Handle_Set_Mileage(request); break;
	default:					Reply_Error(request->type, request->request_id, USBPROTO_ERR_UNKNOWN_TYPE); break;
	}
}

static bool Can_Take_Request() {
	return Small_Has_Room(USBPROTO_LIST_MAX_PAYLOAD);
}

static void Process_Rx() {
	if (!Can_Take_Request()) return;

	uint32_t head = rx_head;
	while (rx_tail != head) {
		uint32_t start = rx_tail % RX_RING_SIZE;
		uint32_t n = head - rx_tail;
		if (n > RX_RING_SIZE - start) n = RX_RING_SIZE - start;

		uint16_t used;
		UsbProto_Packet packet;
		UsbProto_ParseResult result = UsbProto_Parse(&parser, rx_ring + start, (uint16_t)n, &used, &packet);
		rx_tail += used;
		if (result == USBPROTO_PARSE_PACKET) {
			Handle_Request(&packet);
			return;		// One request per pass
		}
		if (result == USBPROTO_PARSE_FRAMING_ERROR) {
			Reply_Error(0, 0, USBPROTO_ERR_FRAMING);
			return;
		}
	}
}

void User_USB_Init() {
	UsbProto_ParserInit(&parser, parser_buf, sizeof parser_buf);
}

void User_USB_Poll() {
	if (!Usb_Ready()) {
		if (was_ready) Disconnect();
		was_ready = false;
		return;
	}
	was_ready = true;

	if (rx_reset_count != rx_reset_seen) {
		HAL_NVIC_DisableIRQ(USB_IRQn);
		uint32_t reset_at = rx_reset_at;
		rx_reset_seen = rx_reset_count;
		if ((int32_t)(reset_at - rx_tail) > 0) rx_tail = reset_at;
		HAL_NVIC_EnableIRQ(USB_IRQn);
		Reset_Connection();
	}
	// The port was closed: nobody reads streams or downloads any more.
	if (!line_dtr) {
		if (streams != 0U) Set_Streams(0);
		if (reader.active) Reader_Abort();
	}

	if (!User_Logger_IsMounted()) User_DBC_Reset();

	Process_Rx();
	Sync_Step();
	Reader_Step();
	if (can_block_started && User_Time_Us() - can_block_since_us >= CAN_BATCH_INTERVAL_US) Can_Stream_Flush();
	Tx_Step();
	Rearm_Rx();
}

// A transfer in flight does not count: its completion interrupt wakes the main loop.
bool User_USB_IsDownloading() {
	return reader.active;
}

bool User_USB_IsBusy() {
	if (!Usb_Ready()) return false;
	bool tx_waiting = tx_kind == TX_NONE && (small_fill[small_append] > 0U || read_bufs[reader.send_next].state == BUF_READY);
	return reader.active || (rx_head != rx_tail && Can_Take_Request()) || tx_waiting;
}

static bool Add_Can_Frame(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	const User_CAN_Frame *frame = arg;
	return LogFmt_AddCanFrame(block, timestamp_us, frame->id, frame->dlc, frame->data);
}

static bool Add_Can_Error(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	return LogFmt_AddCanError(block, timestamp_us, arg);
}

void User_USB_StreamCanFrame(const User_CAN_Frame *frame) {
	Can_Stream_Add(Add_Can_Frame, frame->timestamp_us, frame);
}

void User_USB_StreamCanError(uint64_t timestamp_us, const LogFmt_CanError *error) {
	Can_Stream_Add(Add_Can_Error, timestamp_us, error);
}

void User_USB_OnFileDelete(const char *name) {
	if (reader.active && !reader.ending && strcmp(reader.name, name) == 0) Reader_Finish(USBPROTO_READ_FILE_DELETED);
}

void User_USB_StreamDropped(uint32_t count) {
	if (streams & USBPROTO_STREAM_CAN) can_dropped += count;
}

void User_USB_StreamLive(uint64_t time_us, float voltage, float current, float power, float energy) {
	if (!(streams & USBPROTO_STREAM_LIVE) || !Small_Has_Stream_Room(USBPROTO_LIVE_SIZE)) return;
	UsbProto_Live live = { time_us, voltage, current, power, energy };
	Small_Commit(USBPROTO_LIVE, 0, UsbProto_PutLive(Small_Payload(), &live));
}

// The CDC class arms the OUT endpoint itself when it starts.
void User_USB_OnConnect() {
	rx_reset_at = rx_head;
	rx_reset_count++;
	rx_armed = true;
}

bool User_USB_OnReceive(const uint8_t *data, uint32_t len) {
	uint32_t head = rx_head;
	for (uint32_t i = 0; i < len; i++) rx_ring[(head + i) % RX_RING_SIZE] = data[i];
	rx_head = head + len;
	bool room = RX_RING_SIZE - (rx_head - rx_tail) >= RX_PACKET_SIZE;
	rx_armed = room;
	return room;
}

// The web app sets DTR when it opens the port, so a rising edge starts a new connection.
void User_USB_OnLineState(uint16_t line_state) {
	bool dtr = (line_state & LINE_STATE_DTR) != 0U;
	if (dtr && !line_dtr) {
		rx_reset_at = rx_head;
		rx_reset_count++;
	}
	line_dtr = dtr;
}
