// Host stand-in for the generated USB CDC interface.

#ifndef SIM_USBD_CDC_IF_H_
#define SIM_USBD_CDC_IF_H_

#include <stdint.h>

#define CDC_DATA_FS_MAX_PACKET_SIZE 64U
#define USBD_STATE_CONFIGURED 3U
#define USBD_OK 0U
#define USBD_BUSY 1U
typedef struct { volatile uint32_t TxState; } USBD_CDC_HandleTypeDef;
typedef struct { volatile uint8_t dev_state; void *pClassData; } USBD_HandleTypeDef;
uint8_t CDC_Transmit_FS(uint8_t *buf, uint16_t len);
uint8_t USBD_CDC_ReceivePacket(USBD_HandleTypeDef *dev);

#endif
