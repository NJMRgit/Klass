// Unit test of effect-cpp/common/KlassColor.h: CSS colours, colour scheme roles with and without alpha, scheme changes.
// Build and run: tools/test-color.sh
#include "KlassColor.h"

#include <QGuiApplication>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += ok ? 0 : 1;
}

static bool is(const QString &text, const QColor &expected)
{
    QColor c;
    return KlassColor::parse(text, c) && c.rgba() == expected.rgba();
}

static bool rejected(const QString &text)
{
    QColor c(Qt::red);
    return !KlassColor::parse(text, c) && c == QColor(Qt::red);
}

static KSharedConfigPtr scheme(const QString &path, const QString &text, const QString &accent)
{
    auto config = KSharedConfig::openConfig(path, KConfig::SimpleConfig);
    config->group(QStringLiteral("Colors:View")).writeEntry("ForegroundNormal", text);
    config->group(QStringLiteral("Colors:View")).writeEntry("ForegroundLink", QStringLiteral("41,128,185"));
    config->group(QStringLiteral("Colors:View")).writeEntry("DecorationFocus", QStringLiteral("61,174,233"));
    config->group(QStringLiteral("Colors:Window")).writeEntry("BackgroundNormal", QStringLiteral("32,35,38"));
    config->group(QStringLiteral("Colors:Selection")).writeEntry("BackgroundNormal", QStringLiteral("61,174,233"));
    config->group(QStringLiteral("General")).writeEntry("AccentColor", accent);
    config->sync();
    return config;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("kdeglobals"));

    check(KlassColor::reload(scheme(path, QStringLiteral("252,252,252"), QStringLiteral("233,61,88"))), "first load changes the palette");
    check(!KlassColor::reload(KSharedConfig::openConfig(path, KConfig::SimpleConfig)), "the same scheme again changes nothing");

    // CSS colours, as niri writes them
    check(is(QStringLiteral("#7fc8ff"), QColor(0x7f, 0xc8, 0xff)), "#rrggbb");
    check(is(QStringLiteral("#7fc8ff80"), QColor(0x7f, 0xc8, 0xff, 0x80)), "#rrggbbaa, alpha last");
    check(is(QStringLiteral("#fff"), QColor(255, 255, 255)), "#rgb");
    check(is(QStringLiteral("rgba(127, 200, 255, 0.5)"), QColor::fromRgbF(127 / 255.0, 200 / 255.0, 1, 0.5)), "rgba()");
    check(is(QStringLiteral("red"), QColor(Qt::red)), "a CSS name");
    check(is(QStringLiteral("transparent"), QColor(Qt::transparent)), "transparent");

    // colour scheme roles
    check(is(QStringLiteral("accent"), QColor(233, 61, 88)), "accent is the accent colour");
    check(is(QStringLiteral("text"), QColor(252, 252, 252)), "text");
    check(is(QStringLiteral(" Text "), QColor(252, 252, 252)), "roles ignore case and spaces");
    check(is(QStringLiteral("link"), QColor(41, 128, 185)), "link");
    check(is(QStringLiteral("focus"), QColor(61, 174, 233)), "focus is DecorationFocus");
    check(is(QStringLiteral("window"), QColor(32, 35, 38)), "window");
    check(is(QStringLiteral("highlight"), QColor(61, 174, 233)), "highlight");
    check(is(QStringLiteral("text 20%"), QColor(252, 252, 252, 51)), "a role with a percentage alpha");
    check(is(QStringLiteral("text 0.5"), QColor(252, 252, 252, 128)), "a role with a 0-1 alpha");
    check(is(QStringLiteral("text 150%"), QColor(252, 252, 252)), "alpha is clamped");
    check(is(QStringLiteral("positive"), QColor(0x27, 0xae, 0x60)), "a role the scheme leaves out has a default");

    check(rejected(QStringLiteral("nosuchrole")), "an unknown role is no colour");
    check(rejected(QStringLiteral("text 20 %")), "a broken alpha is no colour");
    check(rejected(QStringLiteral("text abc")), "a word for alpha is no colour");
    check(rejected(QStringLiteral("")), "empty is no colour");
    check(rejected(QStringLiteral("#12345")), "five hex digits are no colour");

    // a gradient's colours can be roles too
    const auto parts = KlassColor::gradientParts(QStringLiteral("from=text 20% to=accent angle=45 in=oklch"));
    check(parts.size() == 4 && parts[0].second == QStringLiteral("text 20%") && parts[1].second == QStringLiteral("accent")
              && parts[2].second == QStringLiteral("45") && parts[3].second == QStringLiteral("oklch"),
          "gradient parts keep a role with its alpha");
    check(is(parts[0].second, QColor(252, 252, 252, 51)), "a gradient's role parses");

    // a light/dark switch or a new accent: the roles follow
    check(KlassColor::reload(scheme(path, QStringLiteral("35,38,41"), QStringLiteral("146,110,228"))), "a new scheme changes the palette");
    check(is(QStringLiteral("text"), QColor(35, 38, 41)), "text follows the scheme");
    check(is(QStringLiteral("accent 50%"), QColor(146, 110, 228, 128)), "accent follows the scheme");

    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
