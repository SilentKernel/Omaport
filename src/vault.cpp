#include "vault.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace {

constexpr int KeyBytes = 32;   // AES-256
constexpr int SaltBytes = 16;
constexpr int NonceBytes = 12; // What GCM is specified for
constexpr int TagBytes = 16;
constexpr int Iterations = 600000;
// The most PBKDF2 rounds we will spend on a file before its tag can be checked.
// The header is authenticated, but only *after* the key exists — so an
// attacker-supplied count is work done on trust, and twenty bytes of JSON must
// not be able to buy an unbounded amount of it.
//
// 16x the count we write, so no file of ours ever trips it and there is room to
// raise Iterations later; about 3.4s of CPU at this machine's measured rate, so
// the worst case is a pause rather than a hang. Max int32 would be 12 minutes.
constexpr int MaxIterations = 10000000;
constexpr int Version = 1;

const char *const FormatName = "omaport-bookmarks";
const char *const KdfName = "pbkdf2-sha256";
const char *const CipherName = "aes-256-gcm";

QString tr(const char *text) {
    return QCoreApplication::translate("vault", text);
}

// The AEAD's additional data: the header exactly as it will be written. Qt
// serialises object keys in sorted order, so this is the same bytes on both
// sides without anyone having to remember a field order.
QByteArray additionalData(const QJsonObject &header) {
    return QJsonDocument(header).toJson(QJsonDocument::Compact);
}

QByteArray randomBytes(int count) {
    QByteArray bytes(count, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char *>(bytes.data()), count) != 1)
        return {};
    return bytes;
}

// PBKDF2-HMAC-SHA256. The password is UTF-8, so a passphrase with an accent in
// it opens the same file on any machine.
QByteArray deriveKey(const QString &password, const QByteArray &salt, int iterations) {
    QByteArray key(KeyBytes, '\0');
    const QByteArray utf8 = password.toUtf8();
    if (PKCS5_PBKDF2_HMAC(utf8.constData(), utf8.size(),
                          reinterpret_cast<const unsigned char *>(salt.constData()),
                          salt.size(), iterations, EVP_sha256(), KeyBytes,
                          reinterpret_cast<unsigned char *>(key.data())) != 1)
        return {};
    return key;
}

// Frees the OpenSSL context however the function leaves, including on an early
// return from a failed step.
struct CipherContext {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    ~CipherContext() {
        if (ctx)
            EVP_CIPHER_CTX_free(ctx);
    }
    operator EVP_CIPHER_CTX *() const { return ctx; }
};

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

} // namespace

QString vault::format() { return QString::fromLatin1(FormatName); }

int vault::iterations() { return Iterations; }

QByteArray vault::seal(const QByteArray &plaintext, const QString &password, QString *error) {
    if (error)
        error->clear();
    // A file "protected" by an empty password protects nothing, and would be
    // the one mistake nobody notices until it matters.
    if (password.isEmpty()) {
        fail(error, tr("Choose a password: an export without one is plain text."));
        return {};
    }

    const QByteArray salt = randomBytes(SaltBytes);
    const QByteArray nonce = randomBytes(NonceBytes);
    if (salt.isEmpty() || nonce.isEmpty()) {
        fail(error, tr("This machine has no source of randomness to seal a file with."));
        return {};
    }

    const QByteArray key = deriveKey(password, salt, Iterations);
    if (key.isEmpty()) {
        fail(error, tr("The password could not be turned into a key."));
        return {};
    }

    QJsonObject header{
        {QStringLiteral("format"), QString::fromLatin1(FormatName)},
        {QStringLiteral("version"), Version},
        {QStringLiteral("kdf"), QString::fromLatin1(KdfName)},
        {QStringLiteral("iterations"), Iterations},
        {QStringLiteral("cipher"), QString::fromLatin1(CipherName)},
        {QStringLiteral("salt"), QString::fromLatin1(salt.toBase64())},
        {QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
    };
    const QByteArray aad = additionalData(header);

    CipherContext ctx;
    if (!ctx.ctx) {
        fail(error, tr("The encryption library would not start."));
        return {};
    }

    const auto bytesOf = [](const QByteArray &value) {
        return reinterpret_cast<const unsigned char *>(value.constData());
    };

    int length = 0;
    QByteArray cipherText(plaintext.size() + EVP_MAX_BLOCK_LENGTH, '\0');
    QByteArray tag(TagBytes, '\0');

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
            || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, NonceBytes, nullptr) != 1
            || EVP_EncryptInit_ex(ctx, nullptr, nullptr, bytesOf(key), bytesOf(nonce)) != 1
            || EVP_EncryptUpdate(ctx, nullptr, &length, bytesOf(aad), aad.size()) != 1) {
        fail(error, tr("The file could not be encrypted."));
        return {};
    }

    int written = 0;
    if (EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char *>(cipherText.data()), &length,
                          bytesOf(plaintext), plaintext.size()) != 1) {
        fail(error, tr("The file could not be encrypted."));
        return {};
    }
    written = length;
    if (EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(cipherText.data()) + written,
                            &length) != 1) {
        fail(error, tr("The file could not be encrypted."));
        return {};
    }
    written += length;
    cipherText.truncate(written);

    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, TagBytes, tag.data()) != 1) {
        fail(error, tr("The file could not be encrypted."));
        return {};
    }

    const QJsonObject envelope{
        {QStringLiteral("header"), header},
        {QStringLiteral("payload"), QString::fromLatin1(cipherText.toBase64())},
        {QStringLiteral("tag"), QString::fromLatin1(tag.toBase64())},
    };
    return QJsonDocument(envelope).toJson(QJsonDocument::Indented);
}

