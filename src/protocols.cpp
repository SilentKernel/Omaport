#include "protocols.h"

namespace {

// The option names and labels almost every host-based backend shares. Spelled
// out here so each entry below reads as its differences from the norm.
Protocol hostBased(const QString &id, const QString &type, const QString &name, int port) {
    Protocol p;
    p.id = id;
    p.type = type;
    p.name = name;
    p.defaultPort = port;
    p.fields = Protocol::Host | Protocol::Port | Protocol::User | Protocol::Password
               | Protocol::Path;
    p.hostKey = QStringLiteral("host");
    p.hostLabel = QObject::tr("Server");
    p.userKey = QStringLiteral("user");
    p.userLabel = QObject::tr("Username");
    p.passKey = QStringLiteral("pass");
    p.passLabel = QObject::tr("Password");
    p.obscurePass = true;
    // Filesystem-shaped backends: rclone reports a mode for each entry, so the
    // Permissions column is worth its cost here.
    p.reportsPermissions = true;
    return p;
}

// An account/key pair: the shape Backblaze and Azure both use. Neither key is
// obscured — rclone stores them verbatim.
Protocol accountKeyBased(const QString &id, const QString &type, const QString &name,
                         const QString &accountLabel, const QString &keyLabel) {
    Protocol p;
    p.id = id;
    p.type = type;
    p.name = name;
    p.fields = Protocol::User | Protocol::Password | Protocol::Path;
    p.userKey = QStringLiteral("account");
    p.userLabel = accountLabel;
    p.passKey = QStringLiteral("key");
    p.passLabel = keyLabel;
    return p;
}

Protocol oauthEntry(const QString &id, const QString &type, const QString &name) {
    Protocol p;
    p.id = id;
    p.type = type;
    p.name = name;
    p.fields = Protocol::Path;
    p.kind = Protocol::OAuth;
    p.note = QObject::tr(
        "%1 signs you in through a browser. Omaport cannot do that yet: run "
        "`rclone config` in a terminal to create a remote, and a later version "
        "will adopt it here.")
                 .arg(name);
    return p;
}

QVector<Protocol> build() {
    QVector<Protocol> table;

    Protocol local;
    local.id = QStringLiteral("local");
    local.type = QStringLiteral("local");
    local.name = QObject::tr("Local disk");
    local.fields = Protocol::Path;
    local.kind = Protocol::Local;
    local.reportsPermissions = true;
    table.append(local);

    // SFTP is the one backend with three ways in: an ssh-agent, a key file, or
    // a password. The catalogue carries the key-file field so the dialog can
    // offer the choice without special-casing sftp.
    Protocol sftp = hostBased(QStringLiteral("sftp"), QStringLiteral("sftp"),
                              QObject::tr("SFTP (SSH)"), 22);
    sftp.fields |= Protocol::KeyFile;
    table.append(sftp);

    table.append(hostBased(QStringLiteral("ftp"), QStringLiteral("ftp"),
                           QObject::tr("FTP"), 21));

    // rclone reaches both FTP-over-TLS flavours through the one ftp backend,
    // so the difference lives entirely in these fixed options.
    Protocol ftps = hostBased(QStringLiteral("ftps"), QStringLiteral("ftp"),
                              QObject::tr("FTP-SSL (implicit)"), 990);
    ftps.fixed.insert(QStringLiteral("tls"), QStringLiteral("true"));
    table.append(ftps);

    Protocol ftpes = hostBased(QStringLiteral("ftpes"), QStringLiteral("ftp"),
                               QObject::tr("FTP-SSL (explicit)"), 21);
    ftpes.fixed.insert(QStringLiteral("explicit_tls"), QStringLiteral("true"));
    table.append(ftpes);

    // WebDAV addresses a whole URL rather than a host, and has no port of its
    // own — it is carried inside the URL.
    Protocol webdav = hostBased(QStringLiteral("webdav"), QStringLiteral("webdav"),
                                QObject::tr("WebDAV"), 0);
    webdav.fields = Protocol::Host | Protocol::User | Protocol::Password | Protocol::Path;
    webdav.hostKey = QStringLiteral("url");
    webdav.hostLabel = QObject::tr("Server URL");
    table.append(webdav);

    Protocol nextcloud = webdav;
    nextcloud.id = QStringLiteral("nextcloud");
    nextcloud.name = QObject::tr("Nextcloud");
    nextcloud.fixed.insert(QStringLiteral("vendor"), QStringLiteral("nextcloud"));
    table.append(nextcloud);

    Protocol owncloud = webdav;
    owncloud.id = QStringLiteral("owncloud");
    owncloud.name = QObject::tr("ownCloud");
    owncloud.fixed.insert(QStringLiteral("vendor"), QStringLiteral("owncloud"));
    table.append(owncloud);

    Protocol s3;
    s3.id = QStringLiteral("s3");
    s3.type = QStringLiteral("s3");
    s3.name = QObject::tr("Amazon S3 (and compatible)");
    s3.fields = Protocol::User | Protocol::Password | Protocol::Path | Protocol::Region
                | Protocol::Endpoint | Protocol::Provider;
    s3.userKey = QStringLiteral("access_key_id");
    s3.userLabel = QObject::tr("Access key ID");
    s3.passKey = QStringLiteral("secret_access_key");
    s3.passLabel = QObject::tr("Secret access key");
    table.append(s3);

    table.append(accountKeyBased(QStringLiteral("b2"), QStringLiteral("b2"),
                                 QObject::tr("Backblaze B2"), QObject::tr("Account ID"),
                                 QObject::tr("Application key")));

    table.append(accountKeyBased(QStringLiteral("azureblob"), QStringLiteral("azureblob"),
                                 QObject::tr("Azure Blob Storage"),
                                 QObject::tr("Storage account"), QObject::tr("Access key")));

    table.append(hostBased(QStringLiteral("smb"), QStringLiteral("smb"),
                           QObject::tr("SMB / CIFS"), 445));

    // Google Cloud Storage authenticates with a service-account JSON file
    // rather than a password. The file path is not a secret, so it lives in
    // options like any other setting.
    Protocol gcs;
    gcs.id = QStringLiteral("gcs");
    gcs.type = QStringLiteral("google cloud storage");
    gcs.name = QObject::tr("Google Cloud Storage");
    gcs.fields = Protocol::Path | Protocol::ServiceAccount;
    table.append(gcs);

    table.append(oauthEntry(QStringLiteral("drive"), QStringLiteral("drive"),
                            QObject::tr("Google Drive")));
    table.append(oauthEntry(QStringLiteral("dropbox"), QStringLiteral("dropbox"),
                            QObject::tr("Dropbox")));
    table.append(oauthEntry(QStringLiteral("onedrive"), QStringLiteral("onedrive"),
                            QObject::tr("Microsoft OneDrive")));

    return table;
}

} // namespace

QString Protocol::optionKey(Field field) {
    switch (field) {
    case Region:
        return QStringLiteral("region");
    case Endpoint:
        return QStringLiteral("endpoint");
    case Provider:
        return QStringLiteral("provider");
    case ServiceAccount:
        return QStringLiteral("service_account_file");
    case KeyFile:
        return QStringLiteral("key_file");
    default:
        return {};
    }
}

const QVector<Protocol> &protocols::all() {
    static const QVector<Protocol> table = build();
    return table;
}

const Protocol &protocols::byId(const QString &id) {
    static const Protocol unknown;
    for (const Protocol &protocol : all()) {
        if (protocol.id == id)
            return protocol;
    }
    return unknown;
}
