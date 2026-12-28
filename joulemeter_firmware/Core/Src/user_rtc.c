/*
 * user_rtc.c
 */

#include "user_rtc.h"
#include "user_logger.h"

bool User_RTC_IsValid() {
	return HAL_RTCEx_BKUPRead(&hrtc, USER_RTC_BKP_VALID_REG) == USER_RTC_VALID_MAGIC;
}

HAL_StatusTypeDef User_RTC_Set(RTC_TimeTypeDef *time, RTC_DateTypeDef *date) {
	time->DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
	time->StoreOperation = RTC_STOREOPERATION_RESET;
	if (HAL_RTC_SetTime(&hrtc, time, RTC_FORMAT_BIN) != HAL_OK) return HAL_ERROR;
	if (HAL_RTC_SetDate(&hrtc, date, RTC_FORMAT_BIN) != HAL_OK) return HAL_ERROR;
	HAL_RTCEx_BKUPWrite(&hrtc, USER_RTC_BKP_VALID_REG, USER_RTC_VALID_MAGIC);
	User_Logger_LogTimeSet();
	return HAL_OK;
}

void User_RTC_Get(User_RTC_DateTime *dt) {
	RTC_TimeTypeDef time;
	RTC_DateTypeDef date;
	// The date must be read after the time: reading the time locks the calendar shadow registers until then.
	HAL_RTC_GetTime(&hrtc, &time, RTC_FORMAT_BIN);
	HAL_RTC_GetDate(&hrtc, &date, RTC_FORMAT_BIN);

	dt->year = 2000U + date.Year;
	dt->month = date.Month;
	dt->day = date.Date;
	dt->hour = time.Hours;
	dt->minute = time.Minutes;
	dt->second = time.Seconds;
	// The sub-second register counts down from SecondFraction.
	dt->subsec_num = (uint16_t)(time.SecondFraction - time.SubSeconds);
	dt->subsec_den = (uint16_t)(time.SecondFraction + 1U);
}
