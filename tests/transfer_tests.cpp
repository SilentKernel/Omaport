// clazy:excludeall=lambda-in-connect
//
// Every connect() below captures a local by reference and then blocks in the
// same scope until the signal has arrived -- QTRY_VERIFY, or waitFor(). The
// lambda cannot outlive what it captured, but clazy cannot see the wait, so it
// warns on all of them. Capturing a pointer by value instead would silence it
// while changing nothing about the lifetime, which is worse than saying so
// here. Only this check is switched off, and only in this file.
#include <QSignalSpy>
#include <QTest>

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRandomGenerator>

#include <functional>

#include "listing.h"
#include "rcclient.h"
#include "rcdaemon.h"
#include "rctestserver.h"
#include "transfers.h"

namespace {
// Byte counts as qint64 from the start. Spelled out in plain int literals the
// product is computed in int and only then widened, which holds right up until
// a test wants a file over 2 GiB and silently gets a negative one.
constexpr qint64 KiB = 1024;
constexpr qint64 MiB = 1024 * KiB;
} // namespace

// The transfer queue, driven against a **real** `rclone rcd` moving **real**
// bytes between two temporary directories. Nothing is mocked: every assertion
// about a finished transfer is checked against the file on disk, by SHA-256,
// as well as against the model.
//
// Several cases need a transfer slow enough to observe. rclone's `--bwlimit` is
// a global token bucket — a per-call `_config` BwLimit is accepted and then
// ignored — so those tests throttle the daemon through `core/bwlimit` and put
// it back afterwards. The daemon is this suite's own, started in a
// QTemporaryDir, so the throttle cannot reach anything else.
class TransferTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanup();

    void speedsAndEtasReadTheWayAHumanWouldSayThem();
    void renamingPicksTheFirstFreeNumberedName();

    void downloadingAFileLandsItByteForByte();
    void aHiddenFileIsStillCopiedWhenTheFolderIsDownloaded();
    void aSelectionOfRowsGoesDownAsASingleBatch();
    void uploadingTheSameFileGoesBackTheOtherWay();
    void progressOnlyEverGoesUpAndEndsAtTheTotal();
    void fourRunAtOnceAndAllTenFinish();
    void theConcurrencyLimitIsWhateverThePreferenceSays();
    void cancellingStopsTheJobAndSaysSo();
    void aFailedTransferKeepsRcloneWordsAndTheQueueCarriesOn();
    void skipLeavesTheDestinationAloneAndOverwriteReplacesIt();
    void renamePolicyKeepsBothCopies();
    void theMemoryBackendRoundTripsToo();
    void oneNotificationFiresWhenTheQueueDrains();

private:
    // A model wired to the suite's daemon, with the prompt answered in advance
    // so a headless run never waits on a dialog.
    TransferModel *newModel(const QString &policy = QStringLiteral("overwrite"));
    static void writeRandomFile(const QString &path, qint64 bytes);
    static QByteArray sha256(const QString &path);
    // Spins the event loop until `done` or the timeout. Returns what `done`
    // last said, so a caller can QVERIFY it directly.
    static bool waitFor(const std::function<bool()> &done, int timeoutMs = 60000);
    static bool waitForState(TransferModel *model, int row, transfers::State state,
                             int timeoutMs = 60000);
    static bool waitForIdle(TransferModel *model, int timeoutMs = 120000);
    // rclone's global bandwidth limit, e.g. "1M" or "off". Synchronous.
    bool setBandwidth(const QString &rate);
    int runningRows(TransferModel *model) const;

    RcTestServer m_server;
    // Restored by cleanup() whether a test passed or threw, so one throttled
    // test can never leave the rest of the suite crawling.
    bool m_throttled = false;
    // Likewise for PATH: a test that prepends a stub directory records the
    // original here, and cleanup() puts it back even when the test bails out
    // early on a failed QVERIFY.
    QByteArray m_originalPath;
};

