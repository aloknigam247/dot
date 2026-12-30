#include "CellMetrics.h"

#include <algorithm>
#include <cmath>

namespace dot {

CellMetrics computeCellMetrics(const QFontMetricsF &fm, int linespace, qreal dpr) {
    // Snap cell dimensions to a unit that is integer in BOTH logical and
    // device pixel space. For an integer DPR (1.0, 2.0) any integer logical
    // value already lands on an integer device pixel, so the unit is 1. For
    // a fractional DPR p/q in reduced form (e.g. 1.25 = 5/4, 1.5 = 3/2),
    // cell sizes must be multiples of q logical pixels for `cols*cellWidth`
    // to be an integer in both pixel spaces — otherwise the window pixel
    // size (always integer device pixels) cannot equal `cols * cellWidth`
    // and visible padding/gap appears at the grid edge (a previous version
    // of this function snapped to whole device pixels, which made cellWidth
    // fractional in logical pixels and broke window sizing).
    const qreal safeDpr = (dpr > 0.0) ? dpr : 1.0;
    const qreal extraHeight = static_cast<qreal>(std::max(0, linespace));

    int unit = 1;
    for(int denominator = 1; denominator <= 16; ++denominator) {
        if(std::abs((safeDpr * denominator) - std::round(safeDpr * denominator)) < 1e-3) {
            unit = denominator;
            break;
        }
    }

    const auto snapToUnit = [unit](qreal dimension) -> qreal {
        const auto step = static_cast<qreal>(unit);
        return std::max(step, std::round(dimension / step) * step);
    };
    const qreal width = snapToUnit(fm.horizontalAdvance(QLatin1Char('M')));
    const qreal height = snapToUnit(fm.height() + extraHeight);

    qreal baseline = std::round(fm.ascent() + (extraHeight / 2.0));
    baseline = std::max(baseline, 0.0);
    baseline = std::min(baseline, height);
    return CellMetrics{ width, height, baseline };
}

} // namespace dot
