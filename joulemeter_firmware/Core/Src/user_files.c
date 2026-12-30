/*
 * user_files.c
 */

#include "user_files.h"
#include "user_usbproto.h"
#include "user_sd.h"
#include "fatfs.h"

static FIL file;

uint32_t User_File_ClusterToSector(uint32_t cluster) {
	return USERFatFS.database + (cluster - 2U) * USERFatFS.csize;
}

uint8_t User_File_Locate(const char *name, User_File_Location *location) {
	FRESULT res = f_open(&file, name, FA_READ);
	if (res == FR_NO_FILE) return USBPROTO_ERR_NOT_FOUND;
	if (res != FR_OK) return USBPROTO_ERR_IO;

	uint8_t error = 0;
	location->start_sector = 0;
	location->size = 0;
	if (file.obj.sclust != 0U) {
		// The fast-seek link map has room for one fragment only, so a second one is an error.
		DWORD map[4] = { 4 };
		file.cltbl = map;
		res = f_lseek(&file, CREATE_LINKMAP);
		file.cltbl = NULL;
		if (res == FR_NOT_ENOUGH_CORE) {
			error = USBPROTO_ERR_FRAGMENTED;
		} else if (res != FR_OK) {
			error = USBPROTO_ERR_IO;
		} else {
			// After an interrupted trim, the size can be larger than the chain.
			uint64_t chain_bytes = (uint64_t)map[1] * USERFatFS.csize * USER_SD_SECTOR_SIZE;
			location->size = f_size(&file) < chain_bytes ? (uint32_t)f_size(&file) : (uint32_t)chain_bytes;
			location->start_sector = User_File_ClusterToSector(map[2]);
		}
	}
	f_close(&file);
	return error;
}
