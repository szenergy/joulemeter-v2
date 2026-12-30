/*
 * user_panelfile.h
 *
 *  The panel's name and mileage, kept in a small file on the SD card (AGENTS.md section 1,
 *  "Name and mileage on the card"). Main loop only. The functions that save return 0 or a UsbProto_Error.
 */

#ifndef INC_USER_PANELFILE_H_
#define INC_USER_PANELFILE_H_

#include <stdint.h>
#include <stdbool.h>

#define USER_PANELFILE_NAME_MAX	31U		// UTF-8 bytes, without the terminating NUL

void User_PanelFile_Init();
// Loads the file after the card was mounted, and saves the mileage in the background.
void User_PanelFile_Poll();
// The other users of the card wait then, otherwise they would block until the write is finished.
bool User_PanelFile_IsWriting();
// False if there is no card to save to.
bool User_PanelFile_IsLoaded();

const char *User_PanelFile_GetName();
uint8_t User_PanelFile_SetName(const char *name);
uint64_t User_PanelFile_GetMileage();
uint8_t User_PanelFile_SetMileage(uint64_t um);
void User_PanelFile_AddDistance(uint32_t um);

#endif /* INC_USER_PANELFILE_H_ */
