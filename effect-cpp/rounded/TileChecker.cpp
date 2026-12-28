
#include "TileChecker.h"
#include <algorithm>
#include <cmath>
#include <effect/effecthandler.h>
#include <ranges>
#include <utility>
#include "Window.h"
#include "WindowManager.h"

/**
 * @brief Maximum recursion depth for tile checking.
 */
constexpr static uint8_t MAX_TILE_DEPTH = 5;

/**
 * @brief Maximum gap size allowed between tiles
 */
constexpr static uint8_t MAX_GAP_SIZE = 40;

/**
 * @brief Tolerance for comparing tile edge positions, in logical pixels.
 */
constexpr static double TILE_TOLERANCE = 1.0;

template<bool vertical>
bool ShapeCorners::TileChecker::checkTiled_Recursive(double window_start, const uint8_t depth)
{
    if (qAbs(window_start - screen_end) <= TILE_TOLERANCE) {
        // Found the last chain of tiles.
        // A single window spanning the screen is not a tile, so require at least 2.
        return depth >= 2;
    }
    if (window_start > screen_end) {
        // Window extends beyond the screen edge, not a valid tile chain.
        return false;
    }
    if (depth > MAX_TILE_DEPTH) {
        // Prevent excessive recursion for too many tiles.
        return false;
    }

    // Memoize states by (depth, start position, gap). Coordinates are quantized to a thousandth of a pixel; exact
    // repeats are common when several windows share an edge or many chains reconverge on the same remainder.
    const auto memoKey = std::make_tuple(static_cast<int>(depth),
                                         static_cast<long long>(std::llround(window_start * 1000.0)),
                                         static_cast<long long>(std::llround(gap * 1000.0)));
    if (const auto memo = m_memo.find(memoKey); memo != m_memo.end()) {
        return memo->second;
    }

    bool found_last_chain = false;
    // Candidates are sorted by their axis position, so each recursion only looks at the few windows that can start
    // at this coordinate (or within the allowed initial gap at depth 0) instead of scanning every managed window.
    const double rangeStart = window_start - TILE_TOLERANCE;
    const double rangeEnd = depth == 0 ? window_start + MAX_GAP_SIZE + TILE_TOLERANCE
                                       : window_start + TILE_TOLERANCE;
    const auto first = std::lower_bound(m_candidates.begin(), m_candidates.end(), rangeStart,
                                        [](const Candidate &candidate, double value) {
                                            return candidate.position < value;
                                        });
    for (auto it = first; it != m_candidates.end() && it->position <= rangeEnd; ++it) {
        Candidate &candidate = *it;
        Window *window = candidate.window;
        if (!window || !window->hasEffect(false)) {
            continue;
        }

        double start = window_start;
        if (depth == 0) {
            // Ignore windows with a gap larger than allowed.
            if (candidate.position - window_start > MAX_GAP_SIZE ||
                candidate.position - window_start < -TILE_TOLERANCE) {
                continue;
            }
            gap = candidate.position - window_start;
            start += gap;
        }

        // If the window starts at the expected position and has a positive size
        if (qAbs(candidate.position - start) <= TILE_TOLERANCE && candidate.size > 0) {
            // Recursively check the next tile in the chain
            if (checkTiled_Recursive<vertical>(start + candidate.size + gap, depth + 1)) {
                window->isTiled = true; // Mark every tile as you go back to the first.
                found_last_chain = true;
            }
        }
    }
    m_memo.emplace(memoKey, found_last_chain);
    return found_last_chain;
}
void ShapeCorners::TileChecker::clearTiles()
{
    const WindowManager *manager = WindowManager::instance();
    if (!manager) {
        return;
    }
    // Iterate over all managed windows and reset their isTiled flag
    for (const auto &window: manager->getWindows() | std::views::values) {
        window->isTiled = false;
    }
}

void ShapeCorners::TileChecker::checkTiles(const QRectF &screen_rect)
{
    const auto populateCandidates = [this](bool vertical) {
        m_candidates.clear();
        m_memo.clear();
        const WindowManager *manager = WindowManager::instance();
        if (!manager) {
            return;
        }
        for (const auto &[kwindow, window] : manager->getWindows()) {
            if (!kwindow || !window) {
                continue;
            }
            m_candidates.push_back(Candidate{
                kwindow,
                window.get(),
                vertical ? kwindow->y() : kwindow->x(),
                vertical ? kwindow->height() : kwindow->width(),
            });
        }
        std::sort(m_candidates.begin(), m_candidates.end(),
                  [](const Candidate &a, const Candidate &b) { return a.position < b.position; });
    };

    // Check horizontally
    populateCandidates(false);
    screen_end = screen_rect.x() + screen_rect.width();
    checkTiled_Recursive<false>(screen_rect.x(), 0);

    // Check vertically
    populateCandidates(true);
    screen_end = screen_rect.y() + screen_rect.height();
    checkTiled_Recursive<true>(screen_rect.y(), 0);
}
