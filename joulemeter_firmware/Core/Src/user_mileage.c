/*
 * user_mileage.c
 */

#include <math.h>
#include <stdbool.h>
#include "main.h"
#include "user_mileage.h"
#include "user_dbc.h"
#include "user_dbcsignal.h"
#include "user_files.h"
#include "user_logger.h"
#include "user_panelfile.h"
#include "user_sd.h"
#include "user_usb.h"

// Without a speed frame for longer than this, the distance in between is not known and not counted.
#define MAX_GAP_US			1000000U
#define MAX_SPEED			100.0F		// m/s. Anything above is not a real speed
#define RETRY_INTERVAL_MS	1000U

typedef enum {
	READ_WAIT,			// For a mounted card
	READ_FIRST_PASS,
	READ_SECOND_PASS,
	READ_DONE,
} Read_State;

static User_Mileage_State state;
static DbcSignal speed_signal;
static bool has_last_speed;
static float last_speed;
static uint64_t last_speed_us;

static Read_State read_state;
static uint32_t dbc_version;
static User_File_Location location;
static uint32_t next_offset;
static bool retry_waiting;
static uint32_t retry_start_ms;
static DbcSignal_Finder finder;
static uint8_t sector_buf[USER_SD_SECTOR_SIZE];

void User_Mileage_Init() {
	state = USER_MILEAGE_NO_DBC;
	read_state = READ_WAIT;
}

static void Finish_Reading(User_Mileage_State new_state) {
	state = new_state;
	has_last_speed = false;
	read_state = READ_DONE;
}

static void Start_Retry_Wait() {
	read_state = READ_WAIT;
	retry_waiting = true;
	retry_start_ms = HAL_GetTick();
}

static void Start_Reading() {
	if (retry_waiting && HAL_GetTick() - retry_start_ms < RETRY_INTERVAL_MS) return;
	retry_waiting = false;
	dbc_version = User_DBC_GetVersion();
	uint8_t error = User_DBC_Locate(&location, NULL);
	if (error == USBPROTO_ERR_IO && !User_DBC_IsUnreadable()) {
		Start_Retry_Wait();
	} else if (error != 0U) {
		Finish_Reading(error == USBPROTO_ERR_NOT_FOUND ? USER_MILEAGE_NO_DBC : USER_MILEAGE_DBC_UNUSABLE);
	} else {
		DbcSignal_Begin(&finder);
		next_offset = 0;
		read_state = READ_FIRST_PASS;
	}
}

static void Finish_Pass() {
	if (read_state == READ_FIRST_PASS && DbcSignal_BeginSecondPass(&finder)) {
		next_offset = 0;
		read_state = READ_SECOND_PASS;
		return;
	}
	User_DBC_ForgetFailures();
	DbcSignal_Result result = DbcSignal_Finish(&finder, &speed_signal);
	Finish_Reading(result == DBCSIGNAL_FOUND ? USER_MILEAGE_READY
		: result == DBCSIGNAL_NOT_MARKED ? USER_MILEAGE_NOT_MARKED : USER_MILEAGE_UNSUPPORTED);
}

void User_Mileage_Poll() {
	// The last signal stays in use without a card, and until the new file has been read.
	if (!User_Logger_IsMounted()) {
		if (!User_SD_IsPresent()) User_DBC_ForgetFailures();
		read_state = READ_WAIT;
		retry_waiting = false;
		return;
	}
	if (read_state != READ_WAIT && dbc_version != User_DBC_GetVersion()) read_state = READ_WAIT;
	if (read_state == READ_DONE || User_Logger_IsBusy() || User_PanelFile_IsWriting()) return;
	if (User_USB_IsDownloading()) return;		// Each read would interrupt it
	if (read_state == READ_WAIT) {
		Start_Reading();
		return;
	}

	uint32_t left = location.size - next_offset;
	uint16_t len = (uint16_t)(left < USER_SD_SECTOR_SIZE ? left : USER_SD_SECTOR_SIZE);
	if (!User_DBC_ReadSector(&location, next_offset / USER_SD_SECTOR_SIZE, sector_buf)) {
		Start_Retry_Wait();
		return;
	}
	DbcSignal_Feed(&finder, sector_buf, len);
	next_offset += len;
	if (next_offset >= location.size) Finish_Pass();
}

void User_Mileage_OnCanFrame(const User_CAN_Frame *frame) {
	float speed;
	if (state != USER_MILEAGE_READY || !DbcSignal_Decode(&speed_signal, frame->id, frame->dlc, frame->data, &speed)) return;
	speed = fabsf(speed);			// Driving backwards counts too
	if (!(speed <= MAX_SPEED)) {	// Also true for NaN
		has_last_speed = false;
		return;
	}

	uint64_t interval_us = frame->timestamp_us - last_speed_us;
	if (has_last_speed && interval_us <= MAX_GAP_US) {
		uint32_t distance_um = (uint32_t)((last_speed + speed) * 0.5F * (float)(uint32_t)interval_us + 0.5F);
		if (distance_um > 0U) User_PanelFile_AddDistance(distance_um);
	}
	has_last_speed = true;
	last_speed = speed;
	last_speed_us = frame->timestamp_us;
}

User_Mileage_State User_Mileage_GetState() {
	return state;
}
