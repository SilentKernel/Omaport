#include <QSignalSpy>
#include <QTest>

#include "navigator.h"

// Path arithmetic and history, with no daemon and no filesystem in sight. If
// this suite is green, every navigation the browser can perform lands on a
// path rclone would accept — and none of them addresses outside the bookmark.
class NavigatorTests : public QObject {
    Q_OBJECT

private slots:
    void normalizationTable_data();
    void normalizationTable();
    void dotDotIsClampedAtTheRoot();
    void segmentsAndParent();
    void joinHandlesEmptySides();

    void openStartsAtTheBookmarksRoot();
    void descendAndUp();
    void upAtTheRootDoesNothing();
    void backAndForwardAcrossASequence();
    void goingSomewhereNewDropsTheForwardHistory();
    void navigatingToWhereYouAlreadyAreIsNotHistory();
    void breadcrumbsDecompose_data();
    void breadcrumbsDecompose();
    void closingForgetsEverything();
};

void NavigatorTests::normalizationTable_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("expected");

    QTest::newRow("empty") << QString() << QString();
    QTest::newRow("root slash") << QStringLiteral("/") << QString();
    QTest::newRow("leading slash") << QStringLiteral("/a") << QStringLiteral("a");
    QTest::newRow("trailing slash") << QStringLiteral("a/") << QStringLiteral("a");
    QTest::newRow("both slashes") << QStringLiteral("/a/b c/") << QStringLiteral("a/b c");
    QTest::newRow("doubled slashes") << QStringLiteral("//a//b//") << QStringLiteral("a/b");
    QTest::newRow("dot segments") << QStringLiteral("a/./b/.") << QStringLiteral("a/b");
    QTest::newRow("dotdot resolves") << QStringLiteral("a/../b") << QStringLiteral("b");
    QTest::newRow("dotdot mid-path") << QStringLiteral("a/b/../c") << QStringLiteral("a/c");
    // The names rclone happily returns and a naive splitter mangles.
    QTest::newRow("comma in name") << QStringLiteral("dir/comma,name.txt")
                                   << QStringLiteral("dir/comma,name.txt");
    QTest::newRow("space in name") << QStringLiteral("/a file/b") << QStringLiteral("a file/b");
    QTest::newRow("dotfile") << QStringLiteral("/.config/") << QStringLiteral(".config");
    QTest::newRow("dotdot-ish name") << QStringLiteral("..hidden")
                                     << QStringLiteral("..hidden");
}

void NavigatorTests::normalizationTable() {
    QFETCH(QString, input);
    QFETCH(QString, expected);
    QCOMPARE(navigator::normalize(input), expected);
}

void NavigatorTests::dotDotIsClampedAtTheRoot() {
    // The path bar accepts free text, so this is the guard that stops someone
    // typing their way out of the bookmark's own directory.
    QCOMPARE(navigator::normalize(QStringLiteral("..")), QString());
    QCOMPARE(navigator::normalize(QStringLiteral("../..")), QString());
    QCOMPARE(navigator::normalize(QStringLiteral("/../../../etc")), QStringLiteral("etc"));
    QCOMPARE(navigator::normalize(QStringLiteral("a/../../b")), QStringLiteral("b"));
}

void NavigatorTests::segmentsAndParent() {
    QCOMPARE(navigator::segments(QString()), QStringList());
    QCOMPARE(navigator::segments(QStringLiteral("/")), QStringList());
    QCOMPARE(navigator::segments(QStringLiteral("/a/b c/")),
             QStringList({QStringLiteral("a"), QStringLiteral("b c")}));

    QCOMPARE(navigator::parent(QStringLiteral("a/b/c")), QStringLiteral("a/b"));
    QCOMPARE(navigator::parent(QStringLiteral("a")), QString());
    QCOMPARE(navigator::parent(QString()), QString());
}

void NavigatorTests::joinHandlesEmptySides() {
    QCOMPARE(navigator::join(QString(), QStringLiteral("a")), QStringLiteral("a"));
    QCOMPARE(navigator::join(QStringLiteral("a"), QString()), QStringLiteral("a"));
    QCOMPARE(navigator::join(QStringLiteral("a/"), QStringLiteral("/b")),
             QStringLiteral("a/b"));
    QCOMPARE(navigator::join(QStringLiteral("a"), QStringLiteral("b c,d")),
             QStringLiteral("a/b c,d"));
}

void NavigatorTests::openStartsAtTheBookmarksRoot() {
    Navigator nav;
    QVERIFY(!nav.isConnected());
    // Disconnected: no crumbs at all, so the path bar is simply empty.
    QVERIFY(nav.breadcrumbs().isEmpty());

    QSignalSpy pathSpy(&nav, &Navigator::pathChanged);
    nav.open(QStringLiteral(":sftp,host=example.com:/srv"), QString(),
             QStringLiteral("example.com"));

    QVERIFY(nav.isConnected());
    QCOMPARE(nav.fs(), QStringLiteral(":sftp,host=example.com:/srv"));
    QCOMPARE(nav.rootLabel(), QStringLiteral("example.com"));
    // The bookmark's directory is baked into the fs, so the path is relative
    // and starts empty.
    QCOMPARE(nav.path(), QString());
    QCOMPARE(pathSpy.count(), 1);
    QVERIFY(!nav.canGoBack());
    QVERIFY(!nav.canGoForward());
    QVERIFY(!nav.canGoUp());
}

