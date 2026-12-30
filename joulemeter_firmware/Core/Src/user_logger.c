/*
 * user_logger.c
 *
 *  Records are encoded into a pool of 512-byte blocks. A block is closed when it is
 *  full, or at the latest after one second, and closed blocks are written to the
 *  current file as raw sectors. FatFs is only used to create, trim and delete files,
 *  so a power cut while logging cannot damage the filesystem (AGENTS.md section 2).
 *
 *  The card is mounted whenever it is present, so USB can read it. A session (and so a
 *  log file) runs only while the car supply is present, or when it was started over USB
 *  (AGENTS.md section 3, "Logging and the power source").
 */

#include <string.h>
#include "user_logger.h"
#include "user_mileage.h"
#include "user_panelfile.h"
#include "user_logfmt.h"
#include "user_sd.h"
#include "user_can.h"
#include "user_rtc.h"
#include "user_time.h"
#include "user_main.h"
#include "user_usb.h"
#include "fatfs.h"

#define POOL_BLOCKS			32U
#define FLUSH_INTERVAL_US	1000000U
#define CHUNK_BYTES			(64UL * 1024UL * 1024UL)
#define CHUNK_BLOCKS		(CHUNK_BYTES / LOGFMT_BLOCK_SIZE)
#define CARD_SETTLE_MS		250U
#define RETRY_INTERVAL_MS	2000U
#define ERROR_CHECK_US		50000U
#define FREE_CHUNKS_WANTED	2U
#define MAX_EXPAND_DELETES	8U
#define MAX_UNREADABLE		8U

// The car's system voltage is 45-51 V.
#define SUPPLY_ON_V			30.0F
#define SUPPLY_OFF_V		20.0F
#define SUPPLY_DELAY_US		200000U
// Until then, records from power-up are kept in case the car supply is confirmed.
#define BOOT_DECISION_US	500000U

#define NAME_PREFIX			"log_"
#define NOTIME_PREFIX		"log_notime_"
#define NOTIME_DIGITS		6U
#define NAME_EXTENSION		".jmlog"
#define MAX_NAME_SUFFIX		99U
#define NAME_LEN			32U

_Static_assert((POOL_BLOCKS & (POOL_BLOCKS - 1U)) == 0U, "The pool indexes wrap around, so its size must be a power of two");

typedef enum {
	STATE_NO_CARD,
	STATE_WAIT,			// Then STATE_MOUNT
	STATE_MOUNT,
	STATE_IDLE,			// Mounted, no file open
	STATE_OPEN,			// Create the next chunk file
	STATE_LOGGING,
	STATE_CLOSING,		// The session ended: write the rest, then trim the file
} State;

typedef enum {
	SESSION_PENDING,	// After power-up, until the car supply is known
	SESSION_NONE,
	SESSION_CAR,
	SESSION_MANUAL,
} Session;

typedef enum {
	WRITE_OK,
	WRITE_FILE_FULL,
	WRITE_FAILED,
} Write_Result;

typedef bool (*Add_Fn)(uint8_t *block, uint64_t timestamp_us, const void *arg);

static uint8_t pool[POOL_BLOCKS][LOGFMT_BLOCK_SIZE];
// Blocks from pool_tail up to pool_head are closed and wait to be written. pool_head is the open block.
static uint32_t pool_head;
static uint32_t pool_tail;
static bool open_block_started;

static uint8_t session_block[LOGFMT_BLOCK_SIZE];
static uint32_t session_id;
static uint16_t next_chunk_index;

static State state;
static Session session;
static bool car_supply;
static bool car_session_blocked;	// After LOG_STOP, until the car supply goes away
static bool manual_start_requested;
static bool supply_was_high;
static uint64_t supply_stable_since_us;	// 0: between the thresholds
static uint64_t init_us;

static bool mounted;
static uint64_t free_bytes;
static uint64_t total_bytes;
static char current_name[NAME_LEN];
static uint32_t wait_start_ms;
static uint32_t wait_ms;
static uint32_t file_start_sector;
static uint32_t file_next_block;
static bool write_in_flight;

static bool trim_pending;
static uint32_t logged_error_state;
static uint64_t last_error_check_us;

