// A simulated panel: the real SD driver, FatFs, logger and USB code, with a simulated SD card
// (byte by byte over SPI, checking CRCs like a real card), CAN bus, clock and USB host.

#ifndef SIM_H_
#define SIM_H_

#include <stdint.h>
#include <stdbool.h>
#include "user_can.h"

typedef struct {
	uint32_t flip_command_every;	// Damage one bit in every n-th command, read or written block. 0: never
	uint32_t flip_read_every;
	uint32_t flip_write_every;
	uint32_t bad_sector;			// Reading it fails until it is written. 0: none
	bool bad_sector_silent;			// The card sends nothing instead of an error token
	uint32_t bad_write_sector;		// Writing it always fails. 0: none
	uint32_t fail_writes;			// So many of the next writes are reported as failed
	bool failed_writes_are_stored;
} Sim_Faults;

typedef struct {
	uint32_t reads, writes;			// Blocks
	uint32_t command_crc_errors;	// Found by the card
	uint32_t write_crc_errors;
	uint32_t damaged_reads;
	uint32_t bus_violations;		// The SPI bus was used while a DMA transfer was running
	uint32_t bad_commands;			// Commands a card would not expect at that moment
	uint32_t inits;
} Sim_Card_Stats;

extern Sim_Faults sim_faults;
extern Sim_Card_Stats sim_card;
extern bool sim_card_present;
extern float sim_supply_volts;
extern float sim_current;
extern float sim_energy;
extern uint8_t *sim_disk;

// disk_path: a disk image file that keeps its data, or NULL for an empty disk in memory.
// Returns true if the disk is new and must be formatted.
bool Sim_Init(const char *disk_path, uint32_t sectors);
void Sim_Seed(uint32_t seed);				// Otherwise every run gets the same session IDs
void Sim_Set_Rtc(int64_t epoch_s, bool valid);
uint64_t Sim_Now_Us();
extern void (*sim_tick)();					// Called on every 20 Hz tick, for example to send CAN frames
void Sim_Run_Ms(uint32_t ms);				// Runs the panel's main loop
bool Sim_Push_Frame(uint32_t id, uint8_t dlc, const uint8_t *data);

void Sim_Usb_Open();						// The host opens the port (DTR rises)
void Sim_Usb_Close();
void Sim_Usb_Unplug();
void Sim_Usb_Plug();
void Sim_Usb_Send(const uint8_t *data, uint32_t len);
uint32_t Sim_Usb_Receive(uint8_t *data, uint32_t max);	// Takes what the panel has sent
extern bool sim_usb_host_reads;				// False: the host stopped reading

#endif
