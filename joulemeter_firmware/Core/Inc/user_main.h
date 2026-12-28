/*
 * user_main.h
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */

#ifndef INC_USER_MAIN_H_
#define INC_USER_MAIN_H_

// Use configured peripherals outside main.c
#include "main.h"

#define USER_FIRMWARE_VERSION 1U		// Stored in every log file

// The fatal error code is shown as the number of LED3 blinks.
typedef enum {
	UERR_UNKNOWN = 1,				// FATAL errors, halt execution
	UERR_TIM_20hz_START_FAIL,
	UERR_CAN_START_FAIL,
	UERR_CAN_FILTER_FAIL,
	UERR_CAN_NOTIFY_FAIL,
	UERR_INA_HIGH_NOT_FOUND,
	UERR_INA_LOW_NOT_FOUND,
	UERR_TIM6_NOT_1MHZ,
	UERR_CAN_SEND_FAIL = 128,		// Non FATAL errors, continue but display a warning
} USER_ERROR;

void User_Init();
void User_Loop();
void User_Error(USER_ERROR err);

#endif /* INC_USER_MAIN_H_ */
