# /// script
# dependencies = ["cantools==46.0.0"]
# ///
"""Writes tests/fixtures/car_{fixed,frames}.csv: the decoded exports of car_log.jmlog, for the web app's tests.

A second implementation on purpose, with cantools and tools/jmlog_decode.py:
uv run tests/make_table_fixtures.py
"""

import csv
import io
import subprocess
import sys
from datetime import datetime, timedelta
from decimal import Decimal
from pathlib import Path

import cantools

TESTS = Path(__file__).parent
FIXTURES = TESTS / "fixtures"
EXTENDED = 0x80000000
STEP = Decimal("0.05")


def number(value):
    return f"{value:.10f}".rstrip("0").rstrip(".") if value else "0"


def main():
    database = cantools.database.load_file(TESTS / "samples/SZElectron_2027.dbc", encoding="cp1252", strict=False)
    raw = subprocess.run(
        [sys.executable, TESTS.parent / "tools/jmlog_decode.py", "--csv", FIXTURES / "car_log.jmlog"], capture_output=True, text=True, check=True
    ).stdout
    records = [(Decimal(row["time_s"]), row) for row in csv.DictReader(io.StringIO(raw))]
    start = records[0][0]

    messages = sorted(database.messages, key=lambda m: m.frame_id | (EXTENDED if m.is_extended_frame else 0))
    columns = {}
    for message in messages:
        for line in message.signals:
            if line.scale != 0:
                unit = f"_[{line.unit}]" if line.unit else ""
                columns[message.name, line.name] = f"x{message.frame_id:X}_{line.name}{unit}"

    def values(row):
        extended = len(row["id"]) == 8
        for message in messages:
            if message.frame_id == int(row["id"], 16) and message.is_extended_frame == extended:
                decoded = message.decode(bytes.fromhex(row["data"]), decode_choices=False, allow_truncated=True)
                return {(message.name, name): number(value) for name, value in decoded.items() if (message.name, name) in columns}
        return None

    def write(name, rows):
        with open(FIXTURES / name, "w", newline="") as file:
            writer = csv.writer(file, lineterminator="\n")
            writer.writerow(["Time_[s]", "Date_Time", *columns.values()])
            for time, cells in rows:
                date = datetime(1970, 1, 1) + timedelta(microseconds=int(time * 1000000))
                writer.writerow([number(time - start), date.strftime("%Y-%m-%d %H:%M:%S.%f")[:-3], *(cells.get(key, "") for key in columns)])

    frames = [(time, cells) for time, row in records if row["type"] == "frame" and (cells := values(row)) is not None]
    write("car_frames.csv", frames)

    fixed = []
    held = {}
    waiting = list(frames)
    time = start
    while True:
        while waiting and waiting[0][0] <= time:
            held = held | waiting.pop(0)[1]
        fixed.append((time, held))
        if time >= records[-1][0]:
            break
        time += STEP
    write("car_fixed.csv", fixed)


if __name__ == "__main__":
    main()
