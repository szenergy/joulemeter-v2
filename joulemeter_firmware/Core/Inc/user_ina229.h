/*
 * user_ina229.h
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */

#ifndef INC_USER_INA229_H_
#define INC_USER_INA229_H_

#include <stdint.h>

#define USER_INA229_SHUNT_OHMS			0.005F		// RS1, RS2
#define USER_INA229_ADC_RANGE			0U			// 0: +-163.84 mV, 1: +-40.96 mV
#define USER_INA229_ADC_FULL_SCALE_V	0.16384F	// Must match USER_INA229_ADC_RANGE
#define USER_INA229_MAX_CURRENT_A		(USER_INA229_ADC_FULL_SCALE_V / USER_INA229_SHUNT_OHMS)

typedef struct {
	float load_voltage;		// V
	float current;			// A
	float power;			// W
	float energy;			// J
} INA229_Measurements_t;

extern INA229_Measurements_t INA229_Measurements;

void User_INA229_Init();
void User_INA229_Read(uint32_t interval_us);
void User_INA229_ResetEnergy();

#endif /* INC_USER_INA229_H_ */