void TransferTests::initTestCase() {
    if (!RcTestServer::rcloneInstalled())
        QSKIP("rclone is not installed: install it to prove transfers against a real daemon");
    QVERIFY2(m_server.start(), qPrintable(m_server.error()));
}

void TransferTests::cleanup() {
    if (m_throttled)
        setBandwidth(QStringLiteral("off"));
    if (!m_originalPath.isNull()) {
        qputenv("PATH", m_originalPath);
        m_originalPath.clear();
    }
}

TransferModel *TransferTests::newModel(const QString &policy) {
    auto *model = new TransferModel(this);
    model->setClient(m_server.client());
    model->setDefaultPolicy(policy);
    return model;
}

void TransferTests::writeRandomFile(const QString &path, qint64 bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));

    // Incompressible and unique, so a destination that "matches" cannot be a
    // stale file from another test or a sparse block of zeroes.
    constexpr qint64 chunk = 64 * KiB;
    QByteArray buffer(chunk, Qt::Uninitialized);
    qint64 written = 0;
    while (written < bytes) {
        QRandomGenerator::global()->fillRange(reinterpret_cast<quint32 *>(buffer.data()),
                                              static_cast<qsizetype>(chunk / sizeof(quint32)));
        const qint64 take = qMin(chunk, bytes - written);
        QCOMPARE(file.write(buffer.constData(), take), take);
        written += take;
    }
    file.close();
}

QByteArray TransferTests::sha256(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) ? hash.result() : QByteArray();
}

bool TransferTests::waitFor(const std::function<bool()> &done, int timeoutMs) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

bool TransferTests::waitForState(TransferModel *model, int row, transfers::State state,
                                 int timeoutMs) {
    return waitFor([model, row, state] { return model->at(row).state == state; }, timeoutMs);
}

bool TransferTests::waitForIdle(TransferModel *model, int timeoutMs) {
    return waitFor([model] { return !model->isBusy(); }, timeoutMs);
}

bool TransferTests::setBandwidth(const QString &rate) {
    RcClient *client = m_server.client();
    if (!client)
        return false;

    bool answered = false;
    bool ok = false;
    RcCall *call = client->call(QStringLiteral("core/bwlimit"),
                                {{QStringLiteral("rate"), rate}});
    connect(call, &RcCall::finished, this, [&answered, &ok](const QJsonObject &) {
        answered = true;
        ok = true;
    });
    connect(call, &RcCall::failed, this, [&answered](const RcError &) { answered = true; });

    waitFor([&answered] { return answered; }, 10000);
    m_throttled = ok && rate != QLatin1String("off");
    return ok;
}

int TransferTests::runningRows(TransferModel *model) const {
    int running = 0;
    for (int row = 0; row < model->count(); ++row) {
        if (model->at(row).state == transfers::Running)
            ++running;
    }
    return running;
}

// ── Pure helpers ─────────────────────────────────────────────────────────────

void TransferTests::speedsAndEtasReadTheWayAHumanWouldSayThem() {
    QCOMPARE(transfers::humanSpeed(1500000), QStringLiteral("1.5 MB/s"));

    // Nothing measurable is rendered as nothing at all, never as "0 B/s" — a
    // transfer too fast for one poll interval has no rate, and saying it is
    // stalled would be a lie.
    QVERIFY(transfers::humanSpeed(0).isEmpty());
    QVERIFY(transfers::humanSpeed(-1).isEmpty());

    QCOMPARE(transfers::humanEta(41), QStringLiteral("0:41"));
    QCOMPARE(transfers::humanEta(62), QStringLiteral("1:02"));
    QCOMPARE(transfers::humanEta(3733), QStringLiteral("1:02:13"));
    QVERIFY(transfers::humanEta(-1).isEmpty());
}

