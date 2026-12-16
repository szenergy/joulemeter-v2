/*
 * user_time.c
 */

#include "user_time.h"
#include "user_main.h"

static volatile uint32_t overflow_count;
static uint32_t period_us;

void User_Time_Init() {
	// TIM6 is on APB1: its clock is PCLK1, doubled when the APB1 prescaler is not 1.
	uint32_t tim_clk = HAL_RCC_GetPCLK1Freq();
	if ((RCC->CFGR & RCC_CFGR_PPRE1) != RCC_CFGR_PPRE1_DIV1) tim_clk *= 2U;
	if (tim_clk / (htim6.Init.Prescaler + 1U) != 1000000U) User_Error(UERR_TIM6_NOT_1MHZ);

	period_us = htim6.Init.Period + 1U;
	overflow_count = 0;
}

void User_Time_TickISR() {
	overflow_count++;
}

uint64_t User_Time_Us() {
	uint32_t primask = __get_PRIMASK();
	__disable_irq();

	uint32_t overflows = overflow_count;
	uint32_t cnt = TIM6->CNT;
	// The overflow may have happened without the ISR having counted it yet (interrupts
	// off, or called from an ISR of the same priority). Re-read CNT so it is after the overflow.
	if (TIM6->SR & TIM_SR_UIF) {
		cnt = TIM6->CNT;
		overflows++;
	}

	__set_PRIMASK(primask);
	return (uint64_t)overflows * period_us + cnt;
}
