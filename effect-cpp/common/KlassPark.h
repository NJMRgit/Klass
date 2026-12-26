// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "effect/effecthandler.h"

#include <QPointF>

#include <algorithm>
#include <cmath>

// The script parks the columns that are out of view below all screens when there is more than one. A parked window that
// kept its x would sit below a neighbouring output, where KWin and Plasma's task manager take it for a window of that
// output, so the script also moves it sideways by whole steps (the narrowest output's width) until its centre is below
// its own output. The effects still have to paint it from its place in the strip. A message with the step count could
// arrive after the geometry, so the count is in the geometry: every count has its own row below the screens, a row being
// as high as all the screens together (Desktop.getParkShift in the script).
namespace KlassPark
{

// How far a parked window with this frame is from its place in the strip, apart from the park offset of its own output:
// x is the sideways move, y the rows below the first one. Zero for a window that is not parked.
template<typename Frame>
inline QPointF parkShift(const Frame &frame)
{
    const auto outputs = KWin::effects->screens();
    if (outputs.size() < 2) {
        return QPointF();
    }
    const auto screens = KWin::effects->virtualScreenGeometry();
    // y + height: KWin 6.8's Rect::bottom() is that already, 6.7's QRect::bottom() is one less
    const double bottom = screens.y() + screens.height();
    const double rowHeight = screens.height();
    if (frame.top() < bottom || rowHeight <= 0) {
        return QPointF();
    }
    double unit = outputs.first()->geometry().width();
    for (const auto *output : outputs) {
        unit = std::min<double>(unit, output->geometry().width());
    }
    const long row = std::lround(std::floor((frame.top() - bottom + 0.5) / rowHeight));
    const long steps = row % 2 == 0 ? row / 2 : -(row + 1) / 2;
    return QPointF(-steps * unit, row * rowHeight);
}

}
