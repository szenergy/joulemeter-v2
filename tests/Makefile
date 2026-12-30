# Host-side unit tests for the pure C firmware modules. Run with `make` in this folder.

FW = ../joulemeter_firmware/Core
CFLAGS = -std=gnu11 -Wall -Wextra -Werror -g -I$(FW)/Inc
# `make SANITIZE=1` needs the libasan and libubsan packages
ifdef SANITIZE
CFLAGS += -fsanitize=address,undefined
endif

all: test_logfmt test_usbproto test_dbcsignal test_decode test_panel test_fixtures sim_panel

test_logfmt: test_logfmt.c $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ test_logfmt.c $(FW)/Src/user_logfmt.c
	./test_logfmt

test_usbproto: test_usbproto.c $(FW)/Src/user_usbproto.c $(FW)/Inc/user_usbproto.h $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ test_usbproto.c $(FW)/Src/user_usbproto.c $(FW)/Src/user_logfmt.c
	./test_usbproto

test_dbcsignal: test_dbcsignal.c $(FW)/Src/user_dbcsignal.c $(FW)/Inc/user_dbcsignal.h samples/SZElectron_2027.dbc
	$(CC) $(CFLAGS) -o $@ test_dbcsignal.c $(FW)/Src/user_dbcsignal.c -lm
	./test_dbcsignal

# End to end: a sample log written by the firmware's C format module, read by the Python decoder.
DECODE = python3 ../tools/jmlog_decode.py
test_decode: make_sample_log ../tools/jmlog_decode.py
	./make_sample_log sample.jmlog
	$(DECODE) sample.jmlog > decoded.txt 2> decoded_events.txt
	$(DECODE) --csv sample.jmlog >> decoded.txt 2>> decoded_events.txt
	cat decoded_events.txt >> decoded.txt
	diff -u expected_decode.txt decoded.txt
	@echo "Decoder test passed"

make_sample_log: make_sample_log.c $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ make_sample_log.c $(FW)/Src/user_logfmt.c

# The firmware's SD, logger and USB code on a simulated panel (sim/), with a simulated SD card and USB host.
FATFS = ../joulemeter_firmware/FATFS
FATFS_SRC = ../joulemeter_firmware/Middlewares/Third_Party/FatFs/src
SIM_FLAGS = -std=gnu11 -Wall -g -O1 -Isim -I$(FW)/Inc -I$(FATFS)/App -I$(FATFS)/Target -isystem $(FATFS_SRC) -include sim/stm32l4xx_hal.h
SIM_SRC = sim/sim.c $(addprefix $(FW)/Src/,user_sd.c user_files.c user_dbc.c user_dbcsignal.c user_mileage.c user_panelfile.c user_logger.c user_usb.c user_usbproto.c user_logfmt.c) \
	$(FATFS)/App/fatfs.c $(FATFS)/Target/user_diskio.c $(addprefix $(FATFS_SRC)/,ff.c diskio.c ff_gen_drv.c option/ccsbcs.c)
SIM_HEADERS = $(wildcard sim/*.h $(FW)/Inc/*.h)
test_panel: test_panel.c $(SIM_SRC) $(SIM_HEADERS)
	$(CC) $(SIM_FLAGS) -o $@ test_panel.c $(SIM_SRC) -lm
	./test_panel

# The simulated panel as a program, for the web app (`bun run sim` in webapp/).
sim_panel: sim/sim_panel.c $(SIM_SRC) $(SIM_HEADERS)
	$(CC) $(SIM_FLAGS) -o $@ sim/sim_panel.c $(SIM_SRC) -lm

# Test data for the web app, written by the firmware's C code. Committed, so the web app can be built without a C compiler.
make_usb_packets: make_usb_packets.c $(FW)/Src/user_usbproto.c $(FW)/Inc/user_usbproto.h $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ make_usb_packets.c $(FW)/Src/user_usbproto.c $(FW)/Src/user_logfmt.c

fixtures: make_sample_log make_usb_packets
	./make_sample_log fixtures/sample_log.jmlog
	./make_usb_packets > fixtures/usb_packets.json

test_fixtures: make_sample_log make_usb_packets
	./make_sample_log sample.jmlog
	./make_usb_packets > usb_packets.json
	cmp sample.jmlog fixtures/sample_log.jmlog && cmp usb_packets.json fixtures/usb_packets.json \
		|| { echo "The C code changed its format: run 'make fixtures', then update the web app"; exit 1; }
	@echo "Fixtures are up to date"

clean:
	rm -f test_panel sim_panel make_usb_packets usb_packets.json test_logfmt test_usbproto test_dbcsignal make_sample_log sample.jmlog decoded.txt decoded_events.txt

.PHONY: all clean fixtures test_logfmt test_usbproto test_dbcsignal test_decode test_panel test_fixtures
