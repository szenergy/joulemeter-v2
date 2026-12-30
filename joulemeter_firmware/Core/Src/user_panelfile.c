/*
 * user_panelfile.c
 *
 *  The file is reserved once and then written as raw sectors, like the logs. It holds two
 *  copies that are written in turn, so a power cut can only damage the older one.
 */

#include <stddef.h>
#include <string.h>
#include "main.h"
#include "user_panelfile.h"
#include "user_files.h"
#include "user_logger.h"
#include "user_sd.h"
#include "user_time.h"
#include "user_usbproto.h"
#include "fatfs.h"

#define FILE_NAME			"panel.dat"
#define FILE_BYTES			(64U * 1024U)
#define COPIES				2U
// Far apart, because an interrupted write can also damage the sectors next to it.
#define COPY_DISTANCE		(FILE_BYTES / COPIES / USER_SD_SECTOR_SIZE)
#define MAGIC				0x31504D4AU		// "JMP1"
// Often enough to lose little in a power cut, but rare enough not to wear out the card.
#define SAVE_INTERVAL_US	10000000U
#define STANDSTILL_US		1000000U
#define RETRY_INTERVAL_US	1000000U
// Each failure can make the logger mount the card again and start a new file, so a damaged
// panel.dat must not be tried forever.
#define MAX_COPY_FAILURES	2U
#define MAX_LOAD_FAILURES	6U

typedef struct {
	uint32_t magic;
	uint32_t sequence;		// The copy with the higher one is newer
	uint64_t mileage_um;
	char name[USER_PANELFILE_NAME_MAX + 1U];
	uint8_t reserved[460];
	uint32_t crc;			// Of everything before it
} Copy;

_Static_assert(sizeof(Copy) == USER_SD_SECTOR_SIZE, "A copy is one sector");

typedef enum {
	FILE_WAIT,				// For a mounted card
	FILE_LOADED,
	FILE_UNUSABLE,			// Until the card is removed
} File_State;

static File_State state;
static uint32_t start_sector;
static uint32_t newest_copy;
static uint32_t sequence;
static Copy copy_buf;
static FIL file;

static char name[USER_PANELFILE_NAME_MAX + 1U];
static uint64_t mileage_um;
static uint64_t unsaved_um;		// The part of it that is not on the card yet
static uint64_t saving_um;		// The part of unsaved_um that the running write saves
static bool writing;
static uint8_t copy_failures[COPIES];
static uint8_t load_failures;

// A failed write can have reached the card anyway. Then its distance must not be added again.
static struct {
	bool pending;
	uint32_t sequence;
	uint64_t mileage_um;
	uint64_t saving_um;
} unconfirmed;
static uint64_t last_save_us;
static uint64_t last_distance_us;
static uint64_t retry_at_us;

void User_PanelFile_Init() {
	state = FILE_WAIT;
	name[0] = '\0';
	mileage_um = 0;
	unsaved_um = 0;
	writing = false;
	unconfirmed.pending = false;
	load_failures = 0;
	memset(copy_failures, 0, sizeof copy_failures);
	retry_at_us = 0;
}

static uint32_t Copy_Sector(uint32_t copy) {
	return start_sector + copy * COPY_DISTANCE;
}

static uint32_t Copy_Crc() {
	return HAL_CRC_Calculate(&hcrc, (uint32_t *)&copy_buf, offsetof(Copy, crc));
}

static uint8_t Create_File() {
	if (f_open(&file, FILE_NAME, FA_CREATE_NEW | FA_WRITE) != FR_OK) return USBPROTO_ERR_IO;
	FRESULT res = f_expand(&file, FILE_BYTES, 1);
	if (res != FR_OK) {
		f_close(&file);
		f_unlink(FILE_NAME);
		return res == FR_DENIED ? USBPROTO_ERR_NO_SPACE : USBPROTO_ERR_IO;
	}
	// Before the directory entry gets the size, so an old deleted panel.dat in these sectors is never loaded.
	start_sector = User_File_ClusterToSector(file.obj.sclust);
	memset(&copy_buf, 0, sizeof copy_buf);
	bool cleared = true;
	for (uint32_t copy = 0; copy < COPIES; copy++) {
		cleared = User_SD_Write((const uint8_t *)&copy_buf, Copy_Sector(copy), 1) && cleared;
	}
	return f_close(&file) == FR_OK && cleared ? 0U : USBPROTO_ERR_IO;
}

static uint8_t Find_Or_Create_File() {
	User_File_Location location;
	uint8_t error = User_File_Locate(FILE_NAME, &location);
	if (error == 0U && location.size == 0U) {		// A power cut while it was created
		if (f_unlink(FILE_NAME) != FR_OK) return USBPROTO_ERR_IO;
		error = USBPROTO_ERR_NOT_FOUND;
	}
	if (error == USBPROTO_ERR_NOT_FOUND) return Create_File();
	if (error != 0U) return error;
	if (location.size < FILE_BYTES) return USBPROTO_ERR_BAD_REQUEST;
	start_sector = location.start_sector;
	return 0;
}

// An unreadable copy counts as an invalid one, and the next save writes it again.
// Returns false if the card failed.
static bool Read_Copy(uint32_t copy, bool *valid) {
	*valid = false;
	while (copy_failures[copy] < MAX_COPY_FAILURES) {
		if (User_SD_Read((uint8_t *)&copy_buf, Copy_Sector(copy), 1)) {
			*valid = copy_buf.magic == MAGIC && copy_buf.crc == Copy_Crc();
			return true;
		}
		copy_failures[copy]++;
		if (!User_SD_IsReady()) return false;
	}
	return true;
}