void TransferTests::renamingPicksTheFirstFreeNumberedName() {
    const QStringList taken{QStringLiteral("report.txt"), QStringLiteral("report (1).txt")};

    QCOMPARE(transfers::availableName(QStringLiteral("free.txt"), taken, false),
             QStringLiteral("free.txt"));
    QCOMPARE(transfers::availableName(QStringLiteral("report.txt"), taken, false),
             QStringLiteral("report (2).txt"));
    // A folder has no extension to preserve, dot in the name or not.
    QCOMPARE(transfers::availableName(QStringLiteral("photos.2024"),
                                      {QStringLiteral("photos.2024")}, true),
             QStringLiteral("photos.2024 (1)"));
}

// ── Real bytes ───────────────────────────────────────────────────────────────

void TransferTests::downloadingAFileLandsItByteForByte() {
    const QString remote = m_server.makeDir(QStringLiteral("dl-remote"));
    const QString local = m_server.makeDir(QStringLiteral("dl-local"));
    const QString source = remote + QStringLiteral("/payload.bin");
    writeRandomFile(source, 5 * MiB);

    TransferModel *model = newModel();
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("payload.bin"),
                           QStringLiteral("payload.bin"), false, local);
    QCOMPARE(model->count(), 1);

    QVERIFY2(waitForState(model, 0, transfers::Complete),
             qPrintable(model->at(0).error));

    const QString destination = local + QStringLiteral("/payload.bin");
    QVERIFY(QFileInfo::exists(destination));
    QCOMPARE(QFileInfo(destination).size(), 5 * MiB);
    QCOMPARE(sha256(destination), sha256(source));

    // The bar ends full, not wherever the last stats sample happened to land.
    QCOMPARE(model->at(0).bytes, model->at(0).totalBytes);
    QVERIFY(model->at(0).error.isEmpty());
}

void TransferTests::aHiddenFileIsStillCopiedWhenTheFolderIsDownloaded() {
    // "Show hidden files" is a *view* filter and nothing else. A folder
    // downloaded while dotfiles are hidden must arrive whole — losing a remote
    // `.env` or `.htaccess` to a display preference is the kind of failure
    // nobody notices until it matters.
    const QString remote = m_server.makeDir(QStringLiteral("hidden-remote"));
    const QString local = m_server.makeDir(QStringLiteral("hidden-local"));
    QVERIFY(QDir(remote).mkpath(QStringLiteral("payload")));

    const QString visibleSource = remote + QStringLiteral("/payload/visible.bin");
    const QString hiddenSource = remote + QStringLiteral("/payload/.hidden.bin");
    writeRandomFile(visibleSource, 256 * KiB);
    writeRandomFile(hiddenSource, 256 * KiB);

    const QString fs = RcTestServer::localFs(remote);

    ListingModel listing;
    listing.setClient(m_server.client());
    listing.setShowHidden(false);

    const auto list = [&listing, &fs](const QString &path) {
        listing.load(fs, path);
        return waitFor([&listing] { return !listing.isLoading(); }, 30000)
               && listing.error().isEmpty();
    };

    // The precondition, asserted rather than assumed: without this the test
    // could pass with the filter quietly off and prove nothing at all.
    QVERIFY(list(QStringLiteral("payload")));
    QCOMPARE(listing.count(), 1);
    QCOMPARE(listing.totalCount(), 2);
    QCOMPARE(listing.hiddenCount(), 1);
    QCOMPARE(listing.rowOfName(QStringLiteral(".hidden.bin")), -1);

    // The folder is downloaded exactly the way the browser does it: the row's
    // own {path, name, isDir} map, through enqueueDownloads(). A directory
    // takes the sync/copy path, which is where a stray filter would land.
    QVERIFY(list(QString()));
    const int row = listing.rowOfName(QStringLiteral("payload"));
    QVERIFY(row >= 0);
    const QVariantMap entry = listing.get(row);
    QVERIFY(entry.value(QStringLiteral("isDir")).toBool());

    TransferModel *model = newModel();
    QVERIFY(!model->enqueueDownloads(fs, {entry}, local).isEmpty());
    QCOMPARE(model->count(), 1);
    QVERIFY2(waitForState(model, 0, transfers::Complete), qPrintable(model->at(0).error));

    // On disk, both files, byte for byte.
    const QString visibleCopy = local + QStringLiteral("/payload/visible.bin");
    const QString hiddenCopy = local + QStringLiteral("/payload/.hidden.bin");
    QVERIFY(QFileInfo::exists(visibleCopy));
    QVERIFY2(QFileInfo::exists(hiddenCopy),
             "the dotfile was left behind: the view filter reached the transfer");
    QCOMPARE(sha256(visibleCopy), sha256(visibleSource));
    QCOMPARE(sha256(hiddenCopy), sha256(hiddenSource));

    // And the other half of the distinction: the file is there, the view is
    // what hides it. Listing the destination with the filter still on shows
    // one row over two files.
    ListingModel destination;
    destination.setClient(m_server.client());
    destination.setShowHidden(false);
    destination.load(RcTestServer::localFs(local), QStringLiteral("payload"));
    QVERIFY(waitFor([&destination] { return !destination.isLoading(); }, 30000));
    QCOMPARE(destination.count(), 1);
    QCOMPARE(destination.hiddenCount(), 1);
    destination.setShowHidden(true);
    QCOMPARE(destination.count(), 2);
    QVERIFY(destination.rowOfName(QStringLiteral(".hidden.bin")) >= 0);
}

