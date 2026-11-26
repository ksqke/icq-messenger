#include "icq/server/database.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QUuid>

namespace icq::server {

namespace {

constexpr int kSchemaVersion = 1;

QStringList schemaStatements()
{
    return {
        QString::fromUtf8(R"sql(
CREATE TABLE IF NOT EXISTS users (
    id              INTEGER PRIMARY KEY AUTOINCREMENT,
    uin             INTEGER UNIQUE NOT NULL,
    password_hash   TEXT NOT NULL,
    salt            TEXT NOT NULL,
    kdf             TEXT NOT NULL DEFAULT 'pbkdf2-sha256',
    kdf_iterations  INTEGER NOT NULL DEFAULT 210000,
    nickname        TEXT NOT NULL,
    created_at      INTEGER NOT NULL,
    last_seen       INTEGER,
    last_status     TEXT NOT NULL DEFAULT 'offline'
        CHECK (last_status IN ('online','away','dnd','invisible','offline'))
)
)sql"),
        QString::fromUtf8(R"sql(
CREATE TABLE IF NOT EXISTS contacts (
    owner_id   INTEGER NOT NULL,
    contact_id INTEGER NOT NULL,
    alias      TEXT,
    added_at   INTEGER NOT NULL,
    updated_at INTEGER NOT NULL,
    PRIMARY KEY (owner_id, contact_id),
    FOREIGN KEY (owner_id)   REFERENCES users(id) ON DELETE CASCADE,
    FOREIGN KEY (contact_id) REFERENCES users(id) ON DELETE CASCADE,
    CHECK (owner_id <> contact_id)
)
)sql"),
        QString::fromUtf8(R"sql(
CREATE TABLE IF NOT EXISTS blocks (
    owner_id   INTEGER NOT NULL,
    blocked_id INTEGER NOT NULL,
    created_at INTEGER NOT NULL,
    PRIMARY KEY (owner_id, blocked_id),
    FOREIGN KEY (owner_id)   REFERENCES users(id) ON DELETE CASCADE,
    FOREIGN KEY (blocked_id) REFERENCES users(id) ON DELETE CASCADE,
    CHECK (owner_id <> blocked_id)
)
)sql"),
        QString::fromUtf8(R"sql(
CREATE TABLE IF NOT EXISTS file_transfers (
    id                INTEGER PRIMARY KEY AUTOINCREMENT,
    sender_id         INTEGER NOT NULL,
    receiver_id       INTEGER NOT NULL,
    client_msg_id     TEXT NOT NULL,
    filename          TEXT NOT NULL,
    size              INTEGER NOT NULL CHECK (size >= 0),
    mime              TEXT,
    sha256            TEXT NOT NULL,
    status            TEXT NOT NULL DEFAULT 'uploading'
        CHECK (status IN ('uploading','stored','accepted','downloading',
                          'completed','rejected','cancelled','failed','expired')),
    storage_path      TEXT,
    bytes_transferred INTEGER NOT NULL DEFAULT 0,
    created_at        INTEGER NOT NULL,
    updated_at        INTEGER NOT NULL,
    uploaded_at       INTEGER,
    expires_at        INTEGER,
    completed_at      INTEGER,
    error             TEXT,
    FOREIGN KEY (sender_id)   REFERENCES users(id),
    FOREIGN KEY (receiver_id) REFERENCES users(id),
    UNIQUE (sender_id, client_msg_id),
    CHECK (sender_id <> receiver_id)
)
)sql"),
        QString::fromUtf8(R"sql(
CREATE TABLE IF NOT EXISTS messages (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    sender_id     INTEGER NOT NULL,
    receiver_id   INTEGER NOT NULL,
    client_msg_id TEXT NOT NULL,
    body          TEXT,
    msg_type      TEXT NOT NULL DEFAULT 'text'
        CHECK (msg_type IN ('text','file')),
    file_id       INTEGER UNIQUE,
    sent_at       INTEGER NOT NULL,
    delivered_at  INTEGER,
    read_at       INTEGER,
    FOREIGN KEY (sender_id)   REFERENCES users(id),
    FOREIGN KEY (receiver_id) REFERENCES users(id),
    FOREIGN KEY (file_id)     REFERENCES file_transfers(id),
    UNIQUE (sender_id, client_msg_id),
    CHECK (sender_id <> receiver_id),
    CHECK (msg_type <> 'text' OR body IS NOT NULL),
    CHECK (msg_type <> 'file' OR file_id IS NOT NULL)
)
)sql"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_contacts_contact "
            "ON contacts(contact_id)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_blocks_blocked "
            "ON blocks(blocked_id)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_messages_offline "
            "ON messages(receiver_id, delivered_at) "
            "WHERE delivered_at IS NULL"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_messages_dialog "
            "ON messages(sender_id, receiver_id, id)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_messages_dialog_rev "
            "ON messages(receiver_id, sender_id, id)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_files_receiver_status "
            "ON file_transfers(receiver_id, status)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_files_sender_status "
            "ON file_transfers(sender_id, status)"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_files_expires "
            "ON file_transfers(expires_at)"),
    };
}

} // namespace

