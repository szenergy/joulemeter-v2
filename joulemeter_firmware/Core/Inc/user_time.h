/*
 * user_time.h
 *
 *  Microsecond timebase on TIM6 (1 MHz, overflows every 50 ms with the 20 Hz tick).
 *  It keeps counting in Sleep mode, unlike the DWT cycle counter.
 */

#ifndef INC_USER_TIME_H_
#define INC_USER_TIME_H_

#include <stdint.h>

void User_Time_Init();
void User_Time_TickISR();
uint64_t User_Time_Us();

#endif /* INC_USER_TIME_H_ */