// While the card is read, AddDistance can be called. So the loaded values are only used at the end.
static uint8_t Load() {
	uint8_t error = Find_Or_Create_File();
	if (error != 0U) return error;

	bool found = false;
	uint64_t loaded_um = 0;
	char loaded_name[sizeof name] = "";
	newest_copy = COPIES - 1U;
	sequence = 0;
	for (uint32_t copy = 0; copy < COPIES; copy++) {
		bool valid;
		if (!Read_Copy(copy, &valid)) return USBPROTO_ERR_IO;
		if (!valid) continue;
		if (found && (int32_t)(copy_buf.sequence - sequence) <= 0) continue;
		found = true;
		newest_copy = copy;
		sequence = copy_buf.sequence;
		loaded_um = copy_buf.mileage_um;
		memcpy(loaded_name, copy_buf.name, sizeof loaded_name);
	}
	loaded_name[USER_PANELFILE_NAME_MAX] = '\0';
	memcpy(name, loaded_name, sizeof name);
	if (unconfirmed.pending && found && sequence == unconfirmed.sequence && loaded_um == unconfirmed.mileage_um) {
		unsaved_um -= unconfirmed.saving_um;
	}
	unconfirmed.pending = false;
	mileage_um = loaded_um + unsaved_um;		// Driven before the card was there
	return 0;
}

static uint32_t Next_Copy() {
	return (newest_copy + 1U) % COPIES;
}

static void Fill_Copy() {
	memset(&copy_buf, 0, sizeof copy_buf);
	copy_buf.magic = MAGIC;
	copy_buf.sequence = sequence + 1U;
	copy_buf.mileage_um = mileage_um;
	memcpy(copy_buf.name, name, sizeof name);
	copy_buf.crc = Copy_Crc();
	saving_um = unsaved_um;
	last_save_us = User_Time_Us();
}

static void Finish_Save(bool ok) {
	uint32_t copy = Next_Copy();
	if (!ok) {				// The other copy is still good. The logger mounts the card again.
		unconfirmed.pending = true;
		unconfirmed.sequence = copy_buf.sequence;
		unconfirmed.mileage_um = copy_buf.mileage_um;
		unconfirmed.saving_um = saving_um;
		if (++copy_failures[copy] >= MAX_COPY_FAILURES) state = FILE_UNUSABLE;
		return;
	}
	copy_failures[copy] = 0;
	newest_copy = copy;
	sequence++;
	unsaved_um -= saving_um;
}

static void Write_Step() {
	User_SD_State result = User_SD_WritePoll();
	if (result == USER_SD_BUSY) return;
	writing = false;
	Finish_Save(result == USER_SD_DONE);
}

static uint8_t Save_Now() {
	if (writing) {
		User_SD_WaitReady();
		Write_Step();
	}
	if (state != FILE_LOADED || !User_Logger_IsMounted()) return USBPROTO_ERR_NO_CARD;
	Fill_Copy();
	bool ok = User_SD_Write((const uint8_t *)&copy_buf, Copy_Sector(Next_Copy()), 1);
	Finish_Save(ok);
	return ok ? 0U : USBPROTO_ERR_IO;
}

static void Card_Not_Mounted() {
	if (writing) {
		writing = false;
		Finish_Save(false);
	}
	if (!User_SD_IsPresent()) {
		load_failures = 0;
		memset(copy_failures, 0, sizeof copy_failures);
		state = FILE_WAIT;
	}
	if (state == FILE_LOADED) state = FILE_WAIT;
}

static void Load_Step(uint64_t now) {
	if (now < retry_at_us) return;
	uint8_t error = Load();
	if (error == 0U) {
		load_failures = 0;
		state = FILE_LOADED;
	} else if (error == USBPROTO_ERR_IO && ++load_failures < MAX_LOAD_FAILURES) {
		retry_at_us = now + RETRY_INTERVAL_US;
	} else {
		state = FILE_UNUSABLE;
		name[0] = '\0';			// It could be from the previous card
		mileage_um = unsaved_um;
	}
}

void User_PanelFile_Poll() {
	if (!User_Logger_IsMounted()) {
		Card_Not_Mounted();
		return;
	}
	if (writing) {
		Write_Step();
		return;
	}
	uint64_t now = User_Time_Us();
	if (User_Logger_IsBusy()) return;
	if (state == FILE_WAIT) {
		Load_Step(now);
		return;
	}
	if (state != FILE_LOADED || unsaved_um == 0U) return;
	if (now - last_save_us < SAVE_INTERVAL_US && now - last_distance_us < STANDSTILL_US) return;
	Fill_Copy();
	writing = User_SD_WriteStart((const uint8_t *)&copy_buf, Copy_Sector(Next_Copy()));
}

bool User_PanelFile_IsWriting() {
	return writing;
}

bool User_PanelFile_IsLoaded() {
	return state == FILE_LOADED;
}

const char *User_PanelFile_GetName() {
	return name;
}

uint8_t User_PanelFile_SetName(const char *new_name) {
	if (state != FILE_LOADED) return USBPROTO_ERR_NO_CARD;
	memset(name, 0, sizeof name);
	strncpy(name, new_name, USER_PANELFILE_NAME_MAX);
	return Save_Now();
}

uint64_t User_PanelFile_GetMileage() {
	return mileage_um;
}

uint8_t User_PanelFile_SetMileage(uint64_t um) {
	if (state != FILE_LOADED) return USBPROTO_ERR_NO_CARD;
	if (writing) {
		User_SD_WaitReady();
		Write_Step();
	}
	mileage_um = um;
	unsaved_um = 0;
	return Save_Now();
}

void User_PanelFile_AddDistance(uint32_t um) {
	mileage_um += um;
	unsaved_um += um;
	last_distance_us = User_Time_Us();
}