static uint32_t dropped_unreported;
static uint32_t ring_dropped_seen;
static uint64_t last_flush_us;

static uint32_t Hardware_Crc(const uint8_t *data, uint32_t len) {
	return HAL_CRC_Calculate(&hcrc, (uint32_t *)(uintptr_t)data, len);
}

static uint32_t New_Session_Id() {
	uint32_t id;
	bool ok = HAL_RNG_Init(&hrng) == HAL_OK && HAL_RNG_GenerateRandomNumber(&hrng, &id) == HAL_OK;
	HAL_RNG_DeInit(&hrng);		// Needed once per session, so its clock is stopped
	if (!ok) id = HAL_GetUIDw0() ^ HAL_GetUIDw1() ^ HAL_GetUIDw2() ^ (uint32_t)User_Time_Us();
	return id;
}

static uint8_t *Open_Block(uint64_t timestamp_us) {
	uint8_t *block = pool[pool_head % POOL_BLOCKS];
	if (!open_block_started) {
		LogFmt_BlockInit(block, session_id, timestamp_us);
		open_block_started = true;
	}
	return block;
}

static bool Close_Block() {
	if (!open_block_started) return true;
	if (pool_head - pool_tail >= POOL_BLOCKS - 1U) return false;	// The next open block needs a free slot
	pool_head++;
	open_block_started = false;
	return true;
}

static bool Append(Add_Fn add, uint64_t timestamp_us, const void *arg) {
	if (add(Open_Block(timestamp_us), timestamp_us, arg)) return true;
	return Close_Block() && add(Open_Block(timestamp_us), timestamp_us, arg);
}

static bool Add_Dropped(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	return LogFmt_AddDropped(block, timestamp_us, *(const uint32_t *)arg);
}

static bool Add_Can_Frame(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	const User_CAN_Frame *frame = arg;
	return LogFmt_AddCanFrame(block, timestamp_us, frame->id, frame->dlc, frame->data);
}

static bool Add_Can_Error(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	return LogFmt_AddCanError(block, timestamp_us, arg);
}

static bool Add_Time_Set(uint8_t *block, uint64_t timestamp_us, const void *arg) {
	return LogFmt_AddTimeSet(block, timestamp_us, arg);
}

static bool Session_Active() {
	return session != SESSION_NONE;
}

// A lost record is counted, and the count is logged before the next record that fits.
static void Log_Record(Add_Fn add, uint64_t timestamp_us, const void *arg) {
	if (!Session_Active()) return;
	if (dropped_unreported > 0U) {
		if (!Append(Add_Dropped, timestamp_us, &dropped_unreported)) {
			dropped_unreported++;
			return;
		}
		dropped_unreported = 0;
	}
	if (!Append(add, timestamp_us, arg)) dropped_unreported++;
}

// Also the SD wait hook, so the small CAN ring buffer keeps draining while FatFs blocks.
static void Drain_Can_Rx() {
	uint32_t ring_dropped = User_CAN_GetStats().dropped_buffer_full;
	uint32_t new_drops = ring_dropped - ring_dropped_seen;
	ring_dropped_seen = ring_dropped;
	if (new_drops > 0U) {
		if (Session_Active()) dropped_unreported += new_drops;
		User_USB_StreamDropped(new_drops);
	}

	User_CAN_Frame frame;
	while (User_CAN_Pop(&frame)) {
		User_USB_StreamCanFrame(&frame);
		User_Mileage_OnCanFrame(&frame);
		Log_Record(Add_Can_Frame, frame.timestamp_us, &frame);
	}
}

// Logged when error events were latched, and when the warning / passive / bus-off state changes (also back to normal).
static void Log_Can_Errors(uint64_t now) {
	if (now - last_error_check_us < ERROR_CHECK_US) return;
	last_error_check_us = now;

	LogFmt_CanError error;
	error.new_errors = User_CAN_TakeErrorStatus(&error.esr);
	uint32_t error_state = error.esr & (CAN_ESR_EWGF | CAN_ESR_EPVF | CAN_ESR_BOFF);
	if (!error.new_errors && error_state == logged_error_state) return;

	logged_error_state = error_state;
	Log_Record(Add_Can_Error, now, &error);
	User_USB_StreamCanError(now, &error);
}

