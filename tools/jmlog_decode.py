#!/usr/bin/env python3
"""Converts joulemeter SD logs (log_*.jmlog) to candump text or CSV.

    python3 jmlog_decode.py [--csv] log_20261216_143005.jmlog [more files ...]

Each file is decoded on its own. Damaged blocks are skipped and counted.
The records are sorted by the time since power-up (frames taken from the panel's RX buffer can be
logged slightly out of order), so setting the clock never changes their order.
The last valid clock reading in the file (session or time-set record) then gives the wall-clock time
of all records, also of those before it. The RTC's time is used as it is, without a time zone.
Without any valid clock reading, the times are seconds since power-up.
In candump output, events other than CAN frames are printed to stderr.
Extended IDs are printed with 8 hex digits, standard IDs with 3.

The format is defined in joulemeter_firmware/Core/Src/user_logfmt.c (see also AGENTS.md section 2).
"""

import argparse
import calendar
import struct
import sys
import zlib

BLOCK_SIZE = 512
HEADER_SIZE = 24
CRC_OFFSET = BLOCK_SIZE - 4
PAYLOAD_SIZE = CRC_OFFSET - HEADER_SIZE
MAGIC = 0x474C4D4A  # "JMLG"
VERSION = 1
ID_EXTENDED = 0x80000000

REC_CAN_FRAME = 0x01
REC_SESSION = 0x02
REC_CAN_ERROR = 0x03
REC_DROPPED = 0x04
REC_TIME_SET = 0x05

HEADER = struct.Struct("<IBBHIIQ")  # magic, version, flags, used bytes, session ID, sequence, base timestamp
RECORD_HEAD = struct.Struct("<BBi")  # type, length, timestamp offset (part of the length)
DATETIME = struct.Struct("<HBBBBBHH")  # year, month, day, hour, minute, second, subsec_num, subsec_den
UID = struct.Struct("<3I")
SESSION_SIZE = 7 + DATETIME.size + UID.size

# The STM32 CRC unit computes CRC-32/MPEG-2, which is zlib's CRC-32 without the bit reflection
# and the final XOR. Reflecting the input bytes and the result lets zlib do the work at C speed.
_REVERSED_BYTES = bytes(int(f"{i:08b}"[::-1], 2) for i in range(256))


def crc32_mpeg2(data):
    crc = zlib.crc32(data.translate(_REVERSED_BYTES)) ^ 0xFFFFFFFF
    return int(f"{crc:032b}"[::-1], 2)


def block_is_valid(block, session_id, seq):
    magic, _, _, used, sid, block_seq, _ = HEADER.unpack_from(block)
    (crc,) = struct.unpack_from("<I", block, CRC_OFFSET)
    return (magic == MAGIC and sid == session_id and block_seq == seq and used <= PAYLOAD_SIZE
            and crc == crc32_mpeg2(block[:CRC_OFFSET]))


def records(block):
    """Yields (type, timestamp_us, payload) and stops at the first malformed record."""
    _, _, _, used, _, _, base_us = HEADER.unpack_from(block)
    pos = 0
    while pos + 2 <= used:
        rec_type, length = block[HEADER_SIZE + pos], block[HEADER_SIZE + pos + 1]
        if length < 4 or pos + 2 + length > used:
            return
        _, _, offset = RECORD_HEAD.unpack_from(block, HEADER_SIZE + pos)
        start = HEADER_SIZE + pos + RECORD_HEAD.size
        yield rec_type, base_us + offset, block[start:start + length - 4]
        pos += 2 + length


def epoch_us(dt):
    year, month, day, hour, minute, second, subsec_num, subsec_den = dt
    us = calendar.timegm((year, month, day, hour, minute, second)) * 1_000_000
    if subsec_den:
        us += subsec_num * 1_000_000 // subsec_den
    return us


def format_time(time_us):
    return f"{time_us // 1_000_000}.{time_us % 1_000_000:06d}"


