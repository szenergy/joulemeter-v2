import { useEffect, useState, type ReactNode } from "react";
import { formatDateUs } from "./core/clock.ts";
import { dateTimeToUs } from "./core/logfmt.ts";
import { recordingStart } from "./core/sessions.ts";
import { CardState, LogState, type Status } from "./core/usbproto.ts";
import { formatBytes, formatDuration } from "./format.ts";
import { MAX_CLOCK_ERROR_S, autoClock, panel, setAutoClock, setPanelClock } from "./panel.ts";
import { useStore } from "./store.ts";

export function StatusPage() {
  const hello = useStore(panel.store, (s) => s.hello);
  const status = useStore(panel.store, (s) => s.status);
  if (!hello) return <p className="empty">Plug the panel in with a USB cable, then connect to see its status.</p>;
  return (
    <>
      <LiveSection />
      {status && <PanelSection status={status} />}
      <p className="details">
        Panel {hello.panelId}, firmware {hello.firmwareVersion}
      </p>
    </>
  );
}

function LiveSection() {
  const live = useStore(panel.store, (s) => s.live);
  return (
    <section>
      <h2>Live values</h2>
      <dl>
        <Value label="Voltage">{live ? `${live.voltage.toFixed(2)} V` : "–"}</Value>
        <Value label="Current">{live ? `${live.current.toFixed(3)} A` : "–"}</Value>
        <Value label="Power">{live ? `${live.power.toFixed(1)} W` : "–"}</Value>
        <Value label="Energy">{live ? `${live.energy.toFixed(1)} J` : "–"}</Value>
      </dl>
    </section>
  );
}

function PanelSection({ status }: { status: Status }) {
  const recording = useStore(panel.store, (s) => s.recording);
  const clockErrorS = useStore(panel.store, (s) => s.clockErrorS);
  const auto = useStore(autoClock, (on) => on);
  const [action, setAction] = useState<{ busy: boolean; error: string | null }>({ busy: false, error: null });

  const run = async (task: () => Promise<void>) => {
    setAction({ busy: true, error: null });
    try {
      await task();
      setAction({ busy: false, error: null });
    } catch (error) {
      setAction({ busy: false, error: error instanceof Error ? error.message : String(error) });
    }
  };

  const idle = status.logState === LogState.idle;
  const card = { [CardState.none]: "No card", [CardState.error]: "Not readable", [CardState.ready]: "Ready" }[status.cardState] ?? "Unknown";
  return (
    <section>
      <h2>Panel</h2>
      {action.error && (
        <p className="notice error" role="alert">
          {action.error}
        </p>
      )}
      <dl className="wide">
        <Value label="Logging">
          <span className={recording ? "good" : ""}>{loggingText(status, recording)}</span>
          <button disabled={action.busy} onClick={() => run(async () => (await panel.whenReady())[idle ? "startLogging" : "stopLogging"]())}>
            {idle ? "Start logging" : "Stop logging"}
          </button>
        </Value>
        <Value label="Clock">
          <span>{status.rtcValid ? formatDateUs(dateTimeToUs(status.rtc)) : "Not set"}</span>
          {clockErrorS !== null && <small className={Math.abs(clockErrorS) > MAX_CLOCK_ERROR_S ? "error" : ""}>{clockErrorText(clockErrorS)}</small>}
          <button disabled={action.busy} onClick={() => run(setPanelClock)}>
            Set to this computer's time
          </button>
          <label>
            <input type="checkbox" checked={auto} onChange={(event) => setAutoClock(event.target.checked)} />
            Set when connecting, if it is wrong
          </label>
        </Value>
        <Value label="Current file">
          {status.fileName || "–"}
          {status.fileName && status.fileBlocks > 0 && <RecordingStart key={status.fileName} fileName={status.fileName} />}
        </Value>
        <Value label="Car supply">{status.carSupply ? "On" : "Off"}</Value>
        <Value label="SD card">
          {card}
          {status.cardState === CardState.ready && (
            <small>
              {formatBytes(status.cardFreeBytes)} free of {formatBytes(status.cardTotalBytes)}
            </small>
          )}
        </Value>
        <Value label="CAN bus">{canText(status.canEsr)}</Value>
      </dl>
    </section>
  );
}

function RecordingStart({ fileName }: { fileName: string }) {
  const [start, setStart] = useState<string | null | undefined>(undefined);
  useEffect(() => {
    let shown = true;
    panel
      .whenReady()
      .then((client) => client.listFiles())
      .then((files) => shown && setStart(recordingStart(files, fileName)))
      .catch(() => {});
    return () => void (shown = false);
  }, [fileName]);
  if (start === undefined) return null;
  return <small>Recording started at {start ?? "an unknown time"}</small>;
}

function clockErrorText(seconds: number): string {
  if (Math.abs(seconds) <= MAX_CLOCK_ERROR_S) return "Same as this computer";
  return `${formatDuration(Math.abs(seconds))} ${seconds > 0 ? "ahead of" : "behind"} this computer`;
}

function canText(esr: number): string {
  if (esr & 4) return "Off after too many errors";
  if (esr & 2) return "Many errors (passive)";
  if (esr & 1) return "Some errors (warning)";
  return "OK";
}

/** The logger also reports a session when there is no card, so only a file that grows means that data is saved. */
function loggingText(status: Status, recording: boolean): string {
  if (recording) return status.logState === LogState.manual ? "Recording, started from the app" : "Recording, started by the car";
  if (status.cardState === CardState.none) return "Not recording: no SD card";
  if (status.cardState === CardState.error) return "Not recording: the SD card is not readable";
  if (status.carSessionBlocked) return "Not recording: stopped until the car is switched off and on";
  if (status.logState === LogState.idle) return "Not recording: the car is off";
  if (status.fileName) return "Not recording: the file does not grow";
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
