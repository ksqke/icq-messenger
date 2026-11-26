# TLS в MVP

TLS обязателен для всех соединений: и для control-пакетов, и для файлов.
Отдельного порта для файлов нет.

## Сертификаты

Для курсовой — самоподписанный сертификат с SAN для localhost:

```bash
mkdir -p certs
openssl req -x509 -newkey rsa:2048 -nodes \
  -keyout certs/server.key -out certs/server.crt -days 365 \
  -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
```

Скрипт положить в `tools/gen_certs.sh`. `certs/` добавить в `.gitignore`,
кроме, возможно, публичного `server.crt` для клиента.

## Сервер

Qt 6.4+ содержит `QSslServer`. Если версия ниже — `QTcpServer` +
`QSslSocket::startServerEncryption()` в `incomingConnection`.

```cpp
QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
cfg.setLocalCertificate(QSslCertificate::fromPath(certPath).value(0));
cfg.setPrivateKey(QSslKey(keyFile, QSsl::Rsa));
cfg.setProtocol(QSsl::TlsV1_2OrLater);
cfg.setPeerVerifyMode(QSslSocket::VerifyNone); // клиент не аутентифицируется сертификатом
```

`VerifyNone` на сервере допустим: клиент аутентифицируется через `auth.login`.
Клиентский сертификат (mTLS) в MVP не нужен.

Конфиг:

```json
{
  "port": 5555,
  "tls": {
    "cert": "certs/server.crt",
    "key": "certs/server.key",
    "min_version": "Tls1_2"
  }
}
```

Требования:

- TLS 1.2+, лучше 1.3.
- Таймаут рукопожатия 10 с; не завершилось — `abort()`.
- `sslErrors` логировать и закрывать соединение, не игнорировать.
- До завершения handshake не принимать JSON-кадры.
- Логировать версию TLS и cipher для отладки, но не секреты.

## Клиент

Клиент проверяет сертификат одним из двух способов.

### Вариант A: CA-файл (рекомендуется)

Клиент загружает `certs/server.crt` как доверенный CA:

```cpp
QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
cfg.setCaCertificates(QSslCertificate::fromPath(caPath));
cfg.setPeerVerifyMode(QSslSocket::VerifyPeer);
socket->setSslConfiguration(cfg);
socket->connectToHostEncrypted(host, port);
```

Так как в сертификате есть SAN `DNS:localhost,IP:127.0.0.1`, проверка имени
хоста работает без отключения верификации.

### Вариант B: fingerprint

Если CA распространять неудобно, в настройках клиента хранится SHA-256
отпечаток сертификата:

```bash
openssl x509 -in certs/server.crt -noout -fingerprint -sha256
```

Клиент выполняет handshake, в слот `encrypted` сравнивает
`QSslCertificate::digest(QCryptographicHash::Sha256)` с сохранённым значением
и только после совпадения отправляет `auth.login`. При несовпадении — `abort()`.
Для этого режима `VerifyPeer` можно не включать, но проверка отпечатка
обязательна. Это осознанный компромисс для курсовой.

Что нельзя делать:

- `QSslSocket::ignoreSslErrors()` без проверки.
- Отправлять пароль до проверки сертификата.
- Хранить пароль в настройках.

## Рукопожатие и протокол

```text
TCP connect
  -> TLS handshake (10 s timeout)
  -> certificate check
  -> auth.login
  -> ...
```

- При ошибке TLS клиент показывает понятное сообщение и не переподключается
  бесконечно.
- При `session.replaced` клиент не пытается снова логиниться.
- При обрыве TLS клиент переподключается с backoff, как и при обычном обрыве.

## Проверка

```bash
# Ручная проверка
openssl s_client -connect 127.0.0.1:5555 -CAfile certs/server.crt -servername localhost

# Отпечаток
openssl x509 -in certs/server.crt -noout -fingerprint -sha256
```

Негативные тесты:

- неверный CA;
- истёкший сертификат;
- несовпадение hostname;
- TLS 1.0/1.1;
- клиент без CA и без fingerprint.

## Ограничения MVP

- Самоподписанный сертификат нужно распространить на клиентские машины.
- Нет mTLS и отзыва сертификатов.
- TLS не заменяет хеширование паролей, rate limiting и проверку прав.
- Ротация сертификата требует обновить CA/fingerprint у клиентов.
- Для демо на нескольких машинах сертификат нужно перегенерировать с SAN
  реального хоста.
