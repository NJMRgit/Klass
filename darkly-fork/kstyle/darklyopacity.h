// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef darklyopacity_h
#define darklyopacity_h

#include "darklystyleconfigdata.h"

#include <QWidget>

namespace Darkly
{
//* opacity (0-100) to paint a translucent area of widget's window with:
//* fully opaque while the window is inactive, if OpaqueInactiveWindows is set
inline int effectiveOpacity(int opacity, const QWidget *widget)
{
    const int value = StyleConfigData::opaqueInactiveWindows() && widget && !widget->isActiveWindow() ? 100 : opacity;
    return qBound(0, value, 100);
}

//* convert a 0-100 opacity value to a clamped 0.0-1.0 alpha factor
inline qreal opacityRatio(int opacity)
{
    return qBound(qreal(0.0), static_cast<qreal>(opacity) / 100.0, qreal(1.0));
}
}

#endif
