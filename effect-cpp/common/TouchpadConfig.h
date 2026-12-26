/*
    The touchpad settings the swipe effects need, read from KWin's libinput device (a QObject whose Q_PROPERTYs
    are the settings, see Plasma's touchpad page). Read at the start of every swipe, so a changed setting
    applies to the next one.
*/
#pragma once

#include "core/inputdevice.h"
#include "input.h"

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QVariant>

namespace KWin
{

inline Q_LOGGING_CATEGORY(KLASS_TOUCHPAD, "klass.touchpad", QtWarningMsg)

struct TouchpadConfig
{
    bool flat = false;       // acceleration profile
    double speed = 0.0;      // -1 .. 1
    bool natural = false;    // natural scrolling; niri inverts the swipe delta when it is on

    static TouchpadConfig read()
    {
        TouchpadConfig c;
        bool first = true;
        for (InputDevice *device : input()->devices()) {
            if (!device->isTouchpad()) {
                continue;
            }
            // a touchpad that is switched off does not count (a laptop's own pad next to an external one)
            const QVariant enabled = device->property("enabled");
            if (enabled.isValid() && !enabled.toBool()) {
                continue;
            }
            const QVariant flat = device->property("pointerAccelerationProfileFlat");
            const QVariant speed = device->property("pointerAcceleration");
            const QVariant natural = device->property("naturalScroll");
            qCDebug(KLASS_TOUCHPAD) << "touchpad" << device->name() << "natural" << natural << "flat" << flat << "speed" << speed;
            // acceleration comes from the first usable pad; natural scrolling is on if any usable pad has it on
            if (first) {
                if (flat.isValid()) {
                    c.flat = flat.toBool();
                }
                if (speed.isValid()) {
                    c.speed = speed.toDouble();
                }
                first = false;
            }
            if (natural.isValid() && natural.toBool()) {
                c.natural = true;
            }
        }
        qCDebug(KLASS_TOUCHPAD) << "touchpad config: natural" << c.natural << "flat" << c.flat << "speed" << c.speed;
        return c;
    }
};

} // namespace KWin
