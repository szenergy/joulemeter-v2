/*
 * user_dbc.c
 *
 *  An upload reserves the whole file first and then writes raw sectors, like the logger,
 *  so the filesystem is only changed at the start. The first block holds zeros until all
 *  the others are written, so a file from an interrupted upload is recognised and not used.
 */

#include <string.h>
#include <strings.h>
#include "user_dbc.h"
#include "user_sd.h"
#include "fatfs.h"

#define EXTENSION	".dbc"
// Each failure can make the logger mount the card again and start a new file, so a damaged
// DBC must not be read forever.
#define MAX_READ_FAILURES	3U

_Static_assert(USBPROTO_DBC_BLOCK_SIZE == USER_SD_SECTOR_SIZE, "A block is written as one sector");

typedef enum {
	DBC_NONE,
	DBC_READING,
	DBC_WRITING,
} Dbc_State;

static Dbc_State state;
static User_File_Location location;
static uint32_t next_block;
static uint32_t version;
static uint8_t read_failures;
static uint8_t sector_buf[USER_SD_SECTOR_SIZE];
static FIL file;

static uint32_t Block_Count() {
	return (location.size + USER_SD_SECTOR_SIZE - 1U) / USER_SD_SECTOR_SIZE;
}

static uint16_t Block_Length(uint32_t block) {
	uint32_t left = location.size - block * USER_SD_SECTOR_SIZE;
	return (uint16_t)(left < USER_SD_SECTOR_SIZE ? left : USER_SD_SECTOR_SIZE);
}

static bool Has_Dbc_Extension(const char *name) {
	size_t len = strlen(name);
	return len > strlen(EXTENSION) && strcasecmp(name + len - strlen(EXTENSION), EXTENSION) == 0;
}

// Plain ASCII, so the name does not depend on a code page.
static bool Is_Valid_Name(const char *name) {
	for (const char *p = name; *p != '\0'; p++) {
		if (*p < ' ' || *p > '~' || strchr("\"*/:<>?\\|", *p) != NULL) return false;
	}
	return name[0] != ' ' && name[0] != '.' && Has_Dbc_Extension(name);
}

static bool Next_Dbc(DIR *dir, FILINFO *info, FRESULT *res) {
	while ((*res = f_readdir(dir, info)) == FR_OK && info->fname[0] != '\0') {
		if (!(info->fattrib & AM_DIR) && Has_Dbc_Extension(info->fname)) return true;
	}
	return false;
}

bool User_DBC_IsUnreadable() {
	return read_failures >= MAX_READ_FAILURES;
}

void User_DBC_ForgetFailures() {
	read_failures = 0;
}

bool User_DBC_ReadSector(const User_File_Location *from, uint32_t index, uint8_t *buf) {
	if (User_DBC_IsUnreadable()) return false;
	if (User_SD_Read(buf, from->start_sector + index, 1)) return true;
	read_failures++;
	return false;
}

static uint8_t Locate(User_File_Location *found, char name[USBPROTO_NAME_MAX + 1U]) {
	DIR dir;
	FILINFO entry;
	FRESULT res;
	if (f_opendir(&dir, "") != FR_OK) return USBPROTO_ERR_IO;

	uint8_t error = USBPROTO_ERR_NOT_FOUND;
	while (error != 0U && Next_Dbc(&dir, &entry, &res)) {
		uint8_t locate_error = User_File_Locate(entry.fname, found);
		if (locate_error != 0U) {
			error = locate_error;
			continue;
		}
		if (found->size == 0U) continue;
		if (found->size > USBPROTO_DBC_MAX_SIZE) error = USBPROTO_ERR_TOO_LARGE;
		else if (!User_SD_Read(sector_buf, found->start_sector, 1)) error = USBPROTO_ERR_IO;
		else if (sector_buf[0] != '\0') error = 0;
		if (!User_SD_IsReady()) break;
	}
	f_closedir(&dir);
	if (error == USBPROTO_ERR_NOT_FOUND && res != FR_OK) return USBPROTO_ERR_IO;
	if (error != 0U) return error;

	if (name != NULL) {
		strncpy(name, entry.fname, USBPROTO_NAME_MAX);
		name[USBPROTO_NAME_MAX] = '\0';
	}
	return 0;
}

