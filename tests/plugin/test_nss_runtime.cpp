// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "paperbox_model.hpp"
#include "plugin/crypto/certificate_database.hpp"
#include "plugin/crypto/nss.hpp"
#include "plugin/crypto/nss_handles.hpp"
#include "plugin/crypto/nss_internal.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

#pragma push_macro("slots")
#undef slots
#include <pk11pub.h>
#pragma pop_macro("slots")

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include <unistd.h>

namespace {

class EnvironmentGuard {
public:
    explicit EnvironmentGuard(const char* name)
        : m_name(name)
        , m_wasSet(qEnvironmentVariableIsSet(name))
        , m_value(qgetenv(name))
    {
    }

    ~EnvironmentGuard()
    {
        if (m_wasSet)
            qputenv(m_name.constData(), m_value);
        else
            qunsetenv(m_name.constData());
    }

    EnvironmentGuard(const EnvironmentGuard&) = delete;
    EnvironmentGuard& operator=(const EnvironmentGuard&) = delete;

private:
    QByteArray m_name;
    bool m_wasSet;
    QByteArray m_value;
};

class PermissionGuard {
public:
    explicit PermissionGuard(const QString& directory)
        : m_directory(directory)
        , m_directoryPermissions(QFileInfo(directory).permissions())
    {
        const QFileInfoList files = QDir(directory).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
        for (const QFileInfo& file : files)
            m_files.emplace_back(file.filePath(), file.permissions());
    }

    ~PermissionGuard()
    {
        QFile::setPermissions(m_directory, m_directoryPermissions);
        for (const auto& [path, permissions] : m_files)
            QFile::setPermissions(path, permissions);
    }

    [[nodiscard]] bool makeReadOnly()
    {
        for (const auto& file : m_files) {
            if (!QFile::setPermissions(file.first, QFileDevice::ReadOwner))
                return false;
        }
        return QFile::setPermissions(m_directory, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    }

    PermissionGuard(const PermissionGuard&) = delete;
    PermissionGuard& operator=(const PermissionGuard&) = delete;

private:
    QString m_directory;
    QFile::Permissions m_directoryPermissions;
    std::vector<std::pair<QString, QFile::Permissions>> m_files;
};

bool runCommand(const QString& program, const QStringList& arguments)
{
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForStarted(10000)) {
        qWarning("%s could not start: %s", qPrintable(program), qPrintable(process.errorString()));
        process.kill();
        return false;
    }
    const bool succeeded =
        process.waitForFinished(60000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (!succeeded) {
        qWarning("%s failed: %s", qPrintable(program), qPrintable(process.readAllStandardError().trimmed()));
        process.kill();
    }
    return succeeded;
}

bool initializeEmptyDatabase(const QString& directory)
{
    return runCommand(QStringLiteral("certutil"),
                      { QStringLiteral("-N"),
                        QStringLiteral("-d"),
                        QStringLiteral("sql:") + directory,
                        QStringLiteral("--empty-password") });
}

} // namespace

class TestNssRuntime : public QObject {
    Q_OBJECT

private slots:

    void defaultPathSelection_data()
    {
        QTest::addColumn<bool>("environmentExists");
        QTest::addColumn<bool>("userExists");
        QTest::addColumn<bool>("systemExists");
        QTest::addColumn<QString>("expectedPath");

        QTest::newRow("environment") << true << true << true << QStringLiteral("environment");
        QTest::newRow("user") << false << true << true << QStringLiteral("user");
        QTest::newRow("system") << false << false << true << QStringLiteral("system");
        QTest::newRow("user fallback") << false << false << false << QStringLiteral("user");
    }

    void defaultPathSelection()
    {
        QFETCH(bool, environmentExists);
        QFETCH(bool, userExists);
        QFETCH(bool, systemExists);
        QFETCH(QString, expectedPath);

        QCOMPARE(::Mu::Plugin::Crypto::Internal::chooseNssDbPath(QStringLiteral("environment"),
                                                                 environmentExists,
                                                                 QStringLiteral("user"),
                                                                 userExists,
                                                                 QStringLiteral("system"),
                                                                 systemExists),
                 expectedPath);
    }

