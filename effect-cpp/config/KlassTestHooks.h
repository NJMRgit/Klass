/*
    Gate for the test-only D-Bus hooks of the Klass effects (debugSwipe, debugKey, debugFrames, warp helpers, ...).

    These slots exist for tools/test-mode.sh, which drives a nested KWin without a touchpad or real input devices. They
    inject synthetic input, warp the pointer or record every frame, so a normal desktop session must not expose them to
    arbitrary session-bus peers. They are enabled only when the effects are built with KLASS_TEST_HOOKS or when KWin was
    started with KLASS_TEST_HOOKS=1 in its environment. Production D-Bus slots (poll, command, setConfig, warpPointer from
    the script's warp-mouse-to-focus, ...) are not gated.
    License: GPL-3.0-or-later.
*/
#pragma once

#include <QByteArray>
#include <QtGlobal>

namespace KlassTestHooks
{

inline bool enabled()
{
#ifdef KLASS_TEST_HOOKS
    return true;
#else
    static const bool on = [] {
        const QByteArray value = qgetenv("KLASS_TEST_HOOKS");
        return !value.isEmpty() && value != "0";
    }();
    return on;
#endif
}

} // namespace KlassTestHooks
