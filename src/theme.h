#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QString>

// The live Omarchy palette. Reads colors.toml from the current theme, follows
// theme switches, and hands QML a named color for every role the UI paints.
//
// Every property has a hardcoded fallback, so omaport looks right on a machine
// with no omarchy themes installed at all.
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString mode READ mode NOTIFY themeChanged)
    Q_PROPERTY(bool isDark READ isDark NOTIFY themeChanged)
    Q_PROPERTY(QString accent READ accent NOTIFY themeChanged)
    Q_PROPERTY(QString accentForeground READ accentForeground NOTIFY themeChanged)
    Q_PROPERTY(QString selection READ selection NOTIFY themeChanged)
    Q_PROPERTY(QString muted READ muted NOTIFY themeChanged)
    Q_PROPERTY(QString background READ background NOTIFY themeChanged)
    Q_PROPERTY(QString darkBackground READ darkBackground NOTIFY themeChanged)
    Q_PROPERTY(QString darkerBackground READ darkerBackground NOTIFY themeChanged)
    Q_PROPERTY(QString lighterBackground READ lighterBackground NOTIFY themeChanged)
    Q_PROPERTY(QString foreground READ foreground NOTIFY themeChanged)
    Q_PROPERTY(QString darkForeground READ darkForeground NOTIFY themeChanged)
    Q_PROPERTY(QString brightForeground READ brightForeground NOTIFY themeChanged)
    Q_PROPERTY(QString red READ red NOTIFY themeChanged)
    Q_PROPERTY(QString yellow READ yellow NOTIFY themeChanged)
    Q_PROPERTY(QString orange READ orange NOTIFY themeChanged)
    Q_PROPERTY(QString green READ green NOTIFY themeChanged)
    Q_PROPERTY(QString cyan READ cyan NOTIFY themeChanged)
    Q_PROPERTY(QString blue READ blue NOTIFY themeChanged)
    Q_PROPERTY(QString magenta READ magenta NOTIFY themeChanged)

    // Typography, from omarchy's own text-size knob. Every one of these is a
    // property rather than a Q_INVOKABLE helper on purpose: QML binding
    // dependency capture works on property reads, and a size computed through
    // an invokable would freeze at whatever it was when the window opened.
    Q_PROPERTY(int baseFontSize READ baseFontSize NOTIFY typographyChanged)
    Q_PROPERTY(qreal textScale READ textScale NOTIFY typographyChanged)
    Q_PROPERTY(int fontCaption READ fontCaption NOTIFY typographyChanged)
    Q_PROPERTY(int fontBodySmall READ fontBodySmall NOTIFY typographyChanged)
    Q_PROPERTY(int fontBody READ fontBody NOTIFY typographyChanged)
    Q_PROPERTY(int fontSubtitle READ fontSubtitle NOTIFY typographyChanged)
    Q_PROPERTY(int fontTitle READ fontTitle NOTIFY typographyChanged)
    Q_PROPERTY(int fontHeading READ fontHeading NOTIFY typographyChanged)
    Q_PROPERTY(int fontDisplay READ fontDisplay NOTIFY typographyChanged)

