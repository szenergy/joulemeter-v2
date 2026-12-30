/*
 * user_dbcsignal.h
 *
 *  Finds the signal that a DBC file marks as the vehicle speed, and decodes it from CAN frames.
 *  The mark is an attribute of the signal: BA_ "JoulemeterValue" SG_ <message> <signal> with the
 *  enum value "VehicleSpeed". Pure C without HAL, so the host unit tests use the same code.
 */

#ifndef INC_USER_DBCSIGNAL_H_
#define INC_USER_DBCSIGNAL_H_

#include <stdint.h>
#include <stdbool.h>

#define DBCSIGNAL_NAME_LEN	64U		// With the terminating NUL
#define DBCSIGNAL_LINE_LEN	256U

typedef struct {
	uint32_t id;				// Bit 31 is set for extended frames, as in DBC files and User_CAN_Frame
	uint8_t start_bit;
	uint8_t length;				// 1 to 32
	bool big_endian;			// Motorola: start_bit is the most significant bit
	bool is_signed;
	bool is_float;
	float factor;				// With the unit, so the result is in m/s
	float offset;
} DbcSignal;

typedef enum {
	DBCSIGNAL_FOUND,
	DBCSIGNAL_NOT_MARKED,		// No signal has the attribute
	DBCSIGNAL_UNSUPPORTED,		// Several marked signals, an unknown unit, multiplexed or over 32 bits
} DbcSignal_Result;

// The signal's definition comes before the mark, so the file is read twice.
typedef struct {
	bool second_pass;
	bool in_string;
	bool escaped;
	uint16_t line_fill;
	int32_t speed_enum_index;	// -1: not known
	uint32_t marked_count;
	uint32_t marked_id;
	char marked_name[DBCSIGNAL_NAME_LEN];
	bool in_marked_message;
	bool defined;
	bool unsupported;
	DbcSignal signal;
	char line[DBCSIGNAL_LINE_LEN];
} DbcSignal_Finder;

void DbcSignal_Begin(DbcSignal_Finder *finder);
void DbcSignal_Feed(DbcSignal_Finder *finder, const uint8_t *data, uint16_t len);
// After the first pass. False if a second one is not needed.
bool DbcSignal_BeginSecondPass(DbcSignal_Finder *finder);
// After the last pass.
DbcSignal_Result DbcSignal_Finish(DbcSignal_Finder *finder, DbcSignal *signal);

// In m/s. False if the frame is another one, or too short for the signal.
bool DbcSignal_Decode(const DbcSignal *signal, uint32_t id, uint8_t dlc, const uint8_t *data, float *value);

#endif /* INC_USER_DBCSIGNAL_H_ */
