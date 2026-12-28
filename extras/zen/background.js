"use strict";

const STORE_KEY = "klassZen";
const NATIVE_HOST = "zen_klass";

// Used until the native bridge supplies the real Klass palette.
const DEFAULT_PALETTE = {
  mode: "default",
  light: false,
  accent: "#315c6c",
  accentHover: "#2a4e5c",
  inactive: "#52a6c5",
  bg: "#2a424b",
  surface: "#2d4f5c",
  raised: "#305d6e",
  border: "#347188",
  text: "#ffffff",
  textDim: "#c6d6df",
  link: "#b0eaff",
  linkHover: "#e2f7ff",
  linkVisited: "#c5def9",
  selectionBg: "#2d5564",
  selectionFg: "#ffffff",
  controlBg: "#294d5a",
};

const PALETTE_COLOR_KEYS = [
  "accent", "accentHover", "inactive", "bg", "surface", "raised", "border",
  "text", "textDim", "link", "linkHover", "linkVisited", "selectionBg",
  "selectionFg", "controlBg",
];
const HEX_COLOR_RE = /^#[0-9a-fA-F]{6}$/;

function sanitizePalette(raw) {
  const out = { ...DEFAULT_PALETTE };
  if (!raw || typeof raw !== "object") return out;
  if (typeof raw.mode === "string") out.mode = raw.mode.slice(0, 64);
  if (typeof raw.light === "boolean") out.light = raw.light;
  for (const key of PALETTE_COLOR_KEYS) {
    const value = raw[key];
    out[key] = typeof value === "string" && HEX_COLOR_RE.test(value)
      ? value
      : DEFAULT_PALETTE[key];
  }
  return out;
}

const DEFAULT_STATE = {
  enabled: true,
  transparent: true,
  pageEngine: "klass",
  themePages: true,
  themeWhenTransparent: false,
  palette: DEFAULT_PALETTE,
  mode: "",
  glassEnabled: null,
  bridge: "starting",
  zenInternetBridge: "starting",
  zenInternetHosts: [],
  zenInternetAll: false,
};

const ZEN_INTERNET_EXTENSION_ID = "{91aa3897-2634-4a8a-9092-279db23a7689}";

async function sendExternal(extensionId, message) {
  try {
    const result = await browser.runtime.sendMessage(extensionId, message);
    if (result && result.ok === false) {
      throw new Error(result.error || "bridge rejected request");
    }
    return { ok: true, result };
  } catch (err) {
    return { ok: false, error: String(err && err.message ? err.message : err) };
  }
}

let nativePort = null;
let reconnectTimer = null;
let reconnectDelay = 1000;
let masterEnabled = true;
const ackWaiters = [];

function waitNativeAck(timeout = 700) {
  return new Promise((resolve) => {
    const waiter = {
      resolve,
      timer: setTimeout(() => {
        const index = ackWaiters.indexOf(waiter);
        if (index !== -1) ackWaiters.splice(index, 1);
        resolve(null);
      }, timeout),
    };
    ackWaiters.push(waiter);
  });
}

function resolveNativeAck(msg) {
  const waiter = ackWaiters.shift();
  if (!waiter) return;
  clearTimeout(waiter.timer);
  waiter.resolve(msg);
}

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
    palette: sanitizePalette(value.palette),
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

async function resetTransparencyPref() {
  try {
    if (typeof browser.browserSettings.contextMenuShowEvent.clear === "function") {
      await browser.browserSettings.contextMenuShowEvent.clear({});
    } else {
      await browser.browserSettings.contextMenuShowEvent.set({ value: "mousedown" });
    }
  } catch (err) {
    console.warn("[KlassZen] could not reset transparency signal pref:", err);
  }
}

async function updateAction(enabled) {
  const on = enabled !== false;
  const base = on ? "icons/icon-on" : "icons/icon-off";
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
      title: `Klass Zen — ${on ? "enabled" : "disabled (Zen defaults restored)"} (click to toggle)`,
    }),
    browser.browserAction.setBadgeText({ text: on ? "" : "OFF" }),
  ];
  if (on) {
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
  if (reconnectTimer || !masterEnabled) return;
  reconnectTimer = setTimeout(() => {
    reconnectTimer = null;
    if (masterEnabled) connectNative();
  }, reconnectDelay);
  reconnectDelay = Math.min(reconnectDelay * 2, 30000);
}