// A selection is downloaded as one batch, which is what makes the overwrite
// prompt one question about six files rather than six questions.
void TransferTests::aSelectionOfRowsGoesDownAsASingleBatch() {
    const QString remote = m_server.makeDir(QStringLiteral("batch-remote"));
    const QString local = m_server.makeDir(QStringLiteral("batch-local"));

    QVariantList entries;
    for (const char *name : {"one.bin", "two.bin", "three.bin"}) {
        const QString leaf = QString::fromLatin1(name);
        writeRandomFile(remote + QLatin1Char('/') + leaf, 64 * KiB);
        entries.append(QVariantMap{{QStringLiteral("path"), leaf},
                                   {QStringLiteral("name"), leaf},
                                   {QStringLiteral("isDir"), false}});
    }

    TransferModel *model = newModel();
    const QString batch =
        model->enqueueDownloads(RcTestServer::localFs(remote), entries, local);
    QVERIFY2(!batch.isEmpty(), "the selection queued nothing");
    QCOMPARE(model->count(), 3);

    // All three under one batch id — one prompt, one answer.
    QCOMPARE(model->batchIds(batch).size(), 3);

    QVERIFY(waitForIdle(model));
    for (const char *name : {"one.bin", "two.bin", "three.bin"}) {
        const QString leaf = QString::fromLatin1(name);
        const QString landed = local + QLatin1Char('/') + leaf;
        QVERIFY2(QFileInfo::exists(landed), qPrintable(leaf + QStringLiteral(" never landed")));
        QCOMPARE(sha256(landed), sha256(remote + QLatin1Char('/') + leaf));
    }
}

void TransferTests::uploadingTheSameFileGoesBackTheOtherWay() {
    const QString local = m_server.makeDir(QStringLiteral("ul-local"));
    const QString remote = m_server.makeDir(QStringLiteral("ul-remote"));
    const QString source = local + QStringLiteral("/payload.bin");
    writeRandomFile(source, 5 * MiB);

    TransferModel *model = newModel();
    model->enqueueUpload(source, RcTestServer::localFs(remote), QString());

    QVERIFY2(waitForState(model, 0, transfers::Complete), qPrintable(model->at(0).error));

    const QString destination = remote + QStringLiteral("/payload.bin");
    QVERIFY(QFileInfo::exists(destination));
    QCOMPARE(sha256(destination), sha256(source));
}

