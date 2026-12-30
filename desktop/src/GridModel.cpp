#include "GridModel.h"

#include <algorithm>

namespace dot {

GridModel::GridModel(QObject *parent) : QObject(parent) {
    // The global grid (id=1) always exists.
    m_grids.insert(1, GridSurface{});
}

GridSurface *GridModel::surface(int gridId) {
    const auto it = m_grids.find(gridId);
    return it == m_grids.end() ? nullptr : &it.value();
}

const GridSurface *GridModel::surface(int gridId) const {
    const auto it = m_grids.constFind(gridId);
    return it == m_grids.constEnd() ? nullptr : &it.value();
}

GridSurface &GridModel::ensure(int gridId) {
    auto it = m_grids.find(gridId);
    if(it == m_grids.end()) { it = m_grids.insert(gridId, GridSurface{}); }
    return it.value();
}

void GridModel::resize(int gridId, int cols, int rows) {
    const bool newGrid = !m_grids.contains(gridId);
    GridSurface &grid = ensure(gridId);
    if(!newGrid && grid.cols == cols && grid.rows == rows) return;

    grid.cols = cols;
    grid.rows = rows;
    grid.cellRows.resize(rows);
    for(auto &row: grid.cellRows) { row.assign(cols, Cell{ QStringLiteral(" "), 0, false }); }
    grid.dirty = true;
    emit sizeChanged();
}

void GridModel::clear(int gridId) {
    GridSurface *grid = surface(gridId);
    if(!grid) return;

    for(auto &row: grid->cellRows) {
        for(auto &cell: row) cell = Cell{ QStringLiteral(" "), 0, false };
    }
    grid->dirty = true;
}

void GridModel::applyLine(int gridId, int row, int colStart, const msgpack::object &cellsArr) {
    if(cellsArr.type != msgpack::type::ARRAY) return;
    GridSurface *grid = surface(gridId);
    if(!grid) return;
    if(row < 0 || row >= grid->rows) return;

    grid->dirty = true;
    int col = colStart;
    int lastHighlightId = 0;
    // Tracks whether the most recently emitted cell carried a non-empty glyph
    // that occupies two display columns. The Neovim grid_line protocol emits an
    // entry with empty text immediately after such a glyph to mark the trailing
    // half; we translate that marker into doubleWidth=true here. Empty-text
    // entries that do not follow a non-empty cell are treated as legitimate
    // blanks (a single space, doubleWidth=false).
    bool previousHasGlyph = false;

    const auto &entries = cellsArr.via.array;
    for(uint32_t i = 0; i < entries.size; ++i) {
        const auto &entry = entries.ptr[i];
        if(entry.type != msgpack::type::ARRAY || entry.via.array.size < 1) continue;
        const auto &fields = entry.via.array;

        QString text;
        if(fields.ptr[0].type == msgpack::type::STR) {
            text = QString::fromUtf8(fields.ptr[0].via.str.ptr, fields.ptr[0].via.str.size);
        }

        int repeat = 1;
        int highlightId = lastHighlightId;
        if(fields.size >= 2 && fields.ptr[1].type == msgpack::type::POSITIVE_INTEGER) {
            highlightId = static_cast<int>(fields.ptr[1].via.u64);
            lastHighlightId = highlightId;
        }
        if(fields.size >= 3 && fields.ptr[2].type == msgpack::type::POSITIVE_INTEGER) {
            repeat = static_cast<int>(fields.ptr[2].via.u64);
        }

        const bool entryEmpty = text.isEmpty();
        QVector<Cell> &rowCells = grid->cellRows[row];
        for(int r = 0; r < repeat; ++r) {
            if(col >= grid->cols) break;
            if(entryEmpty) {
                if(previousHasGlyph) {
                    // Right half of a double-width glyph emitted by the previous cell.
                    rowCells[col] = Cell{ QStringLiteral(""), highlightId, true };
                    previousHasGlyph = false;
                } else {
                    // Standalone empty cell -> render as a real blank.
                    rowCells[col] = Cell{ QStringLiteral(" "), highlightId, false };
                }
            } else {
                rowCells[col] = Cell{ text, highlightId, false };
                previousHasGlyph = true;
            }
            ++col;
        }
    }
}

void GridModel::scroll(int gridId, int top, int bot, int left, int right, int rows) {
    if(rows == 0 || left >= right || top >= bot) return;
    GridSurface *grid = surface(gridId);
    if(!grid) return;
    grid->dirty = true;

    // Fast path: a full-width scroll (left/right cover the whole grid) is what
    // j/k/Ctrl-D/Ctrl-U emit at 200x60. Rotating the QVector<Cell> row handles
    // is O(rows) implicit-share-pointer swaps regardless of cols, where the
    // per-cell loop was O(rows*cols) ref-count touches. Newly revealed rows
    // stay populated with their old contents; the grid_line events that
    // follow grid_scroll overwrite them with the correct cells.
    if(left == 0 && right == grid->cols) {
        if(rows > 0) {
            std::rotate(grid->cellRows.begin() + top, grid->cellRows.begin() + top + rows,
                        grid->cellRows.begin() + bot);
        } else {
            const int rowsDown = -rows;
            std::rotate(grid->cellRows.begin() + top, grid->cellRows.begin() + bot - rowsDown,
                        grid->cellRows.begin() + bot);
        }
        return;
    }

    // Partial-width scroll (split window with sibling columns to the side):
    // we still need a per-cell copy within the [left, right) column band. Use
    // std::copy across full rows where possible — gives the compiler a chance
    // to vectorise the QString refcount touches.
    if(rows > 0) {
        for(int row = top; row < bot - rows; ++row) {
            const QVector<Cell> &source = grid->cellRows[row + rows];
            QVector<Cell> &destination = grid->cellRows[row];
            std::copy(source.begin() + left, source.begin() + right, destination.begin() + left);
        }
    } else {
        const int rowsDown = -rows;
        for(int row = bot - 1; row >= top + rowsDown; --row) {
            const QVector<Cell> &source = grid->cellRows[row - rowsDown];
            QVector<Cell> &destination = grid->cellRows[row];
            std::copy(source.begin() + left, source.begin() + right, destination.begin() + left);
        }
    }
}

void GridModel::setCursor(int gridId, int row, int col) {
    GridSurface *grid = surface(gridId);
    if(!grid) return;

    const bool sameCursor = (grid->cursorRow == row && grid->cursorCol == col);
    const bool sameActive = (m_active == gridId);
    if(sameCursor && sameActive) return;

    grid->cursorRow = row;
    grid->cursorCol = col;
    m_active = gridId;
    emit cursorChanged();
}

void GridModel::reset() {
    for(auto it = m_grids.begin(); it != m_grids.end();) {
        if(it.key() != 1) it = m_grids.erase(it);
        else ++it;
    }
    m_grids[1] = GridSurface{};
    m_active = 1;
    emit sizeChanged();
    emit cursorChanged();
}

int GridModel::gridCols(int gridId) const {
    const auto *grid = surface(gridId);
    return grid ? grid->cols : 0;
}

int GridModel::gridRows(int gridId) const {
    const auto *grid = surface(gridId);
    return grid ? grid->rows : 0;
}

const Cell &GridModel::cell(int gridId, int row, int col) const {
    static const Cell empty{ QStringLiteral(" "), 0, false };
    const GridSurface *grid = surface(gridId);
    if(!grid) return empty;
    if(row < 0 || row >= grid->rows || col < 0 || col >= grid->cols) return empty;
    return grid->cellRows[row][col];
}

QString GridModel::dumpAscii(int gridId) const {
    const GridSurface *grid = surface(gridId);
    if(!grid) return {};

    QString out;
    out.reserve(static_cast<qsizetype>(grid->rows) * (grid->cols + 1));
    for(int r = 0; r < grid->rows; ++r) {
        const QVector<Cell> &rowCells = grid->cellRows[r];
        for(int c = 0; c < grid->cols; ++c) {
            const Cell &cellRef = rowCells[c];
            out += cellRef.text.isEmpty() ? QChar(' ') : cellRef.text.at(0);
        }
        out += QChar('\n');
    }
    return out;
}

} // namespace dot
