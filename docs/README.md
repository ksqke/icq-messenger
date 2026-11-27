# ICQ-like messenger

Курсовой проект: Qt 6 / C++17 / CMake. Монолитный сервер, клиент на Qt Widgets,
TCP, length-prefixed JSON, SQLite.

## Принятые решения

| # | Решение | Следствие |
|---|---|---|
| 1 | Одна сессия на пользователя, второй логин вытесняет первый | `session.replaced`, старый клиент не переподключается |
| 2 | Файлы хранятся на сервере до получения | upload/download, квоты, TTL, очистка |
| 3 | Контакты как в ICQ: односторонние, без accept | add/remove/block, presence по направленному списку |
| 4 | Файл — сообщение | `msg_type='file'`, `file_id`, карточка в истории |
| 5 | Время — epoch ms UTC | int64, сервер — источник времени |
| 6 | Открытый TCP в MVP | трафик не шифруется; TLS можно добавить позже |

## Документы

- [protocol.md](protocol.md) — конверт, методы, события, ошибки.
- [files.md](files.md) — store-and-forward файлы, состояния, квоты.
- [client.md](client.md) — клиент: окна, модели, передачи файлов.
- [demo.md](demo.md) — сценарий демонстрации на защите.

## MVP

- Регистрация, логин, логаут.
- Контакты: add/remove/block/unblock/alias.
- Presence: online/away/dnd/invisible/offline.
- Личные текстовые сообщения, offline-очередь.
- `delivered` / `read` ACK.
- Файлы: загрузка на сервер, хранение, скачивание получателем.
- ✅ Переподключение и outbox.
- Локальная история (кэш на диске).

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
└── docs/
```

Цели CMake: `icq_common` (static), `icq_server`, `icq_client`, `tests`.
Qt6: Core, Network, Sql, Widgets, Test. C++17, `AUTOMOC`.

## Сборка

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Запуск:

```bash
./build/server/icq_server --config server/config.example.json
./build/client/icq_client
```

Клиент по умолчанию подключается к `127.0.0.1:5555`; адрес и порт можно
изменить в окне входа.

Требуется CMake 3.21+ и Qt 6.5+.

## Этапы

1. ✅ `common`: конверт, кодек, лимиты, коды ошибок, unit-тесты на частичные кадры.
2. ✅ Транспорт: TCP-сервер, `QTcpSocket`, heartbeat и обработка обрывов.
3. ✅ БД + auth + сессии + heartbeat.
4. ✅ Контакты + presence + блокировки.
5. ✅ Сообщения online/offline + ACK + идемпотентность.
6. ✅ Файлы: upload → storage → download, checksum, квоты, очистка.
7. ✅ Клиент: GUI, контроллеры, файлы, outbox и reconnect.
8. 🚧 Локальная история, демо-сценарий и финальная документация.

## Критерии приёмки

- Два клиента регистрируются, логинятся, видят статусы друг друга.
- Add/remove/block работают, presence скрывается.
- Сообщение online доходит, тики меняются; offline доставляется после логина
  ровно один раз.
- Файл, отправленный офлайн-получателю, хранится на сервере и скачивается после
  его логина; SHA-256 совпадает.
- Рестарт сервера: клиент переподключается, история на месте.
- Битый пакет и обрыв соединения не роняют сервер.
- Второй логин вытесняет первый, старый клиент не зацикливается на reconnect.

## Риски

- Store-and-forward увеличивает объём MVP; не добавлять параллельные
  передачи и resume после рестарта сервера.
- SQLite — один писатель; для курсовой достаточно WAL и коротких транзакций.
- Открытый TCP: трафик не шифруется, это осознанное упрощение для MVP.
- Store-and-forward файлов требует места на диске; лимиты и cleanup
  ограничивают рост.
