# ICQ-like messenger

Курсовой проект: Qt 6 / C++17 / CMake. Монолитный сервер, клиент на Qt Widgets,
TCP + TLS, length-prefixed JSON, SQLite.

## Принятые решения

| # | Решение | Следствие |
|---|---|---|
| 1 | Одна сессия на пользователя, второй логин вытесняет первый | `session.replaced`, старый клиент не переподключается |
| 2 | Файлы хранятся на сервере до получения | upload/download, квоты, TTL, очистка |
| 3 | Контакты как в ICQ: односторонние, без accept | add/remove/block, presence по направленному списку |
| 4 | Файл — сообщение | `msg_type='file'`, `file_id`, карточка в истории |
| 5 | Время — epoch ms UTC | int64, сервер — источник времени |
| 6 | TLS в MVP | `QSslSocket`, самоподписанный сертификат, проверка на клиенте |

## Документы

- [protocol.md](protocol.md) — конверт, методы, события, ошибки.
- [files.md](files.md) — store-and-forward файлы, состояния, квоты.
- [tls.md](tls.md) — сертификаты, настройка, проверка.

## MVP

- Регистрация, логин, логаут.
- Контакты: add/remove/block/unblock/alias.
- Presence: online/away/dnd/invisible/offline.
- Личные текстовые сообщения, offline-очередь.
- `delivered` / `read` ACK.
- Файлы: загрузка на сервер, хранение, скачивание получателем.
- TLS на всех соединениях.
- Переподключение и outbox.
- Локальная история.

Опционально: typing indicator, аватары, поиск, групповые чаты, мультисессии,
резюме загрузки после рестарта сервера.

Вне scope: редактирование/удаление сообщений, E2E, push, voice/video, федерация.

## Структура

```text
icq/
├── CMakeLists.txt
├── common/      # envelope, codec, limits, errors
├── server/      # TcpServer, ClientConnection, Dispatcher,
│                # SessionManager, services, db, file storage
├── client/      # gui, controllers, network, models, db, services
├── tests/       # unit + integration
├── docs/
└── tools/       # генерация сертификатов
```

Цели CMake: `icq_common` (static), `icq_server`, `icq_client`, `tests`.
Qt6: Core, Network, Sql, Widgets, Test. C++17, `AUTOMOC`.

## Сборка

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Требуется CMake 3.21+ и Qt 6.5+.

## Этапы

1. `common`: конверт, кодек, лимиты, коды ошибок, unit-тесты на частичные кадры.
2. TLS-транспорт: сертификаты, `QSslSocket`, проверка на клиенте.
3. БД + auth + сессии + heartbeat.
4. Контакты + presence + блокировки.
5. Сообщения online/offline + ACK + идемпотентность.
6. Файлы: upload → storage → download, checksum, квоты, очистка.
7. Клиент: GUI, контроллеры, локальная БД, reconnect.
8. Тесты, логи, документация, демо.

## Критерии приёмки

- Два клиента регистрируются, логинятся, видят статусы друг друга.
- Add/remove/block работают, presence скрывается.
- Сообщение online доходит, тики меняются; offline доставляется после логина
  ровно один раз.
- Файл, отправленный офлайн-получателю, хранится на сервере и скачивается после
  его логина; SHA-256 совпадает.
- Рестарт сервера: клиент переподключается, история на месте.
- Битый пакет и неверный TLS-сертификат не роняют сервер.
- Второй логин вытесняет первый, старый клиент не зацикливается на reconnect.

## Риски

- Store-and-forward + TLS увеличивают объём MVP; не добавлять параллельные
  передачи и resume после рестарта сервера.
- SQLite — один писатель; для курсовой достаточно WAL и коротких транзакций.
- Самоподписанный сертификат требует распространения CA или fingerprint.