    void defaultFallbackMode()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        EnvironmentGuard home("HOME");
        EnvironmentGuard defaultDatabase("NSS_DEFAULT_DB");
        qputenv("HOME", root.path().toUtf8());
        qunsetenv("NSS_DEFAULT_DB");
        if (QDir::homePath() != root.path())
            QSKIP("Qt does not permit changing the home directory after application startup");
        if (QFileInfo(QStringLiteral("/etc/pki/nssdb")).isDir())
            QSKIP("the system NSS database takes precedence over the user fallback");

        const QString database = root.filePath(QStringLiteral(".pki/nssdb"));
        QCOMPARE(::Mu::Plugin::Crypto::defaultSystemNssDbPath(), database);
        // Selection alone must not touch the filesystem; the defaulted
        // initializeNss() owns creating the directory.
        QVERIFY(!QFileInfo(database).isDir());

        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QVERIFY(QFileInfo(database).isDir());
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), QFileInfo(database).canonicalFilePath());
    }

    void readWriteMode()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("certutil")).isEmpty())
            QSKIP("certutil is required for the NSS runtime test");

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("database"));
        QVERIFY(QDir().mkpath(database));
        QVERIFY(initializeEmptyDatabase(database));
        const QString alias = root.filePath(QStringLiteral("database-alias"));
        QVERIFY(QFile::link(database, alias));

        const QString canonicalDatabase = QFileInfo(database).canonicalFilePath();
        EnvironmentGuard environment("NSS_DEFAULT_DB");
        qputenv("NSS_DEFAULT_DB", (alias + QStringLiteral("/.")).toUtf8());
        QCOMPARE(::Mu::Plugin::Crypto::defaultSystemNssDbPath(), canonicalDatabase);
        qputenv("NSS_DEFAULT_DB", (QStringLiteral("sql:") + alias + QStringLiteral("/.")).toUtf8());
        QCOMPARE(::Mu::Plugin::Crypto::defaultSystemNssDbPath(), QStringLiteral("sql:") + canonicalDatabase);
        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssMode(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), canonicalDatabase);

        struct ActivePathCase {
            QString path;
            bool expected;
        };

        const std::array cases {
            ActivePathCase { database, true },
            ActivePathCase { QStringLiteral("sql:") + database, true },
            ActivePathCase { database + QStringLiteral("/."), true },
            ActivePathCase { alias, true },
            ActivePathCase { QStringLiteral("dbm:") + database, false },
            ActivePathCase { root.filePath(QStringLiteral("other")), false },
        };
        for (const auto& test : cases)
            QCOMPARE(::Mu::Plugin::Crypto::isNssDatabaseActive(test.path), test.expected);

        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(root.filePath(QStringLiteral("other"))),
                 ::Mu::Plugin::Crypto::NssRuntimeMode::Unavailable);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssMode(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), canonicalDatabase);

        QString error;
        QVERIFY(
            ::Mu::Plugin::Crypto::CertificateDatabase::listCertificates(root.filePath(QStringLiteral("other")), &error)
                .isEmpty());
        QVERIFY(error.contains(QStringLiteral("not active"), Qt::CaseInsensitive));
    }

    void readOnlyMode()
    {
        if (::geteuid() == 0)
            QSKIP("read-only NSS database permissions cannot be tested as root");
        if (QStandardPaths::findExecutable(QStringLiteral("certutil")).isEmpty())
            QSKIP("certutil is required for the NSS runtime test");

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("database"));
        QVERIFY(QDir().mkpath(database));
        QVERIFY(initializeEmptyDatabase(database));
        PermissionGuard permissions(database);
        QVERIFY(permissions.makeReadOnly());

        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(database), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadOnly);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssMode(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadOnly);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), QFileInfo(database).canonicalFilePath());

        QString error;
        QVERIFY(::Mu::Plugin::Crypto::CertificateDatabase::listCertificates(database, &error).isEmpty());
        QVERIFY2(error.isEmpty(), qPrintable(error));

        QVERIFY(!::Mu::Plugin::Crypto::CertificateDatabase::importCertificate(
            database, QByteArrayLiteral("not a certificate"), QStringLiteral("nickname"), &error));
        QVERIFY(error.contains(QStringLiteral("read-only"), Qt::CaseInsensitive));
        QVERIFY(!::Mu::Plugin::Crypto::CertificateDatabase::importTrustedSigner(
            database, QByteArrayLiteral("invalid"), QStringLiteral("signer"), &error));
        QVERIFY(error.contains(QStringLiteral("read-only"), Qt::CaseInsensitive));
        QVERIFY(!::Mu::Plugin::Crypto::CertificateDatabase::removeSignerTrust(database, { }, &error));
        QVERIFY(error.contains(QStringLiteral("read-only"), Qt::CaseInsensitive));
        QVERIFY(::Mu::Plugin::Crypto::CertificateDatabase::listTrustedSigners(database, &error).isEmpty());
        QVERIFY2(error.isEmpty(), qPrintable(error));

        const auto signingResult = paperbox::nss::makeSigningProvider({ })({ "nickname", { } });
        QCOMPARE(signingResult.result, ::Mu::Model::SigningResult::GenericError);
        QVERIFY(
            QString::fromStdString(signingResult.details).contains(QStringLiteral("writable"), Qt::CaseInsensitive));
        QVERIFY(::Mu::Plugin::Crypto::signingCertificates().isEmpty());
    }

    void noDbMode()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString missingDatabase = root.filePath(QStringLiteral("missing/database"));
        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(missingDatabase), ::Mu::Plugin::Crypto::NssRuntimeMode::NoDb);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssMode(), ::Mu::Plugin::Crypto::NssRuntimeMode::NoDb);
        QVERIFY(::Mu::Plugin::Crypto::activeNssDatabasePath().isEmpty());
        QVERIFY(!::Mu::Plugin::Crypto::isNssDatabaseActive(missingDatabase));

        QString error;
        QVERIFY(::Mu::Plugin::Crypto::CertificateDatabase::listCertificates(missingDatabase, &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("persistent"), Qt::CaseInsensitive));
        const auto signingResult = paperbox::nss::makeSigningProvider({ })({ "nickname", { } });
        QCOMPARE(signingResult.result, ::Mu::Model::SigningResult::GenericError);
        QVERIFY(
            QString::fromStdString(signingResult.details).contains(QStringLiteral("writable"), Qt::CaseInsensitive));
    }

    void freshDatabaseMode()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("missing/database"));
        QVERIFY(QDir().mkpath(database));
        QVERIFY(QFileInfo(database).isDir());

        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(QStringLiteral("sql:") + database),
                 ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssMode(), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), QFileInfo(database).canonicalFilePath());

        PK11SlotInfo* internalSlot = PK11_GetInternalKeySlot();
        QVERIFY(internalSlot);
        const bool needsUserInit = PK11_NeedUserInit(internalSlot);
        PK11_FreeSlot(internalSlot);
        QVERIFY(!needsUserInit);

        QString error;
        QVERIFY(::Mu::Plugin::Crypto::CertificateDatabase::listCertificates(database, &error).isEmpty());
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }

    void signingAuthenticationFailures()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("certutil")).isEmpty())
            QSKIP("certutil is required for the NSS authentication test");
        QTemporaryDir database;
        QVERIFY(database.isValid());
        QVERIFY(initializeEmptyDatabase(database.path()));
        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(database.path()), ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        using namespace ::Mu::Plugin::Crypto;
        CertificateDatabase::SelfSignedCertificateOptions options;
        options.nickname = QStringLiteral("authentication-test");
        options.commonName = QStringLiteral("Authentication Test");
        options.validFrom = QDateTime(QDate(2020, 1, 1), QTime(0, 0), QTimeZone::UTC);
        options.validUntil = QDateTime(QDate(2100, 1, 1), QTime(0, 0), QTimeZone::UTC);
        options.signingKey = CertificateDatabase::SigningKey::EcdsaP256;
        QString error;
        QVERIFY2(CertificateDatabase::createSelfSignedCertificate(database.path(), options, &error), qPrintable(error));
        std::array<std::uint8_t, 32> digest { };
        digest.fill(0x5a);
        const auto missing = paperbox::nss::makeSigningProvider({ })({ "missing-certificate", digest });
        QCOMPARE(missing.result, ::Mu::Model::SigningResult::KeyMissing);
        QVERIFY(missing.cms.empty());
        QVERIFY(!missing.details.empty());
        paperbox::nss::NssSlot slot(PK11_GetInternalKeySlot());
        QVERIFY(slot);
        // This runtime mode is a separate CTest process with its own database.
        // Changing the temporary token PIN cannot affect another test mode.
        QCOMPARE(PK11_ChangePW(slot.get(), "", "correct-test-pin"), SECSuccess);
        QCOMPARE(PK11_Logout(slot.get()), SECSuccess);
        QVERIFY(!PK11_IsLoggedIn(slot.get(), nullptr));
        const auto rejected =
            paperbox::nss::makeSigningProvider("wrong-test-pin")({ options.nickname.toStdString(), digest });
        QCOMPARE(rejected.result, ::Mu::Model::SigningResult::BadPassphrase);
        QVERIFY(rejected.cms.empty());
        QVERIFY(!rejected.details.contains("wrong-test-pin"));
        QVERIFY(!checkSigningCertificatePassword(options.nickname, QStringLiteral("wrong-test-pin")));
        // A correct token login restores signing after the failed attempts.
        QCOMPARE(PK11_CheckUserPassword(slot.get(), "correct-test-pin"), SECSuccess);
        QVERIFY(checkSigningCertificatePassword(options.nickname, QStringLiteral("correct-test-pin")));
        const auto signedDigest =
            paperbox::nss::makeSigningProvider("correct-test-pin")({ options.nickname.toStdString(), digest });
        QCOMPARE(signedDigest.result, ::Mu::Model::SigningResult::Success);
        QVERIFY(!signedDigest.cms.empty());
        QVERIFY(signedDigest.details.empty());

        // Reject the whole PIN even when the prefix matches an authenticated token.
        constexpr char pinWithNul[] = "correct-test-pin\0ignored";
        const std::string_view malformedPin(pinWithNul, sizeof(pinWithNul) - 1);
        QVERIFY(!paperbox::nss::checkSigningCertificatePassword(options.nickname.toStdString(), malformedPin));
        const auto rejectedNul =
            paperbox::nss::makeSigningProvider(malformedPin)({ options.nickname.toStdString(), digest });
        QCOMPARE(rejectedNul.result, ::Mu::Model::SigningResult::BadPassphrase);
        QVERIFY(rejectedNul.cms.empty());
    }

    void urlSchemeDatabasePath()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString database = root.filePath(QStringLiteral("database"));
        QVERIFY(QDir().mkpath(database));
        const QString canonicalDatabase = QFileInfo(database).canonicalFilePath();

        struct Case {
            const char* description;
            QString input;
            QString expected;
        };

        const std::array cases {
            Case { "plain path", database, QStringLiteral("sql:") + canonicalDatabase },
            Case { "file scheme", QStringLiteral("file:") + database, QStringLiteral("sql:") + canonicalDatabase },
            Case { "uppercase file scheme",
                   QStringLiteral("FILE:") + database,
                   QStringLiteral("sql:") + canonicalDatabase },
            Case { "file authority", QStringLiteral("file://") + database, QStringLiteral("sql:") + canonicalDatabase },
            Case { "sql scheme", QStringLiteral("sql:") + database, QStringLiteral("sql:") + canonicalDatabase },
            Case { "empty file url", QStringLiteral("file:"), QString { } },
            Case { "empty input", QStringLiteral("  "), QString { } },
        };

        for (const auto& test : cases)
            QVERIFY2(::Mu::Plugin::Crypto::Internal::canonicalNssDatabasePath(test.input) == test.expected,
                     qPrintable(QStringLiteral("%1: input \"%2\"").arg(test.description, test.input)));

        QCOMPARE(::Mu::Plugin::Crypto::initializeNss(QStringLiteral("file:") + database),
                 ::Mu::Plugin::Crypto::NssRuntimeMode::ReadWrite);
        QCOMPARE(::Mu::Plugin::Crypto::activeNssDatabasePath(), canonicalDatabase);
        QVERIFY(::Mu::Plugin::Crypto::isNssDatabaseActive(QStringLiteral("file:") + database));
    }
};

QTEST_GUILESS_MAIN(TestNssRuntime)

#include "test_nss_runtime.moc"
