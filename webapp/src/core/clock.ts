import { dateTimeToUs, type DateTime } from "./logfmt.ts";

/** The PC's local time, in the form that the panel's RTC holds. */
export function localDateTime(date: Date): DateTime {
  return {
    year: date.getFullYear(),
    month: date.getMonth() + 1,
    day: date.getDate(),
    hour: date.getHours(),
    minute: date.getMinutes(),
    second: date.getSeconds(),
    subsecNum: date.getMilliseconds(),
    subsecDen: 1000,
  };
}

/** "2026-12-29 10:20:30", from µs since 1970 in local time (see dateTimeToUs). */
export function formatDateUs(us: number): string {
  return new Date(us / 1000).toISOString().slice(0, 19).replace("T", " ");
}

/** Positive if the panel's clock is ahead. */
export function clockErrorSeconds(rtc: DateTime, pc: Date): number {
  return (dateTimeToUs(rtc) - dateTimeToUs(localDateTime(pc))) / 1e6;
}