Database::Database() = default;

Database::~Database()
{
    close();
}

bool Database::open(const QString& path, QString* error)
{
    close();

    if (path != QLatin1String(":memory:")) {
        const QString directory = QFileInfo(path).absolutePath();
        if (!directory.isEmpty() && !QDir().mkpath(directory)) {
            if (error) {
                *error = QStringLiteral("cannot create database directory %1")
                             .arg(directory);
            }
            return false;
        }
    }

    m_connectionName = QStringLiteral("icq_server_%1")
                           .arg(QUuid::createUuid().toString(
                               QUuid::WithoutBraces));

    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                     m_connectionName);
    if (!m_db.isValid()) {
        if (error) {
            *error = QStringLiteral("SQLite driver is not available");
        }
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
        return false;
    }

    m_db.setDatabaseName(path);
    if (!m_db.open()) {
        if (error) {
            *error = QStringLiteral("cannot open database %1: %2")
                         .arg(path, m_db.lastError().text());
        }
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
        return false;
    }

    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral("PRAGMA foreign_keys = ON"))
        || !query.exec(QStringLiteral("PRAGMA busy_timeout = 5000"))
        || !query.exec(QStringLiteral("PRAGMA journal_mode = WAL"))
        || !query.exec(QStringLiteral("PRAGMA synchronous = NORMAL"))) {
        if (error) {
            *error = QStringLiteral("cannot configure SQLite: %1")
                         .arg(query.lastError().text());
        }
        close();
        return false;
    }

    return true;
}

void Database::close()
{
    if (!m_db.isValid()) {
        return;
    }

    if (m_db.isOpen()) {
        m_db.close();
    }

    m_db = QSqlDatabase();

    if (!m_connectionName.isEmpty()) {
        QSqlDatabase::removeDatabase(m_connectionName);
        m_connectionName.clear();
    }
}

bool Database::exec(const QString& sql, QString* error)
{
    QSqlQuery query(m_db);
    if (!query.exec(sql)) {
        if (error) {
            *error = QStringLiteral("SQL error: %1\n%2")
                         .arg(query.lastError().text(), sql.left(120));
        }
        return false;
    }
    return true;
}

bool Database::migrate(QString* error)
{
    QSqlQuery versionQuery(m_db);
    if (!versionQuery.exec(QStringLiteral("PRAGMA user_version"))
        || !versionQuery.next()) {
        if (error) {
            *error = QStringLiteral("cannot read schema version: %1")
                         .arg(versionQuery.lastError().text());
        }
        return false;
    }

    const int version = versionQuery.value(0).toInt();
    if (version == kSchemaVersion) {
        return true;
    }
    if (version != 0) {
        if (error) {
            *error = QStringLiteral("unsupported schema version %1")
                         .arg(version);
        }
        return false;
    }

    for (const QString& statement : schemaStatements()) {
        if (!exec(statement, error)) {
            return false;
        }
    }

    return exec(QStringLiteral("PRAGMA user_version = %1")
                    .arg(kSchemaVersion),
                error);
}

QSqlDatabase Database::connection() const
{
    return m_db;
}

bool Database::isOpen() const
{
    return m_db.isOpen();
}

} // namespace icq::server
