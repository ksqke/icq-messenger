#include <QtTest>

#include "icq/server/password.h"

using icq::server::hashPassword;
using icq::server::verifyPassword;

class PasswordTest : public QObject
{
    Q_OBJECT

private slots:
    void hashAndVerify();
    void rejectsWrongPassword();
    void saltsAreUnique();
    void recordsIterations();
    void rejectsMalformedHash();
};

void PasswordTest::hashAndVerify()
{
    const auto hash = hashPassword(QStringLiteral("correct horse"), 1000);
    QVERIFY(hash.has_value());
    QCOMPARE(hash->iterations, 1000);
    QVERIFY(!hash->hashBase64.isEmpty());
    QVERIFY(!hash->saltBase64.isEmpty());
    QVERIFY(verifyPassword(QStringLiteral("correct horse"),
                           hash->hashBase64,
                           hash->saltBase64,
                           hash->iterations));
}

void PasswordTest::rejectsWrongPassword()
{
    const auto hash = hashPassword(QStringLiteral("correct horse"), 1000);
    QVERIFY(hash.has_value());
    QVERIFY(!verifyPassword(QStringLiteral("wrong horse"),
                            hash->hashBase64,
                            hash->saltBase64,
                            hash->iterations));
}

void PasswordTest::saltsAreUnique()
{
    const auto first = hashPassword(QStringLiteral("same password"), 1000);
    const auto second = hashPassword(QStringLiteral("same password"), 1000);
    QVERIFY(first.has_value());
    QVERIFY(second.has_value());
    QVERIFY(first->saltBase64 != second->saltBase64);
    QVERIFY(first->hashBase64 != second->hashBase64);
}

void PasswordTest::recordsIterations()
{
    const auto hash = hashPassword(QStringLiteral("password"), 2000);
    QVERIFY(hash.has_value());
    QCOMPARE(hash->iterations, 2000);
    QCOMPARE(hash->kdf, QStringLiteral("pbkdf2-sha256"));
}

void PasswordTest::rejectsMalformedHash()
{
    QVERIFY(!verifyPassword(QStringLiteral("password"),
                            QStringLiteral("not-base64"),
                            QStringLiteral("not-base64"),
                            1000));
}

QTEST_MAIN(PasswordTest)

#include "tst_password.moc"
