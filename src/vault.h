#pragma once

#include <QByteArray>
#include <QString>

// One password-protected file, and the two functions that make it.
//
// The export file carries real credentials, so nothing here is hand-rolled:
// the key comes from PBKDF2-HMAC-SHA256 and the bytes from AES-256-GCM, both
// out of OpenSSL's libcrypto. Omaport's job is the envelope around them.
//
// The file is JSON so it can be inspected — the KDF parameters, the salt and
// the nonce are readable, which is what lets a future version open a file this
// one wrote — while the payload itself is authenticated ciphertext. The header
// is the AEAD's additional data, so an edited iteration count or salt fails the
// tag rather than quietly weakening the file:
//
//   {"header": {"format":"omaport-bookmarks","version":1,"kdf":"pbkdf2-sha256",
//               "iterations":600000,"cipher":"aes-256-gcm",
//               "salt":"…base64…","nonce":"…base64…"},
//    "payload":"…base64…","tag":"…base64…"}
//
// A wrong password and a tampered file are the same event — a tag that does not
// verify — and both come back as a failure with nothing decrypted. There is no
// half-open state.
namespace vault {

// The format string every file this version writes carries, and the only one
// open() accepts.
QString format();
// The PBKDF2 work factor new files are written with. Existing files carry
// their own, so raising this never orphans a file.
int iterations();

// Seals `plaintext` under `password`, returning the whole file. Empty on
// failure, with `error` set to something a user can act on — an empty password
// is refused here rather than producing a file that protects nothing.
QByteArray seal(const QByteArray &plaintext, const QString &password,
                QString *error = nullptr);

// Opens a file seal() wrote. Empty on failure: a wrong password, a file that is
// not one of ours, or one that has been altered.
QByteArray open(const QByteArray &file, const QString &password,
                QString *error = nullptr);

} // namespace vault
