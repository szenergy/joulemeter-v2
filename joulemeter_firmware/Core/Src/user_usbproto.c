/*
 * user_usbproto.c
 */

#include <string.h>
#include "user_usbproto.h"

#define HELLO_SIZE			22U
#define STATUS_SIZE			(LOGFMT_DATETIME_SIZE + 1U + 8U + 3U + NAME_FIELD + 4U + 8U + 8U + 4U + 1U + NAME_FIELD + 4U + 1U)
#define NAME_FIELD			(USBPROTO_NAME_MAX + 1U)	// Fixed size, NUL padded
#define DBC_INFO_SIZE		(NAME_FIELD + 4U)
_Static_assert(USBPROTO_LIST_ENTRY_SIZE == NAME_FIELD + 4U + 2U + 2U + 1U + 4U + 2U, "List entry layout");
#define BLOCK_USED_OFFSET	6U
#define ENTRY_FLAG_BEING_WRITTEN	0x01U
#define ENTRY_FLAG_SESSION_KNOWN	0x02U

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

static void PutFloat(uint8_t *p, float v) {
	uint32_t bits;
	memcpy(&bits, &v, sizeof bits);
	Put32(p, bits);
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

static float GetFloat(const uint8_t *p) {
	uint32_t bits = Get32(p);
	float v;
	memcpy(&v, &bits, sizeof v);
	return v;
}

static void Put_Name_Field(uint8_t *p, const char *name) {
	memset(p, 0, NAME_FIELD);
	size_t len = strlen(name);
	memcpy(p, name, len > USBPROTO_NAME_MAX ? USBPROTO_NAME_MAX : len);
}

static void Get_Name_Field(const uint8_t *p, char *name) {
	memcpy(name, p, USBPROTO_NAME_MAX);
	name[USBPROTO_NAME_MAX] = '\0';
}

void UsbProto_ParserInit(UsbProto_Parser *parser, uint8_t *buf, uint16_t capacity) {
	parser->buf = buf;
	parser->capacity = capacity;
	UsbProto_ParserReset(parser);
}

void UsbProto_ParserReset(UsbProto_Parser *parser) {
	parser->fill = 0;
	parser->complete = false;
	parser->resyncing = false;
}

static uint16_t Payload_Length(const uint8_t *header) {
	return Get16(header + 4);
}

static bool Header_Is_Valid(const UsbProto_Parser *parser) {
	uint16_t length = Payload_Length(parser->buf);
	return (uint16_t)~Get16(parser->buf + 6) == length && length <= parser->capacity - USBPROTO_HEADER_SIZE;
}

// Keeps the bytes after the first one from the next possible sync word on.
static void Skip_To_Next_Sync(UsbProto_Parser *parser) {
	uint16_t i = 1;
	while (i < parser->fill && parser->buf[i] != USBPROTO_SYNC0) i++;
	memmove(parser->buf, parser->buf + i, parser->fill - i);
	parser->fill = (uint16_t)(parser->fill - i);
}

// The bytes kept by Skip_To_Next_Sync must pass the same checks as new ones.
static bool Check_Prefix(UsbProto_Parser *parser) {
	for (;;) {
		bool bad = (parser->fill >= 1U && parser->buf[0] != USBPROTO_SYNC0)
			|| (parser->fill >= 2U && parser->buf[1] != USBPROTO_SYNC1)
			|| (parser->fill >= USBPROTO_HEADER_SIZE && !Header_Is_Valid(parser));
		if (!bad) return true;
		bool first = !parser->resyncing;
		parser->resyncing = true;
		Skip_To_Next_Sync(parser);
		if (first) return false;
	}
}

UsbProto_ParseResult UsbProto_Parse(UsbProto_Parser *parser, const uint8_t *data, uint16_t len, uint16_t *used, UsbProto_Packet *packet) {
	*used = 0;
	if (parser->complete) {
		parser->fill = 0;
		parser->complete = false;
	}

	while (*used < len) {
		uint16_t wanted = USBPROTO_HEADER_SIZE;
		if (parser->fill >= USBPROTO_HEADER_SIZE) wanted = (uint16_t)(USBPROTO_HEADER_SIZE + Payload_Length(parser->buf));
		uint16_t n = (uint16_t)(wanted - parser->fill);
		if (parser->fill < USBPROTO_HEADER_SIZE) n = 1;		// Header bytes one at a time, so a bad one is found at once
		if (n > len - *used) n = (uint16_t)(len - *used);

		memcpy(parser->buf + parser->fill, data + *used, n);
		parser->fill = (uint16_t)(parser->fill + n);
		*used = (uint16_t)(*used + n);

		if (!Check_Prefix(parser)) return USBPROTO_PARSE_FRAMING_ERROR;
		if (parser->fill >= USBPROTO_HEADER_SIZE && parser->fill == USBPROTO_HEADER_SIZE + Payload_Length(parser->buf)) {
			packet->type = parser->buf[2];
			packet->request_id = parser->buf[3];
			packet->length = Payload_Length(parser->buf);
			packet->payload = parser->buf + USBPROTO_HEADER_SIZE;
			parser->complete = true;
			parser->resyncing = false;
			return USBPROTO_PARSE_PACKET;
		}
	}
	return USBPROTO_PARSE_MORE;
}

void UsbProto_PutHeader(uint8_t *buf, uint8_t type, uint8_t request_id, uint16_t length) {
	buf[0] = USBPROTO_SYNC0;
	buf[1] = USBPROTO_SYNC1;
	buf[2] = type;
	buf[3] = request_id;
	Put16(buf + 4, length);
	Put16(buf + 6, (uint16_t)~length);
}

uint16_t UsbProto_PutHello(uint8_t *p, const UsbProto_Hello *hello) {
	Put32(p, hello->magic);
	p[4] = hello->version_major;
	p[5] = hello->version_minor;
	Put32(p + 6, hello->firmware_version);
	for (uint8_t i = 0; i < 3U; i++) Put32(p + 10 + 4U * i, hello->uid[i]);
	return HELLO_SIZE;
}

bool UsbProto_ParseHello(const UsbProto_Packet *packet, UsbProto_Hello *hello) {
	if (packet->length < HELLO_SIZE) return false;
	const uint8_t *p = packet->payload;
	hello->magic = Get32(p);
	hello->version_major = p[4];
	hello->version_minor = p[5];
	hello->firmware_version = Get32(p + 6);
	for (uint8_t i = 0; i < 3U; i++) hello->uid[i] = Get32(p + 10 + 4U * i);
	return true;
}

uint16_t UsbProto_PutStatus(uint8_t *p, const UsbProto_Status *status) {
	LogFmt_PutDateTime(p, &status->rtc);
	p += LOGFMT_DATETIME_SIZE;
	p[0] = status->rtc_valid;
	Put64(p + 1, status->time_us);
	p[9] = status->car_supply;
	p[10] = status->card_state;
	p[11] = status->log_state;
	Put_Name_Field(p + 12, status->file_name);
	p += 12U + NAME_FIELD;
	Put32(p, status->file_blocks);
	Put64(p + 4, status->card_free_bytes);
	Put64(p + 12, status->card_total_bytes);
	Put32(p + 20, status->can_esr);
	p[24] = status->car_session_blocked;
	Put_Name_Field(p + 25, status->panel_name);
	Put32(p + 25U + NAME_FIELD, status->mileage_m);
	p[29U + NAME_FIELD] = status->mileage_state;
	return STATUS_SIZE;
}

bool UsbProto_ParseStatus(const UsbProto_Packet *packet, UsbProto_Status *status) {
	if (packet->length < STATUS_SIZE) return false;
	const uint8_t *p = packet->payload;
	LogFmt_GetDateTime(p, &status->rtc);
	p += LOGFMT_DATETIME_SIZE;
	status->rtc_valid = p[0] != 0U;
	status->time_us = Get64(p + 1);
	status->car_supply = p[9] != 0U;
	status->card_state = p[10];
	status->log_state = p[11];
	Get_Name_Field(p + 12, status->file_name);
	p += 12U + NAME_FIELD;
	status->file_blocks = Get32(p);
	status->card_free_bytes = Get64(p + 4);
	status->card_total_bytes = Get64(p + 12);
	status->can_esr = Get32(p + 20);
	status->car_session_blocked = p[24] != 0U;
	Get_Name_Field(p + 25, status->panel_name);
	status->mileage_m = Get32(p + 25U + NAME_FIELD);
	status->mileage_state = p[29U + NAME_FIELD];
	return true;
}

uint16_t UsbProto_PutDateTime(uint8_t *p, const LogFmt_DateTime *dt) {
	LogFmt_PutDateTime(p, dt);
	return LOGFMT_DATETIME_SIZE;
}

bool UsbProto_ParseDateTime(const UsbProto_Packet *packet, LogFmt_DateTime *dt) {
	if (packet->length < LOGFMT_DATETIME_SIZE) return false;
	LogFmt_GetDateTime(packet->payload, dt);
	return true;
}

uint16_t UsbProto_PutListRequest(uint8_t *p, uint16_t start_index) {
	Put16(p, start_index);
	return 2;
}

bool UsbProto_ParseListRequest(const UsbProto_Packet *packet, uint16_t *start_index) {
	if (packet->length < 2U) return false;
	*start_index = Get16(packet->payload);
	return true;
}

uint16_t UsbProto_PutList(uint8_t *p, const UsbProto_FileEntry *entries, uint8_t count) {
	if (count > USBPROTO_LIST_MAX_ENTRIES) count = USBPROTO_LIST_MAX_ENTRIES;
	p[0] = count;
	uint8_t *e = p + 1;
	for (uint8_t i = 0; i < count; i++, e += USBPROTO_LIST_ENTRY_SIZE) {
		Put_Name_Field(e, entries[i].name);
		Put32(e + NAME_FIELD, entries[i].size);
		Put16(e + NAME_FIELD + 4U, entries[i].fat_date);
		Put16(e + NAME_FIELD + 6U, entries[i].fat_time);
		e[NAME_FIELD + 8U] = (uint8_t)((entries[i].being_written ? ENTRY_FLAG_BEING_WRITTEN : 0U)
			| (entries[i].session_known ? ENTRY_FLAG_SESSION_KNOWN : 0U));
		Put32(e + NAME_FIELD + 9U, entries[i].session_id);
		Put16(e + NAME_FIELD + 13U, entries[i].chunk_index);
	}
	return (uint16_t)(1U + count * USBPROTO_LIST_ENTRY_SIZE);
}

bool UsbProto_ParseList(const UsbProto_Packet *packet, UsbProto_FileEntry *entries, uint8_t *count) {
	if (packet->length < 1U) return false;
	uint8_t n = packet->payload[0];
	if (n > USBPROTO_LIST_MAX_ENTRIES || packet->length < 1U + n * USBPROTO_LIST_ENTRY_SIZE) return false;
	const uint8_t *e = packet->payload + 1;
	for (uint8_t i = 0; i < n; i++, e += USBPROTO_LIST_ENTRY_SIZE) {
		Get_Name_Field(e, entries[i].name);
		entries[i].size = Get32(e + NAME_FIELD);
		entries[i].fat_date = Get16(e + NAME_FIELD + 4U);
		entries[i].fat_time = Get16(e + NAME_FIELD + 6U);
		entries[i].being_written = (e[NAME_FIELD + 8U] & ENTRY_FLAG_BEING_WRITTEN) != 0U;
		entries[i].session_known = (e[NAME_FIELD + 8U] & ENTRY_FLAG_SESSION_KNOWN) != 0U;
		entries[i].session_id = Get32(e + NAME_FIELD + 9U);
		entries[i].chunk_index = Get16(e + NAME_FIELD + 13U);
	}
	*count = n;
	return true;
}

uint16_t UsbProto_PutReadRequest(uint8_t *p, const UsbProto_ReadRequest *request) {
	size_t len = strlen(request->name);
	if (len > USBPROTO_NAME_MAX) len = USBPROTO_NAME_MAX;
	p[0] = (uint8_t)len;
	memcpy(p + 1, request->name, len);
	Put32(p + 1 + len, request->first_block);
	Put32(p + 5 + len, request->block_count);
	return (uint16_t)(9U + len);
}

bool UsbProto_ParseReadRequest(const UsbProto_Packet *packet, UsbProto_ReadRequest *request) {
	if (packet->length < 1U) return false;
	const uint8_t *p = packet->payload;
	uint8_t len = p[0];
	if (len == 0U || len > USBPROTO_NAME_MAX || packet->length < 9U + len) return false;
	if (memchr(p + 1, '\0', len) != NULL) return false;
	memcpy(request->name, p + 1, len);
	request->name[len] = '\0';
	request->first_block = Get32(p + 1 + len);
	request->block_count = Get32(p + 5 + len);
	return true;
}

uint16_t UsbProto_PutReadData(uint8_t *p, uint32_t first_block, uint8_t block_count) {
	Put32(p, first_block);
	return (uint16_t)(USBPROTO_READ_DATA_OFFSET + block_count * USBPROTO_READ_BLOCK_SIZE);
}

// Data packets always hold at least one block, so they cannot be mistaken for the 5-byte end packet.
bool UsbProto_IsReadData(const UsbProto_Packet *packet) {
	return packet->type == (USBPROTO_READ_FILE | USBPROTO_REPLY)
		&& packet->length >= USBPROTO_READ_DATA_OFFSET + USBPROTO_READ_BLOCK_SIZE;
}

bool UsbProto_ParseReadData(const UsbProto_Packet *packet, uint32_t *first_block, uint8_t *block_count, const uint8_t **data) {
	if (!UsbProto_IsReadData(packet)) return false;
	uint16_t data_len = (uint16_t)(packet->length - USBPROTO_READ_DATA_OFFSET);
	if (data_len % USBPROTO_READ_BLOCK_SIZE != 0U || data_len / USBPROTO_READ_BLOCK_SIZE > USBPROTO_READ_BLOCKS_PER_PACKET) return false;
	*first_block = Get32(packet->payload);
	*block_count = (uint8_t)(data_len / USBPROTO_READ_BLOCK_SIZE);
	*data = packet->payload + USBPROTO_READ_DATA_OFFSET;
	return true;
}

uint16_t UsbProto_PutReadEnd(uint8_t *p, const UsbProto_ReadEnd *end) {
	p[0] = end->result;
	Put32(p + 1, end->blocks_sent);
	return USBPROTO_READ_END_SIZE;
}

bool UsbProto_ParseReadEnd(const UsbProto_Packet *packet, UsbProto_ReadEnd *end) {
	if (packet->type != (USBPROTO_READ_FILE | USBPROTO_REPLY) || UsbProto_IsReadData(packet) || packet->length < USBPROTO_READ_END_SIZE) return false;
	end->result = packet->payload[0];
	end->blocks_sent = Get32(packet->payload + 1);
	return true;
}

uint16_t UsbProto_PutDbcInfo(uint8_t *p, const UsbProto_DbcInfo *info) {
	Put_Name_Field(p, info->name);
	Put32(p + NAME_FIELD, info->size);
	return DBC_INFO_SIZE;
}

bool UsbProto_ParseDbcInfo(const UsbProto_Packet *packet, UsbProto_DbcInfo *info) {
	if (packet->length < DBC_INFO_SIZE) return false;
	Get_Name_Field(packet->payload, info->name);
	info->size = Get32(packet->payload + NAME_FIELD);
	return true;
}

uint16_t UsbProto_PutDbcReadRequest(uint8_t *p, uint32_t block_index) {
	Put32(p, block_index);
	return 4;
}

bool UsbProto_ParseDbcReadRequest(const UsbProto_Packet *packet, uint32_t *block_index) {
	if (packet->length < 4U) return false;
	*block_index = Get32(packet->payload);
	return true;
}

uint16_t UsbProto_PutDbcBlock(uint8_t *p, const UsbProto_DbcBlock *block) {
	Put32(p, block->index);
	memcpy(p + 4, block->data, block->length);
	return (uint16_t)(4U + block->length);
}

bool UsbProto_ParseDbcBlock(const UsbProto_Packet *packet, UsbProto_DbcBlock *block) {
	if (packet->length < 4U) return false;
	block->index = Get32(packet->payload);
	block->length = (uint16_t)(packet->length - 4U);
	block->data = packet->payload + 4;
	return true;
}

uint16_t UsbProto_PutName(uint8_t *p, const char *name) {
	Put_Name_Field(p, name);
	return NAME_FIELD;
}

bool UsbProto_ParseName(const UsbProto_Packet *packet, char name[USBPROTO_NAME_MAX + 1U]) {
	if (packet->length < NAME_FIELD) return false;
	Get_Name_Field(packet->payload, name);
	return true;
}

uint16_t UsbProto_PutMileage(uint8_t *p, uint32_t metres) {
	Put32(p, metres);
	return 4;
}

bool UsbProto_ParseMileage(const UsbProto_Packet *packet, uint32_t *metres) {
	if (packet->length < 4U) return false;
	*metres = Get32(packet->payload);
	return true;
}

uint16_t UsbProto_PutByte(uint8_t *p, uint8_t value) {
	p[0] = value;
	return 1;
}

bool UsbProto_ParseByte(const UsbProto_Packet *packet, uint8_t *value) {
	if (packet->length < 1U) return false;
	*value = packet->payload[0];
	return true;
}

uint16_t UsbProto_PutError(uint8_t *p, uint8_t code, uint8_t request_type) {
	p[0] = code;
	p[1] = request_type;
	return USBPROTO_ERROR_SIZE;
}

bool UsbProto_ParseError(const UsbProto_Packet *packet, uint8_t *code, uint8_t *request_type) {
	if (packet->type != USBPROTO_ERROR || packet->length < USBPROTO_ERROR_SIZE) return false;
	*code = packet->payload[0];
	*request_type = packet->payload[1];
	return true;
}

uint16_t UsbProto_PutLive(uint8_t *p, const UsbProto_Live *live) {
	Put64(p, live->time_us);
	PutFloat(p + 8, live->voltage);
	PutFloat(p + 12, live->current);
	PutFloat(p + 16, live->power);
	PutFloat(p + 20, live->energy);
	return USBPROTO_LIVE_SIZE;
}

bool UsbProto_ParseLive(const UsbProto_Packet *packet, UsbProto_Live *live) {
	if (packet->length < USBPROTO_LIVE_SIZE) return false;
	const uint8_t *p = packet->payload;
	live->time_us = Get64(p);
	live->voltage = GetFloat(p + 8);
	live->current = GetFloat(p + 12);
	live->power = GetFloat(p + 16);
	live->energy = GetFloat(p + 20);
	return true;
}

uint16_t UsbProto_PutCanBatch(uint8_t *p, const uint8_t *block) {
	uint16_t length = (uint16_t)(LOGFMT_HEADER_SIZE + Get16(block + BLOCK_USED_OFFSET));
	memcpy(p, block, length);
	return length;
}

bool UsbProto_ParseCanBatch(const UsbProto_Packet *packet, uint8_t block[LOGFMT_BLOCK_SIZE]) {
	if (packet->length < LOGFMT_HEADER_SIZE) return false;
	uint16_t used = Get16(packet->payload + BLOCK_USED_OFFSET);
	if (used > LOGFMT_PAYLOAD_SIZE || packet->length < LOGFMT_HEADER_SIZE + used) return false;
	memset(block, 0, LOGFMT_BLOCK_SIZE);
	memcpy(block, packet->payload, LOGFMT_HEADER_SIZE + used);
	return true;
}
