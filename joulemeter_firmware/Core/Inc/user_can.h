/*
 * user_can.h
 */

#ifndef INC_USER_CAN_H_
#define INC_USER_CAN_H_

#include <stdint.h>
#include <stdbool.h>

#define USER_CAN_RX_BUFFER_LEN 256U


typedef struct {
	uint64_t timestamp_us;			// Taken when the frame is read from the hardware FIFO, not at reception on the bus
	uint32_t id;					// With LOGFMT_ID_EXT set for extended frames
	uint8_t dlc;
	uint8_t data[8];
} User_CAN_Frame;

typedef struct {
	uint32_t received;
	uint32_t dropped_buffer_full;
} User_CAN_Stats;

void User_CAN_Init();
// Main loop only: the ring buffer has a single consumer.
bool User_CAN_Pop(User_CAN_Frame *frame);
User_CAN_Stats User_CAN_GetStats();
void User_CAN_SendStd(uint16_t id, const uint8_t *data, uint8_t dlc);
// Main loop only. Returns true if error events were latched since the previous call.
// *esr is the current CAN_ESR, read before its last error code is reset.
bool User_CAN_TakeErrorStatus(uint32_t *esr);

#endif /* INC_USER_CAN_H_ */
