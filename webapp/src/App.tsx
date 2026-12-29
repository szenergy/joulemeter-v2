import { useRegisterSW } from "virtual:pwa-register/react";
import type { ReactNode } from "react";
import { CardState, LogState, type Status } from "./core/usbproto.ts";
import { PANEL_USB_FILTER, WebSerialPort, webSerialSupported } from "./link/serial-port.ts";
import { SimPort } from "./link/sim-port.ts";
import { usePanel } from "./use-panel.ts";

const two = (n: number) => String(n).padStart(2, "0");

export function App() {
  const { connection, status, live, connect, disconnect } = usePanel();
  const {
    offlineReady: [offlineReady],
    needRefresh: [updateReady],
    updateServiceWorker,
  } = useRegisterSW();

  const connectSerial = async () => {
    let port: SerialPort;
    try {
      port = await navigator.serial.requestPort({ filters: [PANEL_USB_FILTER] });
    } catch {
      return; // The user closed the browser's dialog
    }
    await connect(new WebSerialPort(port));
  };

  return (
    <>
      <header>
        <h1>Joulemeter</h1>
        {connection.state === "ready" ? (
          <button onClick={disconnect}>Disconnect</button>
        ) : (
          <div className="actions">
            {import.meta.env.DEV && (
              <button disabled={connection.state === "connecting"} onClick={() => connect(new SimPort())}>
                Connect simulated panel
              </button>
            )}
            <button className="primary" disabled={connection.state === "connecting" || !webSerialSupported()} onClick={connectSerial}>
              {connection.state === "connecting" ? "Connecting…" : "Connect panel"}
            </button>
          </div>
        )}
      </header>

      <main>
        {!webSerialSupported() && <p className="notice error">This browser cannot use serial ports. Open the app in Chrome, Edge or Opera on a computer.</p>}
        {connection.state === "closed" && connection.message && (
          <p className="notice error" role="alert">
            {connection.message}
          </p>
        )}
        {connection.state !== "ready" && <p className="empty">Plug the panel in with a USB cable, then connect to see its status.</p>}
        {connection.state === "ready" && (
          <>
            <section>
              <h2>Live values</h2>
              <dl>
                <Value label="Voltage">{live ? `${live.voltage.toFixed(2)} V` : "–"}</Value>
                <Value label="Current">{live ? `${live.current.toFixed(3)} A` : "–"}</Value>
                <Value label="Power">{live ? `${live.power.toFixed(1)} W` : "–"}</Value>
                <Value label="Energy">{live ? `${live.energy.toFixed(1)} J` : "–"}</Value>
              </dl>
            </section>
            {status && <StatusSection status={status} />}
            <p className="details">
              Panel {connection.hello.panelId}, firmware {connection.hello.firmwareVersion}
            </p>
          </>
        )}
      </main>

      <footer>
        <span>Version {__APP_VERSION__}</span>
        {offlineReady && <span>Ready for offline use</span>}
        {updateReady && <button onClick={() => updateServiceWorker(true)}>Install the new version</button>}
      </footer>
    </>
  );
}

function StatusSection({ status }: { status: Status }) {
  const { rtc } = status;
  const clock = `${rtc.year}-${two(rtc.month)}-${two(rtc.day)} ${two(rtc.hour)}:${two(rtc.minute)}:${two(rtc.second)}`;
  const card = { [CardState.none]: "No card", [CardState.error]: "Not readable", [CardState.ready]: "Ready" }[status.cardState] ?? "Unknown";
  const gigabytes = (bytes: number) => `${(bytes / 1e9).toFixed(2)} GB`;
  return (
    <section>
      <h2>Panel</h2>
      <dl className="wide">
        <Value label="Logging">{loggingText(status)}</Value>
        <Value label="Current file">{status.fileName || "–"}</Value>
        <Value label="Clock">{status.rtcValid ? clock : "Not set"}</Value>
        <Value label="Car supply">{status.carSupply ? "On" : "Off"}</Value>
        <Value label="SD card">{card}</Value>
        <Value label="Free space">{status.cardState === CardState.ready ? `${gigabytes(status.cardFreeBytes)} of ${gigabytes(status.cardTotalBytes)}` : "–"}</Value>
      </dl>
    </section>
  );
}

/** The logger also reports a session when there is no card, so only a current file means that data is saved. */
function loggingText(status: Status): string {
  if (status.fileName) return status.logState === LogState.manual ? "Recording, started from the app" : "Recording";
  if (status.cardState === CardState.none) return "Not recording: no SD card";
  if (status.cardState === CardState.error) return "Not recording: the SD card is not readable";
  if (status.carSessionBlocked) return "Not recording: stopped until the car is switched off and on";
  if (status.logState === LogState.idle) return "Not recording: the car is off";
  return "Not recording yet";
}

function Value({ label, children }: { label: string; children: ReactNode }) {
  return (
    <div>
      <dt>{label}</dt>
      <dd>{children}</dd>
    </div>
  );
}
