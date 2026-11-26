#pragma once

#include <QString>

#include <optional>

namespace icq::server {

struct TlsConfig {
    bool enabled = true;
    QString certPath;
    QString keyPath;
    int handshakeTimeoutMs = 10'000;
};

struct ServerConfig {
    QString host;
    quint16 port = 0;
    QString databasePath;
    QString filesRoot;
    TlsConfig tls;
    int maxConnections = 0;

    static ServerConfig defaults();
    static std::optional<ServerConfig> fromFile(const QString& path,
                                                QString* error = nullptr);
};

} // namespace icq::server
