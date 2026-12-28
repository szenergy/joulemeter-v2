# Host-side unit tests for the pure C firmware modules. Run with `make` in this folder.

FW = ../joulemeter_firmware/Core
CFLAGS = -std=gnu11 -Wall -Wextra -Werror -g -I$(FW)/Inc
# `make SANITIZE=1` needs the libasan and libubsan packages
ifdef SANITIZE
CFLAGS += -fsanitize=address,undefined
endif

all: test_logfmt test_usbproto test_decode

test_logfmt: test_logfmt.c $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ test_logfmt.c $(FW)/Src/user_logfmt.c
	./test_logfmt

test_usbproto: test_usbproto.c $(FW)/Src/user_usbproto.c $(FW)/Inc/user_usbproto.h $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ test_usbproto.c $(FW)/Src/user_usbproto.c $(FW)/Src/user_logfmt.c
	./test_usbproto

# End to end: a sample log written by the firmware's C format module, read by the Python decoder.
DECODE = python3 ../tools/jmlog_decode.py
test_decode: make_sample_log ../tools/jmlog_decode.py
	./make_sample_log sample.bin
	$(DECODE) sample.bin > decoded.txt 2> decoded_events.txt
	$(DECODE) --csv sample.bin >> decoded.txt 2>> decoded_events.txt
	cat decoded_events.txt >> decoded.txt
	diff -u expected_decode.txt decoded.txt
	@echo "Decoder test passed"

make_sample_log: make_sample_log.c $(FW)/Src/user_logfmt.c $(FW)/Inc/user_logfmt.h
	$(CC) $(CFLAGS) -o $@ make_sample_log.c $(FW)/Src/user_logfmt.c

clean:
	rm -f test_logfmt test_usbproto make_sample_log sample.bin decoded.txt decoded_events.txt

.PHONY: all clean test_logfmt test_usbproto test_decode
