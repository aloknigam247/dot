#include "GridRuns.h"

#include "GridModel.h"
#include "HighlightTable.h"

namespace dot {

bool isPuaChar(QChar c) {
    const ushort u = c.unicode();
    if(u >= 0xE000 && u <= 0xF8FF) return true;
    // Supplementary PUA-A (U+F0000-U+FFFFD) lives in surrogate range
    // U+DB80-U+DBBF; PUA-B (U+100000-U+10FFFD) in U+DBC0-U+DBFF.
    return c.isHighSurrogate() && u >= 0xDB80;
}

// Collect the rounded-highlight spans and the ambient background each one sits
// on. Sampling is deliberately O(1) per span — probe the two adjacent cells
// only — because this runs on every frame in the redraw path.
static void collectPills(const GridModel &grid, const HighlightTable &hl, int gridId, int rows,
                         int cols, QVector<PillSpan> &out) {
    for(int row = 0; row < rows; ++row) {
        int column = 0;
        while(column < cols) {
            const Cell &cell = grid.cell(gridId, row, column);
            if(!hl.isRounded(cell.hlId)) {
                ++column;
                continue;
            }

            const int start = column;
            const int spanHl = cell.hlId;
            const QColor spanBg = hl.resolved(spanHl).bg;
            while(column < cols && hl.isRounded(grid.cell(gridId, row, column).hlId) &&
                  hl.resolved(grid.cell(gridId, row, column).hlId).bg == spanBg)
                ++column;

            QColor surroundingBg;
            if(start > 0) {
                const int leftHl = grid.cell(gridId, row, start - 1).hlId;
                if(!hl.isRounded(leftHl)) surroundingBg = hl.resolved(leftHl).bg;
            }
            if(!surroundingBg.isValid() && column < cols) {
                const int rightHl = grid.cell(gridId, row, column).hlId;
                if(!hl.isRounded(rightHl)) surroundingBg = hl.resolved(rightHl).bg;
            }

            out.push_back({ row, start, column, spanHl, surroundingBg });
        }
    }
}

// Split a row into PUA clusters. A cluster runs while consecutive cells share
// an hl_id and remain PUA, so each cluster needs a single colour and a single
// draw call. Double-width right halves are absorbed without breaking the run.
static void collectPuaClusters(const GridModel &grid, int gridId, int row, int cols,
                               QVector<PuaCluster> &out) {
    int start = 0;
    while(start < cols) {
        const Cell &cell = grid.cell(gridId, row, start);
        if(cell.doubleWidth || cell.text.isEmpty() || !isPuaChar(cell.text[0])) {
            ++start;
            continue;
        }

        const int clusterHl = cell.hlId;
        int end = start + 1;
        while(end < cols) {
            const Cell &next = grid.cell(gridId, row, end);
            if(next.doubleWidth) {
                ++end;
                continue;
            }
            if(next.hlId != clusterHl) break;
            if(next.text.isEmpty() || !isPuaChar(next.text[0])) break;
            ++end;
        }

        out.push_back({ row, start, end, clusterHl });
        start = end;
    }
}

GridRuns buildGridRuns(const GridModel &grid, const HighlightTable &hl, int gridId) {
    GridRuns out;

    const int rows = grid.gridRows(gridId);
    const int cols = grid.gridCols(gridId);
    const QColor defaultBg = hl.defaultBg();
    if(rows <= 0 || cols <= 0) return out;

    collectPills(grid, hl, gridId, rows, cols, out.pills);

    // Worst case is one run per cell; reserving the row width keeps the common
    // case (a handful of runs per row) allocation-free after the first row.
    out.runs.reserve(static_cast<qsizetype>(rows) * 4);

    for(int row = 0; row < rows; ++row) {
        // Set while building this row's runs, so the cluster scan is skipped
        // entirely on PUA-free rows — the common case in code buffers.
        bool rowHasPua = false;

        int runStart = 0;
        while(runStart < cols) {
            const int runHl = grid.cell(gridId, row, runStart).hlId;
            int runEnd = runStart + 1;
            while(runEnd < cols && grid.cell(gridId, row, runEnd).hlId == runHl) ++runEnd;

            const HlAttr attributes = hl.resolved(runHl);
            CellRun run;
            run.row = row;
            run.c0 = runStart;
            run.c1 = runEnd;
            run.hlId = runHl;

            run.bg = attributes.bg;
            run.fg = attributes.fg;
            run.sp = attributes.sp;
            run.bold = attributes.bold;
            run.italic = attributes.italic;
            run.strikethrough = attributes.strikethrough;
            run.underline = attributes.underline;
            run.undercurl = attributes.undercurl;
            run.fillBg = attributes.bg != defaultBg && !hl.isRounded(runHl);

            run.text.reserve(runEnd - runStart);
            for(int column = runStart; column < runEnd; ++column) {
                const Cell &cell = grid.cell(gridId, row, column);
                // Right-half markers of double-width glyphs contribute no glyph
                // of their own; the left cell's glyph already spans both columns.
                if(cell.doubleWidth) continue;
                if(cell.text.isEmpty()) {
                    run.text += QChar(' ');
                    continue;
                }
                // PUA cells are blanked out of the run text and drawn by the
                // cluster pass instead, which positions each one at its own x.
                // Leaving them in would make rendering depend on an unspecified
                // Qt shaper behaviour: whether it drops PUA codepoints or gives
                // them a zero advance. The former renders correctly by accident,
                // the latter double-draws the icon and shifts every later glyph
                // in the run. Substituting a space makes the outcome the same
                // either way, and the cluster pass covers every PUA cell.
                if(isPuaChar(cell.text[0])) {
                    run.text += QChar(' ');
                    rowHasPua = true;
                    continue;
                }
                run.text += cell.text;
            }

            out.runs.push_back(std::move(run));
            runStart = runEnd;
        }

        if(rowHasPua) collectPuaClusters(grid, gridId, row, cols, out.puaClusters);
    }

    return out;
}

} // namespace dot
