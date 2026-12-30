/*
 * user_files.h
 *
 *  Finds where a file is on the card, for code that reads or writes it as raw sectors.
 */

#ifndef INC_USER_FILES_H_
#define INC_USER_FILES_H_

#include <stdint.h>

typedef struct {
	uint32_t start_sector;
	uint32_t size;			// Bytes, at most what the cluster chain holds
} User_File_Location;

uint32_t User_File_ClusterToSector(uint32_t cluster);
// Returns 0 or a UsbProto_Error. The file must be one contiguous run, otherwise it is USBPROTO_ERR_FRAGMENTED.
uint8_t User_File_Locate(const char *name, User_File_Location *location);

#endif /* INC_USER_FILES_H_ */
