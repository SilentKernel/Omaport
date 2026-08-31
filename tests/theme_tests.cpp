#include <QSignalSpy>
#include <QTest>

#include <QColor>
#include <QDir>
#include <QFont>
#include <QGuiApplication>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextStream>

#include "backend.h"
#include "localpane.h"
#include "theme.h"

namespace {
// Restores an environment variable to whatever it was, so one test's fixture
// never leaks into the next.
class EnvVarGuard {
public:
    explicit EnvVarGuard(const char *name)
        : m_name(name), m_oldValue(qgetenv(name)), m_hadValue(qEnvironmentVariableIsSet(name)) {}

    ~EnvVarGuard() {
        if (m_hadValue)
            qputenv(m_name.constData(), m_oldValue);
        else
            qunsetenv(m_name.constData());
    }

private:
    QByteArray m_name;
    QByteArray m_oldValue;
    bool m_hadValue;
};

const char *kStateEnv = "OMAPORT_OMARCHY_STATE";
const char *kConfigEnv = "OMAPORT_OMARCHY_CONFIG";

// A full, valid colors.toml in omarchy's own shape — this is the cyberpunk-2077
// theme as it resolves on a real machine.
const char *kFullToml = R"(mode = "dark"

accent = "#8bc9eb"
selection = "#243d56"
muted = "#304860"

background = "#16242d"
dark_background = "#101b21"
darker_background = "#0b1216"
lighter_background = "#1b2d40"

foreground = "#d6e2ee"
dark_foreground = "#4d86b0"
light_foreground = "#d6e2ee"
bright_foreground = "#f2fcff"

red = "#4d86b0"
yellow = "#6fa4c9"
orange = "#8bc9eb"
green = "#5e95bc"
cyan = "#b4e4f6"
blue = "#6fb8e3"
magenta = "#8bc9eb"
)";

void writeFile(const QString &path, const QString &contents) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text),
             qPrintable(QStringLiteral("cannot write ") + path));
    QTextStream(&file) << contents;
    file.close();
}
}

class ThemeTests : public QObject {
    Q_OBJECT

private slots:
    void fullFileResolvesEveryProperty();
    void lightModeFlipsIsDark();
    void missingFileFallsBackEntirely();
    void partialFileHonoursOnlyWhatIsThere();
    void quotingAndGarbageAreHandledPerKey();
    void rewritingTheWatchedFileEmitsOncePerChange();
    void theTextSizeComesFromTheThemesShellFile();
    void theMachineOverrideOutranksTheTheme();
    void aShellFileWithNoUsableSizeLeavesTheFallback();
    void anAbsurdSizeIsClampedRatherThanObeyed();
    void theTypeScaleIsOmarchys();
    void changingTheSystemTextSizeEmitsOnceAndReflowsTheWindow();
    void theToolbarStillFitsAtEverySizeOmarchyOffers();
    void bothToolbarsStillFitWithTheLocalPaneOpen();
    void identicalRewriteEmitsNothing();
    void foregroundForPicksReadableContrast();
    void contrastRatioMatchesWcag();
    void textOnPicksAPaletteColourThatCanActuallyBeRead();
    void textOnFallsBackToBlackOrWhiteWhenThePaletteCannotHelp();
    void mainQmlLoadsAndBindsTheTheme();
    void switchingThemesRepaintsTheLiveWindow();

private:
    // Writes colors.toml into a scratch state dir and points the env vars at
    // it. The config dir is redirected too, so a machine that has actually run
    // `omarchy display text size` cannot change what these tests measure.
    static QString installFixture(const QTemporaryDir &dir, const QString &contents);
    // The theme's own shell.toml, and the machine-level override next to it.
    static QString themeShellIn(const QTemporaryDir &dir);
    static QString userShellIn(const QTemporaryDir &dir);
    // `[font] base-size = <size>`, as omarchy writes it.
    static QString shellWithBaseSize(const QString &size);
};

