import { formatBytes, formatDuration } from "./format.ts";
import { useStore } from "./store.ts";
import { notice, transfer } from "./transfers.ts";

export function TransferBar() {
  const current = useStore(transfer, (t) => t);
  const result = useStore(notice, (n) => n);
  if (current) {
    const { doneBytes, totalBytes, bytesPerSecond } = current;
    const left = bytesPerSecond ? `, ${formatDuration((totalBytes - doneBytes) / bytesPerSecond)} left` : "";
    return (
      <div className="notice transfer">
        <div>
          <strong>{current.title}</strong>
          <progress aria-label={current.title} value={doneBytes} max={totalBytes || 1} />
          <small>
            {formatBytes(doneBytes)} of {formatBytes(totalBytes)}
            {bytesPerSecond && ` at ${formatBytes(bytesPerSecond)}/s`}
            {left}
          </small>
        </div>
        <button onClick={current.cancel}>Cancel</button>
      </div>
    );
  }
  if (!result) return null;
  return (
    <div className={`notice transfer ${result.kind === "error" ? "error" : ""}`} role={result.kind === "error" ? "alert" : "status"}>
      <div>
        {result.lines.map((line, i) => (
          <div key={i}>{line}</div>
        ))}
      </div>
      <button onClick={() => notice.set(null)}>Dismiss</button>
    </div>
  );
}
