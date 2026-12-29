/** Keeps the connection to a panel: opens it, watches it, and opens it again when it is lost. */

import { clockErrorSeconds } from "../core/clock.ts";
import type { LogRecord } from "../core/logfmt.ts";
import { LogState, StreamMask, type Hello, type Live, type Status } from "../core/usbproto.ts";
import { Store } from "../store.ts";
import { ConnectionLostError, DEFAULT_TIMINGS, PanelClient, type LinkTimings } from "./client.ts";
import type { PanelPort } from "./port.ts";

export interface PanelSource {
  /** The ports where the panel could be. Asked again before every attempt, because plugging in can give a new one. */
  ports(): Promise<PanelPort[]>;
}

export interface ConnectionTimings extends LinkTimings {
  statusIntervalMs: number;
  retryMs: number;
  /** The panel sends live values 20 times per second. After a laptop's sleep it has switched them off. */
  liveSilenceMs: number;
  /** The panel writes at least once per second while it is recording. */
  recordingStallMs: number;
}
export const DEFAULT_CONNECTION_TIMINGS: ConnectionTimings = {
  ...DEFAULT_TIMINGS,
  statusIntervalMs: 1000,
  retryMs: 1000,
  liveSilenceMs: 3000,
  recordingStallMs: 5000,
};

export type ConnectionState = "closed" | "connecting" | "ready" | "notAnswering" | "lost";

export interface ConnectionSnapshot {
  state: ConnectionState;
  /** Why it is closed, if not on request. */
  message: string | null;
  hello: Hello | null;
  status: Status | null;
  /** Panel minus PC, when the status arrived. null if the panel's clock is not set. */
  clockErrorS: number | null;
  /** The logger has a file, and it grows. */
  recording: boolean;
  live: Live | null;
}

const CLOSED: ConnectionSnapshot = { state: "closed", message: null, hello: null, status: null, clockErrorS: null, recording: false, live: null };

const messageOf = (error: unknown) => (error instanceof Error ? error.message : String(error));

export class PanelConnection {
  readonly store = new Store<ConnectionSnapshot>(CLOSED);
  private run: AbortController | null = null;
  /** The last run can still be closing its port. */
  private finished: Promise<void> = Promise.resolve();
  private client: PanelClient | null = null;
  private readonly canListeners = new Set<(records: LogRecord[]) => void>();
  private trouble: ((state: "lost" | "notAnswering") => void) | null = null;

  constructor(private readonly timings: ConnectionTimings = DEFAULT_CONNECTION_TIMINGS) {}

  connect(source: PanelSource): void {
    if (this.run) return;
    this.run = new AbortController();
    this.store.set({ ...CLOSED, state: "connecting" });
    const { signal } = this.run;
    this.finished = this.finished.then(() => this.keepConnected(source, signal));
  }

  disconnect(message: string | null = null): void {
    this.run?.abort();
    this.run = null;
    this.client = null;
    this.store.set({ ...CLOSED, message });
  }

  /** The panel only sends CAN frames while somebody listens. Also works while it is not connected. */
  listenToCan(listener: (records: LogRecord[]) => void): () => void {
    const change = (action: () => void) => {
      const before = this.streamMask;
      action();
      // A failure shows up in the status requests too.
      if (this.streamMask !== before) this.client?.setStreams(this.streamMask).catch(() => {});
    };
    change(() => this.canListeners.add(listener));
    return () => change(() => this.canListeners.delete(listener));
  }

  private get streamMask(): number {
    return StreamMask.live | (this.canListeners.size > 0 ? StreamMask.can : 0);
  }

  /** The client of the open connection. Waits while the connection is being restored. */
  async whenReady(signal?: AbortSignal): Promise<PanelClient> {
    const { promise, resolve, reject } = Promise.withResolvers<PanelClient>();
    const check = () => {
      if (signal?.aborted) reject(signal.reason);
      else if (this.client) resolve(this.client);
      else if (!this.run) reject(new ConnectionLostError("The panel is not connected."));
    };
    const unsubscribe = this.store.subscribe(check);
    signal?.addEventListener("abort", check);
    check();
    try {
      return await promise;
    } finally {
      unsubscribe();
      signal?.removeEventListener("abort", check);
    }
  }

