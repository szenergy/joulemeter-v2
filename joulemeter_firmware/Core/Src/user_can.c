/*
 * user_can.c
 *
 *  The RX ring buffer has one producer (the CAN RX0 interrupt) and one consumer
 *  (the main loop), so it needs no locking: the ISR only writes rx_head and the
 *  main loop only writes rx_tail.
 */

#include <string.h>
#include "user_can.h"
#include "user_main.h"
#include "user_time.h"

static User_CAN_Frame rx_buffer[USER_CAN_RX_BUFFER_LEN];
static volatile uint32_t rx_head;
static volatile uint32_t rx_tail;
static volatile User_CAN_Stats stats;

void User_CAN_Init() {
	rx_head = 0;
	rx_tail = 0;
	stats.received = 0;
	stats.dropped_buffer_full = 0;

	// Receive all messages in FIFO0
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
}

// Every pending frame must be read here: only reading clears FMP0, otherwise the interrupt fires forever.
void HAL_CAN_RxFifo0MsgPendingCallback(CAN_HandleTypeDef *hcan) {
	CAN_RxHeaderTypeDef header;
	uint8_t data[8];

	while (HAL_CAN_GetRxFifoFillLevel(hcan, CAN_RX_FIFO0) > 0U) {
		if (HAL_CAN_GetRxMessage(hcan, CAN_RX_FIFO0, &header, data) != HAL_OK) break;
		uint64_t now = User_Time_Us();
		stats.received++;

		uint32_t head = rx_head;
		if (head - rx_tail >= USER_CAN_RX_BUFFER_LEN) {
			stats.dropped_buffer_full++;
			continue;
		}

		User_CAN_Frame *frame = &rx_buffer[head & (USER_CAN_RX_BUFFER_LEN - 1U)];
		frame->timestamp_us = now;
		if (header.IDE == CAN_ID_EXT) {
			frame->id = header.ExtId;
		} else {
			frame->id = header.StdId;
		}
		frame->dlc = (uint8_t)(header.DLC > 8U ? 8U : header.DLC);
		memcpy(frame->data, data, 8);

		__DMB();	// Frame contents must be visible before the new head
		rx_head = head + 1U;
	}
}

bool User_CAN_Pop(User_CAN_Frame *frame) {
	uint32_t tail = rx_tail;
	if (tail == rx_head) return false;

	__DMB();	// Read the head before the frame contents
	*frame = rx_buffer[tail & (USER_CAN_RX_BUFFER_LEN - 1U)];
	__DMB();	// Finish reading before the slot is released
	rx_tail = tail + 1U;
	return true;
}

User_CAN_Stats User_CAN_GetStats() {
	User_CAN_Stats copy;
	copy.received = stats.received;
	copy.dropped_buffer_full = stats.dropped_buffer_full;
	return copy;
}

void User_CAN_SendStd(uint16_t id, const uint8_t *data, uint8_t dlc) {
	CAN_TxHeaderTypeDef header = {
		.StdId = id,
		.IDE = CAN_ID_STD,
		.RTR = CAN_RTR_DATA,
		.DLC = dlc,
		.TransmitGlobalTime = DISABLE,
	};
	uint32_t mailbox;
	if (HAL_CAN_AddTxMessage(&hcan1, &header, (uint8_t *)data, &mailbox) != HAL_OK) {
		User_Error(UERR_CAN_SEND_FAIL);
	}
}
