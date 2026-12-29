import { expect, test } from "bun:test";
import decoded from "../../tests/fixtures/dbc_decoded.json";
import { DbcError, dbcBytesToText, decodeSignal, formatSignal, parseDbc, type Dbc } from "../src/core/dbc.ts";

const TESTS = `${import.meta.dir}/../../tests`;
const load = async (path: string) => parseDbc(dbcBytesToText(await Bun.file(`${TESTS}/${path}`).bytes()));
const car = await load("samples/SZElectron_2027.dbc");
const synthetic = await load("fixtures/synthetic.dbc");

const signalOf = (dbc: Dbc, id: number, name: string) => dbc.messages.get(id)!.signals.find((s) => s.name === name)!;
const line = (rest: string, more = "") => `BO_ 1 A: 8 X\n SG_ S ${rest}\n${more}`;

for (const { dbc: path, frames } of decoded) {
  test(`${path} decodes the same as with cantools`, () => {
    const dbc = path.includes("synthetic") ? synthetic : car;
    expect(new Set(dbc.messages.keys())).toEqual(new Set(frames.map(({ id }) => id)));
    for (const { id, hex, values } of frames) {
      const data = Uint8Array.fromHex(hex);
      const mine = new Map(dbc.messages.get(id)!.signals.flatMap((s) => {
        const value = decodeSignal(s, data);
        return value === null ? [] : [[s.name, value] as const];
      }));
      expect([...mine.keys()].sort()).toEqual(Object.keys(values).sort());
      for (const [name, value] of Object.entries(values)) {
        const difference = Math.abs(mine.get(name)! - value);
        if (difference > Math.abs(value) * 1e-12 + 1e-12) throw new Error(`0x${id.toString(16)} ${hex} ${name}: ${mine.get(name)} instead of ${value}`);
      }
    }
  });
}

test("the car's DBC needs no warnings, and reserved bits are left out", () => {
  expect(car.warnings).toEqual([]);
  expect(car.messages.get(512)!.signals.map((s) => s.name)).toEqual(["WheelSpeed", "WheelDirection"]);
});

test("values are not longer than the factor's decimals", () => {
  const voltage = signalOf(car, 0x350, "JouleMeter_Voltage");
  for (let raw = 0; raw < 65536; raw++) {
    const value = decodeSignal(voltage, Uint8Array.of(0, 0, 0, raw >> 8, raw & 0xff, 0, 0, 0))!;
    if (String(value).length > 6) throw new Error(`${raw} gives ${value}`);
  }
});

test("units, value names and multiplexed signals", () => {
  const data = Uint8Array.of(100, 0, 0, 0, 0, 0x0f, 0, 0);
  expect(formatSignal(signalOf(synthetic, 256, "Coolant"), data)).toBe("10.0 °C");
  const gear = signalOf(synthetic, 256, "Gear");
  expect(formatSignal(gear, data)).toBe("Reverse");
  expect(formatSignal(gear, Uint8Array.of(0, 0, 0, 0, 0, 1))).toBe("First; low");
  expect(formatSignal(gear, Uint8Array.of(0, 0, 0, 0, 0, 2))).toBe("2");
  expect(formatSignal(gear, Uint8Array.of(0))).toBeNull();
  expect(synthetic.messages.get(261)!.signals.map((s) => s.name)).toEqual(["Selector", "Always"]);
  expect(synthetic.warnings).toEqual(["Multiplexed signals are not decoded: First, Second."]);
  const float = signalOf(synthetic, 257, "FloatLittle");
  const bytes = new Uint8Array(new Float32Array([48.1, 0]).buffer);
  expect(formatSignal(float, bytes)).toBe("48.1 V");
});

test("broken files are refused, with the line", () => {
  expect(() => parseDbc("time,value\n1,2\n")).toThrow(DbcError);
  expect(() => parseDbc(line(": 0|8@1+ (1;0) [0|0] \"\" X"))).toThrow("Line 2");
  expect(() => parseDbc(line(": 0|8@1+ (1,0) [0|0]"))).toThrow(DbcError);
  expect(() => parseDbc(line(": 0|8@2+ (1,0) [0|0] \"\" X"))).toThrow("0 or 1");
});

test("signals that cannot be decoded are left out with a warning", () => {
  for (const bits of ["60|8@1+", "7|65@0+", "56|16@0-", "64|1@1+"]) {
    const dbc = parseDbc(line(`: ${bits} (1,0) [0|0] "" X`));
    expect(dbc.messages.get(1)!.signals).toEqual([]);
    expect(dbc.warnings.length).toBe(1);
  }
  const float = parseDbc(line(': 0|16@1- (1,0) [0|0] "" X', "SIG_VALTYPE_ 1 S : 1;\n"));
  expect(float.messages.get(1)!.signals).toEqual([]);
  expect(float.warnings.length).toBe(1);
});