QString ThemeTests::installFixture(const QTemporaryDir &dir, const QString &contents) {
    const QString colors = dir.path() + QStringLiteral("/theme/colors.toml");
    writeFile(colors, contents);
    QDir().mkpath(dir.path() + QStringLiteral("/config"));
    qputenv(kStateEnv, dir.path().toUtf8());
    qputenv(kConfigEnv, (dir.path() + QStringLiteral("/config")).toUtf8());
    return colors;
}

QString ThemeTests::themeShellIn(const QTemporaryDir &dir) {
    return dir.path() + QStringLiteral("/theme/shell.toml");
}

QString ThemeTests::userShellIn(const QTemporaryDir &dir) {
    return dir.path() + QStringLiteral("/config/shell.toml");
}

QString ThemeTests::shellWithBaseSize(const QString &size) {
    return QStringLiteral("[font]\nbase-size = %1\n").arg(size);
}

void ThemeTests::fullFileResolvesEveryProperty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));

    Theme theme;
    QCOMPARE(theme.mode(), QStringLiteral("dark"));
    QVERIFY(theme.isDark());
    QCOMPARE(theme.accent(), QStringLiteral("#8bc9eb"));
    QCOMPARE(theme.selection(), QStringLiteral("#243d56"));
    QCOMPARE(theme.muted(), QStringLiteral("#304860"));
    QCOMPARE(theme.background(), QStringLiteral("#16242d"));
    QCOMPARE(theme.darkBackground(), QStringLiteral("#101b21"));
    QCOMPARE(theme.darkerBackground(), QStringLiteral("#0b1216"));
    QCOMPARE(theme.lighterBackground(), QStringLiteral("#1b2d40"));
    QCOMPARE(theme.foreground(), QStringLiteral("#d6e2ee"));
    QCOMPARE(theme.darkForeground(), QStringLiteral("#4d86b0"));
    QCOMPARE(theme.brightForeground(), QStringLiteral("#f2fcff"));
    QCOMPARE(theme.red(), QStringLiteral("#4d86b0"));
    QCOMPARE(theme.yellow(), QStringLiteral("#6fa4c9"));
    QCOMPARE(theme.orange(), QStringLiteral("#8bc9eb"));
    QCOMPARE(theme.green(), QStringLiteral("#5e95bc"));
    QCOMPARE(theme.cyan(), QStringLiteral("#b4e4f6"));
    QCOMPARE(theme.blue(), QStringLiteral("#6fb8e3"));
    QCOMPARE(theme.magenta(), QStringLiteral("#8bc9eb"));

    // The accent is light, so text on it has to be dark — and it is the
    // palette's own darkest surface rather than a flat black patch.
    QCOMPARE(theme.accentForeground(), QStringLiteral("#0b1216"));
    QVERIFY(Theme::contrastRatio(theme.accentForeground(), theme.accent())
            >= Theme::MinimumContrast);
}

void ThemeTests::lightModeFlipsIsDark() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    installFixture(dir, QStringLiteral("mode = \"light\"\naccent = \"#8bc9eb\"\n"));

    Theme theme;
    QCOMPARE(theme.mode(), QStringLiteral("light"));
    QVERIFY(!theme.isDark());
}