static void Flush_Open_Block(uint64_t now) {
	if (dropped_unreported > 0U && Append(Add_Dropped, now, &dropped_unreported)) dropped_unreported = 0;
	Close_Block();
}

static char *Put_Text(char *p, const char *text) {
	while (*text != '\0') *p++ = *text++;
	*p = '\0';
	return p;
}

static char *Put_Decimal(char *p, uint32_t value, uint8_t digits) {
	for (uint8_t i = digits; i > 0U; i--) {
		p[i - 1U] = (char)('0' + value % 10U);
		value /= 10U;
	}
	p[digits] = '\0';
	return p + digits;
}

static uint32_t Highest_Notime_Number() {
	DIR dir;
	FILINFO info;
	uint32_t highest = 0;
	if (f_opendir(&dir, "") != FR_OK) return 0;

	while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != '\0') {
		if (strncmp(info.fname, NOTIME_PREFIX, strlen(NOTIME_PREFIX)) != 0) continue;

		const char *p = info.fname + strlen(NOTIME_PREFIX);
		uint32_t number = 0;
		uint8_t digits = 0;
		for (; *p >= '0' && *p <= '9' && digits <= NOTIME_DIGITS; p++, digits++) number = number * 10U + (uint32_t)(*p - '0');
		if (digits == NOTIME_DIGITS && strcmp(p, NAME_EXTENSION) == 0 && number > highest) highest = number;
	}
	f_closedir(&dir);
	return highest;
}

bool User_Logger_IsLogName(const char *name) {
	size_t len = strlen(name);
	return len < NAME_LEN && strncmp(name, NAME_PREFIX, strlen(NAME_PREFIX)) == 0
		&& len > strlen(NAME_EXTENSION) && strcmp(name + len - strlen(NAME_EXTENSION), NAME_EXTENSION) == 0;
}

// The names sort by time, and log_notime_* sorts after all dated names.
static bool Find_Oldest_Log(char *oldest) {
	DIR dir;
	FILINFO info;
	bool found = false;
	if (f_opendir(&dir, "") != FR_OK) return false;

	while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != '\0') {
		if ((info.fattrib & AM_DIR) || !User_Logger_IsLogName(info.fname)) continue;
		if (!found || strcmp(info.fname, oldest) < 0) {
			strcpy(oldest, info.fname);
			found = true;
		}
	}
	f_closedir(&dir);
	return found;
}

static bool Delete_Oldest_Log() {
	char name[NAME_LEN];
	if (!Find_Oldest_Log(name)) return false;
	User_USB_OnFileDelete(name);
	return f_unlink(name) == FR_OK;
}

// Slow only the first time after a mount with an invalid FSINFO sector; then FatFs keeps the count.
static bool Update_Free_Space() {
	DWORD free_clusters;
	FATFS *fs;
	if (f_getfree("", &free_clusters, &fs) != FR_OK) return false;
	uint64_t cluster_bytes = (uint64_t)fs->csize * USER_SD_SECTOR_SIZE;
	free_bytes = free_clusters * cluster_bytes;
	total_bytes = (fs->n_fatent - 2U) * cluster_bytes;
	return true;
}

static bool Has_Room() {
	if (!Update_Free_Space()) return true;	// Unknown: f_expand decides
	return free_bytes >= (uint64_t)FREE_CHUNKS_WANTED * CHUNK_BYTES;
}

static void Make_Room() {
	while (!Has_Room() && Delete_Oldest_Log()) {}
}

typedef enum {
	BLOCK_VALID,
	BLOCK_INVALID,
	BLOCK_UNKNOWN,
} Block_Check;

// An unreadable block can be the last one before a power cut, or a damaged one between valid
// blocks. The blocks after it tell which.
static Block_Check Check_Block(uint32_t start_sector, uint32_t index, uint32_t total, uint32_t sid) {
	for (uint32_t i = index; i < total; i++) {
		if (i - index >= MAX_UNREADABLE) return BLOCK_UNKNOWN;
		if (User_SD_Read(session_block, start_sector + i, 1)) {
			return LogFmt_BlockIsValid(session_block, sid, i, Hardware_Crc) ? BLOCK_VALID : BLOCK_INVALID;
		}
		if (!User_SD_IsReady()) return BLOCK_UNKNOWN;
	}
	return BLOCK_INVALID;
}