public:
    // One resolved palette. Values are always valid: anything colors.toml gets
    // wrong is replaced by the fallback for that key alone, never propagated.
    using Palette = QHash<QString, QString>;

    explicit Theme(QObject *parent = nullptr);

    QString mode() const { return value(QStringLiteral("mode")); }
    bool isDark() const { return mode() != QStringLiteral("light"); }
    QString accent() const { return value(QStringLiteral("accent")); }
    QString accentForeground() const { return textOn(accent()); }
    QString selection() const { return value(QStringLiteral("selection")); }
    QString muted() const { return value(QStringLiteral("muted")); }
    QString background() const { return value(QStringLiteral("background")); }
    QString darkBackground() const { return value(QStringLiteral("dark_background")); }
    QString darkerBackground() const { return value(QStringLiteral("darker_background")); }
    QString lighterBackground() const { return value(QStringLiteral("lighter_background")); }
    QString foreground() const { return value(QStringLiteral("foreground")); }
    QString darkForeground() const { return value(QStringLiteral("dark_foreground")); }
    QString brightForeground() const { return value(QStringLiteral("bright_foreground")); }
    QString red() const { return value(QStringLiteral("red")); }
    QString yellow() const { return value(QStringLiteral("yellow")); }
    QString orange() const { return value(QStringLiteral("orange")); }
    QString green() const { return value(QStringLiteral("green")); }
    QString cyan() const { return value(QStringLiteral("cyan")); }
    QString blue() const { return value(QStringLiteral("blue")); }
    QString magenta() const { return value(QStringLiteral("magenta")); }

    // The resolved omarchy text size, in px. 12 is omarchy's anchor: at 12
    // every token below lands on the size omaport was designed at, so a
    // machine that never touched the knob looks exactly as it always did.
    int baseFontSize() const { return m_baseFontSize; }
    qreal textScale() const { return m_baseFontSize / qreal(DesignBaseFontSize); }
    int fontCaption() const { return fontPx(0.833); }
    int fontBodySmall() const { return fontPx(0.917); }
    int fontBody() const { return fontPx(1.0); }
    int fontSubtitle() const { return fontPx(1.083); }
    int fontTitle() const { return fontPx(1.167); }
    int fontHeading() const { return fontPx(1.333); }
    int fontDisplay() const { return fontPx(2.0); }

    // The palette an omarchy colors.toml resolves to, or the pure fallback set
    // when the file is missing — which is what keeps omaport working on
    // distros without omarchy themes.
    static Palette paletteFromFile(const QString &path);
    // The fallback palette on its own: a coherent dark set.
    static Palette fallbackPalette();
    // "black" or "white", whichever stays legible on the given color.
    static QString foregroundFor(const QString &color);
    // WCAG 2.1 contrast ratio between two colors: 1.0 for a color against
    // itself, 21.0 for black against white. An unparseable color scores 1.0,
    // which is the answer that makes a caller reject it rather than trust it.
    static double contrastRatio(const QString &a, const QString &b);
    // The text color this palette would write on `background`: the palette's
    // own surface color with the most contrast, as long as it clears the WCAG
    // AA threshold for body text, and plain black or white when none does.
    //
    // This is what keeps an accent-filled button legible under a theme whose
    // accent is pale — Lumon's #8bc9eb gets the theme's near-black blue rather
    // than the Material style's white.
    Q_INVOKABLE QString textOn(const QString &background) const;
    // The same decision against an explicit palette. textOn() is this, applied
    // to the live one.
    static QString textOn(const Palette &palette, const QString &background);

    // The ratio WCAG 2.1 asks of body text. A candidate below it is not a
    // candidate at all.
    static constexpr double MinimumContrast = 4.5;

    // The omarchy `[font] base-size` in px: the theme's shell.toml first, the
    // machine override second — `omarchy display text size` writes that one —
    // and `fallback` when neither file names a size we can use. A value we
    // cannot parse loses only itself, exactly as a bad color does.
    static int baseFontSizeFromFiles(const QString &themeShellPath,
                                     const QString &userShellPath,
                                     int fallback);
    // The size to fall back on when omarchy has nothing to say: whatever the
    // platform theme resolved the application font to, so omaport still looks
    // like the rest of a non-omarchy desktop.
    static int platformFontSize();

    // omarchy anchors its whole type scale here, and so do omaport's QML
    // sources: every literal size in the UI is written as it should look at
    // this base.
    static constexpr int DesignBaseFontSize = 12;
    // `omarchy display text size` accepts 9..20. The clamp is wider than that
    // so a hand-edited shell.toml still works, and narrow enough that a typo
    // cannot render the app unusable.
    static constexpr int MinimumFontSize = 6;
    static constexpr int MaximumFontSize = 48;

    // ~/.local/state/omarchy/current, or $OMAPORT_OMARCHY_STATE when set —
    // the escape hatch for running outside omarchy, and the seam the tests
    // use so they never read the user's real theme.
    static QString omarchyStateDir();
    // $OMAPORT_OMARCHY_CONFIG or ~/.config/omarchy: where the machine-level
    // text size lives, and the seam that keeps tests off the real one.
    static QString omarchyConfigDir();
    static QString colorsPath();
    static QString themeShellPath();
    static QString userShellPath();

signals:
    void themeChanged();
    void typographyChanged();

private:
    QString value(const QString &key) const { return m_palette.value(key); }
    int fontPx(double multiplier) const {
        return qMax(1, qRound(m_baseFontSize * multiplier));
    }
    void reload();
    void watchTheme();

    Palette m_palette;
    int m_baseFontSize = DesignBaseFontSize;
    QFileSystemWatcher m_watcher;
};
