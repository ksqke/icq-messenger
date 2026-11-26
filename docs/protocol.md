# Протокол

## Транспорт

- TCP + TLS 1.2+ (`QSslSocket` / `QSslServer`).
- Кадр: 4 байта длины big-endian + UTF-8 JSON.
- Максимальный кадр — 1 MiB. Проверять длину до `QJsonDocument::fromJson`.
- TLS-рукопожатие завершается до `auth.login`. Ошибка TLS — закрыть соединение.
- Клиент не отправляет учётные данные до успешной проверки сертификата.

## Конверт

```json
{ "v": 1, "type": "request",  "id": 42, "method": "messages.send", "payload": {} }
{ "v": 1, "type": "response", "id": 42, "ok": true,  "payload": {} }
{ "v": 1, "type": "response", "id": 42, "ok": false, "error": { "code": "AUTH_FAILED", "message": "..." } }
{ "v": 1, "type": "event",    "event": "message.new", "payload": {} }
```

- `id` — uint64, уникален в пределах соединения; сервер возвращает тот же `id`.
- Клиент отправляет только `request`.
- `v` — версия протокола; несовпадение — `UNSUPPORTED_VERSION` и закрытие.
- Ошибка в `error`: `code`, `message`, опционально `details`.

## Идентификаторы и время

- `uin` — int64, публичный идентификатор пользователя.
- `server_id` — int64, id сообщения.
- `transfer_id` — int64, id файловой передачи.
- `client_msg_id` — UUID v4 строкой, генерирует клиент.
- Время — epoch milliseconds UTC, int64, назначает сервер.
- Внутренний `users.id` наружу не отдаётся.

## Лимиты

| Параметр | Значение |
|---|---|
| Максимальный кадр | 1 MiB |
| Текст сообщения | 8 KiB UTF-8 |
| Никнейм / alias | 64 символа |
| Имя файла | 255 символов |
| Размер файла | 50 MiB |
| Чанк upload/download | 64 KiB сырых данных |
| Страница offline / history | 100 / 50 сообщений |
| Таймаут запроса | 10 с |
| Heartbeat | 30 с, разрыв после 90 с тишины |
| TTL загрузки файла | 1 час |
| TTL хранения файла | 7 дней |
| Квота пользователя | 500 MiB активных файлов |
| Глобальная квота | 10 GiB |
| Активных передач на пользователя | 20 |
| Rate limit | 20 req/s, burst 40 |

## Коды ошибок

`BAD_REQUEST`, `UNSUPPORTED_VERSION`, `METHOD_NOT_FOUND`, `AUTH_REQUIRED`,
`AUTH_FAILED`, `ALREADY_AUTHENTICATED`, `RATE_LIMITED`, `VALIDATION_FAILED`,
`USER_NOT_FOUND`, `CONTACT_NOT_FOUND`, `CONTACT_EXISTS`, `CANNOT_ADD_SELF`,
`BLOCKED`, `FORBIDDEN`, `MESSAGE_TOO_LARGE`, `FILE_TOO_LARGE`,
`QUOTA_EXCEEDED`, `STORAGE_ERROR`, `TRANSFER_NOT_FOUND`, `TRANSFER_STATE`,
`TRANSFER_LIMIT`, `CHECKSUM_MISMATCH`, `INTERNAL`.

`AUTH_FAILED` не различает «нет UIN» и «неверный пароль».

## Методы

| Метод | Запрос | Ответ |
|---|---|---|
| `auth.register` | `{password, nickname}` | `{uin, nickname, created_at}` |
| `auth.login` | `{uin, password, client?}` | `{profile, contacts, offline_count, server_time, limits}` |
| `auth.logout` | `{}` | `{}`, затем закрытие |
| `system.ping` | `{ts}` | `{ts, server_time}` |
| `users.lookup` | `{uin}` | `{uin, nickname, status, last_seen}` |
| `presence.set_status` | `{status}` | `{}` |
| `contacts.get` | `{}` | `{contacts:[...]}` |
| `contacts.add` | `{uin, alias?}` | `{contact}` |
| `contacts.remove` | `{uin}` | `{}` |
| `contacts.rename` | `{uin, alias}` | `{}` |
| `contacts.block` | `{uin}` | `{}` |
| `contacts.unblock` | `{uin}` | `{}` |
| `messages.send` | `{to_uin, client_msg_id, body}` | `{server_id, sent_at}` |
| `messages.offline` | `{after_id?, limit?}` | `{messages, has_more}` |
| `messages.history` | `{peer_uin, before_id?, limit?}` | `{messages, has_more}` |
| `messages.delivered` | `{server_ids:[...]}` | `{}` |
| `messages.read` | `{peer_uin, up_to_server_id}` | `{updated}` |
| `files.offer` | `{to_uin, client_msg_id, filename, size, mime, sha256}` | `{transfer_id, upload_expires_at, chunk_size}` |
| `files.upload_chunk` | `{transfer_id, offset, data}` | `{received}` |
| `files.upload_complete` | `{transfer_id, sha256}` | `{server_id, sent_at, status, expires_at}` |
| `files.accept` | `{transfer_id}` | `{filename, size, mime, sha256, chunk_size}` |
| `files.download_chunk` | `{transfer_id, offset, max_len}` | `{data, eof}` |
| `files.download_complete` | `{transfer_id, sha256}` | `{status}` |
| `files.reject` | `{transfer_id, reason?}` | `{}` |
| `files.cancel` | `{transfer_id, reason?}` | `{}` |
| `files.status` | `{transfer_id}` | `{transfer}` |