void ThemeTests::missingFileFallsBackEntirely() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    qputenv(kStateEnv, dir.path().toUtf8());  // no theme/colors.toml written

    Theme theme;
    const Theme::Palette fallback = Theme::fallbackPalette();

    QCOMPARE(theme.mode(), fallback.value(QStringLiteral("mode")));
    QVERIFY(theme.isDark());
    QCOMPARE(theme.accent(), fallback.value(QStringLiteral("accent")));
    QCOMPARE(theme.selection(), fallback.value(QStringLiteral("selection")));
    QCOMPARE(theme.muted(), fallback.value(QStringLiteral("muted")));
    QCOMPARE(theme.background(), fallback.value(QStringLiteral("background")));
    QCOMPARE(theme.darkBackground(), fallback.value(QStringLiteral("dark_background")));
    QCOMPARE(theme.darkerBackground(), fallback.value(QStringLiteral("darker_background")));
    QCOMPARE(theme.lighterBackground(), fallback.value(QStringLiteral("lighter_background")));
    QCOMPARE(theme.foreground(), fallback.value(QStringLiteral("foreground")));
    QCOMPARE(theme.darkForeground(), fallback.value(QStringLiteral("dark_foreground")));
    QCOMPARE(theme.brightForeground(), fallback.value(QStringLiteral("bright_foreground")));
    QCOMPARE(theme.red(), fallback.value(QStringLiteral("red")));
    QCOMPARE(theme.yellow(), fallback.value(QStringLiteral("yellow")));
    QCOMPARE(theme.orange(), fallback.value(QStringLiteral("orange")));
    QCOMPARE(theme.green(), fallback.value(QStringLiteral("green")));
    QCOMPARE(theme.cyan(), fallback.value(QStringLiteral("cyan")));
    QCOMPARE(theme.blue(), fallback.value(QStringLiteral("blue")));
    QCOMPARE(theme.magenta(), fallback.value(QStringLiteral("magenta")));

    // Every fallback must be a color Qt can actually paint.
    for (auto it = fallback.constBegin(); it != fallback.constEnd(); ++it) {
        if (it.key() == QStringLiteral("mode"))
            continue;
        QVERIFY2(QColor::fromString(it.value()).isValid(), qPrintable(it.key()));
    }
}

void ThemeTests::partialFileHonoursOnlyWhatIsThere() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    installFixture(dir, QStringLiteral("accent = \"#ff0066\"\n"));

    Theme theme;
    const Theme::Palette fallback = Theme::fallbackPalette();

    QCOMPARE(theme.accent(), QStringLiteral("#ff0066"));
    QCOMPARE(theme.background(), fallback.value(QStringLiteral("background")));
    QCOMPARE(theme.foreground(), fallback.value(QStringLiteral("foreground")));
    QCOMPARE(theme.mode(), fallback.value(QStringLiteral("mode")));
    QCOMPARE(theme.magenta(), fallback.value(QStringLiteral("magenta")));
}

void ThemeTests::quotingAndGarbageAreHandledPerKey() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString colors = dir.path() + QStringLiteral("/theme/colors.toml");
    const Theme::Palette fallback = Theme::fallbackPalette();

    writeFile(colors, QStringLiteral(
        "# a leading comment line\n"
        "\n"
        "accent = \"not-a-color\"\n"
        "background = '#aabbcc'\n"
        "foreground = #33ccff\n"
        "red = red\n"
        "green = \"#00ff00\"  # trailing comment\n"
        "mode = sideways\n"
        "unknown_key = \"#123456\"\n"
        "no_equals_sign_here\n"));

    const Theme::Palette palette = Theme::paletteFromFile(colors);

    // Garbage loses only its own key.
    QCOMPARE(palette.value(QStringLiteral("accent")), fallback.value(QStringLiteral("accent")));
    QCOMPARE(palette.value(QStringLiteral("mode")), fallback.value(QStringLiteral("mode")));

    // Single-quoted, double-quoted, bare and named values all parse.
    QCOMPARE(palette.value(QStringLiteral("background")), QStringLiteral("#aabbcc"));
    QCOMPARE(palette.value(QStringLiteral("foreground")), QStringLiteral("#33ccff"));
    QCOMPARE(palette.value(QStringLiteral("red")), QStringLiteral("red"));

    // A trailing comment is stripped, not parsed as part of the color.
    QCOMPARE(palette.value(QStringLiteral("green")), QStringLiteral("#00ff00"));

    // Keys we do not know and malformed lines are ignored, not fatal.
    QVERIFY(!palette.contains(QStringLiteral("unknown_key")));
    QCOMPARE(palette.size(), fallback.size());
}

