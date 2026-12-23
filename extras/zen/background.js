"use strict";

const STORE_KEY = "klassZen";
const NATIVE_HOST = "zen_klass";

// Used until the native bridge supplies the real Klass palette.
const DEFAULT_PALETTE = {
  mode: "default",
  light: false,
  accent: "#49cdff",
  accentHover: "#83ddff",
  inactive: "#52a6c5",
  bg: "#233640",
  surface: "#27414e",
  raised: "#2c4a5a",
  border: "#356075",
  text: "#eef4f7",
  textDim: "#a7bcc6",
  link: "#8fdcff",
  linkHover: "#c4eeff",
  linkVisited: "#b6c9ee",
  selectionBg: "#2f6b86",
  selectionFg: "#ffffff",
  controlBg: "#2b495a",
};

const DEFAULT_STATE = {
  transparent: true,
  themePages: true,
  themeWhenTransparent: false,
  pageOpacity: 0.58,
  palette: DEFAULT_PALETTE,
  mode: "",
  glassEnabled: null,
  bridge: "starting",
};

let nativePort = null;
let reconnectTimer = null;
let reconnectDelay = 1000;

// Serialize all read-modify-write storage updates. Native messages, toolbar
// clicks and the options page can otherwise race and overwrite each other.
let stateQueue = Promise.resolve();
function withStateLock(task) {
  const run = stateQueue.then(task, task);
  stateQueue = run.catch(() => {});
  return run;
}

async function readData() {
  const stored = await browser.storage.local.get(STORE_KEY);
  const value = stored[STORE_KEY] || {};
  return {
    ...DEFAULT_STATE,
    ...value,
    palette: {
      ...DEFAULT_PALETTE,
      ...(value.palette || {}),
    },
  };
}

async function getData() {
  return withStateLock(readData);
}

async function saveData(data) {
  await browser.storage.local.set({ [STORE_KEY]: data });
}

// The chrome-side CSS keys off this pref with @media -moz-pref(). Firefox
// extensions cannot set arbitrary prefs, but browserSettings exposes this one
// through an official API; "mouseup" means opaque, "mousedown" means the
// normal transparent Zen appearance.
async function applyTransparencyPref(transparent) {
  try {
    await browser.browserSettings.contextMenuShowEvent.set({
      value: transparent ? "mousedown" : "mouseup",
    });
  } catch (err) {
    console.warn("[KlassZen] could not update transparency signal pref:", err);
  }
}

async function updateAction(transparent) {
  const base = transparent ? "icons/icon-on" : "icons/icon-off";
  const jobs = [
    browser.browserAction.setIcon({
      path: {
        16: `${base}-16.png`,
        32: `${base}-32.png`,
        48: `${base}-48.png`,
        96: `${base}-96.png`,
      },
    }),
    browser.browserAction.setTitle({
      title: `Klass Zen — transparency ${transparent ? "ON" : "OFF"} (click to toggle)`,
    }),
    browser.browserAction.setBadgeText({ text: transparent ? "" : "OFF" }),
  ];
  if (transparent) {
    jobs.push(browser.browserAction.setBadgeBackgroundColor({ color: "#00000000" }));
  } else {
    jobs.push(browser.browserAction.setBadgeBackgroundColor({ color: "#7a4b00" }));
  }
  if (typeof browser.browserAction.setBadgeTextColor === "function") {
    jobs.push(browser.browserAction.setBadgeTextColor({ color: "#ffffff" }));
  }
  await Promise.allSettled(jobs);
}

function postNative(message) {
  if (!nativePort) return false;
  try {
    nativePort.postMessage(message);
    return true;
  } catch (err) {
    return false;
  }
}

async function setBridgeStatus(status) {
  await withStateLock(async () => {
    const data = await readData();
    if (data.bridge === status) return;
    data.bridge = status;
    await saveData(data);
  }).catch(() => {});
}

function scheduleReconnect() {
  if (reconnectTimer) return;
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    connectNative();
  }, reconnectDelay);
  reconnectDelay = Math.min(reconnectDelay * 2, 30000);
}

function connectNative() {
  if (nativePort) return;
  let port;
  try {
    port = browser.runtime.connectNative(NATIVE_HOST);
  } catch (err) {
    setBridgeStatus("unavailable");
    scheduleReconnect();
    return;
  }
  nativePort = port;

  port.onMessage.addListener((msg) => {
    if (!msg || typeof msg !== "object") return;
    reconnectDelay = 1000;
    if (msg.type === "theme") {
      applyHostTheme(msg).catch((err) => console.warn("[KlassZen] theme:", err));
    } else if (msg.type === "state") {
      applyHostState(Boolean(msg.enabled), msg.glassEnabled).catch((err) =>
        console.warn("[KlassZen] state:", err)
      );
    }
  });

  port.onDisconnect.addListener(() => {
    if (nativePort === port) nativePort = null;
    setBridgeStatus("unavailable");
    scheduleReconnect();
  });

  postNative({ type: "getTheme" });
  postNative({ type: "getState" });
}

