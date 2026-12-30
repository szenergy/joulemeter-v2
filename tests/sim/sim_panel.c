// The simulated panel as a program, in real time. stdout is what the panel sends over USB.
// stdin takes messages: type (1 byte), length (u16, little-endian), payload:
//   D data for the panel    O port opened (DTR on)    C port closed (DTR off)
//   U USB unplugged         P USB plugged in          (the panel keeps its power)
//   V supply voltage        (text, for example "48")
//   R card inserted         ("1" or "0")
// Ending the program is a power cut: the disk image keeps what was written so far.
//
// Usage: sim_panel [--volts V] [--no-rtc] [--no-card] [disk image]

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "sim.h"
#include "fatfs.h"
#include "user_logfmt.h"
#include "user_logger.h"
#include "user_mileage.h"
#include "user_panelfile.h"
#include "user_usb.h"

#define NEW_DISK_SECTORS (512U * 2048U)		// 512 MB
#define CLUSTER_BYTES 4096U
#define ENERGY_CAN_ID 0x350U

static uint64_t Wall_Us() {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000U + (uint64_t)ts.tv_nsec / 1000U;
}

static void Put_Be(uint8_t *p, int32_t v, uint8_t bytes) {
	for (uint8_t i = 0; i < bytes; i++) p[i] = (uint8_t)((uint32_t)v >> (8U * (bytes - 1U - i)));
}

// The messages of tests/fixtures/car.dbc: a made-up car that drives laps.
static void Send_Car_Frames() {
	double t = (double)Sim_Now_Us() / 1e6;
	bool on = sim_supply_volts > 30.0F;
	double speed = on ? 28.0 + 8.0 * sin(t / 7.0) : 0.0;		// km/h

	sim_current = on ? (float)(4.0 + 6.0 * cos(t / 7.0)) : 0.0F;	// Negative while braking
	sim_energy += sim_supply_volts * sim_current * 0.05F;

	uint8_t d[8];
	Put_Be(d, (int32_t)(sim_energy * 10.0F), 3);
	Put_Be(d + 3, (int32_t)(sim_supply_volts * 1000.0F), 2);
	Put_Be(d + 5, (int32_t)(sim_current * 1000.0F), 3);
	User_Logger_LogOwnFrame(ENERGY_CAN_ID, d, 8);
	if (!on) return;

	memset(d, 0, sizeof d);
	Put_Be(d, (int32_t)(speed * 100.0), 2);
	d[2] = 0x01;	// Forward
	Sim_Push_Frame(0x200, 4, d);

	d[0] = sim_current > 0.0F ? (uint8_t)(sim_current * 20.0F) : 0U;
	d[1] = sim_current > 0.0F ? 0x00 : 0x01;
	Sim_Push_Frame(0x201, 2, d);

	Put_Be(d, 3700 + (int32_t)(200.0 * sin(t / 50.0)), 2);
	Put_Be(d + 2, 3900 + (int32_t)(200.0 * sin(t / 50.0)), 2);
	d[4] = (uint8_t)(25 + (int32_t)(10.0 * sin(t / 100.0)));
	Sim_Push_Frame(0x202, 5, d);

	Put_Be(d, (int32_t)(speed * 60.0), 4);
	Put_Be(d + 4, (int32_t)(sim_current * 10.0F), 2);
	Put_Be(d + 6, 400 + (int32_t)(80.0 * sin(t / 90.0)), 2);
	Sim_Push_Frame(0x300U | LOGFMT_ID_EXT, 8, d);

	Put_Be(d, (int32_t)(t * 10.0), 4);
	Put_Be(d + 4, (int32_t)(t * 2.0), 4);
	Sim_Push_Frame(0x301U | LOGFMT_ID_EXT, 8, d);
}

static void Handle_Message(uint8_t type, uint8_t *payload, uint16_t len) {
	char text[16] = { 0 };
	memcpy(text, payload, len < sizeof text - 1U ? len : sizeof text - 1U);
	switch (type) {
	case 'D': Sim_Usb_Send(payload, len); break;
	case 'O': Sim_Usb_Open(); break;
	case 'C': Sim_Usb_Close(); break;
	case 'U': Sim_Usb_Unplug(); break;
	case 'P': Sim_Usb_Plug(); break;
	case 'V': sim_supply_volts = strtof(text, NULL); break;
	case 'R': sim_card_present = text[0] == '1'; break;
	default: fprintf(stderr, "sim_panel: unknown message 0x%02X\n", type); exit(1);
	}
}

// Returns false at the end of stdin.
static bool Read_Input() {
	static uint8_t in[1U << 16];
	static size_t fill;
	struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };
	if (poll(&p, 1, 1) <= 0) return true;
	ssize_t n = read(STDIN_FILENO, in + fill, sizeof in - fill);
	if (n <= 0) return n < 0 && errno == EINTR;
	fill += (size_t)n;

	size_t pos = 0;
	while (fill - pos >= 3U) {
		uint16_t len = (uint16_t)(in[pos + 1U] | (in[pos + 2U] << 8));
		if (len > 1024U) { fprintf(stderr, "sim_panel: message too long\n"); exit(1); }
		if (fill - pos < 3U + len) break;
		Handle_Message(in[pos], in + pos + 3U, len);
		pos += 3U + len;
	}
	memmove(in, in + pos, fill - pos);
	fill -= pos;
	return true;
}

static void Write_Output() {
	static uint8_t out[1U << 16];
	uint32_t n;
	while ((n = Sim_Usb_Receive(out, sizeof out)) > 0U) {
		for (uint32_t done = 0; done < n;) {
			ssize_t w = write(STDOUT_FILENO, out + done, n - done);
			if (w < 0) exit(0);
			done += (uint32_t)w;
		}
	}
}

int main(int argc, char **argv) {
	const char *disk = NULL;
	bool rtc = true;
	sim_supply_volts = 48.0F;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--volts") == 0 && i + 1 < argc) sim_supply_volts = strtof(argv[++i], NULL);
		else if (strcmp(argv[i], "--no-rtc") == 0) rtc = false;
		else if (strcmp(argv[i], "--no-card") == 0) sim_card_present = false;
		else if (argv[i][0] != '-' && disk == NULL) disk = argv[i];
		else { fprintf(stderr, "Usage: %s [--volts V] [--no-rtc] [--no-card] [disk image]\n", argv[0]); return 2; }
	}

	Sim_Seed((uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16));
	if (Sim_Init(disk, NEW_DISK_SECTORS)) {
		static uint8_t work[4096];
		bool present = sim_card_present;
		sim_card_present = true;
		if (f_mkfs("", FM_FAT32, CLUSTER_BYTES, work, sizeof work) != FR_OK) { fprintf(stderr, "sim_panel: format failed\n"); return 1; }
		sim_card_present = present;
	}
	time_t now = time(NULL);
	struct tm local;
	localtime_r(&now, &local);
	Sim_Set_Rtc(rtc ? timegm(&local) - 3 : 946684800, rtc);		// 3 s late, or the RTC's default of 2000-01-01

	sim_tick = Send_Car_Frames;
	User_PanelFile_Init();
	User_Mileage_Init();
	User_Logger_Init();
	User_USB_Init();
	Sim_Usb_Plug();

	uint64_t wall_start = Wall_Us(), sim_start = Sim_Now_Us();
	while (Read_Input()) {
		uint64_t target = Wall_Us() - wall_start;
		while (Sim_Now_Us() - sim_start < target) {
			Sim_Run_Ms(1);
			Write_Output();
		}
	}
	return 0;
}
