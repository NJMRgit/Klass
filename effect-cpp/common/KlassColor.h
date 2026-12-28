// Klass's colour values, shared by the effects: niri's CSS colours, or a role of the Plasma colour scheme ("accent",
// "text 20%") that follows the scheme when it changes.
#pragma once
#include "PlasmaAccent.h"

#include <KConfigGroup>
#include <KSharedConfig>
#include <QColor>
#include <QGuiApplication>
#include <QHash>
#include <QList>
#include <QPalette>
#include <QRegularExpression>
#include <QString>
#include <algorithm>
#include <cmath>

namespace KlassColor
{
// role name -> its colour in the current colour scheme
using Palette = QHash<QString, QColor>;

inline Palette &current()
{
    static Palette palette;
    return palette;
}

// the roles read from kdeglobals (the colour scheme Plasma applied); Qt's palette fills in what a scheme leaves out
inline Palette loadPalette(const KSharedConfigPtr &config)
{
    config->reparseConfiguration();
    const QPalette qt = QGuiApplication::palette();
    Palette p;
    auto read = [&](const char *role, const char *group, const char *key, const QColor &fallback) {
        const QColor c = config->group(QLatin1String(group)).readEntry(key, QColor());
        p.insert(QLatin1String(role), c.isValid() ? c : fallback);
    };
    read("window", "Colors:Window", "BackgroundNormal", qt.window().color());
    read("window-text", "Colors:Window", "ForegroundNormal", qt.windowText().color());
    read("view", "Colors:View", "BackgroundNormal", qt.base().color());
    read("text", "Colors:View", "ForegroundNormal", qt.text().color());
    read("inactive-text", "Colors:View", "ForegroundInactive", qt.placeholderText().color());
    read("link", "Colors:View", "ForegroundLink", qt.link().color());
    read("visited-link", "Colors:View", "ForegroundVisited", qt.linkVisited().color());
    read("negative", "Colors:View", "ForegroundNegative", QColor(0xda, 0x44, 0x53));
    read("neutral", "Colors:View", "ForegroundNeutral", QColor(0xf6, 0x74, 0x00));
    read("positive", "Colors:View", "ForegroundPositive", QColor(0x27, 0xae, 0x60));
    read("focus", "Colors:View", "DecorationFocus", qt.highlight().color());
    read("hover", "Colors:View", "DecorationHover", qt.highlight().color());
    read("highlight", "Colors:Selection", "BackgroundNormal", qt.highlight().color());
    read("highlighted-text", "Colors:Selection", "ForegroundNormal", qt.highlightedText().color());
    // the accent picked in System Settings; without one, the scheme's selection colour
    read("accent", "General", "AccentColor", p.value(QStringLiteral("highlight")));
    read("button", "Colors:Button", "BackgroundNormal", qt.button().color());
    read("button-text", "Colors:Button", "ForegroundNormal", qt.buttonText().color());
    read("header", "Colors:Header", "BackgroundNormal", p.value(QStringLiteral("window")));
    read("header-text", "Colors:Header", "ForegroundNormal", p.value(QStringLiteral("window-text")));
    read("titlebar", "WM", "activeBackground", p.value(QStringLiteral("header")));
    read("titlebar-text", "WM", "activeForeground", p.value(QStringLiteral("header-text")));
    read("inactive-titlebar", "WM", "inactiveBackground", p.value(QStringLiteral("window")));
    read("inactive-titlebar-text", "WM", "inactiveForeground", p.value(QStringLiteral("inactive-text")));
    return p;
}

// reads the colour scheme again; true when a role changed
inline bool reload(const KSharedConfigPtr &config = KSharedConfig::openConfig(QStringLiteral("kdeglobals")))
{
    Palette p = loadPalette(config);
    if (p == current()) {
        return false;
    }
    current() = std::move(p);
    return true;
}

inline QColor accent()
{
    return current().value(QStringLiteral("accent"));
}

// "<role>" or "<role> <alpha>", the alpha as 0-1 or a percentage: "accent", "text 20%", "window 0.5"
inline bool parseRole(const QString &lowered, QColor &out)
{
    static const QRegularExpression re(QStringLiteral("^([a-z][a-z-]*)(?:\\s+(\\d*\\.?\\d+)(%?))?$"));
    const auto m = re.match(lowered);
    if (!m.hasMatch()) {
        return false;
    }
    const auto it = current().constFind(m.captured(1));
    if (it == current().constEnd()) {
        return false;
    }
    QColor c = *it;
    if (m.hasCaptured(2)) {
        const double a = m.captured(2).toDouble() / (m.captured(3).isEmpty() ? 1.0 : 100.0);
        c.setAlphaF(std::clamp(a, 0.0, 1.0));
    }
    out = c;
    return true;
}

// niri's colours are CSS ones: "#rgb", "#rgba", "#rrggbb", "#rrggbbaa" (alpha last), rgb()/rgba()/hsl()/hsla() and names;
// a colour scheme role (parseRole) comes first
inline bool parse(const QString &text, QColor &out)
{
    const QString s = text.trimmed().toLower();
    if (s.isEmpty()) {
        return false;
    }
    if (parseRole(s, out)) {
        return true;
    }
    if (s.startsWith(QLatin1Char('#'))) {
        QString h = s.mid(1);
        bool ok = false;
        if (h.size() == 3 || h.size() == 4) {
            QString full;
            for (const QChar c : h) {
                full += c;
                full += c;
            }
            h = full;
        }
        if (h.size() != 6 && h.size() != 8) {
            return false;
        }
        const uint v = h.toUInt(&ok, 16);
        if (!ok) {
            return false;
        }
        if (h.size() == 6) {
            out = QColor::fromRgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff, 255);
        } else {
            out = QColor::fromRgb((v >> 24) & 0xff, (v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
        }
        return true;
    }
    static const QRegularExpression func(QStringLiteral("^(rgba?|hsla?)\\((.*)\\)$"));
    if (const auto m = func.match(s); m.hasMatch()) {
        // Comma-separated functional notation: 3 or 4 tokens, each an optionally signed decimal with an optional
        // percentage sign. Reject signs lost by the old [\d.]+ regex, extra components, malformed values and
        // non-finite numbers instead of silently accepting them.
        static const QRegularExpression tokenRe(
            QStringLiteral("^\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))\\s*(%?)\\s*$"));
        const QStringList parts = m.captured(2).split(QLatin1Char(','), Qt::KeepEmptyParts);
        if (parts.size() != 3 && parts.size() != 4) {
            return false;
        }
        QList<double> values;
        QList<bool> percent;
        for (const QString &part : parts) {
            const auto token = tokenRe.match(part);
            if (!token.hasMatch()) {
                return false;
            }
            bool ok = false;
            const double v = token.captured(1).toDouble(&ok);
            if (!ok || !std::isfinite(v)) {
                return false;
            }
            percent.push_back(!token.captured(2).isEmpty());
            values.push_back(v);
        }
        double alpha = 1.0;
        if (values.size() == 4) {
            alpha = std::clamp(percent[3] ? values[3] / 100.0 : values[3], 0.0, 1.0);
        }
        if (!std::isfinite(alpha)) {
            return false;
        }
        if (m.captured(1).startsWith(QLatin1String("rgb"))) {
            auto channel = [&](int i) {
                return std::clamp(percent[i] ? values[i] * 2.55 : values[i], 0.0, 255.0);
            };
            out = QColor::fromRgbF(channel(0) / 255.0, channel(1) / 255.0, channel(2) / 255.0, alpha);
        } else {
            out = QColor::fromHslF(std::fmod(std::fmod(values[0], 360.0) + 360.0, 360.0) / 360.0,
                                   std::clamp(values[1] / 100.0, 0.0, 1.0),
                                   std::clamp(values[2] / 100.0, 0.0, 1.0), alpha);
        }
        return true;
    }
    const QColor named(s);
    if (named.isValid()) {
        out = named;
        return true;
    }
    return false;
}

inline QColor parseOr(const QString &text, const QColor &fallback)
{
    QColor c;
    return parse(text, c) ? c : fallback;
}

// niri's gradient, "from=COLOR to=COLOR angle=DEG relative-to=... in=...", as (key, value) pairs in order
inline QList<std::pair<QString, QString>> gradientParts(const QString &text)
{
    static const QRegularExpression key(QStringLiteral("(?:^|\\s)(from|to|angle|relative-to|in)="));
    QList<QRegularExpressionMatch> matches;
    for (auto it = key.globalMatch(text); it.hasNext();) {
        matches.push_back(it.next());
    }
    QList<std::pair<QString, QString>> parts;
    for (int i = 0; i < matches.size(); ++i) {
        const int start = matches[i].capturedEnd(0);
        const int end = i + 1 < matches.size() ? matches[i + 1].capturedStart(0) : text.size();
        parts.push_back({matches[i].captured(1), text.mid(start, end - start).trimmed()});
    }
    return parts;
}
}
