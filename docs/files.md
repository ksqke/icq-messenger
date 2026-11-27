# Файлы: store-and-forward

Сервер принимает файл, хранит его и отдаёт получателю, когда тот будет онлайн.
P2P и прямой relay не используются.

## Состояния

| Состояние | Кто устанавливает | Файл на диске | Переходы |
|---|---|---|---|
| `uploading` | `files.offer` | temp | `stored`, `failed`, `cancelled`, `expired` |
| `stored` | `files.upload_complete` | final | `accepted`, `rejected`, `cancelled`, `expired` |
| `accepted` | `files.accept` | final | `downloading`, `cancelled`, `expired` |
| `downloading` | первый `files.download_chunk` | final | `completed`, `failed`, `cancelled`, `expired` |
| `completed` | `files.download_complete` | удалён | — |
| `rejected` | `files.reject` | удалён | — |
| `cancelled` | `files.cancel` | удалён | — |
| `failed` | сервер | удалён | — |
| `expired` | cleanup | удалён | — |

Отправитель может отменить передачу до `completed`. Получатель может отклонить
только в `stored`; после начала скачивания — `files.cancel`.

## Загрузка

1. `files.offer {to_uin, client_msg_id, filename, size, mime, sha256}`.
   Сервер проверяет получателя, блокировки, размер, квоты, число активных
   передач. Создаёт `file_transfers` в состоянии `uploading`.
   Ответ: `{transfer_id, upload_expires_at, chunk_size}`.
2. `files.upload_chunk {transfer_id, offset, data}`.
   Только отправитель, только `uploading`, `offset == bytes_transferred`,
   декодированный размер не больше `chunk_size`.
   Сервер пишет в `tmp/<transfer_id>.part`, увеличивает `bytes_transferred`.
   Ответ: `{received}`.
3. `files.upload_complete {transfer_id, sha256}`.
   Сервер проверяет размер, считает SHA-256 по temp-файлу и сравнивает с
   присланным. При совпадении: flush, атомарный rename в `store/<transfer_id>`,
   статус `stored`, `uploaded_at`, `expires_at = now + 7d`.
   Создаётся сообщение `msg_type='file'` с `file_id`.
   Ответ: `{server_id, sent_at, status:"stored", expires_at}`.
   Событие `file.stored` отправителю; `message.new` получателю, если он онлайн.
4. Если получатель офлайн, сообщение попадает в offline-очередь и будет отдано
   после логина, уже со статусом `stored`.

Повтор `files.offer` с тем же `(sender_id, client_msg_id)` возвращает
существующую передачу. Повтор `files.upload_complete` при `stored` возвращает
существующий `server_id`.

Резюме загрузки: `files.status` отдаёт `bytes_transferred`; отправитель
продолжает с этого offset. После рестарта сервера незавершённые `uploading`
помечаются `failed`, temp-файлы удаляются — resume через рестарт не входит в MVP.

## Скачивание

1. Получатель видит файловое сообщение со статусом `stored`.
2. `files.accept {transfer_id}` → статус `accepted`, событие `file.accepted`
   отправителю. Ответ содержит метаданные и `chunk_size`.
3. `files.download_chunk {transfer_id, offset, max_len}`.
   Только получатель, статусы `accepted`/`downloading`, `offset < size`,
   `max_len <= chunk_size`. Сервер читает файл и возвращает `{data, eof}`.
   Первый чанк переводит передачу в `downloading`.
4. Получатель пишет во временный файл и считает SHA-256.
5. `files.download_complete {transfer_id, sha256}`.
   Сервер сравнивает хеш с сохранённым. При совпадении — `completed`,
   `completed_at`, файл удаляется, событие `file.completed` обеим сторонам.
   При несовпадении — ошибка `CHECKSUM_MISMATCH`, статус возвращается в
   `accepted`, файл остаётся для повторного скачивания.
6. `files.reject` — статус `rejected`, файл удаляется, событие отправителю.

Резюме скачивания: сервер не хранит прогресс по чанкам. Клиент сам знает размер
локального temp-файла и запрашивает с этого offset. После обрыва соединения
скачивание продолжается с того же места, пока не истёк `expires_at`.

## Схема

```sql
CREATE TABLE file_transfers (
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
);

CREATE INDEX idx_files_receiver_status ON file_transfers(receiver_id, status);
CREATE INDEX idx_files_sender_status   ON file_transfers(sender_id, status);
CREATE INDEX idx_files_expires         ON file_transfers(expires_at);
```

В `messages`:

```sql
file_id INTEGER UNIQUE,
CHECK (msg_type <> 'file' OR file_id IS NOT NULL)
```

Одна передача — не более одного сообщения.

## Хранилище

```text
data/
  files/
    tmp/<transfer_id>.part
    store/<transfer_id>
```

- Имя файла клиента никогда не используется в пути; только `transfer_id`.
- `storage_path` хранится относительным (`store/123`), чтобы можно было
  перенести корень.
- Права: каталоги `0700`, файлы `0600`.
- Запись: temp → flush → атомарный `QFile::rename` в `store/`.
- При старте: удалить orphan temp, `uploading` → `failed`, проверить наличие
  файлов у `stored/accepted/downloading`; отсутствующие → `failed`.

## Квоты и TTL

| Параметр | Значение |
|---|---|
| Максимальный размер файла | 50 MiB |
| Чанк | 64 KiB |
| Активные передачи на отправителя | 20 |
| Квота пользователя | 500 MiB (uploading/stored/accepted/downloading) |
| Глобальная квота | 10 GiB |
| TTL загрузки | 1 час |
| TTL хранения | 7 дней |
| Период cleanup | 10 минут |

Cleanup удаляет `expired`/`rejected`/`cancelled`/`failed` файлы, а также
`completed` (файл удаляется сразу после успешного скачивания). Метаданные
сообщений и передач остаются для истории.

## Ошибки

- `FILE_TOO_LARGE` — размер больше лимита.
- `QUOTA_EXCEEDED` — личная или глобальная квота.
- `STORAGE_ERROR` — нет места, ошибка записи/чтения.
- `TRANSFER_NOT_FOUND` — нет передачи или нет доступа.
- `TRANSFER_STATE` — недопустимый переход.
- `TRANSFER_LIMIT` — слишком много активных передач.
- `CHECKSUM_MISMATCH` — хеш не совпал.
- `FORBIDDEN` — не участник передачи.

## Краевые случаи

- Получатель офлайн: файл хранится, сообщение ждёт в offline-очереди.
- Отправитель оборвался при upload: temp и `bytes_transferred` сохраняются до
  TTL; клиент может продолжить с offset.
- Получатель оборвался при download: файл остаётся, клиент продолжает с
  локального offset.
- Рестарт сервера: `uploading` → `failed`; `downloading` → `accepted`;
  отсутствующие файлы → `failed`.
- Ошибка checksum при upload: temp удаляется, статус `failed`.
- Ошибка checksum при download: файл остаётся, статус `accepted`, клиент может
  повторить.
- Отмена: файл удаляется, обе стороны получают `file.cancelled`.
- Истечение TTL: файл удаляется, обе стороны получают `file.expired`.

## Безопасность

- Только отправитель загружает, только получатель скачивает.
- Путь формирует сервер, не клиент.
- SHA-256 проверяется на сервере при загрузке и при завершении скачивания.
- Размер и offset проверяются до чтения/записи.
- В MVP трафик не шифруется; файлы идут по тому же TCP-соединению.
- Сервер не исполняет и не открывает файлы, только хранит байты.