void TransferTests::progressOnlyEverGoesUpAndEndsAtTheTotal() {
    // Throttled, so the transfer lasts long enough for the 500 ms poll to take
    // several samples. At full local-disk speed it would finish inside one
    // tick and prove nothing about progress at all.
    QVERIFY(setBandwidth(QStringLiteral("4M")));

    const QString remote = m_server.makeDir(QStringLiteral("progress-remote"));
    const QString local = m_server.makeDir(QStringLiteral("progress-local"));
    writeRandomFile(remote + QStringLiteral("/stream.bin"), 8 * MiB);

    TransferModel *model = newModel();
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("stream.bin"),
                           QStringLiteral("stream.bin"), false, local);

    qint64 highest = 0;
    int samplesWithProgress = 0;
    QElapsedTimer timer;
    timer.start();
    while (model->at(0).state != transfers::Complete && timer.elapsed() < 60000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const qint64 bytes = model->at(0).bytes;
        QVERIFY2(bytes >= highest, "a progress bar walked backwards");
        if (bytes > highest)
            ++samplesWithProgress;
        highest = bytes;
    }

    QCOMPARE(model->at(0).state, transfers::Complete);
    // Not one sample, but several: this proves progress was actually observed
    // in flight rather than jumping from zero straight to done.
    QVERIFY2(samplesWithProgress >= 2,
             qPrintable(QStringLiteral("only %1 progress samples").arg(samplesWithProgress)));
    QCOMPARE(model->at(0).bytes, model->at(0).totalBytes);
    QCOMPARE(model->at(0).totalBytes, static_cast<qint64>(8 * MiB));

    QVERIFY(setBandwidth(QStringLiteral("off")));
}

void TransferTests::fourRunAtOnceAndAllTenFinish() {
    QVERIFY(setBandwidth(QStringLiteral("8M")));

    const QString remote = m_server.makeDir(QStringLiteral("queue-remote"));
    const QString local = m_server.makeDir(QStringLiteral("queue-local"));

    QVariantList entries;
    for (int n = 0; n < 10; ++n) {
        const QString name = QStringLiteral("file-%1.bin").arg(n);
        writeRandomFile(remote + QLatin1Char('/') + name, 1 * MiB);
        entries.append(QVariantMap{{QStringLiteral("path"), name},
                                   {QStringLiteral("name"), name},
                                   {QStringLiteral("isDir"), false}});
    }

    TransferModel *model = newModel();
    model->enqueueDownloads(RcTestServer::localFs(remote), entries, local);
    QCOMPARE(model->count(), 10);

    int highWater = 0;
    QElapsedTimer timer;
    timer.start();
    while (model->isBusy() && timer.elapsed() < 120000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        const int running = runningRows(model);
        highWater = qMax(highWater, running);
        QVERIFY2(running <= model->concurrencyLimit(),
                 qPrintable(QStringLiteral("%1 transfers running at once").arg(running)));
    }

    QVERIFY(!model->isBusy());
    // The limit has to actually bite: a queue that only ever ran one at a time
    // would satisfy "never more than four" and prove nothing.
    QVERIFY2(highWater > 1,
             qPrintable(QStringLiteral("never more than %1 ran at once").arg(highWater)));

    for (int row = 0; row < 10; ++row) {
        QVERIFY2(model->at(row).state == transfers::Complete,
                 qPrintable(QStringLiteral("row %1: %2").arg(row).arg(model->at(row).error)));
        const QString name = model->at(row).name;
        QCOMPARE(sha256(local + QLatin1Char('/') + name),
                 sha256(remote + QLatin1Char('/') + name));
    }

    QVERIFY(setBandwidth(QStringLiteral("off")));
}

