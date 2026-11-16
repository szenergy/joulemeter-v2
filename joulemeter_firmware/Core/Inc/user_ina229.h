/*
 * user_ina229.h
 *
 *  Created on: Nov 9, 2026
 *      Author: varma01
 */

#ifndef INC_USER_INA229_H_
#define INC_USER_INA229_H_

typedef struct {
	float voltage;		// V
	float current;		// A
	float power;		// W
	float energy;		// J
} INA229_Measurements_t;

extern INA229_Measurements_t INA229_Measurements;

void User_INA229_Init();
void User_INA229_Read(float interval_s);

#endif /* INC_USER_INA229_H_ */