uint8_t User_DBC_Locate(User_File_Location *found, char name[USBPROTO_NAME_MAX + 1U]) {
	if (User_DBC_IsUnreadable()) return USBPROTO_ERR_IO;
	uint8_t error = Locate(found, name);
	if (error == USBPROTO_ERR_IO) read_failures++;
	return error;
}

uint32_t User_DBC_GetVersion() {
	return version;
}

uint8_t User_DBC_Find(UsbProto_DbcInfo *info) {
	User_DBC_Reset();
	uint8_t error = User_DBC_Locate(&location, info->name);
	if (error != 0U) return error;
	info->size = location.size;
	state = DBC_READING;
	return 0;
}

uint8_t User_DBC_Read(uint32_t block, uint8_t data[USBPROTO_DBC_BLOCK_SIZE], uint16_t *len) {
	if (state != DBC_READING || block >= Block_Count()) return USBPROTO_ERR_BAD_REQUEST;
	if (!User_DBC_ReadSector(&location, block, data)) return USBPROTO_ERR_IO;
	*len = Block_Length(block);
	return 0;
}

static uint8_t Delete_Dbc_Files() {
	for (;;) {
		DIR dir;
		FILINFO entry;
		FRESULT res;
		if (f_opendir(&dir, "") != FR_OK) return USBPROTO_ERR_IO;
		bool found = Next_Dbc(&dir, &entry, &res);
		f_closedir(&dir);
		if (!found) return res == FR_OK ? 0U : USBPROTO_ERR_IO;
		if (f_unlink(entry.fname) != FR_OK) return USBPROTO_ERR_IO;
	}
}

uint8_t User_DBC_WriteStart(const UsbProto_DbcInfo *info) {
	User_DBC_Reset();
	if (!Is_Valid_Name(info->name) || info->size == 0U || info->size > USBPROTO_DBC_MAX_SIZE) return USBPROTO_ERR_BAD_REQUEST;
	version++;
	read_failures = 0;
	uint8_t error = Delete_Dbc_Files();
	if (error != 0U) return error;

	if (f_open(&file, info->name, FA_CREATE_NEW | FA_WRITE) != FR_OK) return USBPROTO_ERR_IO;
	FRESULT res = f_expand(&file, info->size, 1);
	if (res != FR_OK) {
		f_close(&file);
		f_unlink(info->name);
		return res == FR_DENIED ? USBPROTO_ERR_NO_SPACE : USBPROTO_ERR_IO;
	}
	location.start_sector = User_File_ClusterToSector(file.obj.sclust);
	location.size = info->size;
	// Before the directory entry gets the size, so old data in these sectors is never taken for the file.
	memset(sector_buf, 0, sizeof sector_buf);
	bool cleared = User_SD_Write(sector_buf, location.start_sector, 1);
	if (f_close(&file) != FR_OK || !cleared) return USBPROTO_ERR_IO;

	next_block = Block_Count() > 1U ? 1U : 0U;
	state = DBC_WRITING;
	return 0;
}

uint8_t User_DBC_Write(const UsbProto_DbcBlock *block) {
	if (state != DBC_WRITING || block->index != next_block) return USBPROTO_ERR_BAD_REQUEST;
	uint16_t len = Block_Length(block->index);
	if (block->length < len) return USBPROTO_ERR_BAD_REQUEST;

	memcpy(sector_buf, block->data, len);
	memset(sector_buf + len, 0, sizeof sector_buf - len);
	if (!User_SD_Write(sector_buf, location.start_sector + block->index, 1)) return USBPROTO_ERR_IO;

	if (block->index == 0U) {
		User_DBC_Reset();
		version++;
	} else next_block = (next_block + 1U) % Block_Count();
	return 0;
}

void User_DBC_Reset() {
	state = DBC_NONE;
}
