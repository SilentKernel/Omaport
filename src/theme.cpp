#include "theme.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontInfo>
#include <QGuiApplication>
#include <QStringList>
#include <QTextStream>

#include <cmath>

namespace {
// A coherent dark palette for machines with no omarchy theme. The keys are
// exactly the colors.toml keys we read, so a resolved palette and the fallback
// palette are the same shape and can be merged key by key.
const Theme::Palette &defaults() {
    static const Theme::Palette table = {
        {QStringLiteral("mode"), QStringLiteral("dark")},
        {QStringLiteral("accent"), QStringLiteral("#7aa2f7")},
        {QStringLiteral("selection"), QStringLiteral("#283457")},
        {QStringLiteral("muted"), QStringLiteral("#3b4261")},
        {QStringLiteral("background"), QStringLiteral("#1a1b26")},
        {QStringLiteral("dark_background"), QStringLiteral("#16161e")},
        {QStringLiteral("darker_background"), QStringLiteral("#101014")},
        {QStringLiteral("lighter_background"), QStringLiteral("#24283b")},
        {QStringLiteral("foreground"), QStringLiteral("#c0caf5")},
        {QStringLiteral("dark_foreground"), QStringLiteral("#565f89")},
        {QStringLiteral("bright_foreground"), QStringLiteral("#ffffff")},
        {QStringLiteral("red"), QStringLiteral("#f7768e")},
        {QStringLiteral("yellow"), QStringLiteral("#e0af68")},
        {QStringLiteral("orange"), QStringLiteral("#ff9e64")},
        {QStringLiteral("green"), QStringLiteral("#9ece6a")},
        {QStringLiteral("cyan"), QStringLiteral("#7dcfff")},
        {QStringLiteral("blue"), QStringLiteral("#7aa2f7")},
        {QStringLiteral("magenta"), QStringLiteral("#bb9af7")},
    };
    return table;
}

// Strip a trailing `# comment`. Only a '#' that is outside quotes *and*
// preceded by whitespace starts one — otherwise a bare hex value like
// `accent = #8bc9eb` would comment itself out.
QString withoutComment(const QString &value) {
    bool inSingle = false;
    bool inDouble = false;
    for (int i = 0; i < value.size(); ++i) {
        const QChar c = value.at(i);
        if (c == QLatin1Char('\'') && !inDouble)
            inSingle = !inSingle;
        else if (c == QLatin1Char('"') && !inSingle)
            inDouble = !inDouble;
        else if (c == QLatin1Char('#') && !inSingle && !inDouble
                 && i > 0 && value.at(i - 1).isSpace())
            return value.left(i);
    }
    return value;
}

// A color channel, linearised out of sRGB's transfer curve. WCAG 2.1 defines
// contrast on these, not on the raw bytes: #8bc9eb and #7aa2f7 are a hair apart
// as numbers and a long way apart to the eye.
double linearChannel(double channel) {
    return channel <= 0.03928 ? channel / 12.92
                              : std::pow((channel + 0.055) / 1.055, 2.4);
}

// WCAG 2.1 relative luminance: 0.0 for black, 1.0 for white.
double relativeLuminance(const QColor &color) {
    return 0.2126 * linearChannel(color.redF())
         + 0.7152 * linearChannel(color.greenF())
         + 0.0722 * linearChannel(color.blueF());
}

// The `[font] base-size` a shell.toml names, or 0 when it names none we can
// use. Only that one key in that one section is read: shell.toml is the
// omarchy shell's whole configuration, and everything else in it is none of
// omaport's business.
int baseSizeFromShellFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return 0;

    bool inFontSection = false;
    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;

        if (line.startsWith(QLatin1Char('['))) {
            inFontSection = line.startsWith(QStringLiteral("[font]"));
            continue;
        }
        if (!inFontSection)
            continue;

        const int equals = line.indexOf(QLatin1Char('='));
        if (equals < 0 || line.left(equals).trimmed() != QStringLiteral("base-size"))
            continue;

        bool ok = false;
        const int size = withoutComment(line.mid(equals + 1).trimmed()).trimmed().toInt(&ok);
        return ok ? size : 0;
    }
    return 0;
}

// Drop one matching pair of surrounding quotes, as omarchy writes them.
QString unquoted(const QString &value) {
    if (value.size() >= 2
            && ((value.front() == QLatin1Char('"') && value.back() == QLatin1Char('"'))
                || (value.front() == QLatin1Char('\'') && value.back() == QLatin1Char('\''))))
        return value.mid(1, value.size() - 2);
    return value;
}
}

Theme::Theme(QObject *parent) : QObject(parent), m_palette(fallbackPalette()) {
    // Follow omarchy theme switches live. The theme lives behind a symlink that
    // gets swapped, so the reload also re-arms the watch paths every time.
    const auto changed = [this] {
        watchTheme();
        reload();
    };
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, changed);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, changed);
    watchTheme();
    reload();
}

Theme::Palette Theme::fallbackPalette() {
    return defaults();
}

Theme::Palette Theme::paletteFromFile(const QString &path) {
    Palette palette = defaults();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return palette;

    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;

        const int equals = line.indexOf(QLatin1Char('='));
        if (equals < 0)
            continue;

        const QString key = line.left(equals).trimmed();
        if (!palette.contains(key))
            continue;

        const QString value = unquoted(withoutComment(line.mid(equals + 1).trimmed()).trimmed());
        if (value.isEmpty())
            continue;

        // mode is a word, everything else is a color. A value we cannot use
        // loses only its own key — the rest of the palette stands.
        if (key == QStringLiteral("mode")) {
            if (value == QStringLiteral("light") || value == QStringLiteral("dark"))
                palette.insert(key, value);
        } else if (QColor::fromString(value).isValid()) {
            palette.insert(key, value);
        }
    }
    return palette;
}

