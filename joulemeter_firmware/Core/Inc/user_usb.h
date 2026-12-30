/*
 * user_usb.h
 *
 *  USB link to the web app (AGENTS.md section 3): requests, live streams and file
 *  downloads over the CDC serial port. The protocol itself is in user_usbproto.c.
 */

#ifndef INC_USER_USB_H_
#define INC_USER_USB_H_

#include <stdint.h>
#include <stdbool.h>
#include "user_can.h"
#include "user_logfmt.h"

// Main loop only
void User_USB_Init();
void User_USB_Poll();
// True while the main loop has USB work to do, so it must not sleep.
bool User_USB_IsBusy();
bool User_USB_IsDownloading();

// Copies for the live streams. They do nothing unless the web app asked for the stream.
void User_USB_StreamCanFrame(const User_CAN_Frame *frame);
void User_USB_StreamCanError(uint64_t timestamp_us, const LogFmt_CanError *error);
void User_USB_StreamDropped(uint32_t count);
void User_USB_StreamLive(uint64_t time_us, float voltage, float current, float power, float energy);

// Called by the logger before it deletes a file. Ends a download of that file.
void User_USB_OnFileDelete(const char *name);

// Called from the USB interrupt by usbd_cdc_if.c
void User_USB_OnConnect();
// Returns true if the endpoint can take the next packet now. Otherwise User_USB_Poll arms it later.
bool User_USB_OnReceive(const uint8_t *data, uint32_t len);
void User_USB_OnLineState(uint16_t line_state);

#endif /* INC_USER_USB_H_ */