void TransferTests::theConcurrencyLimitIsWhateverThePreferenceSays() {
    const QString remote = m_server.makeDir(QStringLiteral("limit-remote"));
    const QString local = m_server.makeDir(QStringLiteral("limit-local"));

    QVariantList entries;
    for (int n = 0; n < 6; ++n) {
        const QString name = QStringLiteral("file-%1.bin").arg(n);
        writeRandomFile(remote + QLatin1Char('/') + name, 512 * KiB);
        entries.append(QVariantMap{{QStringLiteral("path"), name},
                                   {QStringLiteral("name"), name},
                                   {QStringLiteral("isDir"), false}});
    }

    TransferModel *model = newModel();
    // Out of range in both directions: a hand-edited settings.json cannot
    // wedge the queue at zero or ask rclone for a hundred jobs.
    model->setConcurrencyLimit(0);
    QCOMPARE(model->concurrencyLimit(), TransferModel::MinConcurrency);
    model->setConcurrencyLimit(99);
    QCOMPARE(model->concurrencyLimit(), TransferModel::MaxConcurrency);

    model->setConcurrencyLimit(1);
    model->enqueueDownloads(RcTestServer::localFs(remote), entries, local);
    QCOMPARE(model->count(), 6);

    // One at a time means one at a time, all the way through.
    int highWater = 0;
    QElapsedTimer timer;
    timer.start();
    while (model->isBusy() && timer.elapsed() < 120000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        const int running = runningRows(model);
        highWater = qMax(highWater, running);
        QVERIFY2(running <= 1,
                 qPrintable(QStringLiteral("%1 transfers running at once").arg(running)));
    }
    QVERIFY(!model->isBusy());
    QCOMPARE(highWater, 1);
    for (int row = 0; row < 6; ++row) {
        QVERIFY2(model->at(row).state == transfers::Complete,
                 qPrintable(QStringLiteral("row %1: %2").arg(row).arg(model->at(row).error)));
    }
}

void TransferTests::cancellingStopsTheJobAndSaysSo() {
    QVERIFY(setBandwidth(QStringLiteral("1M")));

    const QString remote = m_server.makeDir(QStringLiteral("cancel-remote"));
    const QString local = m_server.makeDir(QStringLiteral("cancel-local"));
    writeRandomFile(remote + QStringLiteral("/large.bin"), 20 * MiB);

    TransferModel *model = newModel();
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("large.bin"),
                           QStringLiteral("large.bin"), false, local);

    // Mid-flight, not before it started: cancelling a job that does not exist
    // yet is a different code path, and not the one under test.
    QVERIFY(waitFor([model] { return model->at(0).bytes > 0; }, 30000));
    const qint64 jobId = model->at(0).jobId;
    QVERIFY(jobId != 0);

    model->cancel(0);

    QVERIFY2(waitForState(model, 0, transfers::Cancelled, 30000),
             qPrintable(QStringLiteral("state %1, error %2")
                                .arg(model->at(0).state).arg(model->at(0).error)));
    QVERIFY(!model->isBusy());
    // A cancelled row stays on screen, as Cyberduck's does, until it is cleared.
    QCOMPARE(model->count(), 1);

    // And the job really is gone from the daemon. rclone keeps finished ids in
    // job/list for its expiry window, so what settles it is that the id has
    // left `runningIds`.
    bool answered = false;
    bool stillRunning = true;
    RcCall *call = m_server.client()->call(QStringLiteral("job/list"), {});
    connect(call, &RcCall::finished, this, [&](const QJsonObject &result) {
        answered = true;
        stillRunning = false;
        const QJsonArray running = result.value(QStringLiteral("runningIds")).toArray();
        for (const auto &value : running) {
            if (static_cast<qint64>(value.toDouble()) == jobId)
                stillRunning = true;
        }
    });
    QVERIFY(waitFor([&answered] { return answered; }, 10000));
    QVERIFY2(!stillRunning, "the cancelled job is still running in rclone");

    QVERIFY(setBandwidth(QStringLiteral("off")));
}