function openNativeConnection() {
  if (nativePort) return nativePort;
  let port;
  try {
    port = browser.runtime.connectNative(NATIVE_HOST);
  } catch (err) {
    setBridgeStatus("unavailable");
    scheduleReconnect();
    return null;
  }
  nativePort = port;

  port.onMessage.addListener((msg) => {
    if (!msg || typeof msg !== "object") return;
    reconnectDelay = 1000;
    if (msg.type === "ack") {
      resolveNativeAck(msg);
    } else if (msg.type === "theme") {
      applyHostTheme(msg).catch((err) => console.warn("[KlassZen] theme:", err));
    } else if (msg.type === "state") {
      applyHostState(Boolean(msg.enabled), msg.glassEnabled).catch((err) =>
        console.warn("[KlassZen] state:", err)
      );
    }
  });

  port.onDisconnect.addListener(() => {
    if (nativePort === port) nativePort = null;
    if (masterEnabled) {
      setBridgeStatus("unavailable");
      scheduleReconnect();
    } else {
      setBridgeStatus("disabled");
    }
  });

  return port;
}

function connectNative() {
  if (nativePort) return;
  if (!masterEnabled) {
    setBridgeStatus("disabled");
    return;
  }
  const port = openNativeConnection();
  if (!port) return;
  postNative({ type: "setEnabled", enabled: true });
  postNative({ type: "getTheme" });
  postNative({ type: "getState" });
}

async function updateHostMaster(enabled) {
  const on = Boolean(enabled);
  if (!nativePort) {
    if (on) {
      connectNative();
    } else {
      openNativeConnection();
    }
    if (!nativePort) return;
  }
  const port = nativePort;
  const ack = waitNativeAck();
  postNative({ type: "setEnabled", enabled: on });
  await ack;
  if (!on && nativePort === port) {
    try {
      port.disconnect();
    } catch (_) {}
    nativePort = null;
    await setBridgeStatus("disabled");
  }
}

async function applyHostTheme(msg) {
  if (!masterEnabled) return;
  await withStateLock(async () => {
    const data = await readData();
    if (data.enabled === false) return;
    data.palette = sanitizePalette(msg.palette);
    data.mode = typeof msg.mode === "string"
      ? msg.mode.slice(0, 64)
      : (data.palette.mode || "");
    data.bridge = "connected";
    await saveData(data);
  });
  schedulePageSync();
}

// Keep the transparency flag and the Zen Internet host cache in sync. While
// opaque (and while entering glass from opaque), clear the cached host list so
// page scripts never clear Klass styling for a host until Zen Internet has
// actually been restored and reported its live styled hosts.
function setTransparencyField(data, enabled) {
  const value = Boolean(enabled);
  const changed = data.transparent !== value;
  data.transparent = value;
  if (!value || changed) {
    data.zenInternetHosts = [];
    data.zenInternetAll = false;
  }
  return changed;
}

async function applyHostState(enabled, glassEnabled) {
  if (!masterEnabled) return;
  let transparentChanged = false;
  await withStateLock(async () => {
    const data = await readData();
    if (data.enabled === false) return;
    // The bridge toggle now controls the whole integration; transparency
    // follows the active Klass theme's Glass switch reported by the host.
    const transparent = typeof glassEnabled === "boolean" ? glassEnabled : Boolean(enabled);
    transparentChanged = setTransparencyField(data, transparent);
    if (typeof glassEnabled === "boolean") data.glassEnabled = glassEnabled;
    data.bridge = "connected";
    await saveData(data);
  });
  if (transparentChanged) {
    const data = await getData();
    await Promise.allSettled([
      applyTransparencyPref(data.transparent),
      updateAction(data.enabled !== false),
    ]);
  }
  schedulePageSync();
}

async function setTransparency(enabled, { notifyHost = true } = {}) {
  const next = await withStateLock(async () => {
    const data = await readData();
    const value = Boolean(enabled);
    const changed = setTransparencyField(data, value);
    await saveData(data);
    if (changed && data.enabled !== false) {
      await Promise.allSettled([
        applyTransparencyPref(value),
        updateAction(true),
      ]);
    }
    return value;
  });
  if (notifyHost) postNative({ type: "setState", enabled: next });
  schedulePageSync();
  return next;
}

async function toggleTransparency() {
  return withStateLock(async () => {
    const data = await readData();
    const next = !data.transparent;
    const changed = setTransparencyField(data, next);
    await saveData(data);
    if (changed && data.enabled !== false) {
      await Promise.allSettled([
        applyTransparencyPref(next),
        updateAction(true),
      ]);
    }
    return next;
  }).then((next) => {
    postNative({ type: "setState", enabled: next });
    schedulePageSync();
    return next;
  });
}

