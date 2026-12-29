/** The app's connection to the panel, and what the user can do with it. */

import { localDateTime } from "./core/clock.ts";
import { PanelConnection } from "./link/connection.ts";
import { PANEL_USB_FILTER, WebSerialPort, allowedPorts, webSerialSupported } from "./link/serial-port.ts";
import { SimPort } from "./link/sim-port.ts";
import { Store } from "./store.ts";

export const panel = new PanelConnection();

const serialSource = { ports: async () => (await allowedPorts()).map((port) => new WebSerialPort(port)) };

export async function connectSerial(): Promise<void> {
  try {
    await navigator.serial.requestPort({ filters: [PANEL_USB_FILTER] });
  } catch {
    return; // The user closed the browser's dialog
  }
  panel.connect(serialSource);
}

export function connectSimulated(): void {
  panel.connect({ ports: async () => [new SimPort()] });
}

async function connectIfAllowed(): Promise<void> {
  if ((await allowedPorts()).length > 0) panel.connect(serialSource);
}
if (webSerialSupported()) {
  void connectIfAllowed();
  navigator.serial.addEventListener("connect", connectIfAllowed);
}

/** SET_TIME has no sub-seconds, so it is sent when a new second of the PC starts. */
export async function setPanelClock(): Promise<void> {
  const client = await panel.whenReady();
  await new Promise((resolve) => setTimeout(resolve, 1000 - (Date.now() % 1000)));
  await client.setTime({ ...localDateTime(new Date()), subsecNum: 0, subsecDen: 1 });
}

const AUTO_CLOCK_KEY = "joulemeter-auto-clock";
export const MAX_CLOCK_ERROR_S = 2;

export const autoClock = new Store(localStorage.getItem(AUTO_CLOCK_KEY) === "1");

export function setAutoClock(on: boolean): void {
  localStorage.setItem(AUTO_CLOCK_KEY, on ? "1" : "0");
  autoClock.set(on);
}

let checkedClockOf: object | null = null;
panel.store.subscribe(() => {
  const { hello, status, clockErrorS } = panel.store.get();
  if (!hello || !status || hello === checkedClockOf) return;
  checkedClockOf = hello;
  if (autoClock.get() && (clockErrorS === null || Math.abs(clockErrorS) > MAX_CLOCK_ERROR_S)) void setPanelClock().catch(() => {});
});
