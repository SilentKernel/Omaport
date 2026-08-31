#include <QSignalSpy>
#include <QTest>

#include <QUuid>

#include "keychain.h"

// The Secret Service round-trip, against the real service on the session bus.
//
// Everything here is filed under the `omaport-test` application attribute, so
// the suite can never read, overwrite or delete a credential the user's actual
// bookmarks depend on. It cleans up after itself either way.
class KeychainTests : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void storeLookupEraseRoundTrip();
    void anUnknownBookmarkIsEmptyNotAnError();
    void aStoredSecretIsScopedToItsBookmark();

private:
    // Skips the current test, with a reason, when no keyring answered.
    bool keyringOrSkip();

    Keychain *m_keychain = nullptr;
    QVector<QUuid> m_written;
};

void KeychainTests::init() {
    m_keychain = new Keychain(this);
    m_keychain->setApplication(QStringLiteral("omaport-test"));
    m_written.clear();
}

void KeychainTests::cleanup() {
    // Whatever the test did, nothing of ours is left in the user's keyring.
    for (const QUuid &id : std::as_const(m_written)) {
        QSignalSpy erasedSpy(m_keychain, &Keychain::erased);
        m_keychain->erase(id);
        erasedSpy.wait(5000);
    }
    delete m_keychain;
    m_keychain = nullptr;
}

bool KeychainTests::keyringOrSkip() {
    if (m_keychain->isAvailable())
        return true;
    // Not a failure: a machine with no Secret Service is a state Omaport
    // supports, it is simply not a state this test can prove anything in.
    return false;
}

void KeychainTests::storeLookupEraseRoundTrip() {
    if (!keyringOrSkip())
        QSKIP("no Secret Service is running on this session bus");

    const QUuid id = QUuid::createUuid();
    const QString secret = QStringLiteral("s3cr3t p@ss,word — with a colon: and a \"quote\"");

    QSignalSpy storedSpy(m_keychain, &Keychain::stored);
    m_keychain->store(id, QStringLiteral("omaport-test: round trip"), secret);
    QVERIFY(storedSpy.wait(10000));
    m_written.append(id);
    QVERIFY2(storedSpy.first().at(1).toBool(),
             qPrintable(storedSpy.first().at(2).toString()));

    QSignalSpy foundSpy(m_keychain, &Keychain::found);
    QSignalSpy failedSpy(m_keychain, &Keychain::lookupFailed);
    m_keychain->lookup(id);
    QVERIFY(foundSpy.wait(10000));
    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(foundSpy.first().at(0).value<QUuid>(), id);
    // Byte for byte, punctuation and all.
    QCOMPARE(foundSpy.first().at(1).toString(), secret);

    QSignalSpy erasedSpy(m_keychain, &Keychain::erased);
    m_keychain->erase(id);
    QVERIFY(erasedSpy.wait(10000));
    QVERIFY2(erasedSpy.first().at(1).toBool(),
             qPrintable(erasedSpy.first().at(2).toString()));
    m_written.removeAll(id);

    QSignalSpy afterSpy(m_keychain, &Keychain::found);
    m_keychain->lookup(id);
    QVERIFY(afterSpy.wait(10000));
    QVERIFY(afterSpy.first().at(1).toString().isEmpty());
}

void KeychainTests::anUnknownBookmarkIsEmptyNotAnError() {
    if (!keyringOrSkip())
        QSKIP("no Secret Service is running on this session bus");

    QSignalSpy foundSpy(m_keychain, &Keychain::found);
    QSignalSpy failedSpy(m_keychain, &Keychain::lookupFailed);

    // A bookmark saved without a password looks exactly like this, and it is
    // an ordinary answer, not something to raise a dialog about.
    m_keychain->lookup(QUuid::createUuid());
    QVERIFY(foundSpy.wait(10000));
    QVERIFY(foundSpy.first().at(1).toString().isEmpty());
    QVERIFY(failedSpy.isEmpty());
}

void KeychainTests::aStoredSecretIsScopedToItsBookmark() {
    if (!keyringOrSkip())
        QSKIP("no Secret Service is running on this session bus");

    const QUuid one = QUuid::createUuid();
    const QUuid two = QUuid::createUuid();

    QSignalSpy storedSpy(m_keychain, &Keychain::stored);
    m_keychain->store(one, QStringLiteral("omaport-test: one"), QStringLiteral("first"));
    QVERIFY(storedSpy.wait(10000));
    m_written.append(one);
    m_keychain->store(two, QStringLiteral("omaport-test: two"), QStringLiteral("second"));
    QVERIFY(storedSpy.wait(10000));
    m_written.append(two);

    // Uuids are never reused, so one bookmark's password can never be handed
    // to another.
    QSignalSpy foundSpy(m_keychain, &Keychain::found);
    m_keychain->lookup(one);
    QVERIFY(foundSpy.wait(10000));
    QCOMPARE(foundSpy.first().at(1).toString(), QStringLiteral("first"));

    foundSpy.clear();
    m_keychain->lookup(two);
    QVERIFY(foundSpy.wait(10000));
    QCOMPARE(foundSpy.first().at(1).toString(), QStringLiteral("second"));
}

QTEST_GUILESS_MAIN(KeychainTests)

#include "keychain_tests.moc"
