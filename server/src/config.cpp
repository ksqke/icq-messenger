#include "icq/server/config.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

namespace icq::server {

ServerConfig ServerConfig::defaults()
{
    ServerConfig config;
    config.host = QStringLiteral("0.0.0.0");
    config.port = 5555;
    config.databasePath = QStringLiteral("data/icq.db");
    config.filesRoot = QStringLiteral("data/files");
    config.tls.enabled = true;
    config.tls.certPath = QStringLiteral("certs/server.crt");
    config.tls.keyPath = QStringLiteral("certs/server.key");
    config.tls.handshakeTimeoutMs = 10'000;
    config.maxConnections = 1000;
    return config;
}

std::optional<ServerConfig> ServerConfig::fromFile(const QString& path,
                                                   QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("cannot open config %1: %2")
                         .arg(path, file.errorString());
        }
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument document =
        QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error) {
            *error = QStringLiteral("invalid config JSON at offset %1: %2")
                         .arg(parseError.offset)
                         .arg(parseError.errorString());
        }
        return std::nullopt;
    }
    if (!document.isObject()) {
        if (error) {
            *error = QStringLiteral("config root must be a JSON object");
        }
        return std::nullopt;
    }

    const QJsonObject root = document.object();
    ServerConfig config = defaults();

    if (root.contains(QStringLiteral("host"))) {
        config.host = root.value(QStringLiteral("host")).toString();
        if (config.host.isEmpty()) {
            config.host = QStringLiteral("0.0.0.0");
        }
    }

    if (root.contains(QStringLiteral("port"))) {
        const int port = root.value(QStringLiteral("port")).toInt(-1);
        if (port < 1 || port > 65535) {
            if (error) {
                *error = QStringLiteral("port must be in range 1..65535");
            }
            return std::nullopt;
        }
        config.port = static_cast<quint16>(port);
    }

    if (root.contains(QStringLiteral("database"))) {
        config.databasePath =
            root.value(QStringLiteral("database")).toString();
    }
    if (root.contains(QStringLiteral("files_root"))) {
        config.filesRoot = root.value(QStringLiteral("files_root")).toString();
    }

    if (root.contains(QStringLiteral("max_connections"))) {
        const int maxConnections =
            root.value(QStringLiteral("max_connections")).toInt(-1);
        if (maxConnections < 1) {
            if (error) {
                *error = QStringLiteral("max_connections must be positive");
            }
            return std::nullopt;
        }
        config.maxConnections = maxConnections;
    }

    if (root.contains(QStringLiteral("tls"))) {
        const QJsonObject tls = root.value(QStringLiteral("tls")).toObject();
        if (tls.contains(QStringLiteral("enabled"))) {
            config.tls.enabled = tls.value(QStringLiteral("enabled")).toBool();
        }
        if (tls.contains(QStringLiteral("cert"))) {
            config.tls.certPath = tls.value(QStringLiteral("cert")).toString();
        }
        if (tls.contains(QStringLiteral("key"))) {
            config.tls.keyPath = tls.value(QStringLiteral("key")).toString();
        }
        if (tls.contains(QStringLiteral("handshake_timeout_ms"))) {
            const int timeout =
                tls.value(QStringLiteral("handshake_timeout_ms")).toInt(-1);
            if (timeout < 1000) {
                if (error) {
                    *error = QStringLiteral(
                        "tls.handshake_timeout_ms must be at least 1000");
                }
                return std::nullopt;
            }
            config.tls.handshakeTimeoutMs = timeout;
        }
    }

    if (config.tls.enabled
        && (config.tls.certPath.isEmpty() || config.tls.keyPath.isEmpty())) {
        if (error) {
            *error = QStringLiteral(
                "tls.cert and tls.key are required when TLS is enabled");
        }
        return std::nullopt;
    }

    return config;
}

} // namespace icq::server