void ThemeTests::rewritingTheWatchedFileEmitsOncePerChange() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    const QString colors = installFixture(dir, QStringLiteral("accent = \"#111111\"\n"));

    Theme theme;
    QCOMPARE(theme.accent(), QStringLiteral("#111111"));

    QSignalSpy spy(&theme, &Theme::themeChanged);
    QVERIFY(spy.isValid());

    writeFile(colors, QStringLiteral("accent = \"#222222\"\n"));
    QTRY_COMPARE(theme.accent(), QStringLiteral("#222222"));
    QCOMPARE(spy.count(), 1);

    writeFile(colors, QStringLiteral("accent = \"#333333\"\nmode = \"light\"\n"));
    QTRY_COMPARE(theme.accent(), QStringLiteral("#333333"));
    QTRY_VERIFY(!theme.isDark());
    QCOMPARE(spy.count(), 2);
}

void ThemeTests::theTextSizeComesFromTheThemesShellFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));
    // Comments, blank lines and the sections omaport has no business reading:
    // a real theme shell.toml is mostly things that are not the text size.
    writeFile(themeShellIn(dir),
              QStringLiteral("[bar]\nsize-horizontal = 30\n\n"
                             "[font]\n# the rem root for the type scale\n"
                             "base-size = 14   # bigger than the anchor\n"
                             "heading = 22\n"));

    Theme theme;
    QCOMPARE(theme.baseFontSize(), 14);
    QCOMPARE(theme.fontBody(), 14);
}

void ThemeTests::theMachineOverrideOutranksTheTheme() {
    // `omarchy display text size 18` writes ~/.config/omarchy/shell.toml, and
    // it has to survive a theme switch — which is exactly what outranking the
    // theme's own shell.toml means.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));
    writeFile(themeShellIn(dir), shellWithBaseSize(QStringLiteral("12")));
    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("18")));

    Theme theme;
    QCOMPARE(theme.baseFontSize(), 18);
}

void ThemeTests::aShellFileWithNoUsableSizeLeavesTheFallback() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));

    // No shell.toml at all: whatever the platform theme sized the application
    // font at, which is the best guess available off omarchy.
    {
        Theme theme;
        QCOMPARE(theme.baseFontSize(), Theme::platformFontSize());
    }

    // A base-size that belongs to another section is not the font's base-size,
    // and a value that is not a number is not a size.
    writeFile(themeShellIn(dir),
              QStringLiteral("[spacing]\nbase-size = 40\n\n[font]\nbase-size = huge\n"));
    {
        Theme theme;
        QCOMPARE(theme.baseFontSize(), Theme::platformFontSize());
    }

    // A theme that says nothing still leaves the palette entirely intact —
    // the two files answer independently.
    Theme theme;
    QCOMPARE(theme.accent(), QStringLiteral("#8bc9eb"));
}

void ThemeTests::anAbsurdSizeIsClampedRatherThanObeyed() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));

    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("4000")));
    {
        Theme theme;
        QCOMPARE(theme.baseFontSize(), Theme::MaximumFontSize);
    }

    // Zero and negatives are not sizes at all: they fall through to the theme
    // and then to the platform rather than clamping to something arbitrary.
    for (const QString &nonsense : {QStringLiteral("0"), QStringLiteral("-3")}) {
        writeFile(userShellIn(dir), shellWithBaseSize(nonsense));
        Theme theme;
        QCOMPARE(theme.baseFontSize(), Theme::platformFontSize());
    }

    // A size too small to read is clamped up to something that still is.
    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("2")));
    Theme theme;
    QCOMPARE(theme.baseFontSize(), Theme::MinimumFontSize);
}

