/*
 * user_rtc.c
 */

#include "user_rtc.h"

bool User_RTC_IsValid() {
	return HAL_RTCEx_BKUPRead(&hrtc, USER_RTC_BKP_VALID_REG) == USER_RTC_VALID_MAGIC;
}

HAL_StatusTypeDef User_RTC_Set(RTC_TimeTypeDef *time, RTC_DateTypeDef *date) {
	time->DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
	time->StoreOperation = RTC_STOREOPERATION_RESET;
	if (HAL_RTC_SetTime(&hrtc, time, RTC_FORMAT_BIN) != HAL_OK) return HAL_ERROR;
	if (HAL_RTC_SetDate(&hrtc, date, RTC_FORMAT_BIN) != HAL_OK) return HAL_ERROR;
	HAL_RTCEx_BKUPWrite(&hrtc, USER_RTC_BKP_VALID_REG, USER_RTC_VALID_MAGIC);
	return HAL_OK;
}
