/*
 * user_ina229.c
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */

#include "user_ina229.h"
#include "user_main.h"
#include "ina229.h"

#define INA229_MANUFACTURER_TI	0x5449U
#define INA229_DIE_ID			0x229U

INA229_Measurements_t INA229_Measurements;

static INA229_Handle INA_Low;
static INA229_Handle INA_High;
static int64_t energy_nj;

static int32_t Round_To_Int32(float x) {
	return (int32_t)(x >= 0.0F ? x + 0.5F : x - 0.5F);
}

static void Configure_Sensor(INA229_Handle *dev, SPI_HandleTypeDef *hspi, USER_ERROR not_found_error) {
	INA229_Init(dev, hspi, USER_INA229_SHUNT_OHMS, USER_INA229_MAX_CURRENT_A);
	INA229_Reset();
	HAL_Delay(1);								// TPOR is 300 us

	if (INA229_GetManufacturer() != INA229_MANUFACTURER_TI || INA229_GetID() != INA229_DIE_ID) {
		User_Error(not_found_error);
	}

	INA229_SetADCRange(USER_INA229_ADC_RANGE);	// Before SetMaxCurrentShunt: SHUNT_CAL depends on the range
	INA229_SetMaxCurrentShunt(USER_INA229_MAX_CURRENT_A, USER_INA229_SHUNT_OHMS);
	INA229_SetShuntVoltageConversionTime(5);	// 1052 us
	INA229_SetBusVoltageConversionTime(5);		// 1052 us
	INA229_SetAverage(2);						// 16x averaging
	INA229_SetMode(0xB);						// Continuous shunt and bus voltage
}

void User_INA229_Init() {
	// CS stays low but needed at startup for frame alignment
	HAL_GPIO_WritePin(INA_LO_CS_GPIO_Port, INA_LO_CS_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(INA_HI_CS_GPIO_Port, INA_HI_CS_Pin, GPIO_PIN_SET);
	HAL_Delay(1);
	HAL_GPIO_WritePin(INA_LO_CS_GPIO_Port, INA_LO_CS_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(INA_HI_CS_GPIO_Port, INA_HI_CS_Pin, GPIO_PIN_RESET);

	Configure_Sensor(&INA_High, &hspi2, UERR_INA_HIGH_NOT_FOUND);
	Configure_Sensor(&INA_Low, &hspi3, UERR_INA_LOW_NOT_FOUND);

	INA229_Measurements.load_voltage = 0;
	INA229_Measurements.current = 0;
	INA229_Measurements.power = 0;
	User_INA229_ResetEnergy();
}

void User_INA229_Read(uint32_t interval_us) {
	INA229_Select_Device(&INA_High);
	float input_voltage = INA229_GetBusVoltage();
	float current_high = INA229_GetCurrent() - INA_High.zero_current_offset;

	INA229_Select_Device(&INA_Low);
	float current_low = INA229_GetCurrent() - INA_Low.zero_current_offset;

	// U2's VBUS sits on Sys- (only the low-side shunt drop above ground), so it is not a
	// second voltage reading. Both sensors read load current as positive.
	float shunt_drops = (current_high + current_low) * USER_INA229_SHUNT_OHMS;
	INA229_Measurements.load_voltage = input_voltage - shunt_drops;
	INA229_Measurements.current = (current_high + current_low) / 2;

	INA229_Measurements.power = INA229_Measurements.load_voltage * INA229_Measurements.current;
	// Integer sum: mW * us = nJ. Uses no software floating point math and doesn't lose resolution.
	int32_t power_mw = Round_To_Int32(INA229_Measurements.power * 1000.0F);
	energy_nj += (int64_t)power_mw * interval_us;
	// Through int32 mJ: int64 -> float is a library call, int32 -> float is one FPU instruction
	int32_t energy_mj = (int32_t)(energy_nj / 1000000);
	INA229_Measurements.energy = (float)energy_mj * 1e-3F;
}

void User_INA229_ResetEnergy() {
	energy_nj = 0;
	INA229_Measurements.energy = 0;
}
