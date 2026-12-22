// Settings page vs "key1_<action>=none": the page's key field is empty for "none", and applying it used to write "" (the
// default key came back). Uses the page's own flow: KConfigLoader + KKeySequenceWidget + KConfigDialogManager + KeyNone.h.
// Run: tools/test-config-none.sh (needs Qt6 Widgets and KF6 ConfigWidgets/ConfigGui/GlobalAccel headers)
#include "KeyNone.h"

#include <KConfigDialogManager>
#include <KConfigLoader>
#include <KKeySequenceWidget>
#include <KSharedConfig>
#include <QApplication>
#include <QBuffer>
#include <QTemporaryDir>

static int failures = 0;
static void check(bool ok, const char *what, const QString &got = QString())
{
    std::printf("%s %s %s\n", ok ? "ok  " : "FAIL", what, ok ? "" : qPrintable(got));
    failures += !ok;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("rc"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("[Script-klass]\nkey1_focus_right=none\nkey1_focus_left=Meta+H\n");
    }
    const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<kcfg xmlns="http://www.kde.org/standards/kcfg/1.0"><group name="">
<entry name="key1_focus_right" type="String"><default></default></entry>
<entry name="key1_focus_left" type="String"><default></default></entry>
<entry name="key1_focus_up" type="String"><default></default></entry>
</group></kcfg>)";
    QBuffer buffer;
    buffer.setData(xml);
    auto config = KSharedConfig::openConfig(path, KConfig::SimpleConfig);
    KConfigLoader loader(config->group(QStringLiteral("Script-klass")), &buffer);
    QWidget page;
    QHash<QString, KKeySequenceWidget *> keys;
    for (const char *name : {"focus_right", "focus_left", "focus_up"}) {
        auto *w = new KKeySequenceWidget(&page);
        w->setObjectName(QStringLiteral("kcfg_key1_") + QLatin1String(name));
        w->setProperty("kcfg_property", QByteArray("keySequence"));
        w->setProperty("kcfg_propertyNotify", QByteArray("2keySequenceChanged(QKeySequence)"));
        keys[QLatin1String(name)] = w;
    }
    KConfigDialogManager::propertyMap()->insert("KKeySequenceWidget", "keySequence");
    KConfigDialogManager manager(&page, &loader);
    loader.load();
    manager.updateWidgets();
    check(KeyNone::blank(keys["focus_right"]->keySequence()), "none: the field shows no key", keys["focus_right"]->keySequence().toString() + "|" + QString::number(keys["focus_right"]->keySequence().count()));
    check(keys["focus_left"]->keySequence().toString() == QLatin1String("Meta+H"), "a key is shown");

    // what the page does on Apply
    QList<KConfigSkeletonItem *> empty;
    for (auto it = keys.begin(); it != keys.end(); ++it) {
        if (KeyNone::blank(it.value()->keySequence())) {
            empty << loader.findItemByName(it.value()->objectName().mid(5));
        }
    }
    const auto unbound = KeyNone::unboundBeforeSave(empty);
    manager.updateSettings();
    loader.save();
    KeyNone::restoreNone(unbound, &loader);

    config->reparseConfiguration();
    const KConfigGroup g = config->group(QStringLiteral("Script-klass"));
    check(g.readEntry("key1_focus_right", QString()) == QLatin1String("none"), "apply keeps none", g.readEntry("key1_focus_right", QString()));
    check(g.readEntry("key1_focus_left", QString()) == QLatin1String("Meta+H"), "apply keeps a key", g.readEntry("key1_focus_left", QString()));
    check(g.readEntry("key1_focus_up", QString()).isEmpty(), "an empty default field stays empty");
    check(KeyNone::isNone(loader.findItemByName(QStringLiteral("key1_focus_right"))), "item still none", loader.findItemByName(QStringLiteral("key1_focus_right"))->property().toString());
    return failures ? 1 : 0;
}
