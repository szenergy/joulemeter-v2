import { expect, test } from "bun:test";
import fixtures from "../../tests/fixtures/usb_packets.json";
import { concatBytes } from "../src/core/bytes.ts";
import * as logfmt from "../src/core/logfmt.ts";
import * as proto from "../src/core/usbproto.ts";

const { constants } = fixtures;
type Fields = Record<string, any>;
const packets = new Map(fixtures.packets.map((p) => [p.name, { ...p, bytes: Uint8Array.fromHex(p.hex) }]));

function parsed(name: string): proto.Packet {
  const result = new proto.PacketParser().feed(packets.get(name)!.bytes);
  expect(result.length).toBe(1);
  return result[0]!;
}

test("the numbers are the same as in the firmware", () => {
  const upper = (name: string) => name.replace(/[A-Z]/g, (c) => `_${c}`).toUpperCase();
  const mine: Record<string, number> = {
    USBPROTO_MAGIC: proto.HELLO_MAGIC,
    USBPROTO_VERSION_MAJOR: proto.VERSION_MAJOR,
    USBPROTO_REPLY: proto.REPLY,
    USBPROTO_NAME_MAX: proto.NAME_MAX,
    USBPROTO_MAX_PAYLOAD: proto.MAX_PAYLOAD,
    USBPROTO_DBC_BLOCK_SIZE: proto.DBC_BLOCK_SIZE,
    USBPROTO_DBC_MAX_SIZE: proto.DBC_MAX_SIZE,
    USBPROTO_STREAM_CAN: proto.StreamMask.can,
    USBPROTO_STREAM_LIVE: proto.StreamMask.live,
    USBPROTO_READ_IO_ERROR: proto.ReadResult.ioError,
    LOGFMT_BLOCK_SIZE: logfmt.BLOCK_SIZE,
    LOGFMT_VERSION: logfmt.FORMAT_VERSION,
    LOGFMT_ID_EXT: logfmt.ID_EXTENDED,
  };
  for (const [name, value] of Object.entries(proto.MessageType)) mine[`USBPROTO_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(proto.ErrorCode)) mine[`USBPROTO_ERR_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(proto.CardState)) mine[`USBPROTO_CARD_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(proto.LogState)) mine[`USBPROTO_LOG_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(proto.MileageState)) mine[`USBPROTO_MILEAGE_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(proto.ReadResult)) mine[`USBPROTO_READ_${upper(name)}`] = value;
  for (const [name, value] of Object.entries(logfmt.RecordType)) mine[`LOGFMT_REC_${upper(name)}`] = value;

  // Only the panel needs these.
  const unused = ["USBPROTO_VERSION_MINOR", "USBPROTO_MAX_REQUEST_PAYLOAD", "USBPROTO_LIST_MAX_ENTRIES", "USBPROTO_READ_BLOCKS_PER_PACKET"];
  const firmware = Object.fromEntries(Object.entries(constants).filter(([name]) => !unused.includes(name)));
  expect(mine).toEqual(firmware);
});

test("requests have exactly the bytes the firmware expects", () => {
  const payloads: Record<string, (f: Fields) => Uint8Array | undefined> = {
    hello: () => undefined,
    getStatus: () => undefined,
    setTime: (f) => proto.setTimePayload(f as logfmt.DateTime),
    listFiles: (f) => proto.listFilesPayload(f.startIndex),
    readFile: (f) => proto.readFilePayload(f.name, f.firstBlock, f.blockCount),
    cancel: (f) => proto.bytePayload(f.value),
    sync: () => undefined,
    stream: (f) => proto.bytePayload(f.value),
    logStart: () => undefined,
    logStop: () => undefined,
    dbcInfo: () => undefined,
    dbcRead: (f) => proto.dbcReadPayload(f.block),
    dbcWriteStart: (f) => proto.dbcWriteStartPayload(f as proto.DbcInfo),
    setName: (f) => proto.setNamePayload(f.name),
    setMileage: (f) => proto.setMileagePayload(f.metres),
    dbcWrite: (f) => proto.dbcWritePayload(f.block, Uint8Array.from(f.data)),
  };
  const requests = fixtures.packets.filter((p) => p.type < proto.MessageType.canBatch);
  expect(requests.map((p) => p.name).sort()).toEqual(Object.keys(payloads).sort());
  for (const p of requests) {
    const bytes = proto.encodePacket(p.type, p.requestId, payloads[p.name]!(p.fields));
    expect({ name: p.name, hex: bytes.toHex() }).toEqual({ name: p.name, hex: p.hex });
  }
});

test("replies and stream messages are read correctly", () => {
  const plain = (value: unknown) => JSON.parse(JSON.stringify(value, (_, v) => (v instanceof Uint8Array ? [...v] : v)));
  const parsers: Record<string, (p: proto.Packet) => unknown> = {
    helloReply: proto.parseHello,
    statusReply: proto.parseStatus,
    listReply: proto.parseFileList,
    error: proto.parseError,
    dbcInfoReply: proto.parseDbcInfo,
    live: proto.parseLive,
    canBatch: proto.parseCanBatch,
    emptyReply: (p) => (expect(p.payload.length).toBe(0), {}),
    readData: (p) => {
      const { kind, data, ...fields } = proto.parseReadMessage(p) as Extract<proto.ReadMessage, { kind: "data" }>;
      expect(kind).toBe("data");
      expect(data.every((byte, i) => byte === ((i * 7) & 0xff))).toBe(true);
      return fields;
    },
    readEnd: (p) => {
      const { kind, ...fields } = proto.parseReadMessage(p);
      expect(kind).toBe("end");
      return fields;
    },
  };
  const replies = fixtures.packets.filter((p) => p.type >= proto.MessageType.canBatch);
  expect(replies.map((p) => p.name).sort()).toEqual(Object.keys(parsers).sort());
  for (const p of replies) {
    const packet = parsed(p.name);
    expect(packet).toMatchObject({ type: p.type, requestId: p.requestId });
    expect(plain(parsers[p.name]!(packet))).toEqual(p.fields as any);
  }
});

test("messages that are too short are refused", () => {
  for (const [name, parse] of [["helloReply", proto.parseHello], ["statusReply", proto.parseStatus], ["listReply", proto.parseFileList], ["live", proto.parseLive], ["dbcInfoReply", proto.parseDbcInfo], ["canBatch", proto.parseCanBatch]] as const) {
    const packet = parsed(name);
    packet.payload = packet.payload.subarray(0, -1);
    expect(() => parse(packet)).toThrow(proto.ProtocolError);
  }
});

test("packets are found in any split of the received bytes", () => {
  let stream = new Uint8Array();
  for (const p of packets.values()) stream = concatBytes(stream, p.bytes);
  for (const size of [1, 2, 7, 64, 513, stream.length]) {
    const parser = new proto.PacketParser();
    const names: number[] = [];
    for (let pos = 0; pos < stream.length; pos += size) names.push(...parser.feed(stream.subarray(pos, pos + size)).map((p) => p.type));
    expect(names).toEqual([...packets.values()].map((p) => p.type));
    expect(parser.skippedBytes).toBe(0);
  }
});

test("the end of an old packet is skipped", () => {
  const old = packets.get("readData")!.bytes.subarray(5);
  const next = packets.get("helloReply")!.bytes;
  for (const size of [1, 100, 5000]) {
    const parser = new proto.PacketParser();
    const found: proto.Packet[] = [];
    const stream = concatBytes(old, next);
    for (let pos = 0; pos < stream.length; pos += size) found.push(...parser.feed(stream.subarray(pos, pos + size)));
    expect(found.length).toBe(1);
    expect(proto.parseHello(found[0]!).firmwareVersion).toBe(42);
    expect(parser.skippedBytes).toBe(old.length);
  }
});
