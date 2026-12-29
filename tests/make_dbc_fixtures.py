# /// script
# dependencies = ["cantools==46.0.0"]
# ///
"""Writes tests/fixtures/dbc_decoded.json: random frames, decoded by cantools, for the web app's tests.

Run it after a change of the DBC files: uv run tests/make_dbc_fixtures.py
"""

import json
import math
import random
from pathlib import Path

import cantools

TESTS = Path(__file__).parent
FRAMES_PER_MESSAGE = 12
EXTENDED = 0x80000000


def random_frames(message, rng):
    """All bits clear, all set, and random ones. Some are shorter than the DBC says."""
    yield bytes(message.length)
    yield b"\xff" * message.length
    for i in range(FRAMES_PER_MESSAGE - 2):
        yield rng.randbytes(message.length if i % 4 else rng.randrange(message.length))


def main():
    result = []
    rng = random.Random(1)
    for path in ("samples/SZElectron_2027.dbc", "fixtures/synthetic.dbc"):
        database = cantools.database.load_file(TESTS / path, encoding="cp1252", strict=False)
        frames = []
        for message in database.messages:
            if message.length == 0:
                continue
            used = {s.name for s in message.signals if s.scale != 0 and not s.multiplexer_ids}
            for data in random_frames(message, rng):
                try:
                    values = message.decode(data, decode_choices=False, allow_truncated=True)
                except (cantools.database.DecodeError, KeyError):
                    continue  # An unknown multiplexer value
                values = {name: value for name, value in values.items() if name in used}
                if all(math.isfinite(value) for value in values.values()):
                    can_id = message.frame_id | (EXTENDED if message.is_extended_frame else 0)
                    frames.append({"id": can_id, "hex": data.hex(), "values": values})
        result.append({"dbc": path, "frames": frames})
    text = ",\n".join(json.dumps(entry).replace('{"id"', '\n{"id"') for entry in result)
    (TESTS / "fixtures/dbc_decoded.json").write_text(f"[{text}]\n")


if __name__ == "__main__":
    main()
