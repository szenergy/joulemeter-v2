/*
 * user_ina229.c
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */

#include "user_ina229.h"
#include "user_main.h"
#include "ina229.h"

INA229_Measurements_t INA229_Measurements;

static INA229_Handle INA_Low;
static INA229_Handle INA_High;

void User_INA229_Init() {
	HAL_GPIO_WritePin(INA_LO_CS_GPIO_Port, INA_LO_CS_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(INA_HI_CS_GPIO_Port, INA_HI_CS_Pin, GPIO_PIN_RESET);
	INA229_Init(&INA_Low, &hspi3, 0.0004F, 100);
	INA229_Reset();
	INA229_SetADCRange(1);
	INA229_SetMaxCurrentShunt(45.0F, 0.0004F);
	INA229_SetShuntVoltageConversionTime(5);	// 1052 us
	INA229_SetBusVoltageConversionTime(5);		// 1052 us
	INA229_SetAverage(2);						// 16x averaging
	INA229_SetMode(0x9);						// Continuous Shunt and Bus Voltage
	INA229_Init(&INA_High, &hspi2, 0.0004F, 45.0F);
	INA229_SetADCRange(1);
	INA229_SetMaxCurrentShunt(45.0F, 0.0004F);
	INA229_SetShuntVoltageConversionTime(5);
	INA229_SetBusVoltageConversionTime(5);
	INA229_SetAverage(2);
	INA229_SetMode(0x9);
	INA229_Measurements.voltage = 0;
	INA229_Measurements.current = 0;
	INA229_Measurements.energy = 0;
	INA229_Measurements.power = 0;
}


void User_INA229_Read(float interval_s) {
	float temp_low, temp_high;

	INA229_Select_Device(&INA_High);
	temp_high = INA229_GetBusVoltage();
	INA229_Select_Device(&INA_Low);
	temp_low = INA229_GetBusVoltage();
	INA229_Measurements.voltage = (temp_high+temp_low)/2;

	INA229_Select_Device(&INA_High);
	temp_high = INA229_GetCurrent() - INA_High.zero_current_offset;
	INA229_Select_Device(&INA_Low);
	temp_low = INA229_GetCurrent() - INA_Low.zero_current_offset;
	INA229_Measurements.current = (temp_high+temp_low)/2;

	INA229_Measurements.power = INA229_Measurements.voltage * INA229_Measurements.current;
	INA229_Measurements.energy += INA229_Measurements.power * interval_s;
}
