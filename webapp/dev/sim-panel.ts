/** Runs the simulated panel (tests/sim/), which is the real firmware code built for the PC. */

import { resolve } from "node:path";

const TESTS_DIR = resolve(import.meta.dir, "../../tests");

export type PanelMessage = "D" | "O" | "C" | "U" | "P" | "V" | "R";

export class SimPanel {
  private constructor(private readonly process: Bun.Subprocess<"pipe", "pipe", "inherit">) {}

  static build(): void {
    const make = Bun.spawnSync(["make", "-s", "-C", TESTS_DIR, "sim_panel"], { stdout: "inherit", stderr: "inherit" });
    if (!make.success) throw new Error("Could not build the simulated panel. It needs gcc and make.");
  }

  static start(args: string[], onData: (bytes: Uint8Array) => void): SimPanel {
    const process = Bun.spawn([`${TESTS_DIR}/sim_panel`, ...args], { stdin: "pipe", stdout: "pipe", stderr: "inherit" });
    void (async () => {
      for await (const bytes of process.stdout) onData(bytes);
    })();
    return new SimPanel(process);
  }

  get exited(): Promise<number> {
    return this.process.exited;
  }

  send(type: PanelMessage, payload: Uint8Array | string = ""): void {
    const bytes = typeof payload === "string" ? new TextEncoder().encode(payload) : payload;
    for (let pos = 0; pos === 0 || pos < bytes.length; pos += 1024) {
      const part = bytes.subarray(pos, pos + 1024);
      this.process.stdin.write(Uint8Array.of(type.charCodeAt(0), part.length & 0xff, part.length >> 8));
      this.process.stdin.write(part);
    }
    this.process.stdin.flush();
  }

  /** Like a power cut. */
  async stop(): Promise<void> {
    this.process.kill();
    await this.process.exited;
  }
}
