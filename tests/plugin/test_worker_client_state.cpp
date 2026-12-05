// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QFile>
#include <QTest>

#include "plugin/worker_client.hpp"

using Mu::Plugin::WorkerClient;
using State = Mu::Plugin::WorkerClient::State;

class TestWorkerClientState : public QObject {
    Q_OBJECT

private Q_SLOTS:

    void initialStateIsStoppedAndNotOperational()
    {
        WorkerClient client;
        QCOMPARE(client.paperboxClient().state(), State::Stopped);
        QVERIFY(!client.operational());

        // Stopping an unstarted client is idempotent and keeps it gated.
        client.stop();
        QCOMPARE(client.paperboxClient().state(), State::Stopped);
        QVERIFY(!client.operational());
    }

    void committingASessionPublishesReady()
    {
        WorkerClient client;

        client.commitSessionReady();
        QCOMPARE(client.paperboxClient().state(), State::Ready);
        QVERIFY(client.operational());

        // A redundant commit leaves the session ready.
        client.commitSessionReady();
        QCOMPARE(client.paperboxClient().state(), State::Ready);
        QVERIFY(client.operational());
    }

    void failedSessionGatesOperationsUntilReadyIsCommitted()
    {
        WorkerClient client;
        client.commitSessionReady();
        QVERIFY(client.operational());

        client.commitSessionFailed();
        QCOMPARE(client.paperboxClient().state(), State::Failed);
        QVERIFY(!client.operational());

        // A newly committed session restores operational access.
        client.commitSessionReady();
        QCOMPARE(client.paperboxClient().state(), State::Ready);
        QVERIFY(client.operational());
    }

    void renderWithoutWorkerCompletes_data()
    {
        QTest::addColumn<int>("abortAfter");
        QTest::newRow("completion") << 0;
        QTest::newRow("already-cancelled") << 1;
        QTest::newRow("cancel-after-enqueue") << 2;
    }

    void renderWithoutWorkerCompletes()
    {
        QFETCH(int, abortAfter);
        WorkerClient client;
        int checks = 0;
        QVERIFY(client.render(0, 100, 100, { }, [&] { return abortAfter && ++checks >= abortAfter; }).isNull());
        QCOMPARE(client.paperboxClient().state(), State::Stopped);
        client.stop();
    }

    void opensEncryptedDocument_data()
    {
        QTest::addColumn<bool>("fromData");
        QTest::addColumn<QString>("password");
        QTest::newRow("path-needs-password") << false << QString();
        QTest::newRow("bytes-needs-password") << true << QString();
        QTest::newRow("path-with-password") << false << QStringLiteral("forms-test");
        QTest::newRow("bytes-with-password") << true << QStringLiteral("forms-test");
    }

    void opensEncryptedDocument()
    {
        QFETCH(bool, fromData);
        QFETCH(QString, password);
        WorkerClient client;
        QVERIFY(client.start(QStringLiteral(WORKER_BUILD_PATH)));
        const QString path = QStringLiteral(TEST_ENCRYPTED_PDF_PATH);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QList<WorkerClient::PageInfo> pages;
        pages.emplaceBack().number = -1;
        const auto opened =
            fromData ? client.openData(file.readAll(), password, pages) : client.open(path, password, pages);
        if (password.isEmpty()) {
            QVERIFY(!opened);
            QCOMPARE(opened.error().code, Mu::Model::ErrorCode::PasswordRequired);
            QCOMPARE(pages.size(), 1);
            QCOMPARE(pages.front().number, -1);
        } else {
            QVERIFY(opened.has_value());
            QVERIFY(!pages.isEmpty());
            QCOMPARE(pages.front().number, 0);
        }
    }

    void retainedFrameAndCancellation_data()
    {
        QTest::addColumn<QRect>("tile");
        QTest::newRow("full-page") << QRect();
        QTest::newRow("tile") << QRect(12, 16, 48, 32);
    }

    void retainedFrameAndCancellation()
    {
        QFETCH(QRect, tile);
        WorkerClient client;
        QVERIFY(client.start(QStringLiteral(WORKER_BUILD_PATH)));
        QList<WorkerClient::PageInfo> pages;
        QVERIFY(client.open(QStringLiteral(TEST_PDF_PATH), { }, pages).has_value());

        int checks = 0;
        QVERIFY(client.render(0, 128, 128, tile, [&] { return ++checks > 1; }).isNull());
        QVERIFY(checks >= 2);
        Mu::Model::RenderLinks links;
        const QImage frame = client.render(0, 128, 128, tile, { }, &links);
        QVERIFY(!frame.isNull());
        QCOMPARE(frame.size(), tile.isNull() ? QSize(128, 128) : tile.size());

        const QImage expected = frame.copy();
        client.stop();
        QCOMPARE(frame, expected);
    }
};

QTEST_GUILESS_MAIN(TestWorkerClientState)

#include "test_worker_client_state.moc"
