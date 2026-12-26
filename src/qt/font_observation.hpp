#pragma once
#include "cell_text_paint.hpp"
#include <QGlyphRun>
#include <QRawFont>
#include <QTextLayout>
#include <QTextLine>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace termforge::qt::test {
struct GlyphObservation {
    std::string source;
    QString shaped_text;
    std::vector<QString> families;
    std::vector<quint32> indexes;
    int glyphs = 0;
    int missing = 0;
    qreal advance = 0;
};

using PaintObservations = std::map<std::pair<size_t, size_t>, GlyphObservation>;

// Consume the cached layout immediately after QTextLine::draw. Only the
// synthetic frame being checked is observed. No borrowed font handles escape.
inline CellTextPainter::Observer record_painted_cells(PaintObservations& frame) {
    return [&frame](size_t row, size_t column, std::string_view source, const QTextLayout& layout) {
        GlyphObservation observation;
        observation.source = source;
        observation.shaped_text = layout.text();
        observation.advance = layout.lineAt(0).naturalTextWidth();
        for (const QGlyphRun& run : layout.glyphRuns()) {
            const QString family = run.rawFont().familyName();
            if (std::find(observation.families.begin(), observation.families.end(), family) == observation.families.end())
                observation.families.push_back(family);
            for (const quint32 index : run.glyphIndexes()) {
                observation.indexes.push_back(index);
                if (!index) ++observation.missing;
            }
        }
        observation.glyphs = static_cast<int>(observation.indexes.size());
        frame.insert_or_assign(std::make_pair(row, column), std::move(observation));
    };
}
}  // namespace termforge::qt::test
