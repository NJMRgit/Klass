"use strict";

(() => {
  if (window.__klassZenContentLoaded) return;
  window.__klassZenContentLoaded = true;

  const STORE_KEY = "klassZen";
  const STYLE_ID = "klass-zen-page-style";
  const IS_YOUTUBE =
    /(^|\.)youtube\.com$/i.test(location.hostname) ||
    /(^|\.)youtube-nocookie\.com$/i.test(location.hostname);

  const FALLBACK_PALETTE = {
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

  function hexToRgb(value) {
    const text = String(value || "").trim().replace(/^#/, "");
    if (/^[0-9a-f]{3}$/i.test(text)) {
      return [
        parseInt(text[0] + text[0], 16),
        parseInt(text[1] + text[1], 16),
        parseInt(text[2] + text[2], 16),
      ];
    }
    if (/^[0-9a-f]{6}$/i.test(text)) {
      return [
        parseInt(text.slice(0, 2), 16),
        parseInt(text.slice(2, 4), 16),
        parseInt(text.slice(4, 6), 16),
      ];
    }
    return [0, 0, 0];
  }

  function rgba(value, alpha) {
    const [r, g, b] = hexToRgb(value);
    const a = Math.max(0, Math.min(1, Number(alpha)));
    return `rgba(${r}, ${g}, ${b}, ${a.toFixed(3)})`;
  }

  function mixRgb(a, b, amount) {
    const A = hexToRgb(a);
    const B = hexToRgb(b);
    const t = Math.max(0, Math.min(1, Number(amount)));
    const c = (i) => Math.round(A[i] * (1 - t) + B[i] * t);
    return `rgb(${c(0)}, ${c(1)}, ${c(2)})`;
  }

  function clampOpacity(value) {
    const n = Number(value);
    if (!Number.isFinite(n)) return 0.58;
    return Math.max(0.3, Math.min(0.95, n));
  }

  // YouTube is a complex app with its own hardcoded dark surfaces. Keep its
  // layout/media intact, tint the shell with the Klass palette, and avoid
  // touching the video player's own controls.
  function buildYouTubeCss(p, v) {
    const layer = rgba(p.text, 0.1);
    const layerStrong = rgba(p.text, 0.18);
    const accentSoft = rgba(p.accent, 0.2);
    const accentSoftHover = rgba(p.accent, 0.3);
    const textDisabled = mixRgb(p.textDim, p.bg, 0.55);
    const inverseSecondary = mixRgb(p.bg, p.text, 0.35);
    const { pageBg, surfaceBg, raisedBg, controlBg, onAccent } = v;
    const root = "html:root body ytd-app";
    const tint = `${root} :where(*:not(.html5-video-player):not(.html5-video-player *))`;

    return `
:root:root {
  color-scheme: ${p.light ? "light" : "dark"} !important;
  accent-color: ${p.accent} !important;
  --kz-accent: ${p.accent};
  --kz-accent-hover: ${p.accentHover};
  --kz-bg: ${pageBg};
  --kz-bg-solid: ${p.bg};
  --kz-surface: ${surfaceBg};
  --kz-raised: ${raisedBg};
  --kz-text: ${p.text};
  --kz-dim: ${p.textDim};
  --kz-link: ${p.link};
  --kz-link-hover: ${p.linkHover};
  --kz-link-visited: ${p.linkVisited};
  --kz-border: ${p.border};
  --kz-selection-bg: ${p.selectionBg};
  --kz-selection-fg: ${p.selectionFg};
  --kz-on-accent: ${onAccent};
  --kz-control-bg: ${controlBg};
  --kz-layer: ${layer};
  --kz-layer-strong: ${layerStrong};
  --kz-accent-soft: ${accentSoft};
  --kz-accent-soft-hover: ${accentSoftHover};

  --yt-sys-color-baseline--base-background: ${pageBg} !important;
  --yt-sys-color-baseline--raised-background: ${surfaceBg} !important;
  --yt-sys-color-baseline--surface-container: ${surfaceBg} !important;
  --yt-sys-color-baseline--menu-background: ${raisedBg} !important;
  --yt-sys-color-baseline--solid-background: ${p.text} !important;
  --yt-sys-color-baseline--inverted-background: ${p.text} !important;
  --yt-sys-color-baseline--inverted-background-hover: ${p.light ? "#000000" : "#ffffff"} !important;
  --yt-sys-color-baseline--text-primary: ${p.text} !important;
  --yt-sys-color-baseline--text-secondary: ${p.textDim} !important;
  --yt-sys-color-baseline--text-disabled: ${textDisabled} !important;
  --yt-sys-color-baseline--text-primary-inverse: ${p.bg} !important;
  --yt-sys-color-baseline--text-secondary-inverse: ${inverseSecondary} !important;
  --yt-sys-color-baseline--icon-active-other: ${p.text} !important;
  --yt-sys-color-baseline--call-to-action: ${p.link} !important;
  --yt-sys-color-baseline--call-to-action-hover: ${p.linkHover} !important;
  --yt-sys-color-baseline--call-to-action-inverse: ${p.accent} !important;
  --yt-sys-color-baseline--outline: ${p.border} !important;
  --yt-sys-color-baseline--outline-opaque: ${p.border} !important;
  --yt-sys-color-baseline--outline-rim: ${p.border} !important;
  --yt-sys-color-baseline--tonal-background: ${accentSoft} !important;
  --yt-sys-color-baseline--tonal-state-layer: ${accentSoftHover} !important;
  --yt-sys-color-baseline--tonal-hover-light: ${accentSoftHover} !important;
  --yt-sys-color-baseline--additive-background: ${layer} !important;
  --yt-sys-color-baseline--button-chip-background-hover: ${layerStrong} !important;
  --yt-sys-color-baseline--mono-tonal-hover: ${layerStrong} !important;
  --yt-sys-color-baseline--suggested-action: ${accentSoftHover} !important;
  --yt-sys-color-baseline--suggested-action-hover: ${accentSoftHover} !important;
  --yt-sys-color-baseline--wordmark-text: ${p.text} !important;
  --yt-sys-color-baseline--frost-container-heavy: ${rgba(p.bg, 0.85)} !important;
  --yt-sys-color-baseline--frost-container-semi-heavy: ${rgba(p.bg, 0.75)} !important;
  --yt-sys-color-baseline--frost-container-medium: ${rgba(p.bg, 0.6)} !important;
  --yt-sys-color-baseline--frost-container-light: ${rgba(p.bg, 0.3)} !important;
  --yt-sys-color-baseline--frosted-glass-desktop: ${rgba(p.bg, 0.8)} !important;
  --yt-sys-color-baseline--frosted-glass-mobile: ${rgba(p.bg, 0.7)} !important;

  --yt-spec-base-background: ${pageBg} !important;
  --yt-spec-raised-background: ${surfaceBg} !important;
  --yt-spec-menu-background: ${raisedBg} !important;
  --yt-spec-general-background-a: ${pageBg} !important;
  --yt-spec-general-background-b: ${surfaceBg} !important;
  --yt-spec-general-background-c: ${pageBg} !important;
  --yt-spec-text-primary: ${p.text} !important;
  --yt-spec-text-secondary: ${p.textDim} !important;
  --yt-spec-text-disabled: ${textDisabled} !important;
  --yt-spec-icon-active-other: ${p.text} !important;
  --yt-spec-icon-inactive: ${p.textDim} !important;
  --yt-spec-call-to-action: ${p.link} !important;
  --yt-spec-call-to-action-hover: ${p.linkHover} !important;
  --yt-spec-brand-link-text: ${p.link} !important;
  --yt-spec-brand-background-solid: ${pageBg} !important;
  --yt-spec-brand-background-primary: ${pageBg} !important;
  --yt-spec-badge-chip-background: ${accentSoft} !important;
  --yt-spec-10-percent-layer: ${layer} !important;
  --yt-spec-20-percent-layer: ${layerStrong} !important;
  --yt-spec-additive-background: ${layer} !important;
  --yt-spec-inverted-background: ${p.text} !important;
  --yt-spec-selected-nav-text: ${p.text} !important;
  --yt-spec-themed-blue: ${p.link} !important;
}
html:root:root,
html:root:root[dark],
html:root:root:not([dark]),
html:root:root:root {
  background-color: var(--kz-bg) !important;
  background-image: none !important;
  color-scheme: ${p.light ? "light" : "dark"} !important;
  color: var(--kz-text) !important;
  scrollbar-color: ${p.border} transparent !important;
  transition: background-color 140ms ease !important;
}
${root},
${root} :where(#contentContainer.tp-yt-app-drawer, #guide-content, div#background.style-scope.ytd-masthead) {
  background-color: var(--kz-bg) !important;
  color: var(--kz-text) !important;
}
${tint} {
  background-color: transparent !important;
  color: var(--kz-text) !important;
  border-color: var(--kz-border) !important;
  outline-color: var(--kz-accent) !important;
  caret-color: var(--kz-accent) !important;
  text-decoration-color: var(--kz-accent) !important;
  scrollbar-color: var(--kz-border) transparent !important;
}
/* Surfaces, menus and popups */
${root} :where(
  #description,
  #description-inline-expander,
  ytd-comment-simplebox-renderer #simplebox,
  ytd-watch-metadata #description
) {
  background-color: var(--kz-surface) !important;
  border-color: var(--kz-border) !important;
  border-radius: 10px !important;
}
${root} :where(
  .ytdMiniplayerComponentContent,
  ytd-miniplayer-info-bar,
  .ytSearchboxComponentSuggestionsContainer,
  .arrow.center-aligned,
  tp-yt-paper-tooltip,
  tp-yt-paper-tooltip #tooltip,
  #tooltip.tp-yt-paper-tooltip,
  tp-yt-paper-dialog,
  ytd-menu-popup-renderer,
  tp-yt-paper-listbox,
  ytd-multi-page-menu-renderer,
  ytd-multi-page-menu-renderer #container,
  ytd-multi-page-menu-renderer tp-yt-paper-dialog,
  ytd-popup-container tp-yt-paper-dialog,
  ytd-notification-topbar-button-renderer tp-yt-paper-dialog,
  ytd-notifications-panel-renderer,
  ytd-notifications-panel-renderer #contents,
  ytd-settings-sidebar-renderer,
  ytd-compact-link-renderer
) {
  background-color: var(--kz-raised) !important;
  color: var(--kz-text) !important;
  border-color: var(--kz-border) !important;
}
/* Sidebar selection / hover */
${root} :where(ytd-guide-entry-renderer[active], ytd-mini-guide-entry-renderer[active], tp-yt-paper-item[selected]) {
  background-color: var(--kz-control-bg) !important;
  color: var(--kz-text) !important;
  border-radius: 10px !important;
}
${root} :where(ytd-guide-entry-renderer:hover, ytd-mini-guide-entry-renderer:hover, tp-yt-paper-item:hover) {
  background-color: var(--kz-layer) !important;
}
/* Buttons, chips and form controls */
${root} :where(
  .ytSpecButtonShapeNextTonal,
  button.ytSpecButtonShapeNextTonal,
  .ytSpecButtonShapeNextText,
  .yt-icon-button,
  button.yt-icon-button,
  yt-icon-button,
  yt-icon-button button,
  ytd-notification-topbar-button-renderer,
  ytd-notification-topbar-button-renderer > ytd-menu-renderer,
  ytd-notification-topbar-button-renderer yt-icon-button,
  ytd-notification-topbar-button-renderer yt-icon-button button,
  ytd-notification-topbar-button-renderer button,
  .ytSearchboxComponentSearchButton
) {
  background-color: transparent !important;
  color: var(--kz-text) !important;
  border-color: var(--kz-border) !important;
  box-shadow: none !important;
}
${root} ytd-notification-topbar-button-renderer::before,
${root} ytd-notification-topbar-button-renderer::after,
${root} ytd-notification-topbar-button-renderer yt-icon-button::before,
${root} ytd-notification-topbar-button-renderer yt-icon-button::after,
${root} ytd-notification-topbar-button-renderer button::before,
${root} ytd-notification-topbar-button-renderer button::after,
${root} yt-icon-button::before,
${root} yt-icon-button::after {
  background: transparent !important;
  box-shadow: none !important;
}
${root} :where(
  ytd-notification-topbar-button-renderer:hover,
  ytd-notification-topbar-button-renderer > ytd-menu-renderer:hover,
  ytd-notification-topbar-button-renderer yt-icon-button:hover,
  ytd-notification-topbar-button-renderer yt-icon-button button:hover,
  ytd-notification-topbar-button-renderer button:hover,
  yt-icon-button:hover,
  yt-icon-button button:hover
) {
  background-color: transparent !important;
  color: var(--kz-accent-hover) !important;
}
${root} :where(
  .ytSpecButtonShapeNextTonal:hover,
  .ytSpecButtonShapeNextText:hover,
  .yt-icon-button:hover,
  button.yt-icon-button:hover,
  .ytSearchboxComponentSearchButton:hover
) {
  background-color: transparent !important;
  color: var(--kz-accent-hover) !important;
}
${root} :where(
  .ytSpecButtonShapeNextTonal:active,
  .ytSpecButtonShapeNextText:active,
  .yt-icon-button:active,
  .ytSearchboxComponentSearchButton:active
) {
  background-color: transparent !important;
  color: var(--kz-accent) !important;
}
${root} :where(button:not(.ytSpecButtonShapeNextFilled):not(.ytp-button), [role="button"]:not(.ytSpecButtonShapeNextFilled), [role="tab"]):hover {
  background-color: transparent !important;
  color: var(--kz-accent-hover) !important;
}
${root} :where(button:not(.ytSpecButtonShapeNextFilled):not(.ytp-button), [role="button"]:not(.ytSpecButtonShapeNextFilled), [role="tab"]):active {
  background-color: transparent !important;
  color: var(--kz-accent) !important;
}
${root} :where(.ytSpecButtonShapeNextFilled, button.ytSpecButtonShapeNextFilled) {
  background-color: var(--kz-accent) !important;
  color: var(--kz-on-accent) !important;
  border-color: var(--kz-accent) !important;
}
${root} :where(.ytSpecButtonShapeNextFilled:hover) {
  background-color: var(--kz-accent-hover) !important;
  color: var(--kz-on-accent) !important;
}
${root} :where(.ytSpecButtonShapeNextOutline, button.ytSpecButtonShapeNextOutline) {
  background-color: transparent !important;
  color: var(--kz-accent-hover) !important;
  border-color: var(--kz-accent) !important;
}
${root} :where(.ytSpecButtonShapeNextOutline:hover) {
  background-color: transparent !important;
  color: var(--kz-link-hover) !important;
}
${root} :where(a.yt-simple-endpoint:hover) {
  color: var(--kz-link-hover) !important;
}
${root} :where(input:not([type="range"]):not([type="checkbox"]):not([type="radio"]), textarea) {
  background-color: var(--kz-control-bg) !important;
  color: var(--kz-text) !important;
  border-color: var(--kz-border) !important;
}
/* The YouTube search field sits inside a rounded, outlined pill; keep the
 * field itself transparent so it doesn't paint a bright rectangle inside it. */
${root} :where(ytd-searchbox input, .ytSearchboxComponentInput, .ytSearchboxComponentInputBox input, #search-input) {
  background-color: transparent !important;
  border-color: transparent !important;
  box-shadow: none !important;
}
${root} :where(input, textarea)::placeholder {
  color: var(--kz-dim) !important;
  opacity: 1 !important;
}
${root} :where(button, [role="button"], [role="tab"]) :where(svg, path) {
  fill: currentColor !important;
}
${root} :where(a) {
  color: var(--kz-link) !important;
}
${root} :where(a:hover) {
  color: var(--kz-link-hover) !important;
}
${root} :where(mark) {
  background-color: var(--kz-accent) !important;
  color: var(--kz-on-accent) !important;
}
${root} ::selection {
  background-color: var(--kz-selection-bg) !important;
  color: var(--kz-selection-fg) !important;
}
${root} :where(:focus-visible) {
  outline-color: var(--kz-accent) !important;
}
/* Disable YouTube's ambient "cinematics" backdrop (blurred video canvas behind
 * the watch page); it otherwise paints over the Klass theme after playback starts. */
html:root body #cinematics,
html:root body #cinematics *,
html:root body #cinematics-container,
html:root body #cinematics-full-bleed-container,
html:root body .ytwVideoDisplayBillboardLayoutRendererAmbientBackdrop,
html:root body .ytwVideoDisplayBillboardLayoutRendererAmbientCanvas {
  display: none !important;
  visibility: hidden !important;
  opacity: 0 !important;
}
`;
  }

  function buildCss(data) {
    if (data.themePages === false) return "";
    const transparent = data.transparent !== false;
    // Opaque-only by default: while Zen is transparent, leave pages to their
    // own styles (and to Zen Internet / Transparent Zen).
    if (transparent && data.themeWhenTransparent !== true) return "";
    const p = { ...FALLBACK_PALETTE, ...(data.palette || {}) };
    const opacity = clampOpacity(data.pageOpacity);
    const surfaceAlpha = Math.min(1, opacity + 0.08);
    const raisedAlpha = Math.min(1, opacity + 0.16);
    const controlAlpha = Math.min(1, opacity + 0.12);

    const pageBg = transparent ? rgba(p.bg, opacity) : p.bg;
    const surfaceBg = transparent ? rgba(p.surface, surfaceAlpha) : p.surface;
    const raisedBg = transparent ? rgba(p.raised, raisedAlpha) : p.raised;
    const controlBg = transparent ? rgba(p.controlBg, controlAlpha) : p.controlBg;
    const onAccent = p.selectionFg || "#ffffff";
    const scheme = p.light ? "light" : "dark";

    if (IS_YOUTUBE) {
      return buildYouTubeCss(p, {
        pageBg,
        surfaceBg,
        raisedBg,
        controlBg,
        onAccent,
        transparent,
        opacity,
      });
    }

    return `
:root {
  color-scheme: ${p.light ? "light" : "dark"} !important;
  accent-color: ${p.accent} !important;
  scrollbar-color: ${p.border} transparent !important;
  --kz-accent: ${p.accent};
  --kz-accent-hover: ${p.accentHover};
  --kz-bg: ${pageBg};
  --kz-surface: ${surfaceBg};
  --kz-raised: ${raisedBg};
  --kz-text: ${p.text};
  --kz-dim: ${p.textDim};
  --kz-link: ${p.link};
  --kz-link-hover: ${p.linkHover};
  --kz-link-visited: ${p.linkVisited};
  --kz-border: ${p.border};
  --kz-selection-bg: ${p.selectionBg};
  --kz-selection-fg: ${p.selectionFg};
  --kz-on-accent: ${onAccent};
  --kz-control-bg: ${controlBg};
}
html {
  background-color: var(--kz-bg) !important;
  background-image: none !important;
  transition: background-color 140ms ease !important;
  color: var(--kz-text) !important;
}
body {
  background-color: transparent !important;
  background-image: none !important;
  color: var(--kz-text) !important;
}
html body * {
  background-color: transparent !important;
  color: var(--kz-text) !important;
  border-color: var(--kz-border) !important;
  outline-color: var(--kz-accent) !important;
  caret-color: var(--kz-accent) !important;
  text-decoration-color: var(--kz-accent) !important;
  scrollbar-color: var(--kz-border) transparent !important;
}
html body a {
  color: var(--kz-link) !important;
}
html body a:visited {
  color: var(--kz-link-visited) !important;
}
html body a:hover,
html body a:active {
  color: var(--kz-link-hover) !important;
}
html body input:not([type="checkbox"]):not([type="radio"]):not([type="range"]):not([type="color"]):not([type="file"]):not([type="submit"]):not([type="button"]):not([type="reset"]):not([type="image"]),
html body textarea,
html body select {
  background-color: var(--kz-control-bg) !important;
  border-color: var(--kz-border) !important;
  color: var(--kz-text) !important;
}
/* Buttons, icon buttons and tabs stay flush with the page background; only
 * their text/icon changes colour on hover/selection. */
html body button,
html body input[type="submit"],
html body input[type="button"],
html body input[type="reset"],
html body input[type="image"],
html body [role="button"],
html body [role="tab"] {
  background-color: transparent !important;
  border-color: var(--kz-border) !important;
  color: var(--kz-text) !important;
  box-shadow: none !important;
}
html body button:hover,
html body input[type="submit"]:hover,
html body input[type="button"]:hover,
html body input[type="reset"]:hover,
html body [role="button"]:hover,
html body [role="tab"]:hover {
  background-color: transparent !important;
  color: var(--kz-accent-hover) !important;
}
html body button:active,
html body input[type="submit"]:active,
html body input[type="button"]:active,
html body input[type="reset"]:active,
html body [role="button"]:active,
html body [role="tab"]:active {
  background-color: transparent !important;
  color: var(--kz-accent) !important;
}
html body [aria-selected="true"],
html body [aria-current="page"],
html body [role="tab"][aria-selected="true"] {
  color: var(--kz-link) !important;
}
html body button svg,
html body button path,
html body [role="button"] svg,
html body [role="button"] path,
html body [role="tab"] svg,
html body [role="tab"] path {
  fill: currentColor !important;
}
html body input::placeholder,
html body textarea::placeholder {
  color: var(--kz-dim) !important;
  opacity: 1 !important;
}
html body option,
html body optgroup {
  background-color: ${p.controlBg} !important;
  color: var(--kz-text) !important;
}
html body pre,
html body blockquote,
html body table {
  background-color: var(--kz-surface) !important;
  border-color: var(--kz-border) !important;
}
html body code,
html body kbd,
html body samp {
  background-color: var(--kz-surface) !important;
}
html body pre code {
  background-color: transparent !important;
}
html body th,
html body td {
  border-color: var(--kz-border) !important;
}
html body hr {
  border-color: var(--kz-border) !important;
}
html body dialog {
  background-color: var(--kz-raised) !important;
  border-color: var(--kz-border) !important;
}
html body ::selection {
  background-color: var(--kz-selection-bg) !important;
  color: var(--kz-selection-fg) !important;
}
html body mark {
  background-color: var(--kz-accent) !important;
  color: var(--kz-on-accent) !important;
}
html body :focus-visible {
  outline-color: var(--kz-accent) !important;
}
`;
  }

  function createStyleElement() {
    const el = document.createElement("style");
    el.id = STYLE_ID;
    el.setAttribute("data-klass-zen", "true");
    return el;
  }

  function ensureStyleElement() {
    let el = document.getElementById(STYLE_ID);
    const parent = document.documentElement;
    if (!parent) return null;
    if (!el) el = createStyleElement();
    if (el.parentNode !== parent || parent.lastElementChild !== el) {
      parent.appendChild(el);
    }
    return el;
  }

  function applyData(data) {
    const root = document.documentElement;
    if (!root) return;
    const css = buildCss(data || {});
    if (!css) {
      const existing = document.getElementById(STYLE_ID);
      if (existing) existing.textContent = "";
      return;
    }
    const el = ensureStyleElement();
    if (!el) return;
    if (el.textContent !== css) el.textContent = css;
    startObserver();
  }

  let observer = null;
  function startObserver() {
    if (observer || !document.documentElement) return;
    observer = new MutationObserver(() => {
      const el = document.getElementById(STYLE_ID);
      const root = document.documentElement;
      if (!root) return;
      if (!el) {
        ensureStyleElement();
      } else if (el.parentNode !== root) {
        root.appendChild(el);
      }
    });
    observer.observe(document.documentElement, { childList: true });
  }

  browser.storage.local
    .get(STORE_KEY)
    .then((stored) => applyData(stored[STORE_KEY] || {}))
    .catch(() => {});

  browser.storage.onChanged.addListener((changes, area) => {
    if (area !== "local" || !changes[STORE_KEY]) return;
    applyData(changes[STORE_KEY].newValue || {});
  });

  document.addEventListener("DOMContentLoaded", () => {
    const el = document.getElementById(STYLE_ID);
    if (el && document.documentElement) {
      document.documentElement.appendChild(el);
    }
  });
})();
