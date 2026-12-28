"use strict";

// Lightweight Klass page recolouring engine.
//
// Unlike a per-element stateful processor, this separates the
// pass into a read phase (batch all getComputedStyle calls) and a write phase
// (apply only the elements that actually need inline styles), skips media /
// player subtrees, and only writes text colours when an element overrides its
// parent's colour. That avoids layout thrashing and keeps DOM work fast on
// large pages such as YouTube.
(() => {
  if (window.__klassZenContentLoaded) return;
  window.__klassZenContentLoaded = true;

  const STORE_KEY = "klassZen";
  const STYLE_ID = "klass-zen-page-style";
  const IS_TOP_LEVEL = (() => {
    try {
      return window.top === window;
    } catch (_) {
      return false;
    }
  })();

  const SKIP_TAGS = new Set([
    "SCRIPT", "STYLE", "LINK", "META", "NOSCRIPT", "TEMPLATE",
    "VIDEO", "AUDIO", "CANVAS", "IFRAME", "OBJECT", "EMBED", "IMG",
    "PICTURE", "SOURCE", "TRACK", "BR", "WBR", "HR",
  ]);
  const SKIP_IDS = new Set([
    "cinematics",
    "cinematics-container",
    "cinematics-full-bleed-container",
  ]);
  const SKIP_CLASSES = [
    "html5-video-player",
    "ytwVideoDisplayBillboardLayoutRendererAmbientBackdrop",
    "ytwVideoDisplayBillboardLayoutRendererAmbientCanvas",
  ];
  // Third-party page styling that must not leak into Klass's style snapshot.
  // Zen Internet injects a stylesheet that makes page surfaces transparent;
  // reading computed styles while it is active would make Klass skip those
  // surfaces and leave the site's default (dark) backgrounds behind once
  // Zen Internet is paused in opaque mode.
  const FOREIGN_STYLE_IDS = ["zeninternet-styles"];

  const CONTROL_TAGS = new Set(["INPUT", "TEXTAREA", "SELECT", "BUTTON"]);
  const FORM_TAGS = new Set(["INPUT", "TEXTAREA", "SELECT"]);
  const CARD_TAGS = new Set([
    "ASIDE", "ARTICLE", "SECTION", "DIALOG", "DETAILS", "FIELDSET",
    "FIGURE", "BLOCKQUOTE", "FORM",
  ]);
  const BORDER_SIDES = ["Top", "Right", "Bottom", "Left"];
  const CARD_NAME_RE = /(?:^|[\s_-])(description|card|panel|sidebar|recent|comment|widget|module|box|tile)(?:[\s_-]|$)/i;
  const BUTTON_TAG_RE = /(?:^|-)(?:BUTTON|BTN)(?:-|$)/;

  // Must match DEFAULT_PALETTE in background.js and the native host's
  // fallback Klass colours (active #49cdff / inactive #52a6c5, dark mode).
  const FALLBACK_PALETTE = {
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
    const out = { ...FALLBACK_PALETTE };
    if (!raw || typeof raw !== "object") return out;
    if (typeof raw.mode === "string") out.mode = raw.mode.slice(0, 64);
    if (typeof raw.light === "boolean") out.light = raw.light;
    for (const key of PALETTE_COLOR_KEYS) {
      const value = raw[key];
      out[key] = typeof value === "string" && HEX_COLOR_RE.test(value)
        ? value
        : FALLBACK_PALETTE[key];
    }
    return out;
  }

  function clamp(value, min, max) {
    return Math.max(min, Math.min(max, value));
  }

  const colorParseCache = new Map();

  function parseColor(text) {
    if (!text) return null;
    const raw = String(text);
    const hit = colorParseCache.get(raw);
    if (hit !== undefined) return hit;
    const parsed = parseColorUncached(raw);
    if (colorParseCache.size > 4096) colorParseCache.clear();
    colorParseCache.set(raw, parsed);
    return parsed;
  }

  function parseColorUncached(text) {
    if (!text) return null;
    const s = String(text).trim();
    if (s === "transparent") return { r: 0, g: 0, b: 0, a: 0 };
    if (s[0] === "#") {
      let hex = s.slice(1);
      if (hex.length === 3) hex = hex[0] + hex[0] + hex[1] + hex[1] + hex[2] + hex[2];
      if (hex.length === 6) {
        return {
          r: parseInt(hex.slice(0, 2), 16),
          g: parseInt(hex.slice(2, 4), 16),
          b: parseInt(hex.slice(4, 6), 16),
          a: 1,
        };
      }
      return null;
    }
    const m = s.match(/^rgba?\(\s*([\d.]+)[,\s]+([\d.]+)[,\s]+([\d.]+)(?:[,\s/]+([\d.]+%?))?\s*\)$/i);
    if (m) {
      let a = 1;
      if (m[4] !== undefined) {
        a = m[4].endsWith("%") ? parseFloat(m[4]) / 100 : parseFloat(m[4]);
      }
      return {
        r: clamp(Math.round(parseFloat(m[1])), 0, 255),
        g: clamp(Math.round(parseFloat(m[2])), 0, 255),
        b: clamp(Math.round(parseFloat(m[3])), 0, 255),
        a: clamp(a, 0, 1),
      };
    }
    // Firefox returns color-mix()/modern colour functions computed as
    // color(srgb ...) (or another RGB colour space). Treat those as real RGB
    // values instead of leaving the original colour unthemed.
    const cm = s.match(
      /^color\(\s*(srgb|srgb-linear|display-p3)\s+([+-]?[\d.]+%?)\s+([+-]?[\d.]+%?)\s+([+-]?[\d.]+%?)(?:\s*\/\s*([+-]?[\d.]+%?))?\s*\)$/i
    );
    if (!cm) return null;
    const space = cm[1].toLowerCase();
    const channel = (raw) => {
      const n = raw.endsWith("%") ? parseFloat(raw) / 100 : parseFloat(raw);
      return clamp(Number.isFinite(n) ? n : 0, 0, 1);
    };
    let r = channel(cm[2]);
    let g = channel(cm[3]);
    let b = channel(cm[4]);
    const toLinear = (v) => (v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4));
    const toSrgb = (v) => (v <= 0.0031308 ? 12.92 * v : 1.055 * Math.pow(v, 1 / 2.4) - 0.055);
    if (space === "srgb-linear") {
      r = toSrgb(r);
      g = toSrgb(g);
      b = toSrgb(b);
    } else if (space === "display-p3") {
      const lr = toLinear(r);
      const lg = toLinear(g);
      const lb = toLinear(b);
      r = toSrgb(clamp(1.2249401 * lr - 0.2249404 * lg, 0, 1));
      g = toSrgb(clamp(-0.0420569 * lr + 1.0420571 * lg, 0, 1));
      b = toSrgb(clamp(-0.0196376 * lr - 0.0786361 * lg + 1.0982735 * lb, 0, 1));
    }
    let a = 1;
    if (cm[5] !== undefined) {
      a = cm[5].endsWith("%") ? parseFloat(cm[5]) / 100 : parseFloat(cm[5]);
    }
    return {
      r: clamp(Math.round(r * 255), 0, 255),
      g: clamp(Math.round(g * 255), 0, 255),
      b: clamp(Math.round(b * 255), 0, 255),
      a: clamp(a, 0, 1),
    };
  }

  function rgbToHsl(r, g, b) {
    r /= 255;
    g /= 255;
    b /= 255;
    const max = Math.max(r, g, b);
    const min = Math.min(r, g, b);
    const l = (max + min) / 2;
    let h = 0;
    let s = 0;
    if (max !== min) {
      const d = max - min;
      s = l > 0.5 ? d / (2 - max - min) : d / (max + min);
      switch (max) {
        case r:
          h = (g - b) / d + (g < b ? 6 : 0);
          break;
        case g:
          h = (b - r) / d + 2;
          break;
        default:
          h = (r - g) / d + 4;
          break;
      }
      h *= 60;
    }
    return { h: h % 360, s, l, a: 1 };
  }

  function hslToRgb(h, s, l) {
    h = ((h % 360) + 360) % 360;
    const c = (1 - Math.abs(2 * l - 1)) * s;
    const x = c * (1 - Math.abs(((h / 60) % 2) - 1));
    const m = l - c / 2;
    let r = 0;
    let g = 0;
    let b = 0;
    if (h < 60) [r, g, b] = [c, x, 0];
    else if (h < 120) [r, g, b] = [x, c, 0];
    else if (h < 180) [r, g, b] = [0, c, x];
    else if (h < 240) [r, g, b] = [0, x, c];
    else if (h < 300) [r, g, b] = [x, 0, c];
    else [r, g, b] = [c, 0, x];
    return [
      clamp(Math.round((r + m) * 255), 0, 255),
      clamp(Math.round((g + m) * 255), 0, 255),
      clamp(Math.round((b + m) * 255), 0, 255),
    ];
  }

  function colorToHsl(color) {
    const hsl = rgbToHsl(color.r, color.g, color.b);
    hsl.a = color.a;
    return hsl;
  }

  function formatColor(h, s, l, a) {
    const [r, g, b] = hslToRgb(h, s, l);
    if (a >= 0.999) return `rgb(${r}, ${g}, ${b})`;
    return `rgba(${r}, ${g}, ${b}, ${Math.round(a * 1000) / 1000})`;
  }

  function relativeLuminance(rgb) {
    const channel = (value) => {
      value = clamp(value / 255, 0, 1);
      return value <= 0.03928 ? value / 12.92 : Math.pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(rgb[0]) + 0.7152 * channel(rgb[1]) + 0.0722 * channel(rgb[2]);
  }

  function contrastRatio(a, b) {
    const la = relativeLuminance(a);
    const lb = relativeLuminance(b);
    const hi = Math.max(la, lb);
    const lo = Math.min(la, lb);
    return (hi + 0.05) / (lo + 0.05);
  }

  // Move a palette colour's HSL lightness away from the actual background
  // until it reaches the requested WCAG contrast ratio. Returns the input
  // object unchanged when it already passes (the common case).
  function ensureContrast(base, bgRgb, target) {
    const startRgb = hslToRgb(base.h, base.s, base.l);
    if (contrastRatio(startRgb, bgRgb) >= target) return base;
    const startLum = relativeLuminance(startRgb);
    const bgLum = relativeLuminance(bgRgb);
    const endL = startLum < bgLum ? 0 : 1;
    let lo = 0;
    let hi = 1;
    for (let i = 0; i < 24; i++) {
      const mid = (lo + hi) / 2;
      const l = base.l + (endL - base.l) * mid;
      if (contrastRatio(hslToRgb(base.h, base.s, l), bgRgb) >= target) hi = mid;
      else lo = mid;
    }
    const l = base.l + (endL - base.l) * hi;
    return { h: base.h, s: base.s, l, a: base.a };
  }

  function scaleValue(value, limit) {
    return Math.min(Math.min(value, limit * Math.atan(value * Math.PI / 2)), limit);
  }

  function shiftHue(original, target, gravity) {
    let delta = (target - original + 180) % 360 - 180;
    if (delta < -180) delta += 360;
    return original + delta * gravity;
  }

  function preparePalette(p) {
    const bg = colorToHsl(parseColor(p.bg || FALLBACK_PALETTE.bg));
    const surface = colorToHsl(parseColor(p.surface || p.bg || FALLBACK_PALETTE.surface));
    const raised = colorToHsl(parseColor(p.raised || p.surface || FALLBACK_PALETTE.raised));
    const controlBg = colorToHsl(parseColor(p.controlBg || p.surface || FALLBACK_PALETTE.controlBg));
    const text = colorToHsl(parseColor(p.text || FALLBACK_PALETTE.text));
    const textDim = colorToHsl(parseColor(p.textDim || FALLBACK_PALETTE.textDim));
    const link = colorToHsl(parseColor(p.link || FALLBACK_PALETTE.link));
    const linkHover = colorToHsl(parseColor(p.linkHover || FALLBACK_PALETTE.linkHover));
    const linkVisited = colorToHsl(parseColor(p.linkVisited || FALLBACK_PALETTE.linkVisited));
    const accent = colorToHsl(parseColor(p.accent || FALLBACK_PALETTE.accent));
    const border = colorToHsl(parseColor(p.border || FALLBACK_PALETTE.border));
    const selectionBg = colorToHsl(parseColor(p.selectionBg || FALLBACK_PALETTE.selectionBg));
    const selectionFg = colorToHsl(parseColor(p.selectionFg || FALLBACK_PALETTE.selectionFg));
    const bgRgb = hslToRgb(bg.h, bg.s, bg.l);
    const light = p.light === true || relativeLuminance(bgRgb) >= 0.18;
    const bgL = clamp(bg.l, 0.01, 0.99);
    // Render site backgrounds across the palette's real surface band
    // (bg/surface/control/raised), not an artificially darkened sub-band.
    const surfaceLs = [bg.l, surface.l, controlBg.l, raised.l];
    const bgLowL = Math.min(bgL, ...surfaceLs);
    const bgHighL = Math.max(bgL, ...surfaceLs);
    return {
      raw: p,
      light,
      bg,
      bgRgb,
      bgL,
      surface,
      raised,
      controlBg,
      text,
      textDim,
      link,
      linkHover,
      linkVisited,
      accent,
      border,
      selectionBg,
      selectionFg,
      bgLowL,
      bgHighL,
      bgSaturation: clamp(bg.s, 0.06, 0.85),
      accentSaturation: clamp(accent.s, 0.35, 0.8),
      targets: {
        text: 7.2,
        dim: 4.8,
        link: 4.5,
        hover: 5.5,
        border: 2.2,
      },
    };
  }

  function transformBackground(color, tp, mode) {
    if (!color || color.a <= 0) return null;
    let cache = tp.bgCache;
    if (!cache) {
      cache = new Map();
      tp.bgCache = cache;
    }
    const key =
      mode + "|" + color.r + "," + color.g + "," + color.b + "," + Math.round(color.a * 1000);
    const hit = cache.get(key);
    if (hit !== undefined) return hit;
    const result = transformBackgroundUncached(color, tp, mode);
    cache.set(key, result);
    return result;
  }

  function transformBackgroundUncached(color, tp, mode) {
    if (!color || color.a <= 0) return null;
    const hsl = colorToHsl(color);
    if (mode === "control") {
      // Inputs, buttons and pill controls get the dedicated tinted fill.
      return {
        h: tp.controlBg.h,
        s: clamp(tp.controlBg.s, 0.04, 0.85),
        l: tp.controlBg.l,
        a: 1,
      };
    }
    if (mode === "card") {
      // Cards/description panels sit on the raised palette tint, never black.
      return {
        h: tp.raised.h,
        s: clamp(tp.raised.s, 0.04, 0.85),
        l: tp.raised.l,
        a: 1,
      };
    }
    if (mode === "body") {
      return {
        h: tp.bg.h,
        s: clamp(tp.bg.s, 0.04, 0.85),
        l: tp.bgL,
        a: 1,
      };
    }
    const h = tp.bg.h;
    const s = tp.bgSaturation;
    // Expand both ends of the source lightness range (near-black and
    // near-white site surfaces) across the palette band with a smooth,
    // monotonic curve. Mid-tones stay close to the band centre instead of
    // collapsing dark cards to black or light cards to white.
    const l0 = clamp(hsl.l, 0, 1);
    let t;
    if (l0 < 0.5) {
      t = Math.sqrt(l0 / 2);
    } else {
      t = 1 - Math.sqrt((1 - l0) / 2);
    }
    let a = hsl.a;
    if (a < 0.999 && mode !== "overlay") {
      // Translucent tonal fills are common UI surfaces; lift them into the
      // band and make them visible instead of leaving a 5% invisible wash.
      // Decorative overlays keep their own alpha: a 3% scrim over an image
      // must stay a 3% veil, not become an opaque block.
      t = Math.max(t, 0.35);
      a = Math.max(a, 0.8);
    }
    t = clamp(t, 0, 1);
    const l = tp.bgLowL + t * (tp.bgHighL - tp.bgLowL);
    return { h, s, l, a };
  }

  function transformGradientImage(backgroundImage, tp) {
    let cache = tp.gradientCache;
    if (!cache) {
      cache = new Map();
      tp.gradientCache = cache;
    }
    const hit = cache.get(backgroundImage);
    if (hit !== undefined) return hit;
    const transformed = backgroundImage.replace(
      /(?:rgba?|color)\([^)]*\)/gi,
      (match) => {
        const color = parseColor(match);
        if (!color) return match;
        if (color.a <= 0.01) return "rgba(0, 0, 0, 0)";
        let target;
        if (color.a < 0.999) {
          const lum = relativeLuminance([color.r, color.g, color.b]);
          const base = lum < 0.35 ? tp.bg : lum < 0.65 ? tp.surface : tp.raised;
          target = {
            h: base.h,
            s: clamp(base.s, 0.04, 0.85),
            l: base.l,
            a: color.a,
          };
        } else {
          target = transformBackground(color, tp, "generic");
          if (!target) return match;
        }
        const [r, g, b] = hslToRgb(target.h, target.s, target.l);
        if (target.a >= 0.999) return `rgb(${r}, ${g}, ${b})`;
        return `rgba(${r}, ${g}, ${b}, ${Math.round(target.a * 1000) / 1000})`;
      }
    );
    if (cache.size > 512) cache.clear();
    cache.set(backgroundImage, transformed);
    return transformed;
  }

  function averageGradientColor(backgroundImage) {
    const matches = backgroundImage.match(/(?:rgba?|color)\([^)]*\)/gi);
    if (!matches || matches.length === 0) return null;
    let r = 0;
    let g = 0;
    let b = 0;
    let weight = 0;
    for (const part of matches) {
      const c = parseColor(part);
      if (!c || c.a <= 0.05) continue;
      const w = c.a;
      r += c.r * w;
      g += c.g * w;
      b += c.b * w;
      weight += w;
    }
    if (weight <= 0) return null;
    return {
      r: Math.round(r / weight),
      g: Math.round(g / weight),
      b: Math.round(b / weight),
      a: 1,
    };
  }

  function attr(el, name) {
    try {
      return typeof el.getAttribute === "function" ? el.getAttribute(name) : null;
    } catch (_) {
      return null;
    }
  }

  function classText(el) {
    const value = el.className;
    return typeof value === "string" ? value.toLowerCase() : "";
  }

  function parsePxDatum(cs, name) {
    const value = parseFloat(cs[name]);
    return isNaN(value) ? 0 : value;
  }

  function hasRoundedCorners(cs) {
    const radius = cs.borderTopLeftRadius || cs.borderRadius || "";
    if (!radius) return false;
    return parseFloat(radius) > 0;
  }

  function hasVisibleShadow(cs) {
    return Boolean(cs.boxShadow && cs.boxShadow !== "none");
  }

  function paddingSize(cs) {
    return (
      parsePxDatum(cs, "paddingTop") +
      parsePxDatum(cs, "paddingRight") +
      parsePxDatum(cs, "paddingBottom") +
      parsePxDatum(cs, "paddingLeft")
    );
  }

  function isButtonLike(tag, el) {
    if (tag === "BUTTON" || tag === "SUMMARY") return true;
    if (BUTTON_TAG_RE.test(tag)) return true;
    const role = (attr(el, "role") || "").toLowerCase();
    if (
      role === "button" ||
      role === "tab" ||
      role === "menuitem" ||
      role === "option" ||
      role === "checkbox" ||
      role === "radio" ||
      role === "switch"
    ) {
      return true;
    }
    return el.hasAttribute("aria-pressed") || el.hasAttribute("aria-selected");
  }

  function findVisibleBorder(cs) {
    for (const side of BORDER_SIDES) {
      const width = parsePxDatum(cs, "border" + side + "Width");
      const style = cs["border" + side + "Style"];
      if (width <= 0 || !style || style === "none" || style === "hidden") continue;
      const colorText = cs["border" + side + "Color"];
      const color = parseColor(colorText);
      if (color && color.a > 0.01) return { color, colorText };
    }
    return null;
  }

  function isInShadow(el) {
    let node = el;
    while (node) {
      if (node.nodeType === 11 && node.host) return true;
      node = node.parentNode;
    }
    return false;
  }

  function ringShadow(existing, ringCss) {
    if (!existing || existing === "none") return `inset 0 0 0 1px ${ringCss}`;
    return `inset 0 0 0 1px ${ringCss}, ${existing}`;
  }

  function ringColorFor(tp, bgRgb) {
    const ring = ensureContrast(
      { h: tp.border.h, s: clamp(tp.border.s, 0.04, 0.85), l: tp.border.l, a: 1 },
      bgRgb,
      tp.targets.border
    );
    return formatColor(ring.h, ring.s, ring.l, 1);
  }

  function collectSubtree(root, out) {
    if (!root) return;
    const stack = [root];
    while (stack.length) {
      const node = stack.pop();
      if (!node || node.nodeType !== 1) continue;
      out.push(node);
      const shadow = node.shadowRoot;
      if (shadow) {
        const shadowKids = shadow.children;
        for (let i = shadowKids.length - 1; i >= 0; i--) stack.push(shadowKids[i]);
      }
      const kids = node.children;
      for (let i = kids.length - 1; i >= 0; i--) stack.push(kids[i]);
    }
  }

  function hslIsDim(color) {
    const hsl = colorToHsl(color);
    return hsl.s < 0.22 && hsl.l > 0.25 && hsl.l < 0.82;
  }

  function transformForeground(color, tp, bgRgb, kind) {
    if (!color || color.a <= 0) return null;
    let cache = tp.fgCache;
    if (!cache) {
      cache = new Map();
      tp.fgCache = cache;
    }
    const key =
      kind +
      "|" +
      color.r +
      "," +
      color.g +
      "," +
      color.b +
      "," +
      Math.round(color.a * 1000) +
      "|" +
      (bgRgb ? bgRgb.join(",") : "");
    const hit = cache.get(key);
    if (hit !== undefined) return hit;
    const result = transformForegroundUncached(color, tp, bgRgb, kind);
    cache.set(key, result);
    return result;
  }

  function transformForegroundUncached(color, tp, bgRgb, kind) {
    if (!color || color.a <= 0) return null;
    const hsl = colorToHsl(color);
    if (kind === "link" || kind === "visited") {
      const base = kind === "visited" ? tp.linkVisited : tp.link;
      return ensureContrast(
        { h: base.h, s: clamp(base.s, 0, 0.85), l: base.l, a: hsl.a },
        bgRgb,
        tp.targets.link
      );
    }
    if (kind === "dim") {
      const base = tp.textDim;
      return ensureContrast(
        { h: base.h, s: clamp(base.s, 0, 0.35), l: base.l, a: hsl.a },
        bgRgb,
        tp.targets.dim
      );
    }
    if (kind === "border") {
      const base = tp.border;
      return ensureContrast(
        { h: base.h, s: clamp(base.s, 0.04, 0.85), l: base.l, a: 1 },
        bgRgb,
        tp.targets.border
      );
    }
    // Site body copy often carries a slight blue-grey tint (Reddit's is around
    // s=0.24). Treat low-saturation tints as neutral text with only a faint hint
    // of hue so paragraphs don't read like links. Stronger colours still keep
    // their hue.
    const grayish = hsl.s < 0.32;
    if (grayish) {
      const base = tp.text;
      return ensureContrast(
        {
          h: shiftHue(hsl.h, tp.accent.h, 0.25),
          s: clamp(hsl.s * 0.3, 0, 0.08),
          l: base.l,
          a: hsl.a,
        },
        bgRgb,
        tp.targets.text
      );
    }
    // Colored site text keeps a hint of its own hue shifted toward the
    // palette accent, but takes the palette text lightness and is adjusted
    // until it stays readable against the element's actual background.
    const h = shiftHue(hsl.h, tp.accent.h, 0.25);
    const s = clamp(hsl.s * 0.75, 0.25, 0.55);
    return ensureContrast(
      { h, s, l: tp.text.l, a: hsl.a },
      bgRgb,
      tp.targets.text
    );
  }

  function sameColor(a, b) {
    return a.r === b.r && a.g === b.g && a.b === b.b && Math.abs(a.a - b.a) < 0.004;
  }

  const state = {
    active: false,
    data: null,
    tp: null,
    generation: 0,
    changed: new Map(),
    observer: null,
    pending: new Set(),
    retheme: new Set(),
    rethemeShallow: new Set(),
    themeCssCache: new Map(),
    rootStyledGen: -1,
    lastStyle: new WeakMap(),
    customPending: new Set(),
    customTimer: null,
    customSince: 0,
    pendingTimer: null,
    reader: null,
    planned: [],
    writing: false,
    waiters: [],
    observedRoots: null,
  };

  function setProp(el, prop, value) {
    let rec = state.changed.get(el);
    if (!rec) {
      rec = {};
      state.changed.set(el, rec);
    }
    if (!(prop in rec)) {
      rec[prop] = [el.style.getPropertyValue(prop), el.style.getPropertyPriority(prop), "", ""];
    }
    el.style.setProperty(prop, value, "important");
    rec[prop][2] = el.style.getPropertyValue(prop);
    rec[prop][3] = el.style.getPropertyPriority(prop);
    state.lastStyle.set(el, el.style.cssText);
  }

  // Undo only the inline declarations Klass applied. If the page has since
  // replaced a declaration itself (for example clearing a style attribute or
  // animating a property), leave the page's value untouched.
  function restoreElementStyles(el) {
    const rec = state.changed.get(el);
    if (!rec) return false;
    let changed = false;
    for (const prop in rec) {
      const [value, priority, writtenValue, writtenPriority] = rec[prop];
      if (
        el.style.getPropertyValue(prop) === writtenValue &&
        el.style.getPropertyPriority(prop) === writtenPriority
      ) {
        if (value) el.style.setProperty(prop, value, priority);
        else el.style.removeProperty(prop);
        changed = true;
      }
    }
    state.changed.delete(el);
    if (changed) state.lastStyle.set(el, el.style.cssText);
    return changed;
  }

  // Drop style bookkeeping for nodes that left the document (SPA churn, removed
  // cards/lists). Detached nodes are not restored: touching their styles is
  // pointless and they can no longer be observed by the theme observer.
  function pruneDetachedChanged() {
    if (state.changed.size === 0) return;
    for (const el of state.changed.keys()) {
      if (!el.isConnected) {
        state.changed.delete(el);
        state.lastStyle.delete(el);
      }
    }
  }

  function forgetElement(el) {
    restoreElementStyles(el);
    delete el.__kThemeGen;
    delete el.__kSkip;
    delete el.__kOrigColor;
    delete el.__kBgLight;
    delete el.__kBgRgb;
    delete el.__kTarget;
    delete el.__kInsideTarget;
    delete el.__kInLink;
    delete el.__kLinkText;
  }

  function collectSubtreeForget(root, out) {
    if (!root) return;
    const elements = [];
    collectSubtree(root, elements);
    for (let i = 0; i < elements.length; i++) {
      forgetElement(elements[i]);
      if (out) out.push(elements[i]);
    }
  }

  function isSkipRoot(el) {
    const tag = el.tagName;
    if (SKIP_TAGS.has(tag)) return true;
    if (tag === "SVG") return true;
    if (el.id && SKIP_IDS.has(el.id)) return true;
    if (el.classList && el.classList.length) {
      for (const cls of SKIP_CLASSES) {
        if (el.classList.contains(cls)) return true;
      }
    }
    return false;
  }

  function createStyleElement(tp) {
    const cacheKey = JSON.stringify(tp.raw) + (tp.light ? "|light" : "|dark");
    let css = state.themeCssCache.get(cacheKey);
    if (css === undefined) {
      const p = tp.raw;
    const cssBg = p.bg || FALLBACK_PALETTE.bg;
    const cssSurface = p.surface || cssBg;
    const cssRaised = p.raised || cssSurface;
    const cssText = p.text || FALLBACK_PALETTE.text;
    const cssTextDim = p.textDim || FALLBACK_PALETTE.textDim;
    const cssBorder = p.border || FALLBACK_PALETTE.border;
    const cssAccent = p.accent || FALLBACK_PALETTE.accent;
    const cssLink = p.link || FALLBACK_PALETTE.link;
    const cssSelectionBg = p.selectionBg || FALLBACK_PALETTE.selectionBg;
    const rgbaOf = (value, alpha) => {
      const c = parseColor(value);
      return c ? `rgba(${c.r}, ${c.g}, ${c.b}, ${alpha})` : value;
    };
    // Only inline links get link colour/underline: card and text-post preview
    // anchors wrap paragraphs or media and must inherit normal body text.
    const linkSelector =
      'a[href]:not(.pointer-events-none):not(:has(p)):not(:has(img)):not(:has(video)):not(:has(picture)):not(:has(article))';
      css = `:root {
  color-scheme: ${tp.light ? "light" : "dark"} !important;
  accent-color: ${p.accent || FALLBACK_PALETTE.accent} !important;
}
html, body, * {
  scrollbar-color: ${p.border || "#555"} transparent !important;
}
::selection {
  background-color: ${p.selectionBg || p.accent} !important;
  color: ${p.selectionFg || "#fff"} !important;
}
${linkSelector}:link, ${linkSelector}:visited {
  text-decoration-line: underline !important;
  text-decoration-thickness: 1px !important;
  text-underline-offset: 2px !important;
}
${linkSelector}:link {
  color: ${p.link || FALLBACK_PALETTE.link} !important;
}
${linkSelector}:visited {
  color: ${p.linkVisited || FALLBACK_PALETTE.linkVisited} !important;
}
${linkSelector}:hover, ${linkSelector}:active {
  color: ${p.linkHover || FALLBACK_PALETTE.linkHover} !important;
}
a[href] :is(h1, h2, h3, h4, h5, h6) {
  color: ${p.link || FALLBACK_PALETTE.link} !important;
}
a[href]:hover :is(h1, h2, h3, h4, h5, h6) {
  color: ${p.linkHover || FALLBACK_PALETTE.linkHover} !important;
}
a[href]:visited :is(h1, h2, h3, h4, h5, h6) {
  color: ${p.linkVisited || FALLBACK_PALETTE.linkVisited} !important;
}
a[href][role="button"], a[href][role="tab"], a[href][role="menuitem"] {
  text-decoration-line: none !important;
}
input::placeholder, textarea::placeholder {
  color: ${p.textDim || p.text} !important;
  opacity: 1 !important;
}
/* Force YouTube's ambient mode / cinematics backdrop off. */
#cinematics,
#cinematics *,
#cinematics-container,
#cinematics-container *,
#cinematics-full-bleed-container,
#cinematics-full-bleed-container *,
.ytwVideoDisplayBillboardLayoutRendererAmbientBackdrop,
.ytwVideoDisplayBillboardLayoutRendererAmbientBackdrop *,
.ytwVideoDisplayBillboardLayoutRendererAmbientCanvas,
.ytwVideoDisplayBillboardLayoutRendererAmbientCanvas * {
  display: none !important;
  visibility: hidden !important;
  opacity: 0 !important;
}
/* YouTube 2025 hashed colour tokens, hover pseudo-elements and dynamic popups. */
html, html[dark], html[light], body, ytd-app, [dark], [light] {
  --t3e41d7b17b187f69: ${cssRaised} !important;
  --t518e925f61bdcb91: ${cssRaised} !important;
  --t08a7c6c176cbc5c2: ${cssRaised} !important;
  --t7f4f2c6d54836ce0: ${cssSurface} !important;
  --tffc2fd3a644f6275: ${cssText} !important;
  --ta889dfda9605a358: ${cssBg} !important;
  --yt-lockup-metadata-themed-menu-button-additive-background: transparent !important;
}
ytd-app #frosted-glass {
  background-color: ${cssBg} !important;
  backdrop-filter: none !important;
  -webkit-backdrop-filter: none !important;
}
ytd-feed-filter-chip-bar-renderer #chips-wrapper,
ytd-feed-filter-chip-bar-renderer #chips-content,
ytd-feed-filter-chip-bar-renderer #scroll-container {
  background-color: ${cssBg} !important;
}
ytd-feed-filter-chip-bar-renderer ytd-button-renderer {
  background-color: ${cssSurface} !important;
  color: ${cssText} !important;
}
yt-searchbox .ytSearchboxComponentSuggestionsContainer {
  background-color: ${cssRaised} !important;
  color: ${cssText} !important;
  border-color: ${cssBorder} !important;
}
yt-searchbox .ytSuggestionComponentSuggestion {
  color: ${cssText} !important;
}
yt-searchbox .ytSuggestionComponentSuggestion:hover,
yt-searchbox .ytSuggestionComponentSuggestion[aria-selected="true"],
yt-searchbox .ytSuggestionComponentSuggestionHover:hover {
  background-color: ${cssSurface} !important;
}
.ytLockupMetadataViewModelMenuButton::before {
  background-image: radial-gradient(circle, ${cssRaised} 60%, transparent 100%) !important;
}
.ytLockupMetadataViewModelMenuButton::after {
  background-image: radial-gradient(circle, ${rgbaOf(cssAccent, 0.35)} 60%, transparent 100%) !important;
}
/* Reddit semantic colour tokens: keeps late/hydrated surfaces and hover states on-palette. */
html, html[dark], html[light], body, shreddit-app, [class*="theme-"], [class*="theme_"] {
  --color-neutral-background: ${cssBg} !important;
  --color-neutral-background-canvas: ${cssSurface} !important;
  --color-neutral-background-container: ${cssRaised} !important;
  --color-neutral-background-container-hover: ${cssRaised} !important;
  --color-neutral-background-container-strong: ${cssRaised} !important;
  --color-neutral-background-container-strong-hover: ${cssRaised} !important;
  --color-neutral-background-weak: ${cssSurface} !important;
  --color-neutral-background-weak-hover: ${cssRaised} !important;
  --color-neutral-background-strong: ${cssRaised} !important;
  --color-neutral-background-strong-hover: ${cssRaised} !important;
  --color-neutral-background-hover: ${cssRaised} !important;
  --color-neutral-background-selected: ${cssSelectionBg} !important;
  --color-neutral-background-highlighted: ${cssRaised} !important;
  --color-neutral-background-highlighted-strong: ${cssRaised} !important;
  --color-neutral-background-medium: ${cssSurface} !important;
  --color-neutral-background-pinned: ${cssBg} !important;
  --color-neutral-background-gilded: ${cssRaised} !important;
  --color-neutral-background-gilded-hover: ${cssRaised} !important;
  --color-secondary-background: ${cssSurface} !important;
  --color-secondary-background-hover: ${cssRaised} !important;
  --color-secondary-background-selected: ${cssSelectionBg} !important;
  --color-button-secondary-background: ${cssSurface} !important;
  --color-button-secondary-background-hover: ${cssRaised} !important;
  --color-button-secondary-background-activated: ${cssSelectionBg} !important;
  --color-button-secondary-background-focus: ${cssSurface} !important;
  --color-primary-background: ${cssRaised} !important;
  --color-primary-background-hover: ${cssSelectionBg} !important;
  --color-ui-modalbackground: ${cssRaised} !important;
  --color-neutral-content: ${cssText} !important;
  --color-neutral-content-strong: ${cssText} !important;
  --color-neutral-content-weak: ${cssTextDim} !important;
  --color-secondary: ${cssText} !important;
  --color-secondary-weak: ${cssTextDim} !important;
  --color-secondary-plain: ${cssText} !important;
  --color-secondary-plain-weak: ${cssTextDim} !important;
  --color-primary: ${cssLink} !important;
  --color-primary-plain: ${cssLink} !important;
  --color-primarynext-plain: ${cssLink} !important;
  --color-neutral-border: ${cssBorder} !important;
  --color-neutral-border-weak: ${cssBorder} !important;
  --color-neutral-border-medium: ${cssBorder} !important;
  --color-neutral-border-strong: ${cssBorder} !important;
  --color-neutral-border-divider: ${cssBorder} !important;
  --color-primary-border: ${cssBorder} !important;
  --color-primary-border-hover: ${cssBorder} !important;
}
.reddit-search-bar {
  background-color: ${cssSurface} !important;
  color: ${cssText} !important;
  border-color: ${cssBorder} !important;
}
.reddit-search-bar input, .reddit-search-bar textarea {
  background: transparent !important;
  color: ${cssText} !important;
}
.reddit-search-bar ::placeholder, .reddit-search-bar input::placeholder {
  color: ${cssTextDim} !important;
}
.recent-posts-right-rail, .right-rail-popular-communities {
  background-color: ${cssSurface} !important;
  color: ${cssText} !important;
  border-color: ${cssBorder} !important;
}
/* Google Search theme tokens (base + per-page theme scope classes). */
html, body, .NMq1me, .IQTBxd, .vP9LF, .RBR3tb.vP9LF, .DBd2Wb, .b1NYf, .AgWCw,
.bXx1Ed, .uZp6vc, .SjTYjb, .OEFRze, .X1pLC, .iZKbPe {
  --xhUGwc: ${cssBg} !important;
  --cIehld: ${cssBg} !important;
  --ZXiaGf: ${cssBg} !important;
  --CwQ7J: ${cssBg} !important;
  --EpFNW: ${cssSurface} !important;
  --XKMDxc: ${cssSurface} !important;
  --DEeStf: ${cssSurface} !important;
  --aYn2S: ${cssRaised} !important;
  --TSWZIb: ${cssRaised} !important;
  --Lm570b: ${cssRaised} !important;
  --BRLwE: ${cssRaised} !important;
  --mXZkqc: ${cssBorder} !important;
  --gS5jXb: ${cssBorder} !important;
  --ONhrGd: ${cssBorder} !important;
  --JclFj: ${cssBorder} !important;
  --YLNNHc: ${cssText} !important;
  --COEmY: ${cssText} !important;
  --bbQxAb: ${cssTextDim} !important;
  --IXoxUe: ${cssTextDim} !important;
  --uLz37c: ${cssTextDim} !important;
  --amnPwe: ${cssTextDim} !important;
  --JKqx2: ${cssLink} !important;
  --TMYS9: ${cssLink} !important;
  --Nsm0ce: ${cssLink} !important;
  --rrJJUc: ${cssLink} !important;
  --jwFC2e: ${p.linkVisited || cssLink} !important;
  --vdwxpe: ${cssLink} !important;
  --Pa8Wlb: ${cssLink} !important;
  --lhs-selected-background-color: ${cssRaised} !important;
  --lhs-hover-background-color: ${cssSurface} !important;
  --lhs-primary-font: ${cssText} !important;
  --lhs-secondary-font: ${cssTextDim} !important;
}
/* Google AI Mode: these surfaces live on pseudo-elements, so style them here. */
.GZ6lC::after, .hhGtFb::after, .sisB6e::after {
  background-color: ${cssSurface} !important;
  box-shadow: inset 0 0 0 1px ${cssBorder} !important;
}
.uMMzHc::before, .A918Hf::before {
  background-color: ${cssAccent} !important;
}
.u987h.cp7uzb {
  background-color: ${cssRaised} !important;
  box-shadow: inset 0 0 0 1px ${cssBorder} !important;
}`;
      state.themeCssCache.set(cacheKey, css);
      if (state.themeCssCache.size > 24) {
        state.themeCssCache.delete(state.themeCssCache.keys().next().value);
      }
    }
    let el = document.getElementById(STYLE_ID);
    if (!el) {
      el = document.createElement("style");
      el.id = STYLE_ID;
      el.setAttribute("data-klass-zen", "true");
    }
    if (el.__kCss !== css) {
      el.textContent = css;
      el.__kCss = css;
    }
    const parent = document.head || document.documentElement;
    if (parent && el.parentNode !== parent) parent.appendChild(el);
    return el;
  }

  function applyRootStyles(tp) {
    const html = document.documentElement;
    if (!html) return;
    const bg = parseColor(tp.raw.bg || FALLBACK_PALETTE.bg);
    const text = parseColor(tp.raw.text || FALLBACK_PALETTE.text);
    if (bg) setProp(html, "background-color", `rgb(${bg.r}, ${bg.g}, ${bg.b})`);
    if (text) setProp(html, "color", `rgb(${text.r}, ${text.g}, ${text.b})`);
    setProp(html, "color-scheme", tp.light ? "light" : "dark");
  }

  function hasDirectText(el) {
    for (let node = el.firstChild; node; node = node.nextSibling) {
      if (node.nodeType === 3 && /\S/.test(node.nodeValue || "")) return true;
    }
    return false;
  }

  function readElement(el, tp, gen) {
    if (el.__kThemeGen === gen) return;
    el.__kThemeGen = gen;
    if (el.__kSkip) return;

    const tag = el.tagName;
    const parent = el.parentElement || (el.parentNode && el.parentNode.host) || null;
    if (parent && parent.__kSkip) {
      el.__kSkip = true;
      return;
    }
    if (tag !== "HTML" && tag !== "BODY" && isSkipRoot(el)) {
      el.__kSkip = true;
      return;
    }
    el.__kSkip = false;

    const isRoot = tag === "HTML";
    if (isRoot) {
      el.__kOrigColor = null;
      el.__kBgRgb = tp.bgRgb;
      el.__kBgLight = tp.bgL;
      el.__kInLink = false;
      el.__kLinkText = false;
      return;
    }

    const cs = getComputedStyle(el);
    const parentOriginalColor = parent ? parent.__kOrigColor : null;
    let effectiveBg = parent && parent.__kBgRgb ? parent.__kBgRgb : tp.bgRgb;
    let bgLight = parent && typeof parent.__kBgLight === "number" ? parent.__kBgLight : tp.bgL;
    const isLink = tag === "A" && (el.hasAttribute("href") || el.hasAttribute("xlink:href"));
    const inLink = isLink || Boolean(parent && parent.__kInLink);
    el.__kInLink = inLink;
    // Reddit wraps text-post previews in a stretched pointer-events:none
    // anchor; those paragraphs are body copy, not link labels.
    el.__kLinkText = isLink
      ? !(el.classList && el.classList.contains("pointer-events-none"))
      : Boolean(parent && parent.__kLinkText);
    const skipBorderTag = tag === "SVG" || isLink || SKIP_TAGS.has(tag);
    const borderInfo = skipBorderTag ? null : findVisibleBorder(cs);
    const hasVisibleBorder = Boolean(borderInfo);

    const origBg = parseColor(cs.backgroundColor);
    const bgImage = cs.backgroundImage || "none";
    const bgClip = cs.backgroundClip || cs.webkitBackgroundClip || "";
    const bgHasUrl = bgImage.indexOf("url(") !== -1;
    const isGradientOnly =
      bgClip !== "text" &&
      bgImage.indexOf("gradient(") !== -1 &&
      !bgHasUrl;
    const overlayLike =
      cs.pointerEvents === "none" ||
      (el.children.length === 0 &&
        (cs.position === "absolute" || cs.position === "fixed"));
    let bgSource = origBg && origBg.a > 0 ? origBg : null;
    let bgImageTarget = null;
    let gradientSource = null;
    if (isGradientOnly) {
      const avg = averageGradientColor(bgImage);
      if (avg) {
        gradientSource = avg;
        const transformed = transformGradientImage(bgImage, tp);
        if (transformed && transformed !== bgImage) bgImageTarget = transformed;
      }
    }
    const hasVisibleBg = Boolean(bgSource);

    const isBody = tag === "BODY";
    const isFormControl = FORM_TAGS.has(tag);
    const buttonLike = isButtonLike(tag, el);
    const rounded = hasRoundedCorners(cs);
    const shadow = hasVisibleShadow(cs);
    const padding = paddingSize(cs);
    const pressed = el.hasAttribute("aria-pressed") || el.hasAttribute("aria-selected");
    // Nested decorative layers inside a button/card (ripples, wash fills,
    // labels, icon wrappers) must not each become their own boxed surface:
    // that added square rings and doubled outlines around rounded controls.
    const insideTarget = Boolean(parent && (parent.__kTarget || parent.__kInsideTarget));
    el.__kInsideTarget = insideTarget;
    const isControlTarget =
      !isRoot &&
      !isBody &&
      !isLink &&
      !insideTarget &&
      (isFormControl
        ? (hasVisibleBg || hasVisibleBorder)
        : (buttonLike && (hasVisibleBg || hasVisibleBorder || pressed)));
    const identity = (el.id || "") + " " + classText(el);
    const looksLikeCard = CARD_NAME_RE.test(identity);
    const isCardTarget =
      !isRoot &&
      !isBody &&
      !isLink &&
      !isFormControl &&
      !buttonLike &&
      !isControlTarget &&
      !insideTarget &&
      !SKIP_TAGS.has(tag) &&
      (hasVisibleBg || (shadow && rounded)) &&
      (rounded ||
        shadow ||
        (CARD_TAGS.has(tag) && hasVisibleBg) ||
        (padding >= 8 && hasVisibleBg && (tag === "DIV" || tag === "SPAN" || looksLikeCard)) ||
        (looksLikeCard && hasVisibleBg));
    el.__kTarget = isControlTarget || isCardTarget;

    // Track only undefined custom elements that visibly style themselves (for
    // example Reddit's skeleton <recent-posts> host) so the polling timer does
    // not churn on every inert custom tag on a page.
    if (
      tag.indexOf("-") !== -1 &&
      (isCardTarget || isControlTarget || hasVisibleBg)
    ) {
      try {
        if (!el.matches(":defined") && !state.customPending.has(el)) {
          state.customPending.add(el);
          if (!state.customTimer) {
            if (!state.customSince || Date.now() - state.customSince > 15000) {
              state.customSince = Date.now();
            }
            scheduleCustomCheck(200);
          }
        }
      } catch (_) {}
    }

    let tb = null;
    if (isBody) {
      if (bgSource) tb = transformBackground(bgSource, tp, "body");
    } else if (isControlTarget) {
      tb = transformBackground({ r: 0, g: 0, b: 0, a: 1 }, tp, "control");
    } else if (isCardTarget) {
      tb = transformBackground(bgSource || { r: 0, g: 0, b: 0, a: 1 }, tp, "card");
    } else if (bgSource) {
      const selectedRow =
        (el.classList && el.classList.contains("cp7uzb")) ||
        el.getAttribute("aria-current") === "page";
      tb = transformBackground(
        bgSource,
        tp,
        selectedRow
          ? "card"
          : overlayLike && bgSource.a < 0.999
            ? "overlay"
            : "generic"
      );
      if (tb && bgHasUrl) tb.a = bgSource.a;
    }

    let bgTarget = null;
    if (tb) {
      bgLight = tb.l;
      effectiveBg = hslToRgb(tb.h, tb.s, tb.l);
      const out = formatColor(tb.h, tb.s, tb.l, tb.a);
      if (out !== cs.backgroundColor) bgTarget = out;
    } else if (gradientSource) {
      const gradientBg = transformBackground(
        gradientSource,
        tp,
        overlayLike ? "overlay" : "generic"
      );
      if (gradientBg) {
        bgLight = gradientBg.l;
        effectiveBg = hslToRgb(gradientBg.h, gradientBg.s, gradientBg.l);
      }
    }
    el.__kBgRgb = effectiveBg;
    el.__kBgLight = bgLight;

    const origColorText = cs.color;
    const origColor = parseColor(origColorText);
    let colorTarget = null;
    let decorationTarget = null;
    if (origColor && origColor.a > 0) {
      if (isLink) {
        // Light-DOM anchors use the injected :link/:visited/:hover rules.
        // Links inside open shadow roots cannot see document CSS, so colour
        // them inline and add an underline cue there.
        if (isInShadow(el)) {
          const tf = transformForeground(origColor, tp, effectiveBg, "link");
          if (tf) {
            const out = formatColor(tf.h, tf.s, tf.l, tf.a);
            if (out !== origColorText) colorTarget = out;
          }
          const role = (attr(el, "role") || "").toLowerCase();
          if (role !== "button" && role !== "tab" && role !== "menuitem") {
            decorationTarget = "underline";
          }
        }
      } else {
        // A child can explicitly specify the same colour as its parent's
        // original colour (common on dark sites where everything is white).
        // Once the parent is recoloured, that child's own rule would otherwise
        // keep it white, so also recolour elements that render their own text
        // or surface instead of purely inheriting from the parent.
        const needsOwnColor =
          origColorText !== parentOriginalColor ||
          bgSource ||
          Boolean(borderInfo) ||
          isControlTarget ||
          isCardTarget ||
          !el.firstElementChild ||
          hasDirectText(el);
        if (needsOwnColor) {
          let kind = hslIsDim(origColor) ? "dim" : "text";
          if (
            el.__kLinkText &&
            !bgSource &&
            tag !== "P" &&
            (origColorText === parentOriginalColor || /^H[1-6]$/.test(tag))
          ) {
            kind = "link";
          }
          const tf = transformForeground(origColor, tp, effectiveBg, kind);
          if (tf) {
            const out = formatColor(tf.h, tf.s, tf.l, tf.a);
            if (out !== origColorText) colorTarget = out;
          }
        }
      }
    }
    el.__kOrigColor = origColorText;

    let borderTarget = null;
    let outlineTarget = null;
    let shadowTarget = null;
    if (!skipBorderTag) {
      if (borderInfo) {
        const tf = transformForeground(borderInfo.color, tp, effectiveBg, "border");
        if (tf) {
          const out = formatColor(tf.h, tf.s, tf.l, 1);
          if (out !== borderInfo.colorText) borderTarget = out;
        }
      }
      const outlineWidth = parsePxDatum(cs, "outlineWidth");
      const outlineStyle = cs.outlineStyle;
      if (outlineWidth > 0 && outlineStyle && outlineStyle !== "none" && outlineStyle !== "hidden") {
        const oc = parseColor(cs.outlineColor);
        if (oc && oc.a > 0.01) {
          const tf = transformForeground(oc, tp, effectiveBg, "border");
          if (tf) {
            const out = formatColor(tf.h, tf.s, tf.l, 1);
            if (out !== cs.outlineColor) outlineTarget = out;
          }
        }
      }
      if (isCardTarget && !hasVisibleBorder && rounded) {
        const ringCss = ringColorFor(tp, effectiveBg);
        const nextShadow = ringShadow(cs.boxShadow, ringCss);
        if (nextShadow !== cs.boxShadow) shadowTarget = nextShadow;
      }
    }

    if (
      bgTarget ||
      bgImageTarget ||
      colorTarget ||
      decorationTarget ||
      borderTarget ||
      outlineTarget ||
      shadowTarget
    ) {
      state.planned.push({
        el,
        bg: bgTarget,
        bgImage: bgImageTarget,
        color: colorTarget,
        decoration: decorationTarget,
        border: borderTarget,
        outline: outlineTarget,
        shadow: shadowTarget,
      });
    }
  }

  function finishRead() {
    state.reader = null;
    state.reading = false;
    if (!state.active) return;
    const gen = state.generation;
    const tp = state.tp;
    if (gen !== state.generation) return;
    if (state.rootStyledGen !== gen) {
      applyRootStyles(tp);
      state.rootStyledGen = gen;
    }
    createStyleElement(tp);
    const planned = state.planned;
    state.planned = [];
    state.writing = true;
    for (let i = 0; i < planned.length; i++) {
      const item = planned[i];
      if (item.bg) setProp(item.el, "background-color", item.bg);
      if (item.bgImage) setProp(item.el, "background-image", item.bgImage);
      if (item.color) setProp(item.el, "color", item.color);
      if (item.decoration) setProp(item.el, "text-decoration-line", item.decoration);
      if (item.border) setProp(item.el, "border-color", item.border);
      if (item.outline) setProp(item.el, "outline-color", item.outline);
      if (item.shadow) setProp(item.el, "box-shadow", item.shadow);
    }
    state.writing = false;
    notifySettled();
  }

  function suppressForeignStyles() {
    const disabledSheets = [];
    for (const id of FOREIGN_STYLE_IDS) {
      const el = document.getElementById(id);
      const sheet = el && el.sheet;
      if (sheet && !sheet.disabled) {
        sheet.disabled = true;
        disabledSheets.push(sheet);
      }
    }
    return disabledSheets;
  }

  function restoreForeignStyles(sheets) {
    for (const sheet of sheets) {
      try {
        sheet.disabled = false;
      } catch (_) {}
    }
  }

  // Read + write synchronously so a re-theme never paints native styles for a
  // frame between restore and re-apply (which caused hover/page flicker).
  function startRead(elements, gen) {
    if (!state.active || gen !== state.generation) return;
    const tp = state.tp;
    state.reader = true;
    const suppressed = suppressForeignStyles();
    try {
      for (let i = 0; i < elements.length; i++) {
        if ((i & 511) === 0 && (!state.active || gen !== state.generation)) return;
        readElement(elements[i], tp, gen);
      }
    } finally {
      restoreForeignStyles(suppressed);
      state.reader = null;
    }
    if (!state.active || gen !== state.generation) return;
    finishRead();
  }

  function inlineStyleMap(text) {
    const out = new Map();
    const source = text || "";
    let buf = "";
    let depth = 0;
    let quote = "";
    const flush = () => {
      const idx = buf.indexOf(":");
      if (idx > 0) {
        const name = buf.slice(0, idx).trim().toLowerCase();
        const value = buf.slice(idx + 1).trim();
        if (name) out.set(name, value);
      }
      buf = "";
    };
    for (let i = 0; i < source.length; i++) {
      const ch = source[i];
      if (quote) {
        buf += ch;
        if (ch === quote) quote = "";
        continue;
      }
      if (ch === '"' || ch === "'") {
        quote = ch;
        buf += ch;
        continue;
      }
      if (ch === "(") {
        depth++;
        buf += ch;
        continue;
      }
      if (ch === ")") {
        depth = Math.max(0, depth - 1);
        buf += ch;
        continue;
      }
      if (ch === ";" && depth === 0) {
        flush();
        continue;
      }
      buf += ch;
    }
    flush();
    return out;
  }

  const COLOR_PROP_RE =
    /^(?:color|color-scheme|background|border|outline|box-shadow|text-decoration|text-shadow|caret-color|accent-color|fill|stroke|column-rule|-webkit-text-fill-color|-webkit-text-stroke)|^--/i;

  function styleChangeMatters(oldValue, newValue) {
    const before = inlineStyleMap(oldValue);
    const after = inlineStyleMap(newValue);
    const names = new Set([...before.keys(), ...after.keys()]);
    for (const name of names) {
      if (before.get(name) === after.get(name)) continue;
      if (COLOR_PROP_RE.test(name)) return true;
    }
    return false;
  }

  const OBSERVED_ATTRIBUTES = [
    "class",
    "style",
    "id",
    "color-scheme",
    "data-theme",
    "data-color-scheme",
    "data-color-mode",
    "data-dark",
    "data-mode",
    "data-bs-theme",
  ];
  const OBSERVE_OPTIONS = {
    childList: true,
    subtree: true,
    attributes: true,
    attributeOldValue: true,
    attributeFilter: OBSERVED_ATTRIBUTES,
  };

  function scheduleCustomCheck(delay) {
    if (state.customTimer) return;
    state.customTimer = setTimeout(checkCustomElements, delay);
  }

  function checkCustomElements() {
    state.customTimer = null;
    if (!state.active) return;
    if (!state.customPending.size) return;
    if (Date.now() - state.customSince > 15000) {
      state.customPending.clear();
      return;
    }
    let queued = false;
    for (const el of Array.from(state.customPending)) {
      if (!el.isConnected) {
        state.customPending.delete(el);
        continue;
      }
      let defined = false;
      try {
        defined = el.matches(":defined");
      } catch (_) {
        defined = true;
      }
      if (defined) {
        state.customPending.delete(el);
        state.retheme.add(el);
        queued = true;
      }
    }
    if (queued) {
      if (state.reading || state.writing) scheduleDrain(0);
      else drainPending();
    }
    if (state.customPending.size && state.active) scheduleCustomCheck(200);
  }

  function scheduleDrain(delay) {
    const wait = typeof delay === "number" ? delay : 0;
    if (state.pendingTimer) {
      if (wait > 0) return;
      clearTimeout(state.pendingTimer);
    }
    state.pendingTimer = setTimeout(drainPending, wait);
  }

  function queueBodyRetheme(delay) {
    if (!state.active) return;
    const root = document.body || document.documentElement;
    if (!root) return;
    state.retheme.add(root);
    scheduleDrain(delay === undefined ? 0 : delay);
  }

  function drainPending() {
    state.pendingTimer = null;
    pruneDetachedChanged();
    if (
      !state.active ||
      (state.pending.size === 0 &&
        state.retheme.size === 0 &&
        state.rethemeShallow.size === 0)
    ) {
      return;
    }
    if (state.reader || state.writing) {
      state.pendingTimer = setTimeout(drainPending, 16);
      return;
    }
    const gen = state.generation;
    const reRoots = Array.from(state.retheme);
    state.retheme.clear();
    const shallowRoots = Array.from(state.rethemeShallow);
    state.rethemeShallow.clear();
    const roots = Array.from(state.pending);
    state.pending.clear();
    const elements = [];
    for (const root of reRoots) {
      if (!root || !root.isConnected || root.nodeType !== 1) continue;
      let covered = false;
      for (const other of reRoots) {
        if (other !== root && other && other.nodeType === 1 && other.contains(root)) {
          covered = true;
          break;
        }
      }
      if (covered) continue;
      collectSubtreeForget(root, elements);
      if (state.observer) observeShadowTree(root, state.observer);
    }
    for (const root of shallowRoots) {
      if (!root || !root.isConnected || root.nodeType !== 1) continue;
      let covered = false;
      for (const other of reRoots) {
        if (other && other !== root && other.nodeType === 1 && other.contains(root)) {
          covered = true;
          break;
        }
      }
      if (covered) continue;
      forgetElement(root);
      elements.push(root);
    }
    for (const root of roots) {
      if (!root || !root.isConnected || root.nodeType !== 1) continue;
      collectSubtree(root, elements);
      if (state.observer) observeShadowTree(root, state.observer);
    }
    if (!elements.length) return;
    state.planned = [];
    state.reading = true;
    startRead(elements, gen);
  }

  function observeNode(node, observer) {
    if (!node || !observer || !state.observedRoots || state.observedRoots.has(node)) return;
    state.observedRoots.add(node);
    try {
      observer.observe(node, OBSERVE_OPTIONS);
    } catch (_) {}
  }

  function observeShadowTree(root, observer) {
    if (!root || !observer) return;
    const stack = [root];
    while (stack.length) {
      const node = stack.pop();
      if (!node || node.nodeType !== 1) continue;
      const shadow = node.shadowRoot;
      if (shadow) {
        observeNode(shadow, observer);
        const shadowKids = shadow.children;
        for (let i = 0; i < shadowKids.length; i++) stack.push(shadowKids[i]);
      }
      const kids = node.children;
      for (let i = 0; i < kids.length; i++) stack.push(kids[i]);
    }
  }

  function subtreeIsLarge(root, limit) {
    let count = 0;
    const stack = [root];
    while (stack.length) {
      const node = stack.pop();
      if (!node || node.nodeType !== 1) continue;
      if (++count > limit) return true;
      const kids = node.children;
      for (let i = 0; i < kids.length; i++) stack.push(kids[i]);
    }
    return false;
  }

  const THEME_TOKEN_RE =
    /(?:^|[-_])(theme|dark|light|color|colour|scheme|selected|active|current|checked)(?:$|[-_])/i;

  function classChangeIsThematic(oldValue, newValue) {
    const before = new Set(String(oldValue || "").split(/\s+/).filter(Boolean));
    const after = String(newValue || "").split(/\s+/).filter(Boolean);
    for (const token of after) {
      if (!before.has(token) && THEME_TOKEN_RE.test(token)) return true;
    }
    const afterSet = new Set(after);
    for (const token of before) {
      if (!afterSet.has(token) && THEME_TOKEN_RE.test(token)) return true;
    }
    return false;
  }

  function observe(gen) {
    if (state.observer) state.observer.disconnect();
    state.observedRoots = new WeakSet();
    const observer = new MutationObserver((mutations) => {
      if (!state.active || gen !== state.generation) return;
      let added = false;
      let changed = false;
      for (const mutation of mutations) {
        if (mutation.type === "childList") {
          if (mutation.removedNodes.length) pruneDetachedChanged();
          if (!mutation.addedNodes.length) continue;
          for (const node of mutation.addedNodes) {
            if (node.nodeType !== 1) continue;
            if (node.id === STYLE_ID) continue;
            const tag = node.tagName;
            if (
              tag === "STYLE" ||
              (tag === "LINK" && /stylesheet/i.test(node.rel || ""))
            ) {
              if (!IS_TOP_LEVEL) queueBodyRetheme(0);
              continue;
            }
            if (!SKIP_TAGS.has(tag)) {
              state.pending.add(node);
              added = true;
            }
          }
          continue;
        }
        if (mutation.type !== "attributes") continue;
        const target = mutation.target;
        if (!target || target.nodeType !== 1) continue;
        if (mutation.attributeName === "style") {
          if (state.lastStyle.get(target) === target.style.cssText) continue;
          if (!styleChangeMatters(mutation.oldValue || "", target.getAttribute("style") || "")) {
            continue;
          }
        }
        const isRootTarget = target === document.documentElement || target === document.body;
        let shallow = false;
        if (!isRootTarget) {
          const large = subtreeIsLarge(target, 260);
          if (large) {
            if (mutation.attributeName === "class") {
              shallow = !classChangeIsThematic(
                mutation.oldValue || "",
                target.getAttribute("class") || ""
              );
            } else if (mutation.attributeName === "style") {
              shallow = true;
            }
          }
        }
        if (shallow) state.rethemeShallow.add(target);
        else state.retheme.add(target);
        changed = true;
      }
      if (added || changed) {
        if (state.reading || state.writing) scheduleDrain(0);
        else drainPending();
      }
    });
    observeNode(document.documentElement, observer);
    observeShadowTree(document.documentElement, observer);
    state.observer = observer;
  }

  function applyTheme(data) {
    const palette = sanitizePalette(data.palette);
    const tp = preparePalette(palette);
    clearTheme();
    state.generation++;
    const gen = state.generation;
    state.active = true;
    state.data = { ...data, palette };
    state.tp = tp;
    state.planned = [];
    state.rootStyledGen = -1;
    state.pending.clear();
    state.retheme.clear();
    state.rethemeShallow.clear();
    const html = document.documentElement;
    const body = document.body;
    const elements = [];
    if (html) elements.push(html);
    if (body) collectSubtree(body, elements);
    state.reading = true;
    observe(gen);
    startRead(elements, gen);
  }

  function clearTheme() {
    state.generation++;
    state.active = false;
    state.reading = false;
    state.reader = null;
    state.writing = false;
    if (state.observer) {
      state.observer.disconnect();
      state.observer = null;
    }
    state.observedRoots = null;
    if (state.pendingTimer) {
      clearTimeout(state.pendingTimer);
      state.pendingTimer = null;
    }
    if (state.customTimer) {
      clearTimeout(state.customTimer);
      state.customTimer = null;
    }
    state.customPending.clear();
    state.customSince = 0;
    state.pending.clear();
    state.retheme.clear();
    state.rethemeShallow.clear();
    state.rootStyledGen = -1;
    state.planned = [];
    for (const el of Array.from(state.changed.keys())) {
      if (el.isConnected) restoreElementStyles(el);
    }
    state.changed.clear();
    const styleEl = document.getElementById(STYLE_ID);
    if (styleEl) styleEl.remove();
    if (document.documentElement) {
      forgetElement(document.documentElement);
      if (document.body) {
        const all = [];
        collectSubtree(document.body, all);
        for (let i = 0; i < all.length; i++) forgetElement(all[i]);
      }
    }
  }

  function normalizeHost(host) {
    const text = String(host || "").trim().toLowerCase();
    return text.startsWith("www.") ? text.slice(4) : text;
  }

  function styledByZenInternet(data) {
    if (data.zenInternetAll === true) return true;
    const hosts = Array.isArray(data.zenInternetHosts) ? data.zenInternetHosts : [];
    if (hosts.length === 0) return false;
    const host = normalizeHost(location.hostname || "");
    for (const entry of hosts) {
      if (normalizeHost(entry) === host) return true;
    }
    return false;
  }

  function shouldTheme(data) {
    if (data.enabled === false) return false;
    const engine = data.pageEngine || "klass";
    if (engine !== "klass") return false;
    if (data.themePages === false) return false;
    const transparent = data.transparent !== false;
    if (!transparent) return true;
    if (data.themeWhenTransparent === true) return true;
    // In glass mode Zen Internet keeps its own pages; Klass themes the rest so
    // other sites still match the system theme.
    return !styledByZenInternet(data);
  }

  function samePalette(a, b) {
    if (a === b) return true;
    if (!a || !b) return false;
    return JSON.stringify(sanitizePalette(a)) === JSON.stringify(sanitizePalette(b));
  }

  function matchesSettleTarget(target) {
    const data = state.data;
    if (!data) return false;
    if (target && typeof target.transparent === "boolean") {
      const transparent = data.transparent !== false;
      if (transparent !== target.transparent) return false;
    }
    if (target && typeof target.themeWhenTransparent === "boolean") {
      if ((data.themeWhenTransparent === true) !== target.themeWhenTransparent) {
        return false;
      }
    }
    if (target && target.hostsEmpty === true) {
      if (Array.isArray(data.zenInternetHosts) && data.zenInternetHosts.length > 0) {
        return false;
      }
      if (data.zenInternetAll === true) return false;
    }
    return true;
  }

  function isSettled() {
    return !(state.active && (state.reading || state.reader || state.writing));
  }

  function notifySettled() {
    if (state.waiters.length === 0) return;
    const waiters = state.waiters;
    state.waiters = [];
    for (const waiter of waiters) {
      let done = false;
      try {
        done = waiter.check();
      } catch (_) {
        done = true;
      }
      if (done) {
        waiter.finish({ ok: true });
      } else {
        state.waiters.push(waiter);
      }
    }
  }

  function update(data) {
    const next = data || {};
    // Decide whether this page belongs to Klass first. Host-list changes
    // (zenInternetHosts / zenInternetAll) can arrive asynchronously after a
    // transparency switch and may require clearing or applying the theme.
    if (shouldTheme(next)) {
      // If this page is already themed with the same palette, keep the inline
      // theme untouched. This avoids a full clear/reapply when toggling glass
      // on pages that stay under the Klass engine (non-Zen-Internet hosts).
      if (state.active && state.data && samePalette(state.data.palette, next.palette)) {
        state.data = { ...next, palette: sanitizePalette(next.palette) };
        notifySettled();
        return;
      }
      applyTheme(next);
    } else if (state.active || state.changed.size) {
      clearTheme();
    }
    state.data = next;
    notifySettled();
  }

  browser.runtime.onMessage.addListener((msg) => {
    if (!msg || msg.type !== "klassWaitSettled") return undefined;
    const target = msg.target || {};
    return new Promise((resolve) => {
      const check = () => matchesSettleTarget(target) && isSettled();
      if (check()) {
        resolve({ ok: true });
        return;
      }
      const waiter = {
        check,
        timer: null,
        finish: null,
      };
      waiter.finish = (result) => {
        if (waiter.timer) {
          clearTimeout(waiter.timer);
          waiter.timer = null;
        }
        const index = state.waiters.indexOf(waiter);
        if (index !== -1) state.waiters.splice(index, 1);
        resolve(result);
      };
      waiter.timer = setTimeout(() => waiter.finish({ ok: false, timeout: true }), 5000);
      state.waiters.push(waiter);
    });
  });

  browser.storage.local
    .get(STORE_KEY)
    .then((stored) => update(stored[STORE_KEY] || {}))
    .catch(() => {});

  browser.storage.onChanged.addListener((changes, area) => {
    if (area !== "local" || !changes[STORE_KEY]) return;
    update(changes[STORE_KEY].newValue || {});
  });

  document.addEventListener("DOMContentLoaded", () => {
    const data = state.data;
    if (data && shouldTheme(data) && document.body) {
      applyTheme(data);
    }
  });

  // Stylesheets can finish after the first read (especially in Google's
  // dynamically loaded iframes). Once they arrive, re-read with their rules in
  // effect; otherwise elements processed before the CSS arrived keep native
  // dark/white colours forever.
  document.addEventListener(
    "load",
    (event) => {
      const target = event.target;
      if (
        target &&
        target.nodeType === 1 &&
        target.tagName === "LINK" &&
        /stylesheet/i.test(target.rel || "") &&
        !IS_TOP_LEVEL
      ) {
        queueBodyRetheme(0);
      }
    },
    true
  );
})();