void ThemeTests::theTypeScaleIsOmarchys() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));

    // At omarchy's anchor every token lands on the size omaport's QML was
    // written at, so a machine that never touched the knob looks unchanged.
    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("12")));
    {
        Theme theme;
        QCOMPARE(theme.textScale(), 1.0);
        QCOMPARE(theme.fontCaption(), 10);
        QCOMPARE(theme.fontBodySmall(), 11);
        QCOMPARE(theme.fontBody(), 12);
        QCOMPARE(theme.fontSubtitle(), 13);
        QCOMPARE(theme.fontTitle(), 14);
        QCOMPARE(theme.fontHeading(), 16);
        QCOMPARE(theme.fontDisplay(), 24);
    }

    // And the same multipliers the omarchy shell uses, so the two agree at
    // every other size too.
    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("16")));
    Theme theme;
    QCOMPARE(theme.baseFontSize(), 16);
    QCOMPARE(theme.fontCaption(), 13);
    QCOMPARE(theme.fontBodySmall(), 15);
    QCOMPARE(theme.fontBody(), 16);
    QCOMPARE(theme.fontSubtitle(), 17);
    QCOMPARE(theme.fontTitle(), 19);
    QCOMPARE(theme.fontHeading(), 21);
    QCOMPARE(theme.fontDisplay(), 32);
}

void ThemeTests::changingTheSystemTextSizeEmitsOnceAndReflowsTheWindow() {
    // `omarchy display text size 20` rewrites the override under the running
    // app. The window has to re-flow without a restart, the same way it
    // re-themes — which is only true if every size in the QML is a binding on
    // a property rather than a value computed once.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard state(kStateEnv);
    EnvVarGuard config(kConfigEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));
    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("12")));

    Backend backend;
    QCOMPARE(backend.theme()->baseFontSize(), 12);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    QCOMPARE(window->property("font").value<QFont>().pixelSize(), 12);

    // A piece of structure, to prove the chrome around the text moves with it.
    QQuickItem *toolbar = nullptr;
    QList<QQuickItem *> pending{window->contentItem()};
    while (!pending.isEmpty() && !toolbar) {
        QQuickItem *item = pending.takeFirst();
        if (item->objectName() == QStringLiteral("browserToolbar"))
            toolbar = item;
        else
            pending.append(item->childItems());
    }
    QVERIFY2(toolbar, "the browser toolbar is not in the scene");
    QCOMPARE(qRound(toolbar->height()), 48);

    QSignalSpy spy(backend.theme(), &Theme::typographyChanged);
    QVERIFY(spy.isValid());

    writeFile(userShellIn(dir), shellWithBaseSize(QStringLiteral("20")));

    QTRY_COMPARE(backend.theme()->baseFontSize(), 20);
    QCOMPARE(spy.count(), 1);
    // The window's own font, which is what every Control inherits...
    QTRY_COMPARE(window->property("font").value<QFont>().pixelSize(), 20);
    // ...and the structure around the text, which has to grow with it.
    QTRY_COMPARE(qRound(toolbar->height()), qRound(48 * 20 / 12.0));
    // The window's own minimum deliberately does not move: a tiling compositor
    // would not honour a bigger one, it would just clip.
    QCOMPARE(window->minimumWidth(), 820);
    // The application font too, for the menus and tooltips Qt builds outside
    // the window's item tree.
    QCOMPARE(QGuiApplication::font().pixelSize(), 20);
}

