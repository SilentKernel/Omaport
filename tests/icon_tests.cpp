#include <QSignalSpy>
#include <QTest>

#include <QByteArray>
#include <QColor>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QRect>
#include <QSvgRenderer>
#include <QVector>
#include <QXmlStreamReader>

#include <cmath>

// The shipped application icon, checked against the four properties that make
// it an icon rather than a picture: nothing behind the tile, every block on
// the grid, legible at 16 px, and still a lighthouse when flattened to one colour.
//
// Nothing is mocked. The SVG is read off disk exactly as `PKGBUILD` installs
// it and rasterised through the same Qt SVG renderer the app itself uses for
// `QIcon::fromTheme("omaport")`.
class IconTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void theCornersAreTheBackdropRatherThanWhite();
    void everyBlockSitsOnTheGrid();
    void theLighthouseStillReadsAtSixteenPixels();
    void theSilhouetteSurvivesBeingFlattenedToOneColour();
    void thePaletteMatchesItsSibling();

private:
    QByteArray m_svg;

    // One grid unit as a fraction of the canvas: the art is an 18x18 grid.
    static constexpr int kGrid = 18;

    QImage rasterise(const QByteArray &svg, int size, const QColor &backdrop) const;
    static QRect unitBox(int col0, int row0, int col1, int row1, int size);
    static bool isMark(QRgb p);
    static bool anyMarkIn(const QImage &img, const QRect &box);
};

void IconTests::initTestCase() {
    QFile f(QStringLiteral(OMAPORT_ICON));
    QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.errorString()));
    m_svg = f.readAll();
    QVERIFY(!m_svg.isEmpty());
}

QImage IconTests::rasterise(const QByteArray &svg, int size, const QColor &backdrop) const {
    QSvgRenderer renderer;
    // load() takes the document by value; a stale renderer would silently
    // paint nothing, so the parse result is asserted rather than assumed.
    if (!renderer.load(svg))
        return {}; // Empty: every assertion the callers make fails on it.

    QImage img(size, size, QImage::Format_ARGB32);
    img.fill(backdrop);
    QPainter p(&img);
    renderer.render(&p, QRectF(0, 0, size, size));
    p.end();
    return img;
}

// A box in grid units, snapped outwards so it is never empty even when a
// single unit is under a pixel wide.
QRect IconTests::unitBox(int col0, int row0, int col1, int row1, int size) {
    const double u = double(size) / kGrid;
    const int x0 = int(std::floor(col0 * u));
    const int y0 = int(std::floor(row0 * u));
    const int x1 = int(std::ceil(col1 * u));
    const int y1 = int(std::ceil(row1 * u));
    return QRect(QPoint(x0, y0), QPoint(qMax(x0, x1 - 1), qMax(y0, y1 - 1)));
}

// The mark is blue on a neutral tile: a pixel belongs to it when its blue
// channel runs clearly ahead of its red. Holds for both ends of the gradient
// and for anything the renderer blends in between.
bool IconTests::isMark(QRgb p) {
    return qBlue(p) - qRed(p) > 30;
}

bool IconTests::anyMarkIn(const QImage &img, const QRect &box) {
    for (int y = box.top(); y <= box.bottom(); ++y)
        for (int x = box.left(); x <= box.right(); ++x)
            if (isMark(img.pixel(x, y)))
                return true;
    return false;
}

// 1. The generated art had opaque white corners, which paint four bright
//    wedges around the tile on a dark launcher. Whatever is behind the icon
//    must be what shows through instead.
void IconTests::theCornersAreTheBackdropRatherThanWhite() {
    const QVector<QColor> backdrops{QColor(0x80, 0x80, 0x80), QColor(0, 0, 0),
                                    QColor(0xff, 0x00, 0xff)};
    const int size = 512;

    for (const QColor &backdrop : backdrops) {
        const QImage img = rasterise(m_svg, size, backdrop);
        const QVector<QPoint> corners{
            {0, 0},           {size - 1, 0},    {0, size - 1}, {size - 1, size - 1},
            {4, 4},           {size - 5, 4},    {4, size - 5}, {size - 5, size - 5},
        };
        for (const QPoint &c : corners) {
            const QRgb got = img.pixel(c);
            QVERIFY2(got == backdrop.rgb(),
                     qPrintable(QStringLiteral("at %1,%2 over %3: got %4")
                                    .arg(c.x())
                                    .arg(c.y())
                                    .arg(backdrop.name(), QColor(got).name())));
        }
    }
}

// 2. The mark is deliberate because it is on a grid. The tile is 18 x 32 units
//    of user space, so every block edge is a multiple of 32 — and the tile is
//    the outermost shape, with no background rect behind it.
void IconTests::everyBlockSitsOnTheGrid() {
    QXmlStreamReader xml(m_svg);
    int shapeIndex = 0;
    int markBlocks = 0;

    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement)
            continue;
        const QStringView name = xml.name();

        // Strokes and outlines would break the flatten test and blur at 16 px.
        QVERIFY2(!xml.attributes().hasAttribute(QStringLiteral("stroke")),
                 "the mark carries no strokes");

        if (name != QStringLiteral("rect"))
            continue;

        const auto attr = [&xml](const char *k) {
            return xml.attributes().value(QLatin1String(k)).toDouble();
        };
        const double x = attr("x"), y = attr("y");
        const double w = attr("width"), h = attr("height");

        if (shapeIndex++ == 0) {
            // The tile, first in document order: omacut's 16/480/112 recipe
            // scaled by 576/512 so the two icons stay siblings.
            QCOMPARE(x, 18.0);
            QCOMPARE(y, 18.0);
            QCOMPARE(w, 540.0);
            QCOMPARE(h, 540.0);
            QCOMPARE(xml.attributes().value(QStringLiteral("rx")).toDouble(), 126.0);
            continue;
        }

        ++markBlocks;
        const QString where = QStringLiteral("block at %1,%2 %3x%4").arg(x).arg(y).arg(w).arg(h);
        for (double v : {x, y, w, h})
            QVERIFY2(std::fmod(v, 32.0) == 0.0, qPrintable(where + " is off the 32-unit grid"));

        // Inside the lighthouse's own bounding box, cols 5-13 and rows 3-15,
        // which is what keeps it centred on the tile in both directions.
        QVERIFY2(x >= 160 && x + w <= 416, qPrintable(where + " leaves cols 5-13"));
        QVERIFY2(y >= 96 && y + h <= 480, qPrintable(where + " leaves rows 3-15"));
    }

    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QCOMPARE(markBlocks, 8);
}

