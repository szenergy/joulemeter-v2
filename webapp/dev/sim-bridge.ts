/**
 * Connects the simulated panel to the web app over a WebSocket: `bun run sim [options] [disk image]`.
 * The options are those of tests/sim/sim_panel.c. The card's content is kept in webapp/panel.img.
 * Opening and closing the socket is like opening and closing the serial port.
 */

import { resolve } from "node:path";
import { createInterface } from "node:readline";
import { SimPanel } from "./sim-panel.ts";

const PORT = 8765;
const HELP = "Commands: on, off (car supply) | volts 24 | card in, card out | unplug, plug (USB) | quit";

SimPanel.build();
const args = process.argv.slice(2);
const valueOptions = new Set(["--volts"]);
const hasDisk = args.some((arg, i) => !arg.startsWith("--") && !valueOptions.has(args[i - 1] ?? ""));
if (!hasDisk) args.push(resolve(import.meta.dir, "../panel.img"));

let socket: Bun.ServerWebSocket<undefined> | null = null;
const panel = SimPanel.start(args, (bytes) => void socket?.sendBinary(bytes));
void panel.exited.then((code) => process.exit(code));

Bun.serve({
  hostname: "localhost",
  port: PORT,
  fetch(request, server) {
    // Other websites must not reach the simulated panel.
    const origin = request.headers.get("origin");
    if (origin && new URL(origin).hostname !== "localhost") return new Response("Forbidden", { status: 403 });
    if (socket) return new Response("The simulated panel is already in use", { status: 409 });
    return server.upgrade(request) ? undefined : new Response("This is the simulated panel's WebSocket");
  },
  websocket: {
    open(ws) {
      socket = ws;
      panel.send("O");
      console.log("Port opened");
    },
    message(_ws, message) {
      if (typeof message !== "string") panel.send("D", message);
    },
    close() {
      socket = null;
      panel.send("C");
      console.log("Port closed");
    },
  },
});

console.log(`Simulated panel on ws://localhost:${PORT}, card image: ${args.at(-1)}\n${HELP}`);
createInterface({ input: process.stdin }).on("line", (line) => {
  const [command, value] = line.trim().split(/\s+/);
  if (command === "on") panel.send("V", "48");
  else if (command === "off") panel.send("V", "0");
  else if (command === "volts" && value) panel.send("V", value);
  else if (command === "card" && value) panel.send("R", value === "in" ? "1" : "0");
  else if (command === "unplug") panel.send("U");
  else if (command === "plug") panel.send("P");
  else if (command === "quit") void panel.stop();
  else if (command) console.log(HELP);
});