async function setEnabled(enabled) {
  const value = Boolean(enabled);
  masterEnabled = value;
  if (!value && reconnectTimer) {
    clearTimeout(reconnectTimer);
    reconnectTimer = null;
  }
  const data = await withStateLock(async () => {
    const current = await readData();
    current.enabled = value;
    if (!value) {
      current.zenInternetHosts = [];
      current.zenInternetAll = false;
      current.bridge = "disabled";
    }
    await saveData(current);
    return current;
  });
  await Promise.allSettled([
    value ? applyTransparencyPref(data.transparent) : resetTransparencyPref(),
    updateAction(value),
  ]);
  if (!value) {
    await sendExternal(ZEN_INTERNET_EXTENSION_ID, { type: "klassRestore" });
  }
  await updateHostMaster(value);
  schedulePageSync();
  return value;
}

async function toggleEnabled() {
  const data = await getData();
  return setEnabled(data.enabled === false);
}

async function updateOptions(patch) {
  await withStateLock(async () => {
    const data = await readData();
    if (patch.pageEngine === "klass" || patch.pageEngine === "off") {
      data.pageEngine = patch.pageEngine;
    }
    if (typeof patch.themePages === "boolean") data.themePages = patch.themePages;
    if (typeof patch.themeWhenTransparent === "boolean") {
      data.themeWhenTransparent = patch.themeWhenTransparent;
    }
    await saveData(data);
  });
}

// Pause Zen Internet's page styling while the built-in Klass page engine is
// active (opaque mode), and restore it again when transparency comes back.
async function setPageBridgeStatus(patch) {
  await withStateLock(async () => {
    const data = await readData();
    let changed = false;
    for (const [key, value] of Object.entries(patch)) {
      if (data[key] !== value) {
        data[key] = value;
        changed = true;
      }
    }
    if (changed) await saveData(data);
  }).catch(() => {});
}

const CONTENT_SETTLE_TIMEOUT = 4000;

// Give content scripts a chance to finish applying the Klass theme before Zen
// Internet's stylesheet is removed. Klass reads its style snapshot without Zen
// Internet's rules, but keeping Zen Internet's CSS on screen until the inline
// Klass styles are in place avoids a default-theme flash during the switch.
async function waitForPagesSettled(target) {
  let tabs = [];
  try {
    tabs = await browser.tabs.query({});
  } catch (_) {
    return;
  }
  let timeoutId = null;
  const timeout = new Promise((resolve) => {
    timeoutId = setTimeout(() => resolve({ timeout: true }), CONTENT_SETTLE_TIMEOUT);
  });
  const waits = [];
  try {
    for (const tab of tabs) {
      if (!tab || typeof tab.id !== "number" || tab.id < 0) continue;
      try {
        const request = browser.tabs
          .sendMessage(tab.id, { type: "klassWaitSettled", target }, { frameId: 0 })
          .catch(() => null);
        waits.push(Promise.race([request, timeout]));
      } catch (_) {}
    }
    if (waits.length) await Promise.allSettled(waits);
  } finally {
    if (timeoutId !== null) clearTimeout(timeoutId);
  }
}

async function syncPageTheme() {
  const data = await getData();
  const engine = data.pageEngine || "klass";

  if (data.enabled === false || engine !== "klass" || data.themePages === false) {
    const zi = await sendExternal(ZEN_INTERNET_EXTENSION_ID, {
      type: "klassRestore",
    });
    await setPageBridgeStatus({
      zenInternetBridge: zi.ok ? "connected" : "unavailable",
      zenInternetHosts: [],
      zenInternetAll: false,
    });
    return;
  }

  const themeAllPages = !data.transparent || data.themeWhenTransparent === true;

  if (themeAllPages) {
    // Opaque mode (or explicit transparent theming): Klass handles every page,
    // so pause Zen Internet to avoid stacked styles. Clear the cached host list
    // before pausing so a later switch back to glass starts without stale hosts.
    await setPageBridgeStatus({
      zenInternetHosts: [],
      zenInternetAll: false,
    });
    await waitForPagesSettled({
      transparent: data.transparent !== false,
      themeWhenTransparent: data.themeWhenTransparent === true,
      hostsEmpty: true,
    });
    const latest = await getData();
    const stillThemeAllPages =
      latest.enabled !== false &&
      (latest.pageEngine || "klass") === "klass" &&
      latest.themePages !== false &&
      (!latest.transparent || latest.themeWhenTransparent === true);
    if (!stillThemeAllPages) return;
    const zi = await sendExternal(ZEN_INTERNET_EXTENSION_ID, {
      type: "klassDisableStyling",
    });
    await setPageBridgeStatus({
      zenInternetBridge: zi.ok ? "connected" : "unavailable",
    });
    return;
  }

  // Transparent mode: Zen Internet keeps its pages, and Klass themes the rest.
  // Query the host list while paused (the bridge reads its saved original
  // settings), restore Zen Internet first so its page styles are applied, and
  // only then publish the host list to the content scripts. That ordering keeps
  // Klass styling on Zen Internet hosts until their replacement styling exists.
  const hostsRes = await sendExternal(ZEN_INTERNET_EXTENSION_ID, {
    type: "klassGetStyledHosts",
  });
  const info = hostsRes.ok && hostsRes.result ? hostsRes.result : {};
  const hosts = Array.isArray(info.hosts) ? info.hosts : [];

  const latest = await getData();
  if (
    latest.enabled === false ||
    (latest.pageEngine || "klass") !== "klass" ||
    latest.themePages === false ||
    !latest.transparent ||
    latest.themeWhenTransparent === true
  ) {
    return;
  }

  const zi = await sendExternal(ZEN_INTERNET_EXTENSION_ID, {
    type: "klassRestore",
  });
  await setPageBridgeStatus({
    zenInternetBridge: zi.ok ? "connected" : "unavailable",
    zenInternetHosts: hosts,
    zenInternetAll: info.all === true,
  });
}

