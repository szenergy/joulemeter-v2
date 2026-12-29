import { useCallback, useEffect, useRef, useState } from "react";
import { StreamMask, type Hello, type Live, type Status } from "./core/usbproto.ts";
import { PanelClient } from "./link/client.ts";
import type { PanelPort } from "./link/port.ts";

const STATUS_INTERVAL_MS = 1000;

export type Connection =
  | { state: "closed"; message: string | null }
  | { state: "connecting" }
  | { state: "ready"; client: PanelClient; hello: Hello };

export function usePanel() {
  const [connection, setConnection] = useState<Connection>({ state: "closed", message: null });
  const [status, setStatus] = useState<Status | null>(null);
  const [live, setLive] = useState<Live | null>(null);
  const current = useRef<PanelClient | null>(null);

  const stop = useCallback((client: PanelClient, message: string | null) => {
    if (current.current !== client) return;
    current.current = null;
    void client.close();
    setStatus(null);
    setLive(null);
    setConnection({ state: "closed", message });
  }, []);

  const connect = useCallback(
    async (port: PanelPort) => {
      if (current.current) return;
      const client: PanelClient = new PanelClient(port, { onLive: setLive, onLost: (reason) => stop(client, reason) });
      current.current = client;
      setConnection({ state: "connecting" });
      try {
        const hello = await client.connect();
        await client.setStreams(StreamMask.live);
        if (current.current === client) setConnection({ state: "ready", client, hello });
      } catch (error) {
        stop(client, error instanceof Error ? error.message : String(error));
      }
    },
    [stop],
  );

  const disconnect = useCallback(() => {
    if (current.current) stop(current.current, null);
  }, [stop]);

  const client = connection.state === "ready" ? connection.client : null;
  useEffect(() => {
    if (!client) return;
    let timer: ReturnType<typeof setTimeout>;
    let active = true;
    const poll = async () => {
      try {
        const next = await client.getStatus();
        if (!active) return;
        setStatus(next);
        timer = setTimeout(poll, STATUS_INTERVAL_MS);
      } catch (error) {
        if (active) stop(client, error instanceof Error ? error.message : String(error));
      }
    };
    void poll();
    return () => {
      active = false;
      clearTimeout(timer);
    };
  }, [client, stop]);

  return { connection, status, live, connect, disconnect };
}