  /** Opens the connection again, which resets the panel's side. For when a request got no answer. */
  restart(client: PanelClient): void {
    if (this.client === client) this.trouble?.("notAnswering");
  }

  private async keepConnected(source: PanelSource, signal: AbortSignal): Promise<void> {
    let panelId: string | null = null;
    while (!signal.aborted) {
      let failure = "No panel was found.";
      const ended = Promise.withResolvers<"lost" | "notAnswering">();
      const opened = await source.ports().then(
        async (ports) => {
          for (const port of ports) {
            if (signal.aborted) return null;
            try {
              return await this.open(port, panelId, ended.resolve, signal);
            } catch (error) {
              failure = messageOf(error);
            }
          }
          return null;
        },
        (error) => ((failure = messageOf(error)), null),
      );
      if (signal.aborted) {
        await opened?.client.close();
        return;
      }
      if (opened) {
        const { client, hello } = opened;
        panelId = hello.panelId;
        this.client = client;
        this.trouble = ended.resolve;
        this.store.set({ ...CLOSED, state: "ready", hello });
        signal.addEventListener("abort", () => ended.resolve("lost"), { once: true });
        void this.watch(client, () => signal.aborted || this.client !== client);
        const reason = await ended.promise;
        if (this.client === client) this.client = null;
        if (!signal.aborted) this.store.set({ ...CLOSED, state: reason, hello });
        await client.close();
      } else if (panelId === null) {
        // The first attempt: the user is there and can fix it. Later ones go on until the panel is back.
        this.disconnect(failure);
        return;
      }
      if (!signal.aborted) await new Promise((resolve) => setTimeout(resolve, opened ? 0 : this.timings.retryMs));
    }
  }

  private async open(port: PanelPort, panelId: string | null, onEnd: (state: "lost") => void, signal: AbortSignal): Promise<{ client: PanelClient; hello: Hello }> {
    const client: PanelClient = new PanelClient(
      port,
      {
        onLive: (live) => this.client === client && this.store.update({ live }),
        onCan: (records) => {
          if (this.client === client) for (const listener of this.canListeners) listener(records);
        },
        onLost: () => onEnd("lost"),
      },
      this.timings,
    );
    const cancel = () => void client.close();
    signal.addEventListener("abort", cancel);
    const hello = await client.connect().finally(() => signal.removeEventListener("abort", cancel));
    if (panelId !== null && hello.panelId !== panelId) {
      await client.close();
      throw new Error("This is another panel.");
    }
    return { client, hello };
  }

  private async watch(client: PanelClient, ended: () => boolean): Promise<void> {
    let blocks = -1;
    let fileName = "";
    let grownAt = Date.now();
    let liveAt = -Infinity;
    let lastLive: Live | null = null;
    while (!ended()) {
      try {
        const { live } = this.store.get();
        if (live !== lastLive) {
          lastLive = live;
          liveAt = Date.now();
        }
        if (Date.now() - liveAt > this.timings.liveSilenceMs) {
          await client.setStreams(this.streamMask);
          liveAt = Date.now();
        }
        const status = await client.getStatus();
        if (ended()) return;
        if (status.fileBlocks !== blocks || status.fileName !== fileName) grownAt = Date.now();
        blocks = status.fileBlocks;
        fileName = status.fileName;
        const recording = status.logState !== LogState.idle && fileName !== "" && Date.now() - grownAt < this.timings.recordingStallMs;
        const clockErrorS = status.rtcValid ? clockErrorSeconds(status.rtc, new Date()) : null;
        this.store.update({ status, clockErrorS, recording });
      } catch {
        this.restart(client);
        return;
      }
      await new Promise((resolve) => setTimeout(resolve, this.timings.statusIntervalMs));
    }
  }
}