def describe_event(rec_type, payload, csv):
    """Returns (CSV type, text), or None if the payload is too short."""
    if rec_type == REC_SESSION and len(payload) >= SESSION_SIZE:
        firmware, chunk, flags = struct.unpack_from("<IHB", payload)
        panel = "".join(f"{word:08X}" for word in UID.unpack_from(payload, 7 + DATETIME.size))
        rtc = "valid" if flags & 0x01 else "not set"
        return "session", (f"firmware {firmware} chunk {chunk} rtc {rtc} panel {panel}" if csv
                           else f"session: firmware {firmware}, chunk {chunk}, rtc {rtc}, panel {panel}")
    if rec_type == REC_DROPPED and len(payload) >= 4:
        (count,) = struct.unpack_from("<I", payload)
        return "dropped", (f"{count}" if csv else f"dropped {count} records")
    if rec_type == REC_CAN_ERROR and len(payload) >= 5:
        esr, flags = struct.unpack_from("<IB", payload)
        states = "".join(name for bit, name in ((0x1, " warning"), (0x2, " passive"), (0x4, " bus-off")) if esr & bit)
        if flags & 0x01:
            states += " new-errors"
        tec, rec, lec = (esr >> 16) & 0xFF, esr >> 24, (esr >> 4) & 0x7
        return "can_error", (f"esr 0x{esr:08X} tec {tec} rec {rec} lec {lec}{states}" if csv
                             else f"can error: esr 0x{esr:08X}, tec {tec}, rec {rec}, lec {lec}{states}")
    if rec_type == REC_TIME_SET and len(payload) >= DATETIME.size:
        year, month, day, hour, minute, second, _, _ = DATETIME.unpack_from(payload)
        text = f"{year:04d}-{month:02d}-{day:02d} {hour:02d}:{minute:02d}:{second:02d}"
        return "time_set", (text if csv else f"time set to {text}")
    return "unknown", (f"type 0x{rec_type:02X}" if csv else f"unknown record type 0x{rec_type:02X}")


def format_id(can_id):
    return f"{can_id & ~ID_EXTENDED:08X}" if can_id & ID_EXTENDED else f"{can_id:03X}"


def parse_can_frame(payload):
    if len(payload) < 5:
        return None
    can_id, dlc = struct.unpack_from("<IB", payload)
    if dlc > 8 or len(payload) != 5 + dlc:
        return None
    return can_id, payload[5:5 + dlc]


def decode_file(path, csv):
    with open(path, "rb") as f:
        data = f.read()

    blocks = len(data) // BLOCK_SIZE
    session_id = HEADER.unpack_from(data)[4] if blocks else 0
    if blocks == 0 or not block_is_valid(data[:BLOCK_SIZE], session_id, 0):
        print(f"{path}: not a joulemeter log (block 0 is invalid)", file=sys.stderr)
        return False

    if data[4] != VERSION:
        print(f"{path}: log format version {data[4]} is not supported", file=sys.stderr)
        return False

    entries = []
    wall_offset_us = 0  # Added to the power-up timestamps
    valid = last_valid = 0
    for index in range(blocks):
        block = data[index * BLOCK_SIZE:(index + 1) * BLOCK_SIZE]
        # The end of a file that was not trimmed holds old data with other session IDs.
        if not block_is_valid(block, session_id, index):
            continue
        valid += 1
        last_valid = index
        for rec_type, timestamp_us, payload in records(block):
            if rec_type == REC_SESSION and len(payload) >= SESSION_SIZE and payload[6] & 0x01:
                wall_offset_us = epoch_us(DATETIME.unpack_from(payload, 7)) - timestamp_us
            elif rec_type == REC_TIME_SET and len(payload) >= DATETIME.size:
                wall_offset_us = epoch_us(DATETIME.unpack_from(payload)) - timestamp_us
            entries.append((timestamp_us, rec_type, payload))
    damaged = last_valid + 1 - valid
    print(f"{path}: {valid} valid blocks of {blocks}, {damaged} damaged, session 0x{session_id:08X}", file=sys.stderr)

    entries.sort(key=lambda entry: entry[0])  # Stable: equal times keep the logged order
    for timestamp_us, rec_type, payload in entries:
        time_us = timestamp_us + wall_offset_us
        if rec_type == REC_CAN_FRAME:
            frame = parse_can_frame(payload)
            if frame is None:
                continue
            can_id, frame_data = frame
            if csv:
                print(f"{format_time(time_us)},frame,{format_id(can_id)},{len(frame_data)},{frame_data.hex().upper()},")
            else:
                print(f"({format_time(time_us)}) can0 {format_id(can_id)}#{frame_data.hex().upper()}")
        else:
            kind, text = describe_event(rec_type, payload, csv)
            if csv:
                print(f"{format_time(time_us)},{kind},,,,{text}")
            else:
                print(f"# {format_time(time_us)} {text}", file=sys.stderr)
    return True


def main():
    parser = argparse.ArgumentParser(description="Convert joulemeter SD logs to candump text or CSV.")
    parser.add_argument("--csv", action="store_true", help="write CSV instead of candump text")
    parser.add_argument("files", nargs="+", help="log_*.jmlog files, decoded one after the other")
    args = parser.parse_args()

    if args.csv:
        print("time_s,type,id,dlc,data,info")
    ok = all([decode_file(path, args.csv) for path in args.files])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
