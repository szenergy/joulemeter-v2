export function viewOf(bytes: Uint8Array): DataView {
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
}

/** Exact up to 2^53, which is 285 years in µs. */
export function getU64(view: DataView, offset: number): number {
  return view.getUint32(offset, true) + view.getUint32(offset + 4, true) * 0x1_0000_0000;
}

/** The MCU's unique ID, written the same way in the USB protocol and in the logs. */
export function getPanelId(view: DataView, offset: number): string {
  return [0, 4, 8].map((i) => view.getUint32(offset + i, true).toString(16).toUpperCase().padStart(8, "0")).join("");
}

export function concatBytes(a: Uint8Array, b: Uint8Array): Uint8Array<ArrayBuffer> {
  const out = new Uint8Array(a.length + b.length);
  out.set(a);
  out.set(b, a.length);
  return out;
}
