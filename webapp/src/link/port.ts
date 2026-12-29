/** A connection to a panel, so the app works the same with a real, a simulated and a fake one. */
export interface PanelPort {
  /** Opens the port with DTR rising, which resets the panel's side of the link. */
  open(onData: (bytes: Uint8Array) => void, onLost: (reason: string) => void): Promise<void>;
  write(bytes: Uint8Array<ArrayBuffer>): Promise<void>;
  close(): Promise<void>;
}
