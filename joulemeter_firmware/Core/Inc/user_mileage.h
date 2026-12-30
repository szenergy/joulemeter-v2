/*
 * user_mileage.h
 *
 *  Measures the distance driven, from the speed signal that is marked in the DBC file on the SD
 *  card (AGENTS.md section 1, "Mileage"). user_panelfile.h keeps the total. Main loop only.
 */

#ifndef INC_USER_MILEAGE_H_
#define INC_USER_MILEAGE_H_

#include <stdint.h>
#include "user_can.h"

typedef enum {
	USER_MILEAGE_NO_DBC,			// No usable DBC file was found on the card yet
	USER_MILEAGE_READY,
	USER_MILEAGE_NOT_MARKED,		// The DBC marks no speed signal
	USER_MILEAGE_DBC_UNUSABLE,		// There is a DBC file, but it is unreadable, fragmented or too large
	USER_MILEAGE_UNSUPPORTED,		// The marked signal cannot be used, see DBCSIGNAL_UNSUPPORTED
} User_Mileage_State;

void User_Mileage_Init();
// Reads the DBC file in small steps, after the card was mounted or the file was replaced.
void User_Mileage_Poll();
void User_Mileage_OnCanFrame(const User_CAN_Frame *frame);
User_Mileage_State User_Mileage_GetState();

#endif /* INC_USER_MILEAGE_H_ */
