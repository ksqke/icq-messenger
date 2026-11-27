#pragma once

#include <QString>

#include <optional>

namespace icq::server {

struct ServerConfig {
    QString host;
    quint16 port = 0;
    QString databasePath;
    QString filesRoot;
    int maxConnections = 0;

    static ServerConfig defaults();
    static std::optional<ServerConfig> fromFile(const QString& path,
                                                QString* error = nullptr);
};

} // namespace icq::server
