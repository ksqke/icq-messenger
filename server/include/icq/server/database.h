#pragma once

#include <QSqlDatabase>
#include <QString>

namespace icq::server {

class Database
{
public:
    Database();
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const QString& path, QString* error = nullptr);
    void close();

    bool migrate(QString* error = nullptr);

    QSqlDatabase connection() const;
    bool isOpen() const;

private:
    bool exec(const QString& sql, QString* error);

    QString m_connectionName;
    QSqlDatabase m_db;
};

} // namespace icq::server
