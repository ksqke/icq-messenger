#include <QtTest>

#include <QSqlQuery>
#include <QTemporaryDir>

#include "icq/server/database.h"

using icq::server::Database;

class DatabaseTest : public QObject
{
    Q_OBJECT

private slots:
    void createsSchema();
    void enablesForeignKeys();
    void rejectsUnknownSchemaVersion();
};

void DatabaseTest::createsSchema()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));
    QVERIFY2(db.migrate(&error), qPrintable(error));

    QSqlQuery query(db.connection());
    QVERIFY(query.exec(QStringLiteral(
        "SELECT name FROM sqlite_master WHERE type='table' ORDER BY name")));

    QStringList tables;
    while (query.next()) {
        tables.append(query.value(0).toString());
    }

    const QStringList expected = {
        QStringLiteral("blocks"),
        QStringLiteral("contacts"),
        QStringLiteral("file_transfers"),
        QStringLiteral("messages"),
        QStringLiteral("users"),
    };

    for (const QString& table : expected) {
        QVERIFY2(tables.contains(table), qPrintable(table));
    }
}

void DatabaseTest::enablesForeignKeys()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));

    QSqlQuery query(db.connection());
    QVERIFY(query.exec(QStringLiteral("PRAGMA foreign_keys")));
    QVERIFY(query.next());
    QCOMPARE(query.value(0).toInt(), 1);
}

void DatabaseTest::rejectsUnknownSchemaVersion()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    Database db;
    QString error;
    QVERIFY2(db.open(dir.filePath(QStringLiteral("test.db")), &error),
             qPrintable(error));

    QSqlQuery query(db.connection());
    QVERIFY(query.exec(QStringLiteral("PRAGMA user_version = 99")));

    QVERIFY(!db.migrate(&error));
    QVERIFY(error.contains(QStringLiteral("99")));
}

QTEST_MAIN(DatabaseTest)

#include "tst_database.moc"
