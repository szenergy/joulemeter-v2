// Host stand-in for the ST HAL: only what user_sd.c, user_logger.c, user_usb.c and FatFs use.
// The functions are in sim.c.

#ifndef SIM_STM32L4XX_HAL_H_
#define SIM_STM32L4XX_HAL_H_

#include <stdint.h>
#include <stddef.h>

#define __IO volatile

// FatFs needs these types to be exactly 32 bits, but its own `unsigned long` is 64 bits on a PC.
#define _FF_INTEGER
typedef int INT;
typedef unsigned int UINT;
typedef unsigned char BYTE;
typedef short SHORT;
typedef unsigned short WORD;
typedef unsigned short WCHAR;
typedef int32_t LONG;
typedef uint32_t DWORD;
typedef uint64_t QWORD;

typedef enum { HAL_OK, HAL_ERROR, HAL_BUSY, HAL_TIMEOUT } HAL_StatusTypeDef;
uint32_t HAL_GetTick(void);
uint32_t HAL_GetUIDw0(void);
uint32_t HAL_GetUIDw1(void);
uint32_t HAL_GetUIDw2(void);

typedef int IRQn_Type;
#define USB_IRQn 67
void HAL_NVIC_DisableIRQ(IRQn_Type irq);
void HAL_NVIC_EnableIRQ(IRQn_Type irq);

typedef enum { GPIO_PIN_RESET, GPIO_PIN_SET } GPIO_PinState;
typedef struct { int unused; } GPIO_TypeDef;
extern GPIO_TypeDef sim_gpioa;
#define GPIOA (&sim_gpioa)
#define GPIO_PIN_2 0x0004U
#define GPIO_PIN_3 0x0008U
void HAL_GPIO_WritePin(GPIO_TypeDef *port, uint16_t pin, GPIO_PinState state);
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *port, uint16_t pin);

typedef enum { HAL_SPI_STATE_READY, HAL_SPI_STATE_BUSY } HAL_SPI_StateTypeDef;
#define HAL_SPI_ERROR_NONE 0U
#define SPI_BAUDRATEPRESCALER_2 0U
#define SPI_BAUDRATEPRESCALER_64 40U
typedef struct {
	struct { uint32_t BaudRatePrescaler; } Init;
	uint32_t ErrorCode;
} SPI_HandleTypeDef;
HAL_StatusTypeDef HAL_SPI_Init(SPI_HandleTypeDef *h);
HAL_SPI_StateTypeDef HAL_SPI_GetState(const SPI_HandleTypeDef *h);
HAL_StatusTypeDef HAL_SPI_Abort(SPI_HandleTypeDef *h);
HAL_StatusTypeDef HAL_SPI_Transmit(SPI_HandleTypeDef *h, const uint8_t *tx, uint16_t len, uint32_t timeout);
HAL_StatusTypeDef HAL_SPI_Receive(SPI_HandleTypeDef *h, uint8_t *rx, uint16_t len, uint32_t timeout);
HAL_StatusTypeDef HAL_SPI_TransmitReceive(SPI_HandleTypeDef *h, const uint8_t *tx, uint8_t *rx, uint16_t len, uint32_t timeout);
HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef *h, const uint8_t *tx, uint16_t len);
HAL_StatusTypeDef HAL_SPI_TransmitReceive_DMA(SPI_HandleTypeDef *h, const uint8_t *tx, uint8_t *rx, uint16_t len);

#define DEFAULT_POLYNOMIAL_ENABLE 0U
#define DEFAULT_POLYNOMIAL_DISABLE 1U
#define DEFAULT_INIT_VALUE_ENABLE 0U
#define DEFAULT_INIT_VALUE_DISABLE 1U
#define CRC_POLYLENGTH_16B 8U
typedef struct {
	uint8_t DefaultPolynomialUse;
	uint8_t DefaultInitValueUse;
	uint32_t GeneratingPolynomial;
	uint32_t CRCLength;
	uint32_t InitValue;
} CRC_InitTypeDef;
typedef struct { CRC_InitTypeDef Init; } CRC_HandleTypeDef;
HAL_StatusTypeDef HAL_CRC_Init(CRC_HandleTypeDef *h);
uint32_t HAL_CRC_Calculate(CRC_HandleTypeDef *h, uint32_t *data, uint32_t len);

typedef struct { int unused; } RNG_HandleTypeDef;
HAL_StatusTypeDef HAL_RNG_Init(RNG_HandleTypeDef *h);
HAL_StatusTypeDef HAL_RNG_DeInit(RNG_HandleTypeDef *h);
HAL_StatusTypeDef HAL_RNG_GenerateRandomNumber(RNG_HandleTypeDef *h, uint32_t *value);

#define CAN_ESR_EWGF 0x1U
#define CAN_ESR_EPVF 0x2U
#define CAN_ESR_BOFF 0x4U
typedef struct { volatile uint32_t ESR; } CAN_TypeDef;
typedef struct { CAN_TypeDef *Instance; } CAN_HandleTypeDef;

typedef struct { uint8_t Hours, Minutes, Seconds; } RTC_TimeTypeDef;
typedef struct { uint8_t WeekDay, Month, Date, Year; } RTC_DateTypeDef;
typedef struct { int unused; } RTC_HandleTypeDef;
typedef struct { int unused; } TIM_HandleTypeDef;

#endif
