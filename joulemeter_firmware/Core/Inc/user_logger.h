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
bool User_Logger_IsBusy();

#endif /* INC_USER_LOGGER_H_ */
