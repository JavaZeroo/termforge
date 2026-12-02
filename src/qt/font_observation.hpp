#pragma once
#include <QFont>
#include <QGlyphRun>
#include <QRawFont>
#include <QTextLayout>
#include <QTextLine>
#include <algorithm>
#include <vector>

namespace termforge::qt::test {
struct GlyphObservation {
    std::vector<QString> families;
    int glyphs = 0;
    int missing = 0;
    qreal advance = 0;
};
// Parallel measurement of the same font/text pair the widget paints per cell.
// It records the fallback faces actually chosen and any notdef glyph, but it is not
// a hook inside QPainter and therefore claims no per-pixel glyph attribution.
inline GlyphObservation observe_glyphs(const QString& text, const QFont& font) {
    GlyphObservation observation;
    if (text.isEmpty()) return observation;
    QTextLayout layout(text, font);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(4096.0);
    layout.endLayout();
    observation.advance = line.naturalTextWidth();
    for (const QGlyphRun& run : layout.glyphRuns()) {
        const QString family = run.rawFont().familyName();
        if (std::find(observation.families.begin(), observation.families.end(), family) == observation.families.end())
            observation.families.push_back(family);
        const auto indexes = run.glyphIndexes();
        observation.glyphs += static_cast<int>(indexes.size());
        for (const quint32 index : indexes)
            if (index == 0) ++observation.missing;
    }
    return observation;
}
}  // namespace termforge::qt::test