`messages.offline` — старые сначала (`ORDER BY id ASC`), курсор `after_id`.
`messages.history` — новые сначала (`ORDER BY id DESC`), курсор `before_id`.

## События

| Событие | Payload |
|---|---|
| `presence.update` | `{uin, status, last_seen}` |
| `message.new` | `{message}` |
| `message.delivered` | `{peer_uin, items:[{server_id, client_msg_id}], delivered_at}` |
| `message.read` | `{peer_uin, up_to_server_id, read_at}` |
| `file.stored` | `{transfer_id}` — отправителю |
| `file.accepted` | `{transfer_id}` — отправителю |
| `file.rejected` | `{transfer_id, reason?}` — отправителю |
| `file.completed` | `{transfer_id}` — обеим сторонам |
| `file.failed` | `{transfer_id, code, message}` — обеим сторонам |
| `file.cancelled` | `{transfer_id, by_uin, reason?}` — обеим сторонам |
| `file.expired` | `{transfer_id}` — обеим сторонам |
| `session.replaced` | `{reason}` — вытесненной сессии |
| `error` | только асинхронные ошибки, не связанные с запросом |

`message.delivered` содержит `client_msg_id`, потому что событие может прийти
отправителю раньше ответа на `messages.send`.

## Объекты

```json
// contact
{ "uin": 123456, "nickname": "Alice", "alias": null,
  "status": "online", "last_seen": 1760000000000, "is_blocked": false }

// message
{ "server_id": 1001, "from_uin": 123456, "to_uin": 654321,
  "client_msg_id": "uuid", "body": "hi", "msg_type": "text",
  "sent_at": 1760000000000, "delivered_at": null, "read_at": null,
  "file": null }

// file
{ "transfer_id": 77, "filename": "doc.pdf", "size": 1048576,
  "mime": "application/pdf", "sha256": "...", "status": "stored",
  "created_at": 1760000000000, "expires_at": 1760604800000 }
```

Для файлового сообщения `msg_type="file"`, `body=null`, `file` заполнен.
`message.new` для файла отправляется только после успешной загрузки на сервер,
то есть при `file.status="stored"`.

## Сценарий логина

1. TLS-соединение, проверка сертификата.
2. `auth.login`.
3. Сервер проверяет пароль и создаёт сессию. Если пользователь уже онлайн —
   старому соединению уходит `session.replaced`, оно закрывается.
4. `auth.ok`: профиль, контакты, `offline_count`, `server_time`, лимиты.
5. Рассылка `presence.update(online)` контактам.
6. Клиент запрашивает `messages.offline` страницами, сохраняет, отправляет
   `messages.delivered`.

## Сценарий сообщения

1. Клиент создаёт локальную запись `sending`, кладёт в `outbox`.
2. `messages.send`.
3. Сервер проверяет получателя и блокировки, вставляет сообщение в транзакции.
   При повторе `(sender_id, client_msg_id)` возвращает существующий `server_id`.
4. Ответ `{server_id, sent_at}`; при онлайне получателя — `message.new`.
5. Получатель сохраняет и отправляет `messages.delivered`.
6. Сервер ставит `delivered_at`, отправляет отправителю `message.delivered`.
7. При открытии чата получатель отправляет `messages.read`.

## Правила авторизации

- `from_uin` никогда не берётся из запроса — только из сессии.
- Пользователь работает только со своими контактами, сообщениями и передачами.
- Файлы: upload — только отправитель, download — только получатель.
- Блокировка в любую сторону запрещает сообщения, файлы и скрывает presence.
- `invisible` для других выглядит как `offline`; сам пользователь видит свой статус.
