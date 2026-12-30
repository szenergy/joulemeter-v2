/*
 * user_dbc.h
 *
 *  The DBC file on the SD card, which the web app uses by default (AGENTS.md section 3,
 *  "DBC on the panel"). The panel only stores it. Main loop only, with a mounted card.
 *  The functions return 0 or a UsbProto_Error.
 */

#ifndef INC_USER_DBC_H_
#define INC_USER_DBC_H_

#include <stdint.h>
#include <stdbool.h>
#include "user_files.h"
#include "user_usbproto.h"

// Finds the first complete .dbc file. name can be NULL. It does not disturb an upload.
uint8_t User_DBC_Locate(User_File_Location *location, char name[USBPROTO_NAME_MAX + 1U]);
// Reads one sector of a located file. After a few failures the file counts as unreadable, until
// a new one is uploaded or User_DBC_ForgetFailures is called.
bool User_DBC_ReadSector(const User_File_Location *location, uint32_t index, uint8_t *buf);
bool User_DBC_IsUnreadable();
void User_DBC_ForgetFailures();
// Changes when an upload starts and when it is complete.
uint32_t User_DBC_GetVersion();

// The same file, for User_DBC_Read. User_DBC_Read then reads it, one block at a time.
uint8_t User_DBC_Find(UsbProto_DbcInfo *info);
uint8_t User_DBC_Read(uint32_t block, uint8_t data[USBPROTO_DBC_BLOCK_SIZE], uint16_t *len);

// Replaces the .dbc files on the card. Then the blocks must come in order, but block 0 last.
uint8_t User_DBC_WriteStart(const UsbProto_DbcInfo *info);
uint8_t User_DBC_Write(const UsbProto_DbcBlock *block);

// Must be called when the card is not mounted any more: the next card can have other data in the same place.
void User_DBC_Reset();

#endif /* INC_USER_DBC_H_ */