void ThemeTests::theToolbarStillFitsAtEverySizeOmarchyOffers() {
    // `omarchy display text size` goes up to 20px, and at the top of that
    // range the browser's chrome is two thirds wider than it was drawn. If the
    // toolbar's minimum outgrows the pane it does not wrap or elide — it lays
    // itself out past the edge of the window, where the filter and the View
    // menu simply cannot be reached. So it is measured, at every size the knob
    // offers, in the window omaport opens at.
    // The window omaport opens at, and the narrowest it can be squeezed to.
    for (const QSize &windowSize : {QSize(1080, 720), QSize(820, 520)})
    for (int size = 9; size <= 20; ++size) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EnvVarGuard state(kStateEnv);
        EnvVarGuard config(kConfigEnv);
        installFixture(dir, QString::fromUtf8(kFullToml));
        writeFile(userShellIn(dir), shellWithBaseSize(QString::number(size)));

        Backend backend;
        QCOMPARE(backend.theme()->baseFontSize(), size);

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        QVERIFY(window);
        // The window omaport opens at, laid out: offscreen there is no
        // compositor to give it a size, and an unlaid-out window measures its
        // panes at their minimums rather than at anything a user would see.
        window->resize(windowSize);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        // Repeater delegates have no QObject parent, so the toolbar is found
        // by walking the scene the way the compositor does.
        QQuickItem *toolbar = nullptr;
        QList<QQuickItem *> pending{window->contentItem()};
        while (!pending.isEmpty() && !toolbar) {
            QQuickItem *item = pending.takeFirst();
            if (item->objectName() == QStringLiteral("browserToolbar"))
                toolbar = item;
            else
                pending.append(item->childItems());
        }
        QVERIFY2(toolbar, "the browser toolbar is not in the scene");

        // A RowLayout whose preferred widths do not fit compresses what it
        // can and then pushes the rest out past its right edge. Where the
        // last visible control ends is therefore the honest question, not
        // what the row would have liked to be.
        qreal rightmost = 0;
        QString spilled;
        // QVERIFY2 above returns from the test when the pointer is null; the
        // analyser cannot see through the macro, so it reads the next line as a
        // null deref.
        // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
        const QList<QQuickItem *> controls = toolbar->childItems();
        for (QQuickItem *control : controls) {
            if (!control->isVisible() || control->width() <= 0)
                continue;
            if (control->x() + control->width() > rightmost) {
                rightmost = control->x() + control->width();
                spilled = control->metaObject()->className();
            }
        }

        const QString where =
            QStringLiteral("base-size %1: the toolbar ends at %2px of the %3px "
                           "it has (%4), in a %5px window")
                .arg(size).arg(rightmost).arg(toolbar->width())
                .arg(spilled).arg(window->width());
        QVERIFY2(rightmost <= toolbar->width(), qPrintable(where));
    }
}

void ThemeTests::bothToolbarsStillFitWithTheLocalPaneOpen() {
    // With the local pane open the browser's chrome has half the width it was
    // measured at above, and there is a second toolbar beside it. Both are
    // walked at every size the knob offers, in the window omaport opens at and
    // in the narrowest one it can be squeezed to.
    for (const QSize &windowSize : {QSize(1080, 720), QSize(820, 520)})
    for (int size = 9; size <= 20; ++size) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        EnvVarGuard state(kStateEnv);
        EnvVarGuard config(kConfigEnv);
        installFixture(dir, QString::fromUtf8(kFullToml));
        writeFile(userShellIn(dir), shellWithBaseSize(QString::number(size)));

        Backend backend;
        QCOMPARE(backend.theme()->baseFontSize(), size);
        backend.localPane()->setVisible(true);

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
        QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        QVERIFY(window);
        window->resize(windowSize);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);

        for (const QString &name : {QStringLiteral("browserToolbar"),
                                    QStringLiteral("localToolbar")}) {
            QQuickItem *toolbar = nullptr;
            QList<QQuickItem *> pending{window->contentItem()};
            while (!pending.isEmpty() && !toolbar) {
                QQuickItem *item = pending.takeFirst();
                if (item->objectName() == name)
                    toolbar = item;
                else
                    pending.append(item->childItems());
            }
            QVERIFY2(toolbar, qPrintable(name + QStringLiteral(" is not in the scene")));

            qreal rightmost = 0;
            QString spilled;
            // QVERIFY2 above returns from the test when the pointer is null; the
            // analyser cannot see through the macro, so it reads the next line
            // as a null deref.
            // NOLINTNEXTLINE(clang-analyzer-core.CallAndMessage)
            const QList<QQuickItem *> controls = toolbar->childItems();
            for (QQuickItem *control : controls) {
                if (!control->isVisible() || control->width() <= 0)
                    continue;
                if (control->x() + control->width() > rightmost) {
                    rightmost = control->x() + control->width();
                    spilled = control->metaObject()->className();
                }
            }

            const QString where =
                QStringLiteral("base-size %1: %2 ends at %3px of the %4px it has "
                               "(%5), in a %6px window with both panes open")
                    .arg(size).arg(name).arg(rightmost).arg(toolbar->width())
                    .arg(spilled).arg(window->width());
            QVERIFY2(rightmost <= toolbar->width(), qPrintable(where));
        }
    }
}