void TransferTests::aFailedTransferKeepsRcloneWordsAndTheQueueCarriesOn() {
    const QString remote = m_server.makeDir(QStringLiteral("fail-remote"));
    const QString readOnly = m_server.makeDir(QStringLiteral("fail-readonly"));
    const QString writable = m_server.makeDir(QStringLiteral("fail-writable"));
    writeRandomFile(remote + QStringLiteral("/doomed.bin"), 256 * KiB);
    writeRandomFile(remote + QStringLiteral("/fine.bin"), 256 * KiB);

    QVERIFY(QFile::setPermissions(readOnly,
                                  QFileDevice::ReadOwner | QFileDevice::ExeOwner));

    TransferModel *model = newModel();
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("doomed.bin"),
                           QStringLiteral("doomed.bin"), false, readOnly);
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("fine.bin"),
                           QStringLiteral("fine.bin"), false, writable);

    QVERIFY(waitForIdle(model));

    QCOMPARE(model->at(0).state, transfers::Failed);
    // rclone's own words, verbatim — the row is the only place the user will
    // ever see why.
    QVERIFY2(!model->at(0).error.isEmpty(), "a failed transfer explained nothing");
    QVERIFY2(model->at(0).error.contains(QStringLiteral("permission"), Qt::CaseInsensitive),
             qPrintable(model->at(0).error));

    // The queue kept going: one failure is not a stop-the-world.
    QCOMPARE(model->at(1).state, transfers::Complete);
    QCOMPARE(sha256(writable + QStringLiteral("/fine.bin")),
             sha256(remote + QStringLiteral("/fine.bin")));

    QVERIFY(QFile::setPermissions(readOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                                    | QFileDevice::ExeOwner));
}

void TransferTests::skipLeavesTheDestinationAloneAndOverwriteReplacesIt() {
    const QString remote = m_server.makeDir(QStringLiteral("policy-remote"));
    const QString local = m_server.makeDir(QStringLiteral("policy-local"));
    const QString source = remote + QStringLiteral("/notes.txt");
    const QString destination = local + QStringLiteral("/notes.txt");

    QFile incoming(source);
    QVERIFY(incoming.open(QIODevice::WriteOnly));
    incoming.write("the new contents\n");
    incoming.close();

    const QByteArray existingBytes = "the contents already there\n";
    QFile existing(destination);
    QVERIFY(existing.open(QIODevice::WriteOnly));
    existing.write(existingBytes);
    existing.close();

    // Skip: rclone's own IgnoreExisting, so there is no window between our
    // check and its copy.
    TransferModel *skipping = newModel(QStringLiteral("skip"));
    skipping->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("notes.txt"),
                              QStringLiteral("notes.txt"), false, local);
    QVERIFY(waitForIdle(skipping));
    QCOMPARE(skipping->at(0).state, transfers::Complete);

    QFile after(destination);
    QVERIFY(after.open(QIODevice::ReadOnly));
    QCOMPARE(after.readAll(), existingBytes);
    after.close();

    TransferModel *overwriting = newModel(QStringLiteral("overwrite"));
    overwriting->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("notes.txt"),
                                 QStringLiteral("notes.txt"), false, local);
    QVERIFY(waitForIdle(overwriting));
    QCOMPARE(overwriting->at(0).state, transfers::Complete);
    QCOMPARE(sha256(destination), sha256(source));
}

void TransferTests::renamePolicyKeepsBothCopies() {
    const QString remote = m_server.makeDir(QStringLiteral("rename-remote"));
    const QString local = m_server.makeDir(QStringLiteral("rename-local"));
    writeRandomFile(remote + QStringLiteral("/photo.jpg"), 64 * KiB);

    QFile existing(local + QStringLiteral("/photo.jpg"));
    QVERIFY(existing.open(QIODevice::WriteOnly));
    existing.write("not the same file at all\n");
    existing.close();

    TransferModel *model = newModel(QStringLiteral("rename"));
    model->enqueueDownload(RcTestServer::localFs(remote), QStringLiteral("photo.jpg"),
                           QStringLiteral("photo.jpg"), false, local);
    QVERIFY(waitForIdle(model));
    QCOMPARE(model->at(0).state, transfers::Complete);

    // Both are there, and the extension came along so the renamed one still
    // opens as a JPEG.
    QCOMPARE(model->at(0).name, QStringLiteral("photo (1).jpg"));
    QVERIFY(QFileInfo::exists(local + QStringLiteral("/photo.jpg")));
    QCOMPARE(sha256(local + QStringLiteral("/photo (1).jpg")),
             sha256(remote + QStringLiteral("/photo.jpg")));
}

