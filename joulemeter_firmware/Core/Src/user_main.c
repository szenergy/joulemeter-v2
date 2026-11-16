/*
 * user_main.c
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */
#include "user_main.h"
#include "user_ina229.h"

static volatile uint8_t tim_20hz_flag;

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim) {
	if (htim->Instance == TIM6) {
		tim_20hz_flag = SET;
	}
}

static void Reset_Variables() {
	tim_20hz_flag = RESET;
}

static void Send_Energy_CAN() {
	CAN_TxHeaderTypeDef header;
	header.IDE = CAN_ID_STD;
	header.StdId = 0x350;
	header.RTR = CAN_RTR_DATA;
	header.DLC = 8;

	uint8_t data[8];
	uint16_t tmp_voltage = (uint16_t)(INA229_Measurements.voltage * 1000.0F);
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

	uint32_t mailbox;
	if (HAL_CAN_AddTxMessage(&hcan1, &header, data, &mailbox) != HAL_OK) User_Error(UERR_CAN_SEND_FAIL);
}

void User_Init() {
	HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_SET);

	Reset_Variables();

	User_INA229_Init();

	// Init CAN1 and configure to receive all messages in FIFO0
	HAL_CAN_Init(&hcan1);
	CAN_FilterTypeDef filter = {
		.FilterBank = 0,
		.FilterMode = CAN_FILTERMODE_IDMASK,
		.FilterScale = CAN_FILTERSCALE_32BIT,
		.FilterIdHigh = 0x0000,
		.FilterIdLow = 0x0000,
		.FilterMaskIdHigh = 0x0000,
		.FilterMaskIdLow = 0x0000,
		.FilterFIFOAssignment = CAN_FILTER_FIFO0,
		.FilterActivation = CAN_FILTER_ENABLE,
		.SlaveStartFilterBank = 14,
	};
	if (HAL_CAN_ConfigFilter(&hcan1, &filter) != HAL_OK) User_Error(UERR_CAN_FILTER_FAIL);
	if (HAL_CAN_ActivateNotification(&hcan1, CAN_IT_RX_FIFO0_MSG_PENDING) != HAL_OK) User_Error(UERR_CAN_NOTIFY_FAIL);
	if (HAL_CAN_Start(&hcan1) != HAL_OK) User_Error(UERR_CAN_START_FAIL);

	// Start main 20hz timer
	if (HAL_TIM_Base_Start_IT(&htim6) != HAL_OK) User_Error(UERR_TIM_20hz_START_FAIL);

	HAL_GPIO_WritePin(LED3_GPIO_Port, LED3_Pin, GPIO_PIN_RESET);
}

void User_Loop() {
	if (tim_20hz_flag == SET) {
		tim_20hz_flag = RESET;
		User_INA229_Read(0.05F);
		Send_Energy_CAN();
	}
	HAL_PWR_EnterSLEEPMode(PWR_MAINREGULATOR_ON, PWR_SLEEPENTRY_WFI);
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
