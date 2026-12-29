import type { PanelPort } from "./port.ts";

/** The IDs of ST's virtual COM port. HELLO tells whether it is really a joulemeter. */
export const PANEL_USB_FILTER: SerialPortFilter = { usbVendorId: 0x0483, usbProductId: 0x5740 };

export function webSerialSupported(): boolean {
  return "serial" in navigator;
}

const OPEN_FAILED =
  "The port could not be opened. Close other tabs and programs that use it. On Linux, your user needs access to serial ports (usually the dialout group).";

/** A panel that the user allowed before needs no dialog. */
export async function allowedPorts(): Promise<SerialPort[]> {
  return (await navigator.serial.getPorts()).filter((port) => {
    const { usbVendorId, usbProductId } = port.getInfo();
    return usbVendorId === PANEL_USB_FILTER.usbVendorId && usbProductId === PANEL_USB_FILTER.usbProductId;
  });
}

export class WebSerialPort implements PanelPort {
  private reader: ReadableStreamDefaultReader<Uint8Array> | null = null;
  private writer: WritableStreamDefaultWriter<Uint8Array> | null = null;
  private reading: Promise<void> = Promise.resolve();
  private closing = false;

  constructor(private readonly port: SerialPort) {}

  async open(onData: (bytes: Uint8Array) => void, onLost: (reason: string) => void): Promise<void> {
    this.closing = false;
    // USB has no baud rate, but the API needs one. The default buffer of 255 bytes would slow down downloads.
    try {
      await this.port.open({ baudRate: 115200, bufferSize: 1 << 20 });
    } catch (error) {
      throw new Error(OPEN_FAILED, { cause: error });
    }
    try {
      // DTR can still be on after a crashed tab, and only a rising edge resets the panel's side.
      await this.port.setSignals({ dataTerminalReady: false });
      await this.port.setSignals({ dataTerminalReady: true });
      this.writer = this.port.writable!.getWriter();
    } catch (error) {
      await this.port.close().catch(() => {});
      throw error;
    }
    this.reading = this.readLoop(onData, onLost);
  }

  private async readLoop(onData: (bytes: Uint8Array) => void, onLost: (reason: string) => void): Promise<void> {
    let reason = "The port was closed.";
    // After a non-fatal error, port.readable is a new stream. After the device is gone, it is null.
    while (this.port.readable && !this.closing) {
      this.reader = this.port.readable.getReader();
      try {
        for (;;) {
          const { value, done } = await this.reader.read();
          if (done) break;
          if (value) onData(value);
        }
      } catch (error) {
        reason = error instanceof Error ? error.message : String(error);
      } finally {
        this.reader.releaseLock();
        this.reader = null;
      }
    }
    if (!this.closing) {
      this.writer?.releaseLock();
      this.writer = null;
      await this.port.close().catch(() => {});
      onLost(reason);
    }
  }

  async write(bytes: Uint8Array<ArrayBuffer>): Promise<void> {
    if (!this.writer) throw new Error("The port is not open.");
    await this.writer.write(bytes);
  }

  async close(): Promise<void> {
    this.closing = true;
    await this.reader?.cancel().catch(() => {});
    await this.reading;
    this.writer?.releaseLock();
    this.writer = null;
    await this.port.setSignals({ dataTerminalReady: false }).catch(() => {});
    await this.port.close().catch(() => {});
  }
}