// Raw sector reads, because the log files are contiguous (f_expand), and because after a power cut
// during an earlier trim the directory size can be larger than the cluster chain, which FatFs reads reject.
// The valid blocks are always a prefix of the file, so the end is found by binary search.
// If it cannot be found, total is returned, which leaves the file alone.
static uint32_t Valid_Block_Count(uint32_t start_sector, uint32_t total) {
	if (!User_SD_Read(session_block, start_sector, 1)) return total;
	uint32_t sid = LogFmt_BlockSessionId(session_block);
	if (!LogFmt_BlockIsValid(session_block, sid, 0, Hardware_Crc)) return 0;
	if (Check_Block(start_sector, total - 1U, total, sid) == BLOCK_VALID) return total;

	uint32_t lo = 1, hi = total - 1U;	// The first invalid block is in [lo, hi]
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2U;
		Block_Check result = Check_Block(start_sector, mid, total, sid);
		if (result == BLOCK_UNKNOWN) return total;
		if (result == BLOCK_VALID) lo = mid + 1U;
		else hi = mid;
	}
	return lo;
}

static void Trim_Log(const char *name) {
	if (f_open(&USERFile, name, FA_READ | FA_WRITE) != FR_OK) return;

	uint32_t start_sector = USERFatFS.database + (USERFile.obj.sclust - 2U) * USERFatFS.csize;
	uint32_t valid = Valid_Block_Count(start_sector, CHUNK_BLOCKS);
	if (valid > 0U && valid < CHUNK_BLOCKS && f_lseek(&USERFile, (FSIZE_t)valid * LOGFMT_BLOCK_SIZE) == FR_OK) {
		f_truncate(&USERFile);
	}
	f_close(&USERFile);
	if (valid == 0U) f_unlink(name);	// Not even the session block was written
}

// Only untrimmed files are checked: those still at the full chunk size.
static void Trim_Logs() {
	DIR dir;
	FILINFO info;
	if (f_opendir(&dir, "") != FR_OK) return;

	while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != '\0') {
		if (!(info.fattrib & AM_DIR) && User_Logger_IsLogName(info.fname) && info.fsize == CHUNK_BYTES) Trim_Log(info.fname);
	}
	f_closedir(&dir);
}

