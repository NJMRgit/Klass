"use strict";

// Minimal external-message bridge added to Zen Internet by the Klass Zen
// installer. It pauses/restores Zen Internet's page styling when Klass switches
// into/out of opaque mode, and reports which hosts Zen Internet styles.
(() => {
  const ALLOWED = "klass-zen@local";
  const SETTINGS_KEY = "transparentZenSettings";
  const BACKUP_KEY = "_klassOriginalStyling";

  function normalizeHost(host) {
    const text = String(host || "").trim().toLowerCase();
    return text.startsWith("www.") ? text.slice(4) : text;
  }

  function addStyleHost(hosts, raw) {
    let host = String(raw || "").trim().toLowerCase();
    if (!host) return;
    if (host.endsWith(".css")) host = host.slice(0, -4);
    if (host.startsWith("+") || host.startsWith("-")) host = host.slice(1);
    if (host && !host.includes("*")) hosts.add(normalizeHost(host));
  }

  async function getStyledHosts() {
    const stored = await browser.storage.local.get([
      SETTINGS_KEY,
      BACKUP_KEY,
      "skipThemingList",
      "skipForceThemingList",
      "styles",
      "stylesMapping",
      "userStylesMapping",
    ]);
    const current = stored[SETTINGS_KEY] || {};
    const backup = stored[BACKUP_KEY];
    const settings = {
      enableStyling: true,
      forceStyling: false,
      whitelistMode: false,
      whitelistStyleMode: false,
      ...current,
    };
    // While opaque Klass sets enableStyling=false; use the saved original
    // value to know which hosts will be styled again once glass returns.
    if (backup && typeof backup.enableStyling === "boolean") {
      settings.enableStyling = backup.enableStyling;
    }
    if (!settings.enableStyling) return { ok: true, hosts: [], all: false };

    const skip = new Set(
      (Array.isArray(stored.skipThemingList) ? stored.skipThemingList : [])
        .map(normalizeHost)
        .filter(Boolean)
    );

    if (settings.whitelistStyleMode) {
      return { ok: true, hosts: [...skip], all: false };
    }

    if (settings.forceStyling) {
      if (settings.whitelistMode) {
        const force = (Array.isArray(stored.skipForceThemingList)
          ? stored.skipForceThemingList
          : []
        )
          .map(normalizeHost)
          .filter(Boolean);
        return { ok: true, hosts: force, all: false };
      }
      // Force styling without a whitelist covers every site.
      return { ok: true, hosts: [], all: true };
    }

    const hosts = new Set();
    const styles = stored.styles && stored.styles.website
      ? stored.styles.website
      : {};
    for (const key of Object.keys(styles)) addStyleHost(hosts, key);
    const mapping = {
      ...(stored.stylesMapping && stored.stylesMapping.mapping
        ? stored.stylesMapping.mapping
        : {}),
    };
    if (stored.userStylesMapping && stored.userStylesMapping.mapping) {
      for (const [source, targets] of Object.entries(stored.userStylesMapping.mapping)) {
        if (!mapping[source]) mapping[source] = [];
        for (const target of targets || []) {
          if (!mapping[source].includes(target)) mapping[source].push(target);
        }
      }
    }
    for (const targets of Object.values(mapping)) {
      for (const target of targets || []) addStyleHost(hosts, target);
    }
    for (const host of skip) hosts.delete(host);
    return { ok: true, hosts: [...hosts], all: false };
  }

  // Apply the just-saved settings to all open tabs and wait for that pass to
  // finish. The Klass background publishes the styled-host list only after
  // restore resolves, so waiting here guarantees Zen Internet's CSS is already
  // on the page before Klass removes its temporary opaque styling.
  async function refreshNow() {
    try {
      if (typeof refreshAllTabs === "function") {
        await refreshAllTabs();
      }
    } catch (err) {}
  }

  async function disableStyling() {
    const stored = await browser.storage.local.get([SETTINGS_KEY, BACKUP_KEY]);
    const current = stored[SETTINGS_KEY] || {};
    if (!stored[BACKUP_KEY]) {
      await browser.storage.local.set({
        [BACKUP_KEY]: { enableStyling: current.enableStyling !== false },
      });
    }
    await browser.storage.local.set({
      [SETTINGS_KEY]: { ...current, enableStyling: false },
    });
    await refreshNow();
    return { ok: true, disabled: true };
  }

  async function restoreStyling() {
    const stored = await browser.storage.local.get([SETTINGS_KEY, BACKUP_KEY]);
    const backup = stored[BACKUP_KEY];
    if (!backup) return { ok: true, restored: false };
    const current = stored[SETTINGS_KEY] || {};
    await browser.storage.local.set({
      [SETTINGS_KEY]: {
        ...current,
        enableStyling: backup.enableStyling !== false,
      },
    });
    await browser.storage.local.remove(BACKUP_KEY);
    await refreshNow();
    return { ok: true, restored: true };
  }

  async function status() {
    const stored = await browser.storage.local.get(BACKUP_KEY);
    return { ok: true, patched: true, paused: Boolean(stored[BACKUP_KEY]) };
  }

  browser.runtime.onMessageExternal.addListener((message, sender) => {
    if (!sender || sender.id !== ALLOWED) {
      return Promise.resolve({ ok: false, error: "forbidden" });
    }
    if (!message || typeof message !== "object") {
      return Promise.resolve({ ok: false, error: "invalid message" });
    }
    if (message.type === "klassDisableStyling") return disableStyling();
    if (message.type === "klassRestore") return restoreStyling();
    if (message.type === "klassGetStyledHosts") return getStyledHosts();
    if (message.type === "klassPing" || message.type === "klassStatus") return status();
    return Promise.resolve({ ok: false, error: "unknown message" });
  });
})();
