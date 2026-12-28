"use strict";

const STORE_KEY = "klassZen";

const toggleBtn = document.getElementById("enabled-toggle");
const toggleStatus = document.getElementById("enabled-status");
const useKlassEngine = document.getElementById("use-klass-engine");
const themeWhenTransparent = document.getElementById("theme-when-transparent");
const swatches = document.getElementById("swatches");
const modeLabel = document.getElementById("klass-mode");
const pageBridgeStatus = document.getElementById("page-bridge-status");
const bridgeStatus = document.getElementById("bridge-status");
const refreshBtn = document.getElementById("refresh");

const HEX_COLOR_RE = /^#[0-9a-fA-F]{6}$/;

function safeColor(value, fallback) {
  return typeof value === "string" && HEX_COLOR_RE.test(value) ? value : fallback;
}

let data = null;

async function load() {
  const res = await browser.storage.local.get(STORE_KEY);
  data = res[STORE_KEY] || {};
  render();
}

async function savePatch(patch) {
  await browser.runtime.sendMessage({ type: "setOptions", patch });
}

function render() {
  if (!data) return;
  const enabled = data.enabled !== false;
  toggleBtn.setAttribute("aria-pressed", String(enabled));
  toggleStatus.textContent = enabled
    ? "Enabled — Klass theming and bridge are on"
    : "Disabled — Zen default styling and settings restored";
  const engine = data.pageEngine || "klass";
  useKlassEngine.checked = engine === "klass";
  themeWhenTransparent.checked = data.themeWhenTransparent === true;
  if (!enabled) {
    pageBridgeStatus.textContent = "Klass Zen is disabled.";
  } else if (engine !== "klass") {
    pageBridgeStatus.textContent = "Klass page engine is off.";
  } else if (data.zenInternetBridge === "unavailable") {
    pageBridgeStatus.textContent =
      "Klass page engine ready (Zen Internet bridge unavailable).";
  } else if (data.transparent === false) {
    pageBridgeStatus.textContent =
      "Klass page engine active — Zen Internet styling is paused.";
  } else {
    pageBridgeStatus.textContent =
      "Klass page engine ready — page theming follows transparency and Klass mode.";
  }

  const palette = data.palette && typeof data.palette === "object" ? data.palette : {};
  modeLabel.textContent = String(data.mode || palette.mode || "default").slice(0, 64);
  swatches.textContent = "";
  for (const [label, key] of [
    ["bg", "bg"],
    ["surface", "surface"],
    ["border", "border"],
    ["accent", "accent"],
    ["link", "link"],
    ["text", "text"],
  ]) {
    const hex = safeColor(palette[key], "#000000");
    const item = document.createElement("div");
    item.className = "swatch";
    item.style.background = hex;
    const caption = document.createElement("span");
    caption.textContent = label;
    item.appendChild(caption);
    swatches.appendChild(item);
  }

  if (!enabled) {
    bridgeStatus.textContent = "Bridge disabled — Zen defaults restored.";
  } else if (data.bridge === "connected" || data.nativeConnected) {
    bridgeStatus.textContent = "Connected — palette is synced with Klass.";
  } else if (data.bridge === "unavailable") {
    bridgeStatus.textContent = "Bridge unavailable — using built-in fallback palette.";
  } else {
    bridgeStatus.textContent = "Connecting…";
  }
}

toggleBtn.addEventListener("click", async () => {
  const next = !(data && data.enabled !== false);
  await browser.runtime.sendMessage({ type: "setEnabled", enabled: next });
  await load();
});

useKlassEngine.addEventListener("change", () => {
  savePatch({ pageEngine: useKlassEngine.checked ? "klass" : "off" });
});

themeWhenTransparent.addEventListener("change", () => {
  savePatch({ themeWhenTransparent: themeWhenTransparent.checked });
});

refreshBtn.addEventListener("click", async () => {
  await browser.runtime.sendMessage({ type: "refreshTheme" });
  bridgeStatus.textContent = "Refreshing…";
  setTimeout(load, 600);
});

browser.storage.onChanged.addListener((changes, area) => {
  if (area === "local" && changes[STORE_KEY]) {
    data = changes[STORE_KEY].newValue || {};
    render();
  }
});

load();
