/*
 * user_logger.h
 *
 *  CAN logger on the SD card (AGENTS.md section 2). It owns the CAN RX ring
 *  buffer's consumer side. All functions are for the main loop only.
 */

#ifndef INC_USER_LOGGER_H_
#define INC_USER_LOGGER_H_

#include <stdint.h>
#include <stdbool.h>

// After User_Time_Init and User_CAN_Init.
void User_Logger_Init();
void User_Logger_Poll();
void User_Logger_LogOwnFrame(uint16_t id, const uint8_t *data, uint8_t dlc);
// Call after the RTC was set, to log the new time.
void User_Logger_LogTimeSet();
// True while the card is being written. The main loop must not sleep then, or it would poll the card only at 20 Hz.
// USB reads must not use the card then either.
bool User_Logger_IsBusy();

typedef enum {
	USER_LOGGER_IDLE,
	USER_LOGGER_CAR,		// Session started by the car supply
	USER_LOGGER_MANUAL,		// Session started by User_Logger_Start
} User_Logger_Session;

typedef struct {
	bool car_supply;
	bool card_present;
	bool card_mounted;
	User_Logger_Session session;
	const char *file_name;	// The file being written, "" if none
	uint32_t file_blocks;	// Blocks written to it so far
	uint64_t free_bytes;	// As of the last mount, create, trim or delete
	uint64_t total_bytes;
	bool car_session_blocked;	// The car supply is present, but LOG_STOP ended the session
} User_Logger_Status;

// The high-side bus voltage, on every joulemeter tick. It decides when a car session starts and ends.
void User_Logger_SetSupplyVoltage(float volts);
// LOG_START and LOG_STOP (AGENTS.md section 3), applied by the next User_Logger_Poll. Starting while
// already logging changes nothing. Stopping writes the rest of the session in the background.
void User_Logger_Start();
void User_Logger_Stop();
// Closes the open block now, so it is written within a moment.
void User_Logger_Sync();
void User_Logger_GetStatus(User_Logger_Status *status);
// The card is mounted (USERFatFS) and can be read.
bool User_Logger_IsMounted();
bool User_Logger_IsLogName(const char *name);
// Reads the session ID and chunk index from a log file's first block.
bool User_Logger_ReadSession(uint32_t start_sector, uint32_t *id, uint16_t *chunk_index);
// True if name is the file being written. Only blocks below *blocks_written are valid yet.
bool User_Logger_IsCurrentFile(const char *name, uint32_t *blocks_written);

#endif /* INC_USER_LOGGER_H_ */