void NavigatorTests::descendAndUp() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"));

    nav.descend(QStringLiteral("photos"));
    QCOMPARE(nav.path(), QStringLiteral("photos"));
    QVERIFY(nav.canGoUp());

    nav.descend(QStringLiteral("holiday 2025"));
    QCOMPARE(nav.path(), QStringLiteral("photos/holiday 2025"));

    nav.up();
    QCOMPARE(nav.path(), QStringLiteral("photos"));
    nav.up();
    QCOMPARE(nav.path(), QString());
    QVERIFY(!nav.canGoUp());
}

void NavigatorTests::upAtTheRootDoesNothing() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"));

    QSignalSpy pathSpy(&nav, &Navigator::pathChanged);
    nav.up();
    // No signal at all: a no-op must not cost a listing request.
    QCOMPARE(pathSpy.count(), 0);
    QCOMPARE(nav.path(), QString());
    QVERIFY(!nav.canGoBack());
}

void NavigatorTests::backAndForwardAcrossASequence() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"));

    nav.goTo(QStringLiteral("a"));
    nav.goTo(QStringLiteral("a/b"));
    nav.goTo(QStringLiteral("a/b/c"));
    QCOMPARE(nav.path(), QStringLiteral("a/b/c"));
    QVERIFY(nav.canGoBack());
    QVERIFY(!nav.canGoForward());

    nav.back();
    QCOMPARE(nav.path(), QStringLiteral("a/b"));
    nav.back();
    QCOMPARE(nav.path(), QStringLiteral("a"));
    nav.back();
    QCOMPARE(nav.path(), QString());
    QVERIFY(!nav.canGoBack());
    QVERIFY(nav.canGoForward());

    // At the far end of the history, back is a no-op rather than an underflow.
    nav.back();
    QCOMPARE(nav.path(), QString());

    nav.forward();
    QCOMPARE(nav.path(), QStringLiteral("a"));
    nav.forward();
    nav.forward();
    QCOMPARE(nav.path(), QStringLiteral("a/b/c"));
    QVERIFY(!nav.canGoForward());
    nav.forward();
    QCOMPARE(nav.path(), QStringLiteral("a/b/c"));
}

void NavigatorTests::goingSomewhereNewDropsTheForwardHistory() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"));
    nav.goTo(QStringLiteral("a"));
    nav.goTo(QStringLiteral("a/b"));
    nav.back();
    QVERIFY(nav.canGoForward());

    nav.goTo(QStringLiteral("z"));
    QVERIFY(!nav.canGoForward());
    QVERIFY(nav.canGoBack());
    nav.back();
    QCOMPARE(nav.path(), QStringLiteral("a"));
}

void NavigatorTests::navigatingToWhereYouAlreadyAreIsNotHistory() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"));
    nav.goTo(QStringLiteral("a"));

    QSignalSpy pathSpy(&nav, &Navigator::pathChanged);
    // Both spellings of the same place: pressing Enter on the path bar twice
    // must not stack duplicates into the history.
    nav.goTo(QStringLiteral("a"));
    nav.goTo(QStringLiteral("/a/"));
    QCOMPARE(pathSpy.count(), 0);

    nav.back();
    QCOMPARE(nav.path(), QString());
    QVERIFY(!nav.canGoBack());
}

void NavigatorTests::breadcrumbsDecompose_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<QStringList>("names");
    QTest::addColumn<QStringList>("paths");

    QTest::newRow("root") << QStringLiteral("/")
                          << QStringList({QStringLiteral("srv")})
                          << QStringList({QString()});
    QTest::newRow("one level") << QStringLiteral("/a")
                               << QStringList({QStringLiteral("srv"), QStringLiteral("a")})
                               << QStringList({QString(), QStringLiteral("a")});
    QTest::newRow("with a space")
        << QStringLiteral("/a/b c/")
        << QStringList({QStringLiteral("srv"), QStringLiteral("a"), QStringLiteral("b c")})
        << QStringList({QString(), QStringLiteral("a"), QStringLiteral("a/b c")});
}

void NavigatorTests::breadcrumbsDecompose() {
    QFETCH(QString, path);
    QFETCH(QStringList, names);
    QFETCH(QStringList, paths);

    Navigator nav;
    nav.open(QStringLiteral(":sftp,host=example.com:/srv"), path, QStringLiteral("srv"));

    const QVariantList crumbs = nav.breadcrumbs();
    QCOMPARE(crumbs.size(), names.size());
    for (int i = 0; i < crumbs.size(); ++i) {
        const QVariantMap crumb = crumbs.at(i).toMap();
        QCOMPARE(crumb.value(QStringLiteral("name")).toString(), names.at(i));
        QCOMPARE(crumb.value(QStringLiteral("path")).toString(), paths.at(i));
    }
}

void NavigatorTests::closingForgetsEverything() {
    Navigator nav;
    nav.open(QStringLiteral(":local:/tmp"), QStringLiteral("a/b"));
    nav.goTo(QStringLiteral("a"));

    nav.close();
    QVERIFY(!nav.isConnected());
    QVERIFY(nav.breadcrumbs().isEmpty());
    QCOMPARE(nav.fs(), QString());
    QCOMPARE(nav.path(), QString());
    // The previous connection's history means nothing here, and must not be
    // reachable from the next one.
    QVERIFY(!nav.canGoBack());
    QVERIFY(!nav.canGoForward());
}

QTEST_MAIN(NavigatorTests)

#include "navigator_tests.moc"
