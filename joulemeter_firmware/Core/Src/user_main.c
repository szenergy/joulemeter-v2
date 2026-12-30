/*
 * user_main.c
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */
#include "user_main.h"
#include "user_ina229.h"
#include "user_can.h"
#include "user_time.h"
#include "user_logger.h"
#include "user_mileage.h"
#include "user_panelfile.h"
#include "user_usb.h"

#define ENERGY_CAN_ID 0x350U

static volatile uint8_t tim_20hz_flag;
static uint64_t last_measurement_us;

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim) {
	if (htim->Instance == TIM6) {
		User_Time_TickISR();
		tim_20hz_flag = SET;
	}
}

static void Reset_Variables() {
	tim_20hz_flag = RESET;
}

static void Send_Energy_CAN() {
	uint8_t data[8];
	uint16_t tmp_voltage = (uint16_t)(INA229_Measurements.load_voltage * 1000.0F);
	int32_t tmp_current = (int32_t)(INA229_Measurements.current * 1000.0F);
	int32_t tmp_energy = (int32_t)(INA229_Measurements.energy * 10.0F);

	data[0] = tmp_energy >> 16;
	data[1] = tmp_energy >> 8;
	data[2] = tmp_energy;
	data[3] = tmp_voltage >> 8;
	data[4] = tmp_voltage;
	data[5] = tmp_current >> 16;
	data[6] = tmp_current >> 8;
	data[7] = tmp_current;

	User_CAN_SendStd(ENERGY_CAN_ID, data, 8);
	User_Logger_LogOwnFrame(ENERGY_CAN_ID, data, 8);
}

void User_Init() {
	HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_SET);

	Reset_Variables();
	User_Time_Init();

	User_INA229_Init();
	User_CAN_Init();
	User_PanelFile_Init();
	User_Mileage_Init();
	User_Logger_Init();
	User_USB_Init();

	// Start main 20hz timer
	if (HAL_TIM_Base_Start_IT(&htim6) != HAL_OK) User_Error(UERR_TIM_20hz_START_FAIL);
	last_measurement_us = User_Time_Us();

	HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_RESET);
}

void User_Loop() {
	User_Logger_Poll();
	User_USB_Poll();
	User_PanelFile_Poll();
	User_Mileage_Poll();

	if (tim_20hz_flag == SET) {
		tim_20hz_flag = RESET;

		// Measured, not 50 ms: a late or missed tick must not lose energy
		uint64_t now = User_Time_Us();
		uint32_t interval_us = (uint32_t)(now - last_measurement_us);
		last_measurement_us = now;

		User_INA229_Read(interval_us);
		// Within 0.3 V of the supply input even at full current, close enough for the thresholds
		User_Logger_SetSupplyVoltage(INA229_Measurements.load_voltage);
		User_USB_StreamLive(now, INA229_Measurements.load_voltage, INA229_Measurements.current,
				INA229_Measurements.power, INA229_Measurements.energy);
		Send_Energy_CAN();
	}
	if (!User_Logger_IsBusy() && !User_USB_IsBusy()) HAL_PWR_EnterSLEEPMode(PWR_MAINREGULATOR_ON, PWR_SLEEPENTRY_WFI);
}


void User_Error(USER_ERROR err) {
	if (err < 128) {
		while (1) {
			HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_RESET);
			for (uint8_t i = 0; i < err*2; i++) {
				HAL_GPIO_TogglePin(LED3_GPIO_Port, LED3_Pin);
				HAL_Delay(200);
			}
			HAL_Delay(1000);
		}
	} else {
		HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_SET);
	}
}