QString Theme::foregroundFor(const QString &color) {
    // Whichever of the two extremes the eye can actually read on this color.
    // Equal ratios cannot happen for a valid color, and an invalid one scores
    // 1.0 both ways and falls through to black.
    return contrastRatio(QStringLiteral("white"), color)
                    > contrastRatio(QStringLiteral("black"), color)
               ? QStringLiteral("white")
               : QStringLiteral("black");
}

double Theme::contrastRatio(const QString &a, const QString &b) {
    const QColor first = QColor::fromString(a);
    const QColor second = QColor::fromString(b);
    // A color we cannot parse must never look like a good choice, and 1.0 is
    // the worst score there is.
    if (!first.isValid() || !second.isValid())
        return 1.0;

    const double lighter = qMax(relativeLuminance(first), relativeLuminance(second));
    const double darker = qMin(relativeLuminance(first), relativeLuminance(second));
    return (lighter + 0.05) / (darker + 0.05);
}

QString Theme::textOn(const QString &background) const {
    return textOn(m_palette, background);
}

QString Theme::textOn(const Palette &palette, const QString &background) {
    // Surfaces only, darkest first then lightest: these are the colors the
    // theme already paints large areas in, so text drawn in one of them reads
    // as part of the theme rather than as a black or white patch on it.
    static const QStringList candidates = {
        QStringLiteral("darker_background"), QStringLiteral("dark_background"),
        QStringLiteral("background"), QStringLiteral("bright_foreground"),
        QStringLiteral("foreground"),
    };

    QString best;
    double bestRatio = MinimumContrast;
    for (const QString &key : candidates) {
        const QString color = palette.value(key);
        if (color.isEmpty())
            continue;
        const double ratio = contrastRatio(color, background);
        // Strictly greater, so the earliest candidate wins a tie — which is
        // what makes the answer stable across two identical surface colors.
        if (ratio > bestRatio) {
            bestRatio = ratio;
            best = color;
        }
    }
    // Nothing in the palette is legible on this background: black or white is
    // ugly, but it is readable, and readable wins.
    return best.isEmpty() ? foregroundFor(background) : best;
}

int Theme::baseFontSizeFromFiles(const QString &themeShellPath,
                                 const QString &userShellPath,
                                 int fallback) {
    // The machine override layers on top of the theme, so a text size survives
    // a theme switch — which is the whole reason `omarchy display text size`
    // writes to ~/.config rather than into the theme.
    int size = baseSizeFromShellFile(userShellPath);
    if (size <= 0)
        size = baseSizeFromShellFile(themeShellPath);
    if (size <= 0)
        size = fallback;
    return qBound(MinimumFontSize, size, MaximumFontSize);
}

int Theme::platformFontSize() {
    // No QGuiApplication yet (a unit test constructing a Theme on its own):
    // omarchy's own anchor is the honest answer.
    if (!qApp)
        return DesignBaseFontSize;
    // font() carries a point size, not a pixel size; QFontInfo is what resolves
    // it against the screen the platform theme measured it for.
    const int pixels = QFontInfo(QGuiApplication::font()).pixelSize();
    return pixels > 0 ? pixels : DesignBaseFontSize;
}

QString Theme::omarchyStateDir() {
    QString override = qEnvironmentVariable("OMAPORT_OMARCHY_STATE");
    if (!override.isEmpty())
        return override;
    return QDir::homePath() + QStringLiteral("/.local/state/omarchy/current");
}

QString Theme::omarchyConfigDir() {
    QString override = qEnvironmentVariable("OMAPORT_OMARCHY_CONFIG");
    if (!override.isEmpty())
        return override;
    return QDir::homePath() + QStringLiteral("/.config/omarchy");
}

QString Theme::colorsPath() {
    return omarchyStateDir() + QStringLiteral("/theme/colors.toml");
}

QString Theme::themeShellPath() {
    return omarchyStateDir() + QStringLiteral("/theme/shell.toml");
}

QString Theme::userShellPath() {
    return omarchyConfigDir() + QStringLiteral("/shell.toml");
}

void Theme::reload() {
    const int baseFontSize =
        baseFontSizeFromFiles(themeShellPath(), userShellPath(), platformFontSize());
    // A single write can fire both fileChanged and directoryChanged; comparing
    // values is what keeps that one write to one signal. The palette and the
    // text size come out of two different files, so they answer separately.
    if (baseFontSize != m_baseFontSize) {
        m_baseFontSize = baseFontSize;
        emit typographyChanged();
    }

    const Palette palette = paletteFromFile(colorsPath());
    if (palette == m_palette)
        return;
    m_palette = palette;
    emit themeChanged();
}

void Theme::watchTheme() {
    const QStringList watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);

    const QString stateDir = omarchyStateDir();
    const QString themeDir = stateDir + QStringLiteral("/theme");
    if (QDir(stateDir).exists())
        m_watcher.addPath(stateDir);
    if (QDir(themeDir).exists())
        m_watcher.addPath(themeDir);
    if (QFileInfo::exists(colorsPath()))
        m_watcher.addPath(colorsPath());
    if (QFileInfo::exists(themeShellPath()))
        m_watcher.addPath(themeShellPath());

    // The machine-level text size. `omarchy display text size` creates this
    // file the first time it is run, so the directory is watched too — there
    // may be nothing to watch yet.
    const QString configDir = omarchyConfigDir();
    if (QDir(configDir).exists())
        m_watcher.addPath(configDir);
    if (QFileInfo::exists(userShellPath()))
        m_watcher.addPath(userShellPath());
}
