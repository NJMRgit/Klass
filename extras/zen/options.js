"use strict";

const STORE_KEY = "klassZen";

const toggleBtn = document.getElementById("transparency-toggle");
const toggleStatus = document.getElementById("transparency-status");
const themePages = document.getElementById("theme-pages");
const themeWhenTransparent = document.getElementById("theme-when-transparent");
const opacityInput = document.getElementById("page-opacity");
const opacityValue = document.getElementById("page-opacity-value");
const swatches = document.getElementById("swatches");
const modeLabel = document.getElementById("klass-mode");
const bridgeStatus = document.getElementById("bridge-status");
const refreshBtn = document.getElementById("refresh");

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
  const transparent = data.transparent !== false;
  toggleBtn.setAttribute("aria-pressed", String(transparent));
  toggleStatus.textContent = transparent ? "Transparency is on" : "Transparency is off (opaque window)";
  themePages.checked = data.themePages !== false;
  themeWhenTransparent.checked = data.themeWhenTransparent === true;
  const opacity = Math.max(0.3, Math.min(0.95, Number(data.pageOpacity) || 0.58));
  opacityInput.value = String(opacity);
  opacityValue.textContent = `${Math.round(opacity * 100)}%`;

  const palette = data.palette || {};
  modeLabel.textContent = data.mode || palette.mode || "default";
  swatches.textContent = "";
  for (const [label, key] of [
    ["bg", "bg"],
    ["surface", "surface"],
    ["border", "border"],
    ["accent", "accent"],
    ["link", "link"],
    ["text", "text"],
  ]) {
    const hex = palette[key] || "#000000";
    const item = document.createElement("div");
    item.className = "swatch";
    item.style.background = hex;
    const caption = document.createElement("span");
    caption.textContent = label;
    item.appendChild(caption);
    swatches.appendChild(item);
  }

  if (data.bridge === "connected" || data.nativeConnected) {
    bridgeStatus.textContent = "Connected — palette is synced with Klass.";
  } else if (data.bridge === "unavailable") {
    bridgeStatus.textContent = "Bridge unavailable — using built-in fallback palette and local toggle.";
  } else {
    bridgeStatus.textContent = "Connecting…";
  }
}

toggleBtn.addEventListener("click", async () => {
  const next = !(data && data.transparent !== false);
  await browser.runtime.sendMessage({ type: "setTransparency", enabled: next });
  await load();
});

themePages.addEventListener("change", () => {
  savePatch({ themePages: themePages.checked });
});

themeWhenTransparent.addEventListener("change", () => {
  savePatch({ themeWhenTransparent: themeWhenTransparent.checked });
});

opacityInput.addEventListener("input", () => {
  const value = Number(opacityInput.value);
  opacityValue.textContent = `${Math.round(value * 100)}%`;
  savePatch({ pageOpacity: value });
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
