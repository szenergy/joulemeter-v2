export function formatBytes(bytes: number): string {
  if (bytes < 1e3) return `${Math.round(bytes)} B`;
  if (bytes < 1e6) return `${(bytes / 1e3).toFixed(0)} KB`;
  if (bytes < 1e9) return `${(bytes / 1e6).toFixed(1)} MB`;
  return `${(bytes / 1e9).toFixed(2)} GB`;
}

export function formatDuration(seconds: number): string {
  const s = Math.max(0, Math.round(seconds));
  const minutes = Math.floor(s / 60);
  if (minutes === 0) return `${s} s`;
  if (minutes < 60) return `${minutes} min ${s % 60} s`;
  return `${Math.floor(minutes / 60)} h ${minutes % 60} min`;
}

export function formatKm(metres: number): string {
  return `${(metres / 1000).toFixed(1)} km`;
}

/** In metres, or null. The panel stores 32 bits. */
export function parseKm(text: string): number | null {
  const match = /^\s*(\d+(?:[.,]\d*)?)\s*(?:km)?\s*$/i.exec(text);
  if (!match) return null;
  const metres = Math.round(Number(match[1]!.replace(",", ".")) * 1000);
  return metres <= 0xffff_ffff ? metres : null;
}
