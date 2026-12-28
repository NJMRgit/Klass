/*
    Cancels a pending modifier-only shortcut (Plasma's "Meta alone opens the launcher"). License: GPL-3.0-or-later.

    KGlobalAccelD fires such a shortcut when the modifier is released and nothing else happened in between. KWin tells it
    about key presses and pointer buttons, but not about touchpad gestures, and Klass's own pointer binds consume their
    wheel/button events before KWin's shortcut filter sees them, so a Klass mouse command done while Meta is held let the
    launcher pop up when Meta was released. GlobalShortcutsManager::cancelModiferOnlySequence() (what KWin itself calls for
    tablet buttons) is not exported, so the member it works on is reached through an explicit instantiation (which is
    exempt from access checks) and the same call is made here.

    This is an intentional, narrow ABI dependency. It is only used with KWin 6.6/6.7 (KLASS_KWIN_OLD, the
    KGlobalAccelInterface member) and KWin 6.8 (the KGlobalAccelD member), and KwinVersion.h's strict build/running
    version match refuses to load the effects into anything else. The dlsym/vtable checks below are fail-closed: if the
    symbol or the vtable's library cannot be confirmed to belong to KGlobalAccelD, nothing is called.
*/
#pragma once

#include "globalshortcuts.h"
#include "input.h"

#include <QByteArray>
#include <QMetaObject>
#include <QObject>

#if !defined(KLASS_KWIN_OLD) && !defined(KLASS_NO_MODIFIER_ONLY)
#include <dlfcn.h>
#endif

namespace KlassModifierOnly
{
#if KWIN_BUILD_GLOBALSHORTCUTS && !defined(KLASS_NO_MODIFIER_ONLY)
#ifdef KLASS_KWIN_OLD
// KWin 6.6 and 6.7: a slot of the platform plugin (KGlobalAccelInterface, a QObject)
using Member = KGlobalAccelInterface *KWin::GlobalShortcutsManager::*;
#else
using Member = std::unique_ptr<KGlobalAccelD> KWin::GlobalShortcutsManager::*;
#endif

template<typename Tag, typename Tag::type M>
struct Rob
{
    friend typename Tag::type steal(Tag)
    {
        return M;
    }
};
struct ManagerTag
{
    using type = Member;
    friend type steal(ManagerTag);
};
#ifdef KLASS_KWIN_OLD
template struct Rob<ManagerTag, &KWin::GlobalShortcutsManager::m_kglobalAccelInterface>;
#else
template struct Rob<ManagerTag, &KWin::GlobalShortcutsManager::m_kglobalAccel>;
#endif
#endif

// Meta (or any modifier) pressed and released alone no longer counts as "alone" after this
inline void cancel()
{
#if KWIN_BUILD_GLOBALSHORTCUTS && !defined(KLASS_NO_MODIFIER_ONLY)
    if (!KWin::input() || !KWin::input()->shortcuts()) {
        return;
    }
    KWin::GlobalShortcutsManager *manager = KWin::input()->shortcuts();
#ifdef KLASS_KWIN_OLD
    if (auto *interface = manager->*steal(ManagerTag{})) {
        QMetaObject::invokeMethod(reinterpret_cast<QObject *>(interface), "cancelModiferOnlySequence");
    }
#else
    // KGlobalAccelD::resetModifierOnlyState(), found in the copy of libKGlobalAccelD that KWin itself has loaded: the effect
    // neither links the library (no second copy, no header package needed) nor calls anything else of it. The object is only
    // used if its vtable lies in that library, so a KWin whose class layout differs does nothing instead of crashing.
    static void (*reset)(void *) = reinterpret_cast<void (*)(void *)>(dlsym(RTLD_DEFAULT, "_ZN13KGlobalAccelD22resetModifierOnlyStateEv"));
    if (!reset) {
        return;
    }
    const auto &accel = manager->*steal(ManagerTag{});
    if (!accel) {
        return;
    }
    Dl_info functionInfo;
    if (!dladdr(reinterpret_cast<void *>(reset), &functionInfo) || !functionInfo.dli_fname ||
        !QByteArray(functionInfo.dli_fname).contains("KGlobalAccelD")) {
        return; // the exported symbol is not from KWin's KGlobalAccelD copy: fail closed
    }
    void *const *vtable = *reinterpret_cast<void *const *const *>(accel.get());
    Dl_info info;
    if (vtable && dladdr(vtable[0], &info) && info.dli_fname && QByteArray(info.dli_fname).contains("KGlobalAccelD")) {
        reset(accel.get());
    }
#endif
#endif
}
}
