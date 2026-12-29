import type { PanelPort } from "./port.ts";

export const SIM_URL = "ws://localhost:8765";

/** The simulated panel, through dev/sim-bridge.ts. The bridge sets DTR when the socket opens. */
export class SimPort implements PanelPort {
  private socket: WebSocket | null = null;

  constructor(private readonly url: string = SIM_URL) {}

  open(onData: (bytes: Uint8Array) => void, onLost: (reason: string) => void): Promise<void> {
    const socket = new WebSocket(this.url);
    socket.binaryType = "arraybuffer";
    this.socket = socket;
    return new Promise((resolve, reject) => {
      let opened = false;
      socket.onopen = () => {
        opened = true;
        resolve();
      };
      socket.onmessage = (event) => onData(new Uint8Array(event.data as ArrayBuffer));
      socket.onclose = () => {
        if (!opened) reject(new Error("The simulated panel is not running, or another tab uses it. Start it with `bun run sim`."));
        else if (this.socket === socket) onLost("The simulated panel was stopped.");
      };
    });
  }

  async write(bytes: Uint8Array<ArrayBuffer>): Promise<void> {
    if (this.socket?.readyState !== WebSocket.OPEN) throw new Error("The port is not open.");
    this.socket.send(bytes);
  }

  async close(): Promise<void> {
    const socket = this.socket;
    this.socket = null;
    socket?.close();
  }
}