void ThemeTests::identicalRewriteEmitsNothing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    const QString body = QStringLiteral("accent = \"#445566\"\n");
    const QString colors = installFixture(dir, body);

    Theme theme;
    QCOMPARE(theme.accent(), QStringLiteral("#445566"));

    QSignalSpy spy(&theme, &Theme::themeChanged);
    writeFile(colors, body);

    // Give the watcher a real chance to fire before asserting it stayed quiet.
    QTest::qWait(400);
    QCOMPARE(spy.count(), 0);
    QCOMPARE(theme.accent(), QStringLiteral("#445566"));
}

void ThemeTests::foregroundForPicksReadableContrast() {
    QCOMPARE(Theme::foregroundFor(QStringLiteral("#8bc9eb")), QStringLiteral("black"));
    QCOMPARE(Theme::foregroundFor(QStringLiteral("#FFD60A")), QStringLiteral("black"));
    QCOMPARE(Theme::foregroundFor(QStringLiteral("#222266")), QStringLiteral("white"));
    QCOMPARE(Theme::foregroundFor(QStringLiteral("#16242d")), QStringLiteral("white"));
    QCOMPARE(Theme::foregroundFor(QStringLiteral("garbage")), QStringLiteral("black"));
}

namespace {
// The real Lumon palette, which is where this started: an accent so pale that
// the Material style's white label on it is barely there.
Theme::Palette lumonPalette() {
    Theme::Palette palette = Theme::fallbackPalette();
    palette.insert(QStringLiteral("accent"), QStringLiteral("#8bc9eb"));
    palette.insert(QStringLiteral("background"), QStringLiteral("#16242d"));
    palette.insert(QStringLiteral("dark_background"), QStringLiteral("#101b21"));
    palette.insert(QStringLiteral("darker_background"), QStringLiteral("#0b1216"));
    palette.insert(QStringLiteral("lighter_background"), QStringLiteral("#1b2d40"));
    palette.insert(QStringLiteral("foreground"), QStringLiteral("#d6e2ee"));
    palette.insert(QStringLiteral("bright_foreground"), QStringLiteral("#f2fcff"));
    return palette;
}
}

void ThemeTests::contrastRatioMatchesWcag() {
    // The two anchors of the scale, from both directions.
    QCOMPARE(Theme::contrastRatio(QStringLiteral("black"), QStringLiteral("white")), 21.0);
    QCOMPARE(Theme::contrastRatio(QStringLiteral("white"), QStringLiteral("black")), 21.0);
    QCOMPARE(Theme::contrastRatio(QStringLiteral("#8bc9eb"), QStringLiteral("#8bc9eb")), 1.0);

    // WCAG's own worked value for #777777 on white, to two decimals.
    QVERIFY(qAbs(Theme::contrastRatio(QStringLiteral("#777777"), QStringLiteral("white"))
                 - 4.48) < 0.01);

    // An unreadable color must never look like a good choice.
    QCOMPARE(Theme::contrastRatio(QStringLiteral("garbage"), QStringLiteral("white")), 1.0);
}