void TransferTests::theMemoryBackendRoundTripsToo() {
    const QString local = m_server.makeDir(QStringLiteral("memory-local"));
    const QString back = m_server.makeDir(QStringLiteral("memory-back"));
    const QString source = local + QStringLiteral("/through-memory.bin");
    writeRandomFile(source, 512 * KiB);

    // rclone's in-memory backend: no disk on the remote side at all, which is
    // as different from `:local:` as a backend gets without a network.
    const QString memory = QStringLiteral(":memory:bucket");

    TransferModel *up = newModel();
    up->enqueueUpload(source, memory, QStringLiteral("nested/dir"));
    QVERIFY2(waitForIdle(up), "the upload to :memory: never settled");
    QCOMPARE(up->at(0).state, transfers::Complete);

    TransferModel *down = newModel();
    down->enqueueDownload(memory, QStringLiteral("nested/dir/through-memory.bin"),
                          QStringLiteral("through-memory.bin"), false, back);
    QVERIFY(waitForIdle(down));
    QCOMPARE(down->at(0).state, transfers::Complete);

    QCOMPARE(sha256(back + QStringLiteral("/through-memory.bin")), sha256(source));
}

void TransferTests::oneNotificationFiresWhenTheQueueDrains() {
    // A stub earlier on PATH than any real omarchy-notification-send, writing a
    // line per invocation. This is the only way to prove the notification
    // without a compositor listening.
    const QString binDir = m_server.makeDir(QStringLiteral("stub-bin"));
    const QString marker = m_server.makeDir(QStringLiteral("stub-marker"))
                           + QStringLiteral("/calls.txt");
    const QString stub = binDir + QStringLiteral("/omarchy-notification-send");

    QFile script(stub);
    QVERIFY(script.open(QIODevice::WriteOnly));
    script.write(QStringLiteral("#!/bin/sh\necho \"$@\" >> %1\n").arg(marker).toUtf8());
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                  | QFileDevice::ExeOwner));

    m_originalPath = qgetenv("PATH");
    qputenv("PATH", binDir.toUtf8() + ':' + m_originalPath);

    const QString remote = m_server.makeDir(QStringLiteral("notify-remote"));
    const QString local = m_server.makeDir(QStringLiteral("notify-local"));
    QVariantList entries;
    for (int n = 0; n < 3; ++n) {
        const QString name = QStringLiteral("note-%1.bin").arg(n);
        writeRandomFile(remote + QLatin1Char('/') + name, 32 * KiB);
        entries.append(QVariantMap{{QStringLiteral("path"), name},
                                   {QStringLiteral("name"), name},
                                   {QStringLiteral("isDir"), false}});
    }

    TransferModel *model = newModel();
    QSignalSpy drained(model, &TransferModel::queueDrained);
    model->enqueueDownloads(RcTestServer::localFs(remote), entries, local);

    QVERIFY(waitForIdle(model));
    QVERIFY(waitFor([&drained] { return !drained.isEmpty(); }, 10000));

    // Three files, one batch, one notification — not one per file.
    QCOMPARE(drained.size(), 1);
    QCOMPARE(drained.first().at(0).toInt(), 3);
    QCOMPARE(drained.first().at(1).toInt(), 0);

    // startDetached() is asynchronous; the stub has to have actually run.
    // Wait for content, not for existence: the stub is `echo "$@" >> marker`,
    // and the shell creates the file when it opens it for append, before echo
    // writes a byte. Waiting on existence alone can win that race and read an
    // empty file.
    QVERIFY2(waitFor([&marker] { return QFileInfo(marker).size() > 0; }, 10000),
             "omarchy-notification-send was never invoked");
    QFile calls(marker);
    QVERIFY(calls.open(QIODevice::ReadOnly));
    const QList<QByteArray> lines = calls.readAll().trimmed().split('\n');
    QCOMPARE(lines.size(), 1);
    QVERIFY(!lines.first().isEmpty());
}

QTEST_MAIN(TransferTests)
#include "transfer_tests.moc"
