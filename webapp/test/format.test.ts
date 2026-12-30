import { expect, test } from "bun:test";
import { formatKm, parseKm } from "../src/format.ts";

test("mileage is shown and read in km", () => {
  expect(formatKm(1_234_567)).toBe("1234.6 km");
  for (const [text, metres] of [["0", 0], [" 12.5 km ", 12_500], ["1234,567", 1_234_567], ["7.", 7000], ["", null], ["-5", null], ["1 000", null], ["1.000,5", null], ["12 miles", null], ["5000000", null]] as const) {
    expect(parseKm(text)).toBe(metres);
  }
});