void ThemeTests::textOnPicksAPaletteColourThatCanActuallyBeRead() {
    const Theme::Palette lumon = lumonPalette();
    const QString accent = lumon.value(QStringLiteral("accent"));

    const QString chosen = Theme::textOn(lumon, accent);
    // The bug in one line: white on Lumon's accent is 1.7:1, and that is what
    // the Material style was painting.
    QVERIFY(Theme::contrastRatio(QStringLiteral("white"), accent) < Theme::MinimumContrast);
    QVERIFY2(Theme::contrastRatio(chosen, accent) >= Theme::MinimumContrast,
             qPrintable(QStringLiteral("%1 on %2 is only %3:1")
                            .arg(chosen, accent)
                            .arg(Theme::contrastRatio(chosen, accent))));

    // And it is the theme's own dark blue, not a flat black patch.
    QCOMPARE(chosen, QStringLiteral("#0b1216"));
    QVERIFY(chosen != QStringLiteral("black"));

    // A dark accent gets the light end of the same palette.
    const QString onDark = Theme::textOn(lumon, QStringLiteral("#101b21"));
    QCOMPARE(onDark, QStringLiteral("#f2fcff"));
    QVERIFY(Theme::contrastRatio(onDark, QStringLiteral("#101b21")) >= Theme::MinimumContrast);

    // The live palette answers the same way through the property QML binds to.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    installFixture(dir, QStringLiteral("mode = \"dark\"\naccent = \"#8bc9eb\"\n"
                                       "background = \"#16242d\"\n"
                                       "dark_background = \"#101b21\"\n"
                                       "darker_background = \"#0b1216\"\n"
                                       "foreground = \"#d6e2ee\"\n"
                                       "bright_foreground = \"#f2fcff\"\n"));
    Theme theme;
    QCOMPARE(theme.accentForeground(), QStringLiteral("#0b1216"));
}

void ThemeTests::textOnFallsBackToBlackOrWhiteWhenThePaletteCannotHelp() {
    // A palette of mid greys: nothing in it clears 4.5:1 against a mid grey
    // background, so readability wins over staying on-theme.
    Theme::Palette flat;
    flat.insert(QStringLiteral("background"), QStringLiteral("#808080"));
    flat.insert(QStringLiteral("dark_background"), QStringLiteral("#7a7a7a"));
    flat.insert(QStringLiteral("darker_background"), QStringLiteral("#6f6f6f"));
    flat.insert(QStringLiteral("foreground"), QStringLiteral("#909090"));
    flat.insert(QStringLiteral("bright_foreground"), QStringLiteral("#9a9a9a"));

    QCOMPARE(Theme::textOn(flat, QStringLiteral("#808080")), QStringLiteral("black"));
    // An empty palette has nothing to offer at all, and still answers usefully.
    QCOMPARE(Theme::textOn(Theme::Palette(), QStringLiteral("#101010")),
             QStringLiteral("white"));
}

void ThemeTests::mainQmlLoadsAndBindsTheTheme() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    installFixture(dir, QString::fromUtf8(kFullToml));

    Backend backend;
    QVERIFY(backend.theme() != nullptr);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));

    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window != nullptr);
    QCOMPARE(window->title(), QStringLiteral("omaport"));
    QCOMPARE(window->color(), QColor::fromString(backend.theme()->background()));
}

void ThemeTests::switchingThemesRepaintsTheLiveWindow() {
    // `omarchy-theme-set` rewrites colors.toml under the running app. The
    // window must follow it without a restart — that is the whole promise of
    // "re-themes the instant you switch", and it is checked here rather than
    // by eye.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    EnvVarGuard guard(kStateEnv);
    const QString colors = installFixture(
        dir, QStringLiteral("mode = \"dark\"\nbackground = \"#101010\"\n"
                           "accent = \"#8bc9eb\"\nforeground = \"#d0d0d0\"\n"));

    Backend backend;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    QCOMPARE(window->color(), QColor::fromString(QStringLiteral("#101010")));

    // A different theme arrives the way Omarchy delivers one: the file changes
    // underneath us.
    writeFile(colors, QStringLiteral("mode = \"light\"\nbackground = \"#fbf1c7\"\n"
                                    "accent = \"#d65d0e\"\nforeground = \"#3c3836\"\n"));

    QTRY_COMPARE(window->color(), QColor::fromString(QStringLiteral("#fbf1c7")));
    QCOMPARE(backend.theme()->accent(), QStringLiteral("#d65d0e"));
    QVERIFY(!backend.theme()->isDark());
}

QTEST_MAIN(ThemeTests)
#include "theme_tests.moc"
