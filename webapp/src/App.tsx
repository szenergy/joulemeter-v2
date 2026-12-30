import { useRegisterSW } from "virtual:pwa-register/react";
import { useState } from "react";
import { FilesPage } from "./FilesPage.tsx";
import { LivePage } from "./LivePage.tsx";
import { StatusPage } from "./StatusPage.tsx";
import type { ConnectionState } from "./link/connection.ts";
import { webSerialSupported } from "./link/serial-port.ts";
import { connectSerial, connectSimulated, panel } from "./panel.ts";
import { useStore } from "./store.ts";
import { TransferBar } from "./TransferBar.tsx";
import { transfer } from "./transfers.ts";

const PAGES = { status: "Status", live: "Live CAN", files: "Files" } as const;

const STATE_TEXT: Record<ConnectionState, string> = {
  closed: "Not connected",
  connecting: "Connecting…",
  ready: "Connected",
  notAnswering: "The panel does not answer, trying again…",
  lost: "Connection lost, trying again…",
};

export function App() {
  const [page, setPage] = useState<keyof typeof PAGES>("status");
  const state = useStore(panel.store, (s) => s.state);
  const message = useStore(panel.store, (s) => s.message);
  const panelName = useStore(panel.store, (s) => s.status?.panelName ?? "");
  const busy = useStore(transfer, (t) => t !== null);
  const {
    offlineReady: [offlineReady],
    needRefresh: [updateReady],
    updateServiceWorker,
  } = useRegisterSW();

  return (
    <>
      <header>
        <h1>
          Joulemeter {panelName && <span>{panelName}</span>}
        </h1>
        <nav>
          {Object.entries(PAGES).map(([key, title]) => (
            <button key={key} aria-current={page === key ? "page" : undefined} onClick={() => setPage(key as keyof typeof PAGES)}>
              {title}
            </button>
          ))}
        </nav>
        <div className="actions">
          <span className={`state ${state}`} role="status">
            {STATE_TEXT[state]}
          </span>
          {state === "closed" ? (
            <>
              {import.meta.env.DEV && <button onClick={connectSimulated}>Connect simulated panel</button>}
              <button className="primary" disabled={!webSerialSupported()} onClick={connectSerial}>
                Connect panel
              </button>
            </>
          ) : (
            <button onClick={() => panel.disconnect()}>Disconnect</button>
          )}
        </div>
      </header>

      <main>
        {!webSerialSupported() && (
          <p className="notice error">This browser cannot use serial ports. Open the app in Chrome, Edge or Opera on a computer.</p>
        )}
        {message && (
          <p className="notice error" role="alert">
            {message}
          </p>
        )}
        <TransferBar />
        {page === "status" && <StatusPage />}
        {page === "live" && <LivePage />}
        {page === "files" && <FilesPage />}
      </main>

      <footer>
        <span>Version {__APP_VERSION__}</span>
        {offlineReady && <span>Ready for offline use</span>}
        {updateReady && (
          <button disabled={busy} onClick={() => updateServiceWorker(true)}>
            Install the new version
          </button>
        )}
      </footer>
    </>
  );
}
