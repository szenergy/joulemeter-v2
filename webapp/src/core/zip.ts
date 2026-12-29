/** Writes a zip file piece by piece, so its content is never in RAM at once. */

import { viewOf } from "./bytes.ts";

export type Output = (bytes: Uint8Array<ArrayBuffer>) => Promise<void>;

/** Larger files need the zip64 format, which not every program reads. */
const MAX_SIZE = 0xffff_ffff;
const FLAGS = 0x0808; // Sizes after the data, UTF-8 names
const DEFLATE = 8;
const VERSION = 20;
const DATE_1980 = 0x21;

const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, i) => {
  let crc = i;
  for (let bit = 0; bit < 8; bit++) crc = crc & 1 ? (crc >>> 1) ^ 0xedb8_8320 : crc >>> 1;
  return crc >>> 0;
});

export class ZipTooLargeError extends Error {
  constructor() {
    super("The file would be larger than 4 GB. Export it as CSV instead.");
  }
}

interface Entry {
  name: Uint8Array;
  offset: number;
  crc: number;
  size: number;
  packedSize: number;
}

export class ZipWriter {
  private offset = 0;
  private readonly entries: Entry[] = [];
  private current: { entry: Entry; input: WritableStreamDefaultWriter<BufferSource>; packed: Promise<void> } | null = null;

  constructor(
    private readonly output: Output,
    private readonly maxSize = MAX_SIZE,
  ) {}

  async start(name: string): Promise<void> {
    const entry: Entry = { name: new TextEncoder().encode(name), offset: this.offset, crc: 0xffff_ffff, size: 0, packedSize: 0 };
    const header = new Uint8Array(30 + entry.name.length);
    const view = viewOf(header);
    view.setUint32(0, 0x0403_4b50, true);
    view.setUint16(4, VERSION, true);
    view.setUint16(6, FLAGS, true);
    view.setUint16(8, DEFLATE, true);
    view.setUint16(12, DATE_1980, true);
    view.setUint16(26, entry.name.length, true);
    header.set(entry.name, 30);
    await this.put(header);

    const stream = new CompressionStream("deflate-raw");
    const packed = (async () => {
      const reader = stream.readable.getReader();
      for (;;) {
        const { value, done } = await reader.read();
        if (done) return;
        entry.packedSize += value.length;
        await this.put(value as Uint8Array<ArrayBuffer>);
      }
    })();
    packed.catch(() => {}); // Reported by the next write or end
    this.current = { entry, input: stream.writable.getWriter(), packed };
  }

  async write(bytes: Uint8Array<ArrayBuffer>): Promise<void> {
    const { entry, input, packed } = this.current!;
    let { crc } = entry;
    for (let i = 0; i < bytes.length; i++) crc = (crc >>> 8) ^ CRC_TABLE[(crc ^ bytes[i]!) & 0xff]!;
    entry.crc = crc;
    entry.size += bytes.length;
    if (entry.size > this.maxSize) throw new ZipTooLargeError();
    // After a failed output nobody reads the packed data any more, and the write alone would wait forever.
    await Promise.race([input.write(bytes), packed]);
  }

  async end(): Promise<void> {
    const { entry, input, packed } = this.current!;
    await Promise.race([input.close(), packed]);
    await packed;
    this.current = null;
    entry.crc = (entry.crc ^ 0xffff_ffff) >>> 0;
    const descriptor = new Uint8Array(16);
    viewOf(descriptor).setUint32(0, 0x0807_4b50, true);
    putSizes(viewOf(descriptor), 4, entry);
    await this.put(descriptor);
    this.entries.push(entry);
  }

  async add(name: string, text: string): Promise<void> {
    await this.start(name);
    await this.write(new TextEncoder().encode(text));
    await this.end();
  }

  async finish(): Promise<void> {
    const start = this.offset;
    for (const entry of this.entries) {
      const header = new Uint8Array(46 + entry.name.length);
      const view = viewOf(header);
      view.setUint32(0, 0x0201_4b50, true);
      view.setUint16(4, VERSION, true);
      view.setUint16(6, VERSION, true);
      view.setUint16(8, FLAGS, true);
      view.setUint16(10, DEFLATE, true);
      view.setUint16(14, DATE_1980, true);
      putSizes(view, 16, entry);
      view.setUint16(28, entry.name.length, true);
      view.setUint32(42, entry.offset, true);
      header.set(entry.name, 46);
      await this.put(header);
    }
    const end = new Uint8Array(22);
    const view = viewOf(end);
    view.setUint32(0, 0x0605_4b50, true);
    view.setUint16(8, this.entries.length, true);
    view.setUint16(10, this.entries.length, true);
    view.setUint32(12, this.offset - start, true);
    view.setUint32(16, start, true);
    await this.put(end);
  }

  private async put(bytes: Uint8Array<ArrayBuffer>): Promise<void> {
    this.offset += bytes.length;
    if (this.offset > this.maxSize) throw new ZipTooLargeError();
    await this.output(bytes);
  }
}

function putSizes(view: DataView, offset: number, entry: Entry): void {
  view.setUint32(offset, entry.crc, true);
  view.setUint32(offset + 4, entry.packedSize, true);
  view.setUint32(offset + 8, entry.size, true);
}
