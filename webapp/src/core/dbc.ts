/** Reads the parts of a DBC file that are needed to decode frames, and decodes them. */

import { ID_EXTENDED } from "./logfmt.ts";

export class DbcError extends Error {}

export interface DbcSignal {
  name: string;
  unit: string;
  factor: number;
  offset: number;
  signed: boolean;
  /** Bits of an IEEE float, 0 for integers. */
  floatBits: 0 | 32 | 64;
  /** Decimals of the scaled value, null if they are not known (floats, and factors with very many digits). */
  decimals: number | null;
  /** Names of raw values, from VAL_. */
  valueNames: Map<number, string> | null;
  length: number;
  /** Where the bits are, least significant first. */
  parts: { byte: number; shift: number; mask: number; weight: number }[];
}

export interface DbcMessage {
  /** With ID_EXTENDED for extended frames. */
  id: number;
  name: string;
  signals: DbcSignal[];
}

export interface Dbc {
  messages: Map<number, DbcMessage>;
  warnings: string[];
}

/** Older tools write DBC files in Windows-1252, for example for "°C". */
export function dbcBytesToText(bytes: Uint8Array): string {
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder("windows-1252").decode(bytes);
  }
}

/** A name that the panel accepts: plain ASCII, and short enough for its messages. */
export function panelDbcName(name: string, maxLength: number): string {
  const base = name
    .replace(/\.dbc$/i, "")
    .normalize("NFD")
    .replace(/\p{Mn}/gu, "")
    .replace(/[^\w .()+-]/g, "_")
    .replace(/^[ .]+/, "")
    .slice(0, maxLength - 4)
    .trimEnd();
  return `${base || "car"}.dbc`;
}

interface Token {
  text: string;
  isString: boolean;
  startsLine: boolean;
  line: number;
}