async function applyHostTheme(msg) {
  await withStateLock(async () => {
    const data = await readData();
    data.palette = {
      ...DEFAULT_PALETTE,
      ...(msg.palette || {}),
    };
    data.mode = msg.mode || data.palette.mode || "";
    data.bridge = "connected";
    await saveData(data);
  });
}

async function applyHostState(enabled, glassEnabled) {
  await withStateLock(async () => {
    const data = await readData();
    const previous = data.transparent;
    data.transparent = Boolean(enabled);
    if (typeof glassEnabled === "boolean") data.glassEnabled = glassEnabled;
    data.bridge = "connected";
    await saveData(data);
    if (previous !== data.transparent) {
      await Promise.allSettled([
        applyTransparencyPref(data.transparent),
        updateAction(data.transparent),
      ]);
    }
  });
}

async function setTransparency(enabled, { notifyHost = true } = {}) {
  const next = await withStateLock(async () => {
    const data = await readData();
    const value = Boolean(enabled);
    const changed = data.transparent !== value;
    data.transparent = value;
    await saveData(data);
    if (changed) {
      await Promise.allSettled([
        applyTransparencyPref(value),
        updateAction(value),
      ]);
    }
    return value;
  });
  if (notifyHost) postNative({ type: "setState", enabled: next });
  return next;
}

async function toggleTransparency() {
  return withStateLock(async () => {
    const data = await readData();
    const next = !data.transparent;
    const changed = data.transparent !== next;
    data.transparent = next;
    await saveData(data);
    if (changed) {
      await Promise.allSettled([
        applyTransparencyPref(next),
        updateAction(next),
      ]);
    }
    return next;
  }).then((next) => {
    postNative({ type: "setState", enabled: next });
    return next;
  });
}

async function updateOptions(patch) {
  await withStateLock(async () => {
    const data = await readData();
    if (typeof patch.themePages === "boolean") data.themePages = patch.themePages;
    if (typeof patch.themeWhenTransparent === "boolean") {
      data.themeWhenTransparent = patch.themeWhenTransparent;
    }
    if (typeof patch.pageOpacity === "number" && Number.isFinite(patch.pageOpacity)) {
      data.pageOpacity = Math.max(0.3, Math.min(0.95, patch.pageOpacity));
    }
    await saveData(data);
  });
}

async function init() {
  const data = await getData();
  await Promise.allSettled([
    applyTransparencyPref(data.transparent),
    updateAction(data.transparent),
    saveData(data),
  ]);
  browser.alarms.create("klass-sync", { periodInMinutes: 1 });
  connectNative();
}

browser.browserAction.onClicked.addListener(() => {
  toggleTransparency().catch((err) => console.warn("[KlassZen]", err));
});

browser.commands.onCommand.addListener((command) => {
  if (command === "toggle-transparency") {
    toggleTransparency().catch((err) => console.warn("[KlassZen]", err));
  }
});

browser.runtime.onMessage.addListener((msg) => {
  if (!msg || typeof msg !== "object") return undefined;
  if (msg.type === "setTransparency") {
    return setTransparency(Boolean(msg.enabled)).then((transparent) => ({
      ok: true,
      transparent,
    }));
  }
  if (msg.type === "toggleTransparency") {
    return toggleTransparency().then((transparent) => ({ ok: true, transparent }));
  }
  if (msg.type === "setOptions") {
    return updateOptions(msg.patch || {}).then(() => ({ ok: true }));
  }
  if (msg.type === "refreshTheme") {
    if (nativePort) {
      postNative({ type: "getTheme" });
      postNative({ type: "getState" });
    } else {
      reconnectDelay = 1000;
      connectNative();
    }
    return Promise.resolve({ ok: true });
  }
  if (msg.type === "getStatus") {
    return getData().then((data) => ({
      ...data,
      nativeConnected: Boolean(nativePort),
    }));
  }
  return undefined;
});

browser.alarms.onAlarm.addListener((alarm) => {
  if (alarm.name !== "klass-sync") return;
  if (!nativePort) {
    reconnectDelay = 1000;
    connectNative();
  } else {
    postNative({ type: "getTheme" });
    postNative({ type: "getState" });
  }
});

init().catch((err) => console.warn("[KlassZen] init failed:", err));