let pageSyncRunning = false;
let pageSyncQueued = false;
function schedulePageSync() {
  if (pageSyncRunning) {
    pageSyncQueued = true;
    return;
  }
  pageSyncRunning = true;
  (async () => {
    try {
      do {
        pageSyncQueued = false;
        await syncPageTheme();
      } while (pageSyncQueued);
    } catch (err) {
      console.warn("[KlassZen] page sync:", err);
    } finally {
      pageSyncRunning = false;
    }
  })();
}

async function init() {
  const data = await getData();
  masterEnabled = data.enabled !== false;
  await Promise.allSettled([
    masterEnabled ? applyTransparencyPref(data.transparent) : resetTransparencyPref(),
    updateAction(masterEnabled),
    saveData(data),
  ]);
  browser.alarms.create("klass-sync", { periodInMinutes: 1 });
  if (masterEnabled) {
    connectNative();
  } else {
    updateHostMaster(false).catch(() => {});
  }
  schedulePageSync();
}

browser.browserAction.onClicked.addListener(() => {
  toggleEnabled().catch((err) => console.warn("[KlassZen]", err));
});

browser.commands.onCommand.addListener((command) => {
  if (command === "toggle-transparency" || command === "toggle-klass-zen") {
    toggleEnabled().catch((err) => console.warn("[KlassZen]", err));
  }
});

function isOwnOptionsPage(sender) {
  if (!sender || sender.id !== browser.runtime.id) return false;
  const optionsUrl = browser.runtime.getURL("options.html");
  return typeof sender.url === "string" && sender.url.startsWith(optionsUrl);
}

browser.runtime.onMessage.addListener((msg, sender) => {
  if (!msg || typeof msg !== "object") return undefined;
  // Only our own options page may drive state-changing actions. Content
  // scripts and other extensions have no reason to send these messages.
  if (!isOwnOptionsPage(sender)) return undefined;
  if (msg.type === "setEnabled") {
    return setEnabled(Boolean(msg.enabled)).then((enabled) => ({
      ok: true,
      enabled,
    }));
  }
  if (msg.type === "toggleEnabled") {
    return toggleEnabled().then((enabled) => ({ ok: true, enabled }));
  }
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
    return updateOptions(msg.patch || {}).then(() => {
      schedulePageSync();
      return { ok: true };
    });
  }
  if (msg.type === "refreshTheme") {
    if (!masterEnabled) {
      schedulePageSync();
      return Promise.resolve({ ok: true });
    }
    if (nativePort) {
      postNative({ type: "getTheme" });
      postNative({ type: "getState" });
    } else {
      reconnectDelay = 1000;
      connectNative();
    }
    schedulePageSync();
    return Promise.resolve({ ok: true });
  }
  if (msg.type === "getStatus") {
    return getData().then((data) => ({
      transparent: data.transparent,
      pageEngine: data.pageEngine,
      themePages: data.themePages,
      themeWhenTransparent: data.themeWhenTransparent,
      palette: data.palette,
      mode: data.mode,
      glassEnabled: data.glassEnabled,
      bridge: data.bridge,
      zenInternetBridge: data.zenInternetBridge,
      nativeConnected: Boolean(nativePort),
    }));
  }
  return undefined;
});

browser.alarms.onAlarm.addListener((alarm) => {
  if (alarm.name !== "klass-sync") return;
  if (!masterEnabled) return;
  if (!nativePort) {
    reconnectDelay = 1000;
    connectNative();
  } else {
    postNative({ type: "getTheme" });
    postNative({ type: "getState" });
  }
  schedulePageSync();
});

init().catch((err) => console.warn("[KlassZen] init failed:", err));
