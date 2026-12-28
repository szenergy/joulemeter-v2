/*
 * user_sd.h
 *
 *  SD card in SPI mode on hspi1. Blocking sector access for FatFs, and a
 *  non-blocking single-block write for the logger. After any error the card
 *  counts as not ready until User_SD_Init succeeds again.
 */

#ifndef INC_USER_SD_H_
#define INC_USER_SD_H_

#include <stdint.h>
#include <stdbool.h>

#define USER_SD_SECTOR_SIZE 512U

typedef enum {
	USER_SD_WRITE_BUSY,
	USER_SD_WRITE_DONE,
	USER_SD_WRITE_ERROR,
} User_SD_WriteState;

bool User_SD_IsPresent();
bool User_SD_Init();
bool User_SD_IsReady();
uint32_t User_SD_SectorCount();

bool User_SD_Read(uint8_t *buf, uint32_t sector, uint32_t count);
bool User_SD_Write(const uint8_t *buf, uint32_t sector, uint32_t count);
bool User_SD_WaitReady();

// Returns once the card has accepted the data. Then poll until DONE or ERROR,
// and do not start another SD operation before that.
bool User_SD_WriteStart(const uint8_t *buf, uint32_t sector);
User_SD_WriteState User_SD_WritePoll();

// Called repeatedly while a blocking call waits for the card, so the caller can
// keep draining its inputs. It must not use the SD card.
void User_SD_SetWaitHook(void (*hook)());

#endif /* INC_USER_SD_H_ */