static bool Make_File_Name(char *name, bool rtc_valid, const User_RTC_DateTime *dt) {
	if (!rtc_valid) {
		char *p = Put_Text(name, NOTIME_PREFIX);
		p = Put_Decimal(p, Highest_Notime_Number() + 1U, NOTIME_DIGITS);
		Put_Text(p, NAME_EXTENSION);
		return true;
	}

	char *p = Put_Text(name, NAME_PREFIX);
	p = Put_Decimal(p, dt->year, 4);
	p = Put_Decimal(p, dt->month, 2);
	p = Put_Decimal(p, dt->day, 2);
	p = Put_Text(p, "_");
	p = Put_Decimal(p, dt->hour, 2);
	p = Put_Decimal(p, dt->minute, 2);
	char *suffix = Put_Decimal(p, dt->second, 2);

	// Two power-ups in the same second get log_..._2.jmlog, log_..._3.jmlog and so on.
	for (uint32_t n = 1; n <= MAX_NAME_SUFFIX; n++) {
		p = suffix;
		if (n > 1U) {
			p = Put_Text(p, "_");
			p = Put_Decimal(p, n, n < 10U ? 1U : 2U);
		}
		Put_Text(p, NAME_EXTENSION);

		FILINFO info;
		FRESULT res = f_stat(name, &info);
		if (res == FR_NO_FILE) return true;
		if (res != FR_OK) return false;
	}
	return false;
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

// Blocking. The card must be initialised here, also after an error or a swap: ST's disk_initialize()
// calls the driver only the first time.
static bool Mount() {
	mounted = false;
	if (!User_SD_Init()) return false;
	if (f_mount(&USERFatFS, USERPath, 1) != FR_OK) return false;

	// Trimming needs a moment when no log file is being written.
	if (trim_pending) {
		Trim_Logs();
		trim_pending = false;
	}
	Update_Free_Space();
	mounted = true;
	return true;
}

// Blocking: creates the next chunk file and writes its session block.
static bool Open_File() {
	Make_Room();

	bool rtc_valid = User_RTC_IsValid();
	User_RTC_DateTime dt = { 0 };
	if (rtc_valid) User_RTC_Get(&dt);
	uint64_t rtc_read_us = User_Time_Us();

	char name[NAME_LEN];
	if (!Make_File_Name(name, rtc_valid, &dt)) return false;

	if (f_open(&USERFile, name, FA_CREATE_NEW | FA_WRITE) != FR_OK) return false;
	// Free space can be enough in total but too fragmented for one contiguous chunk.
	FRESULT res = f_expand(&USERFile, CHUNK_BYTES, 1);
	for (uint8_t i = 0; res == FR_DENIED && i < MAX_EXPAND_DELETES && Delete_Oldest_Log(); i++) {
		res = f_expand(&USERFile, CHUNK_BYTES, 1);
	}
	if (res != FR_OK) {
		f_close(&USERFile);
		f_unlink(name);
		return false;
	}
	DWORD first_cluster = USERFile.obj.sclust;
	if (f_close(&USERFile) != FR_OK) return false;	// Writes the directory entry with the full size
	file_start_sector = USERFatFS.database + (first_cluster - 2U) * USERFatFS.csize;

	LogFmt_Session header = {
		.firmware_version = USER_FIRMWARE_VERSION,
		.chunk_index = next_chunk_index,
		.rtc_valid = rtc_valid,
		.uid = { HAL_GetUIDw0(), HAL_GetUIDw1(), HAL_GetUIDw2() },
	};
	To_LogFmt_DateTime(&dt, &header.rtc);
	LogFmt_BlockInit(session_block, session_id, rtc_read_us);
	LogFmt_AddSession(session_block, rtc_read_us, &header);
	LogFmt_BlockSeal(session_block, 0, Hardware_Crc);
	if (!User_SD_Write(session_block, file_start_sector, 1)) return false;

	file_next_block = 1;
	next_chunk_index++;
	strcpy(current_name, name);
	Update_Free_Space();
	return true;
}

// The session is over, so the file is cut to what was written. A power cut before this
// leaves it at the full size, and the next trim pass cuts it.
static void Close_File() {
	if (f_open(&USERFile, current_name, FA_WRITE) == FR_OK) {
		if (f_lseek(&USERFile, (FSIZE_t)file_next_block * LOGFMT_BLOCK_SIZE) == FR_OK) f_truncate(&USERFile);
		f_close(&USERFile);
	}
	current_name[0] = '\0';
	Update_Free_Space();
}

static void Start_Wait(uint32_t ms) {
	state = STATE_WAIT;
	wait_start_ms = HAL_GetTick();
	wait_ms = ms;
}

// What was written so far stays readable, and the next trim pass cuts the file.
// Unwritten blocks go to the next file. The card is mounted again first.
static void Abandon_File() {
	write_in_flight = false;
	mounted = false;
	trim_pending = true;
	current_name[0] = '\0';
	Start_Wait(RETRY_INTERVAL_MS);
}

static void Discard_Pool() {
	pool_tail = pool_head;
	open_block_started = false;
	dropped_unreported = 0;
}

static Write_Result Write_Closed_Blocks() {
	if (!User_SD_IsReady()) return WRITE_FAILED;	// Also after another user of the card had an error
	if (write_in_flight) {
		User_SD_State result = User_SD_WritePoll();
		if (result == USER_SD_BUSY) return WRITE_OK;

		write_in_flight = false;
		if (result == USER_SD_ERROR) return WRITE_FAILED;
		pool_tail++;
		file_next_block++;
	}

	if (file_next_block >= CHUNK_BLOCKS) return WRITE_FILE_FULL;
	if (pool_tail == pool_head || User_PanelFile_IsWriting()) return WRITE_OK;

	uint8_t *block = pool[pool_tail % POOL_BLOCKS];
	LogFmt_BlockSeal(block, file_next_block, Hardware_Crc);
	if (!User_SD_WriteStart(block, file_start_sector + file_next_block)) return WRITE_FAILED;
	write_in_flight = true;
	return WRITE_OK;
}

static void Start_Session(Session mode, uint64_t now) {
	if (session == SESSION_NONE) {
		Discard_Pool();
		session_id = New_Session_Id();
		next_chunk_index = 0;
		logged_error_state = 0;		// So a CAN error state that is already present is logged
		last_flush_us = now;
	}
	session = mode;		// A pending session keeps its records from power-up
}

static void End_Session(uint64_t now) {
	if (session == SESSION_NONE) return;
	Flush_Open_Block(now);
	session = SESSION_NONE;
	if (state == STATE_LOGGING) state = STATE_CLOSING;
	else if (state != STATE_CLOSING) Discard_Pool();
}

// A failed sensor read gives 0 V, so the supply must also stay low for a while to count as gone.
static void Update_Car_Supply(float volts, uint64_t now) {
	bool high = volts > SUPPLY_ON_V;
	bool low = volts < SUPPLY_OFF_V;
	if (!high && !low) {
		supply_stable_since_us = 0;
		return;
	}
	if (supply_stable_since_us == 0U || high != supply_was_high) {
		supply_stable_since_us = now;
		supply_was_high = high;
	}
	if (now - supply_stable_since_us < SUPPLY_DELAY_US) return;

	car_supply = high;
	if (low) car_session_blocked = false;
}

static void Update_Session(uint64_t now) {
	switch (session) {
	case SESSION_PENDING:
		if (manual_start_requested) session = SESSION_MANUAL;
		else if (car_supply) session = SESSION_CAR;
		else if (now - init_us >= BOOT_DECISION_US) {
			session = SESSION_NONE;
			Discard_Pool();
		}
		break;
	case SESSION_NONE:
		// A new session waits until the last one's file is closed.
		if (state == STATE_CLOSING) break;
		if (manual_start_requested) Start_Session(SESSION_MANUAL, now);
		else if (car_supply && !car_session_blocked) Start_Session(SESSION_CAR, now);
		break;
	case SESSION_CAR:
		if (!car_supply) End_Session(now);
		break;
	case SESSION_MANUAL:
		break;
	}
	if (session != SESSION_NONE) manual_start_requested = false;	// Also when already logging
}

static void Logging_Step() {
	Write_Result result = Write_Closed_Blocks();
	if (result == WRITE_FAILED) {
		Abandon_File();
	} else if (result == WRITE_FILE_FULL) {
		current_name[0] = '\0';	// Complete at its full size, so it needs no trim
		state = STATE_OPEN;
	}
}

static void Closing_Step() {
	Write_Result result = Write_Closed_Blocks();
	if (result == WRITE_FAILED) {
		Discard_Pool();
		Abandon_File();
		return;
	}
	// Blocks that no longer fit after a full chunk are dropped: the session is over.
	if (result == WRITE_FILE_FULL || (!write_in_flight && pool_tail == pool_head)) {
		Discard_Pool();
		Close_File();
		state = STATE_IDLE;
	}
}

void User_Logger_Init() {
	session_id = New_Session_Id();
	session = SESSION_PENDING;
	ring_dropped_seen = User_CAN_GetStats().dropped_buffer_full;
	init_us = User_Time_Us();
	last_flush_us = init_us;
	state = STATE_NO_CARD;
	trim_pending = true;
	User_SD_SetWaitHook(Drain_Can_Rx);
}

void User_Logger_Poll() {
	Drain_Can_Rx();

	uint64_t now = User_Time_Us();
	if (now - last_flush_us >= FLUSH_INTERVAL_US) {
		last_flush_us = now;
		Flush_Open_Block(now);
	}

	Log_Can_Errors(now);
	Update_Session(now);

	if (!User_SD_IsPresent()) {
		if (state == STATE_CLOSING) Discard_Pool();
		write_in_flight = false;
		mounted = false;
		trim_pending = true;
		current_name[0] = '\0';
		state = STATE_NO_CARD;
		return;
	}

	switch (state) {
	case STATE_NO_CARD:
		Start_Wait(CARD_SETTLE_MS);
		break;
	case STATE_WAIT:
		if (HAL_GetTick() - wait_start_ms >= wait_ms) state = STATE_MOUNT;
		break;
	case STATE_MOUNT:
		if (Mount()) state = STATE_IDLE;
		else Start_Wait(RETRY_INTERVAL_MS);
		break;
	case STATE_IDLE:
		if (!User_SD_IsReady()) {		// A USB read failed, for example
			mounted = false;
			Start_Wait(RETRY_INTERVAL_MS);
		} else if (session == SESSION_CAR || session == SESSION_MANUAL) {
			state = STATE_OPEN;
		}
		break;
	case STATE_OPEN:
		if (!Session_Active()) state = STATE_IDLE;
		else if (session != SESSION_PENDING) {
			if (Open_File()) state = STATE_LOGGING;
			else Abandon_File();
		}
		break;
	case STATE_LOGGING:
		Logging_Step();
		break;
	case STATE_CLOSING:
		Closing_Step();
		break;
	}
}

void User_Logger_SetSupplyVoltage(float volts) {
	Update_Car_Supply(volts, User_Time_Us());
}

void User_Logger_Start() {
	manual_start_requested = true;
}

void User_Logger_Stop() {
	manual_start_requested = false;
	car_session_blocked = true;		// Cleared when the car supply goes away
	End_Session(User_Time_Us());
}

void User_Logger_Sync() {
	Flush_Open_Block(User_Time_Us());
}

void User_Logger_GetStatus(User_Logger_Status *status) {
	status->car_supply = car_supply;
	status->card_present = User_SD_IsPresent();
	status->card_mounted = mounted;
	status->session = session == SESSION_CAR ? USER_LOGGER_CAR : session == SESSION_MANUAL ? USER_LOGGER_MANUAL : USER_LOGGER_IDLE;
	status->file_name = current_name;
	status->file_blocks = current_name[0] != '\0' ? file_next_block : 0U;
	status->free_bytes = free_bytes;
	status->total_bytes = total_bytes;
	status->car_session_blocked = car_session_blocked && car_supply;
}

bool User_Logger_ReadSession(uint32_t start_sector, uint32_t *id, uint16_t *chunk_index) {
	if (!User_SD_Read(session_block, start_sector, 1)) return false;
	*id = LogFmt_BlockSessionId(session_block);
	if (!LogFmt_BlockIsValid(session_block, *id, 0, Hardware_Crc)) return false;

	uint16_t pos = 0;
	LogFmt_Record rec;
	LogFmt_Session header;
	if (!LogFmt_NextRecord(session_block, &pos, &rec) || !LogFmt_ParseSession(&rec, &header)) return false;
	*chunk_index = header.chunk_index;
	return true;
}

bool User_Logger_IsMounted() {
	return mounted && User_SD_IsReady();
}

bool User_Logger_IsCurrentFile(const char *name, uint32_t *blocks_written) {
	if (current_name[0] == '\0' || strcmp(name, current_name) != 0) return false;
	*blocks_written = file_next_block;
	return true;
}

void User_Logger_LogOwnFrame(uint16_t id, const uint8_t *data, uint8_t dlc) {
	User_CAN_Frame frame = {
		.timestamp_us = User_Time_Us(),
		.id = id,
		.dlc = dlc > 8U ? 8U : dlc,
	};
	memcpy(frame.data, data, frame.dlc);
	User_USB_StreamCanFrame(&frame);
	Log_Record(Add_Can_Frame, frame.timestamp_us, &frame);
}

void User_Logger_LogTimeSet() {
	User_RTC_DateTime dt;
	User_RTC_Get(&dt);
	uint64_t now = User_Time_Us();

	LogFmt_DateTime new_time;
	To_LogFmt_DateTime(&dt, &new_time);
	Log_Record(Add_Time_Set, now, &new_time);
}

bool User_Logger_IsBusy() {
	return (state == STATE_LOGGING || state == STATE_CLOSING) && (write_in_flight || pool_tail != pool_head);
}
