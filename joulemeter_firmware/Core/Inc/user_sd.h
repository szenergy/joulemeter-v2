/*
 * user_sd.h
 *
 *  SD card in SPI mode on hspi1. Blocking sector access for FatFs, a non-blocking
 *  single-block write for the logger, and a non-blocking multi-block read for USB
 *  downloads. Sector data goes by DMA. Transfers with a CRC error are repeated (not in a
 *  multi-block read, where the reader must check the data). After any other error the card counts as not ready
 *  until User_SD_Init succeeds again, except when the card reports a single sector as unreadable.
 */

#ifndef INC_USER_SD_H_
#define INC_USER_SD_H_

#include <stdint.h>
#include <stdbool.h>

#define USER_SD_SECTOR_SIZE 512U

typedef enum {
	USER_SD_BUSY,
	USER_SD_DONE,
	USER_SD_ERROR,
} User_SD_State;

bool User_SD_IsPresent();
bool User_SD_Init();
bool User_SD_IsReady();
uint32_t User_SD_SectorCount();

// After a failed read, User_SD_IsReady tells if only the sector was unreadable.
bool User_SD_Read(uint8_t *buf, uint32_t sector, uint32_t count);
bool User_SD_Write(const uint8_t *buf, uint32_t sector, uint32_t count);
bool User_SD_WaitReady();

// Returns once the block is being sent; buf must stay valid. Then poll until DONE or ERROR.
// Another SD call in between first waits for the write to finish, and a poll after that
// still reports the result.
bool User_SD_WriteStart(const uint8_t *buf, uint32_t sector);
User_SD_State User_SD_WritePoll();

// Multi-block read (CMD18): Start, then for each sector Next and Poll until DONE, then Stop.
// Between sectors the read can pause for as long as needed. Any other SD call ends it
// (a sector being received is then lost), so check IsMultiReadActive before Next.
bool User_SD_ReadMultiStart(uint32_t sector);
bool User_SD_IsMultiReadActive();
void User_SD_ReadMultiNext(uint8_t *buf);
User_SD_State User_SD_ReadMultiPoll();
void User_SD_ReadMultiStop();

// Called repeatedly while a blocking call waits for the card, so the caller can
// keep draining its inputs. It must not use the SD card.
void User_SD_SetWaitHook(void (*hook)());

#endif /* INC_USER_SD_H_ */