function tokenize(text: string): Token[] {
  const tokens: Token[] = [];
  const pattern = /(\s+)|"((?:\\"|[^"])*)"|[A-Za-z_]\w*|[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?|\S/g;
  let line = 1;
  let startsLine = true;
  for (const match of text.matchAll(pattern)) {
    const [all, space, string] = match;
    if (space === undefined) {
      tokens.push({ text: string === undefined ? all : string.replaceAll('\\"', '"'), isString: string !== undefined, startsLine, line });
      startsLine = false;
    }
    const newLines = all.split("\n").length - 1;
    line += newLines;
    if (space !== undefined && newLines > 0) startsLine = true;
  }
  return tokens;
}

class Reader {
  private pos = 0;
  constructor(private readonly tokens: Token[]) {}

  get done(): boolean {
    return this.pos >= this.tokens.length;
  }
  peek(): Token | undefined {
    return this.tokens[this.pos];
  }
  next(what: string): Token {
    const token = this.tokens[this.pos++];
    if (!token) throw new DbcError(`The DBC file ends too early, in ${what}.`);
    return token;
  }
  fail(token: Token, what: string): never {
    throw new DbcError(`Line ${token.line} of the DBC file: expected ${what}, found "${token.text}".`);
  }
  expect(text: string): void {
    const token = this.next(`"${text}"`);
    if (token.isString || token.text !== text) this.fail(token, `"${text}"`);
  }
  word(what: string): string {
    const token = this.next(what);
    if (token.isString || !/^[A-Za-z_]/.test(token.text)) this.fail(token, what);
    return token.text;
  }
  numberText(what: string): string {
    const token = this.next(what);
    if (token.isString || !Number.isFinite(Number(token.text))) this.fail(token, what);
    return token.text;
  }
  number(what: string): number {
    return Number(this.numberText(what));
  }
  string(what: string): string {
    const token = this.next(what);
    if (!token.isString) this.fail(token, what);
    return token.text;
  }
  nextIsNumber(): boolean {
    const token = this.peek();
    return token !== undefined && !token.isString && /^\d/.test(token.text);
  }
}

export function parseDbc(text: string): Dbc {
  const messages = new Map<number, DbcMessage>();
  const warnings: string[] = [];
  const multiplexed: string[] = [];
  const reader = new Reader(tokenize(text));
  let message: DbcMessage | null = null;

  const findSignal = (id: number, name: string) => messages.get(id)?.signals.find((signal) => signal.name === name);

  while (!reader.done) {
    const token = reader.next("a statement");
    // Keywords inside a statement (CM_ SG_ …) do not start a line. The keyword list in NS_ has no numbers.
    if (token.isString || !token.startsLine) continue;
    if (token.text === "BO_" && reader.nextIsNumber()) {
      const id = reader.number("a message ID");
      const name = reader.word("a message name");
      reader.expect(":");
      reader.number("a message length");
      message = { id, name, signals: [] };
      if (name === "VECTOR__INDEPENDENT_SIG_MSG") continue; // Holds the signals that are in no message
      if (messages.has(id)) warnings.push(`There are two messages with the ID 0x${(id % ID_EXTENDED).toString(16).toUpperCase()}. Only the first one is used.`);
      else messages.set(id, message);
    } else if (token.text === "SG_" && message) {
      const { signal, isMultiplexed, problem } = readSignal(reader);
      if (isMultiplexed) multiplexed.push(signal.name);
      else if (problem) warnings.push(`${message.name}, ${signal.name}: ${problem}`);
      else if (signal.factor !== 0) message.signals.push(signal); // 0 marks reserved bits
    } else if (token.text === "VAL_" && reader.nextIsNumber()) {
      const signal = findSignal(reader.number("a message ID"), reader.word("a signal name"));
      const names = new Map<number, string>();
      while (reader.peek() && reader.peek()!.text !== ";" && !reader.peek()!.startsLine) names.set(reader.number("a value"), reader.string("a value name"));
      if (signal) signal.valueNames = names;
    } else if (token.text === "SIG_VALTYPE_" && reader.nextIsNumber()) {
      const signal = findSignal(reader.number("a message ID"), reader.word("a signal name"));
      if (reader.peek()?.text === ":") reader.expect(":");
      const type = reader.number("a value type");
      if (!signal || type === 0) continue;
      const floatBits = type === 1 ? 32 : 64;
      if (signal.length !== floatBits) warnings.push(`${signal.name}: a float signal with ${signal.length} bits is not supported.`);
      signal.floatBits = floatBits;
      signal.decimals = null;
    }
  }
  if (messages.size === 0) throw new DbcError("This is not a DBC file, or it has no messages.");
  for (const { signals } of messages.values()) {
    for (let i = signals.length - 1; i >= 0; i--) if (signals[i]!.floatBits && signals[i]!.floatBits !== signals[i]!.length) signals.splice(i, 1);
  }
  if (multiplexed.length > 0) warnings.push(`Multiplexed signals are not decoded: ${multiplexed.join(", ")}.`);
  return { messages, warnings };
}

function readSignal(reader: Reader): { signal: DbcSignal; isMultiplexed: boolean; problem: string | null } {
  const name = reader.word("a signal name");
  // "M" selects which of the "m0", "m1", … signals are in the frame, and is itself always there.
  const multiplexer = reader.peek()?.text === ":" ? "" : reader.word("a multiplexer");
  reader.expect(":");
  const start = reader.number("a start bit");
  reader.expect("|");
  const length = reader.number("a length");
  reader.expect("@");
  const order = reader.next("a byte order");
  if (order.text !== "0" && order.text !== "1") reader.fail(order, "0 or 1");
  const sign = reader.next("a sign");
  if (sign.text !== "+" && sign.text !== "-") reader.fail(sign, "+ or -");
  reader.expect("(");
  const factor = reader.numberText("a factor");
  reader.expect(",");
  const offset = reader.numberText("an offset");
  reader.expect(")");
  reader.expect("[");
  reader.number("a minimum");
  reader.expect("|");
  reader.number("a maximum");
  reader.expect("]");
  const unit = reader.string("a unit");

  const parts = bitParts(start, length, order.text === "1");
  return {
    signal: {
      name,
      unit,
      factor: Number(factor),
      offset: Number(offset),
      signed: sign.text === "-",
      floatBits: 0,
      decimals: decimalsOf(factor, offset),
      valueNames: null,
      length,
      parts: parts ?? [],
    },
    isMultiplexed: /^m\d/.test(multiplexer),
    problem: parts ? null : "its bits do not fit in a CAN frame.",
  };
}

/** Bits are numbered from the lowest one of byte 0. The start bit is the lowest one (Intel) or the highest one (Motorola). */
function bitParts(start: number, length: number, littleEndian: boolean): DbcSignal["parts"] | null {
  if (!Number.isInteger(start) || !Number.isInteger(length) || start < 0 || start > 63 || length < 1 || length > 64) return null;
  const parts: DbcSignal["parts"] = [];
  let byte = start >> 3;
  if (littleEndian) {
    for (let done = 0, bit = start & 7; done < length; byte++, bit = 0) {
      const count = Math.min(8 - bit, length - done);
      parts.push({ byte, shift: bit, mask: (1 << count) - 1, weight: 2 ** done });
      done += count;
    }
  } else {
    for (let left = length, top = start & 7; left > 0; byte++, top = 7) {
      const count = Math.min(top + 1, left);
      left -= count;
      parts.unshift({ byte, shift: top + 1 - count, mask: (1 << count) - 1, weight: 2 ** left });
    }
  }
  return byte > 8 ? null : parts;
}

function decimalsOf(...numbers: string[]): number | null {
  const decimals = numbers.map((text) => {
    const [mantissa = "", exponent = "0"] = text.toLowerCase().split("e");
    const fraction = (mantissa.split(".")[1] ?? "").replace(/0+$/, "");
    return Math.max(0, fraction.length - Number(exponent));
  });
  const max = Math.max(...decimals);
  return max <= 15 ? max : null;
}

const floatView = new DataView(new ArrayBuffer(8));

/** The number in the frame, before factor and offset. null if the frame is too short for the signal. */
export function rawValue(signal: DbcSignal, data: Uint8Array): number | null {
  const { parts, length, floatBits } = signal;
  for (const { byte } of parts) if (byte >= data.length) return null;
  if (length > 53) {
    let raw = 0n;
    for (const { byte, shift, mask, weight } of parts) raw += BigInt((data[byte]! >> shift) & mask) * BigInt(weight);
    if (floatBits) {
      floatView.setBigUint64(0, raw);
      return floatView.getFloat64(0);
    }
    return Number(signal.signed ? BigInt.asIntN(length, raw) : raw);
  }
  let raw = 0;
  for (const { byte, shift, mask, weight } of parts) raw += ((data[byte]! >> shift) & mask) * weight;
  if (floatBits) {
    floatView.setUint32(0, raw);
    return floatView.getFloat32(0);
  }
  return signal.signed && raw >= 2 ** (length - 1) ? raw - 2 ** length : raw;
}

/** Rounded to the decimals of the factor, so 3 × 0.1 is 0.3 and not 0.30000000000000004. */
export function scaleValue(signal: DbcSignal, raw: number): number {
  const { factor, offset, decimals } = signal;
  if (!decimals) return raw * factor + offset;
  const power = 10 ** decimals;
  const scaled = raw * Math.round(factor * power) + Math.round(offset * power);
  return Number.isSafeInteger(scaled) ? scaled / power : raw * factor + offset;
}

export function decodeSignal(signal: DbcSignal, data: Uint8Array): number | null {
  const raw = rawValue(signal, data);
  return raw === null ? null : scaleValue(signal, raw);
}

/** For the screen: the value's name if it has one, otherwise the number with a fixed number of decimals. */
export function formatSignal(signal: DbcSignal, data: Uint8Array): string | null {
  const raw = rawValue(signal, data);
  if (raw === null) return null;
  const name = signal.valueNames?.get(raw);
  if (name !== undefined) return name;
  const value = scaleValue(signal, raw);
  const text = signal.decimals === null ? String(Number(value.toPrecision(7))) : value.toFixed(signal.decimals);
  return signal.unit ? `${text} ${signal.unit}` : text;
}