QByteArray vault::open(const QByteArray &file, const QString &password, QString *error) {
    if (error)
        error->clear();

    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(file, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        fail(error, tr("That file is not an Omaport export."));
        return {};
    }

    const QJsonObject envelope = document.object();
    const QJsonObject header = envelope.value(QStringLiteral("header")).toObject();
    if (header.value(QStringLiteral("format")).toString() != QString::fromLatin1(FormatName)) {
        fail(error, tr("That file is not an Omaport export."));
        return {};
    }
    // A file from a future version may use a cipher this build does not have.
    // Saying so is better than failing as though the password were wrong.
    if (header.value(QStringLiteral("version")).toInt() != Version
            || header.value(QStringLiteral("kdf")).toString() != QString::fromLatin1(KdfName)
            || header.value(QStringLiteral("cipher")).toString()
                    != QString::fromLatin1(CipherName)) {
        fail(error, tr("That export was written by a newer Omaport than this one."));
        return {};
    }

    const QByteArray salt = QByteArray::fromBase64(
        header.value(QStringLiteral("salt")).toString().toLatin1());
    const QByteArray nonce = QByteArray::fromBase64(
        header.value(QStringLiteral("nonce")).toString().toLatin1());
    const QByteArray cipherText = QByteArray::fromBase64(
        envelope.value(QStringLiteral("payload")).toString().toLatin1());
    const QByteArray tag = QByteArray::fromBase64(
        envelope.value(QStringLiteral("tag")).toString().toLatin1());
    const int rounds = header.value(QStringLiteral("iterations")).toInt();

    // An out-of-range work factor is either a damaged file or someone probing,
    // and it gets the same sentence as any other malformed header: neither
    // deserves to be told which of the two it managed to be.
    if (salt.size() != SaltBytes || nonce.size() != NonceBytes || tag.size() != TagBytes
            || rounds <= 0 || rounds > MaxIterations) {
        fail(error, tr("That export is damaged and cannot be opened."));
        return {};
    }

    const QByteArray key = deriveKey(password, salt, rounds);
    if (key.isEmpty()) {
        fail(error, tr("The password could not be turned into a key."));
        return {};
    }

    CipherContext ctx;
    if (!ctx.ctx) {
        fail(error, tr("The encryption library would not start."));
        return {};
    }

    const auto bytesOf = [](const QByteArray &value) {
        return reinterpret_cast<const unsigned char *>(value.constData());
    };
    // Verified against the header as it actually is, so an edited iteration
    // count or a swapped salt fails here rather than downgrading the file.
    const QByteArray aad = additionalData(header);

    int length = 0;
    QByteArray plaintext(cipherText.size() + EVP_MAX_BLOCK_LENGTH, '\0');

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
            || EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, NonceBytes, nullptr) != 1
            || EVP_DecryptInit_ex(ctx, nullptr, nullptr, bytesOf(key), bytesOf(nonce)) != 1
            || EVP_DecryptUpdate(ctx, nullptr, &length, bytesOf(aad), aad.size()) != 1) {
        fail(error, tr("That export is damaged and cannot be opened."));
        return {};
    }

    int written = 0;
    if (EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(plaintext.data()), &length,
                          bytesOf(cipherText), cipherText.size()) != 1) {
        fail(error, tr("That export is damaged and cannot be opened."));
        return {};
    }
    written = length;

    QByteArray verifyTag = tag;
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, TagBytes, verifyTag.data()) != 1) {
        fail(error, tr("That export is damaged and cannot be opened."));
        return {};
    }

    // The whole point: a wrong password and an altered file both land here, and
    // neither gets a single decrypted byte back.
    if (EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(plaintext.data()) + written,
                            &length) != 1) {
        fail(error, tr("That password does not open this file."));
        return {};
    }
    written += length;
    plaintext.truncate(written);
    return plaintext;
}