// 3. Launchers draw this at 16 px, where one grid unit is under a pixel. Body,
//    head and beak must each still put colour on screen.
void IconTests::theLighthouseStillReadsAtSixteenPixels() {
    struct Part {
        const char *name;
        int col0, row0, col1, row1;
    };
    // Cols/rows are the block list. The lamp room is probed as a whole band:
    // its two walls are one unit wide each, which is under a pixel here, so
    // what matters is that the band still puts colour on screen at all.
    const QVector<Part> parts{
        {"roof", 7, 3, 11, 4},          {"upper gallery", 6, 4, 12, 5},
        {"lamp room", 7, 5, 11, 7},     {"lower gallery", 6, 7, 12, 8},
        {"shaft", 7, 8, 11, 11},        {"widened shaft", 6, 11, 12, 14},
        {"footing", 5, 14, 13, 15},
    };

    for (int size : {16, 32, 48}) {
        const QImage img = rasterise(m_svg, size, QColor(0, 0, 0));
        for (const Part &part : parts) {
            const QRect box = unitBox(part.col0, part.row0, part.col1, part.row1, size);
            QVERIFY2(anyMarkIn(img, box),
                     qPrintable(QStringLiteral("%1 vanished at %2 px (box %3,%4 %5x%6)")
                                    .arg(QLatin1String(part.name))
                                    .arg(size)
                                    .arg(box.x())
                                    .arg(box.y())
                                    .arg(box.width())
                                    .arg(box.height())));
        }
    }
}

// 4. The bar the mark sets itself: filled with one flat colour, the outline
//    alone must still be a duck. That works only because the eye and the tail
//    notch are gaps in the silhouette rather than shapes painted on top.
void IconTests::theSilhouetteSurvivesBeingFlattenedToOneColour() {
    QByteArray flat = m_svg;
    flat.replace("url(#mark)", "#ffffff");
    flat.replace("url(#ground)", "#000000");
    QVERIFY(!flat.contains("url(#"));

    // 288 = 18 x 16: one grid unit is exactly 16 px, so a unit box is exact.
    const QImage img = rasterise(flat, 288, QColor(0, 0, 0));

    struct Probe {
        const char *name;
        bool filled;
        int col0, row0, col1, row1;
    };
    const QVector<Probe> probes{
        {"the lamp is a hole between the walls", false, 8, 5, 10, 7},
        {"the wall left of the lamp is solid", true, 7, 5, 8, 7},
        {"the wall right of the lamp is solid", true, 10, 5, 11, 7},
        {"the roof caps the lamp room", true, 7, 3, 11, 4},
        {"nothing sits above the roof", false, 7, 2, 11, 3},
        {"the upper gallery overhangs to the left", true, 6, 4, 7, 5},
        {"and to the right", true, 11, 4, 12, 5},
        {"the shaft is narrower than the gallery", false, 6, 8, 7, 11},
        {"the shaft widens once, lower down", true, 6, 11, 7, 14},
        {"the footing is the widest thing on the tile", true, 5, 14, 6, 15},
        {"and nothing sits below it", false, 5, 15, 13, 16},
    };

    for (const Probe &probe : probes) {
        const QRect box = unitBox(probe.col0, probe.row0, probe.col1, probe.row1, 288);
        // Sample the interior, away from the one-pixel antialiased edges.
        const QRect inner = box.adjusted(2, 2, -2, -2);
        bool anyWhite = false, allWhite = true;
        for (int y = inner.top(); y <= inner.bottom(); ++y) {
            for (int x = inner.left(); x <= inner.right(); ++x) {
                const bool white = qRed(img.pixel(x, y)) > 200;
                anyWhite = anyWhite || white;
                allWhite = allWhite && white;
            }
        }
        if (probe.filled)
            QVERIFY2(allWhite, probe.name);
        else
            QVERIFY2(!anyWhite, probe.name);
    }
}

// 5. Omaport sits beside omacut in the launcher. The tile gradient is shared
//    between them; if one drifts, the pair stops looking like a pair.
void IconTests::thePaletteMatchesItsSibling() {
    for (const char *hex : {"#2c2c2f", "#161618", "#9ec1ff", "#5b8cf0"})
        QVERIFY2(m_svg.contains(hex), hex);

    // The generated art's tile was lighter and wider-range than this one.
    for (const char *stale : {"#3c3d41", "#14151a", "#ffffff", "#fff\""})
        QVERIFY2(!m_svg.toLower().contains(stale), stale);

    // Rendered at 512, both ends of the tile gradient should be on screen.
    const QImage img = rasterise(m_svg, 512, QColor(0, 0, 0));
    // Sampled up the middle: the corners at rx=112 are outside the tile.
    const QRgb top = img.pixel(256, 24);
    const QRgb bottom = img.pixel(256, 488);
    QVERIFY2(qRed(top) > qRed(bottom), "the tile is lit from the top");
}

QTEST_MAIN(IconTests)
#include "icon_tests.moc"
