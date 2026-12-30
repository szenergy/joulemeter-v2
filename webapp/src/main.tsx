import { StrictMode } from "react";
import { createRoot } from "react-dom/client";
import { App } from "./App.tsx";
import "./styles.css";

// Otherwise the browser may delete the offline app and the DBC files when the disk is nearly full.
// It can refuse until the app is installed or used more often, so this is asked at every start.
void navigator.storage?.persist();

createRoot(document.getElementById("root")!).render(
  <StrictMode>
    <App />
  </StrictMode>,
);
