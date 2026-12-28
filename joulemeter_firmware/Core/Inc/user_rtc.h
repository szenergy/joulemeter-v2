/*
 * user_rtc.h
 *
 *  The RTC runs on VBAT, so it is not reset at boot. A magic value in a backup
 *  register marks that the time was set from a real source (for example the web app).
 */

#ifndef INC_USER_RTC_H_
#define INC_USER_RTC_H_

#include <stdbool.h>
#include "main.h"

#define USER_RTC_BKP_VALID_REG	RTC_BKP_DR0
#define USER_RTC_VALID_MAGIC	0x4A4D5254U		// "JMRT"

typedef struct {
	uint16_t year;
	uint8_t month;
	uint8_t day;
	uint8_t hour;
	uint8_t minute;
	uint8_t second;
	uint16_t subsec_num;	// Fraction of the second is subsec_num / subsec_den
	uint16_t subsec_den;
} User_RTC_DateTime;

bool User_RTC_IsValid();
// Binary format (RTC_FORMAT_BIN), 24-hour time. Main loop only, because it also logs the new time.
HAL_StatusTypeDef User_RTC_Set(RTC_TimeTypeDef *time, RTC_DateTypeDef *date);
void User_RTC_Get(User_RTC_DateTime *dt);

#endif /* INC_USER_RTC_H_ */
