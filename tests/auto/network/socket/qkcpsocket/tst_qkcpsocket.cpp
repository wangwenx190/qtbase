// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtCore/qelapsedtimer.h>
#include <QtCore/qtimer.h>
#include <QtNetwork/QKcpSocket>
#include <QtNetwork/qnetworkdatagram.h>
#include <QtNetwork/qudpsocket.h>
#include <QtTest/qsignalspy.h>
#include <QtTest/qtest.h>

#if QT_CONFIG(dtls)
#  include <QtCore/qfile.h>
#  include <QtNetwork/qsslcertificate.h>
#  include <QtNetwork/qsslkey.h>
#endif

#include "ikcp.h"

#include <utility>

class tst_QKcpSocket : public QObject
{
    Q_OBJECT

private slots:
    void settings();
    void duplex_data();
    void duplex();
    void nativePeer_data();
    void nativePeer();
    void lossAndReordering();
    void backPressureAndReuse();
    void resumeAfterPausedReader();
    void nestedEventLoop();
#if QT_CONFIG(dtls)
    void encrypted_data();
    void encrypted();
#endif
};

static QByteArray sampleData(qsizetype size)
{
    QByteArray data(size, Qt::Uninitialized);
    for (qsizetype i = 0; i < size; ++i)
        data[i] = char((i * 13 + i / 1021) & 255);
    return data;
}

void tst_QKcpSocket::settings()
{
    QKcpSocket socket;
    QCOMPARE(socket.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(socket.isSequential());
    QVERIFY(!socket.isOpen());
    QCOMPARE(socket.mtu(), 1232);
    QCOMPARE(socket.sendWindowSize(), 256);
    QCOMPARE(socket.receiveWindowSize(), 256);
    QVERIFY(!socket.setMtu(255));
    QVERIFY(socket.setMtu(1400));
    QVERIFY(!socket.setWindowSizes(1024, 127));
    QVERIFY(socket.setWindowSizes(1024, 2048));

    QSignalSpy errors(&socket, &QKcpSocket::errorOccurred);
    QVERIFY(!socket.connectToHost(QHostAddress::Any, 45454));
    QCOMPARE(errors.size(), 1);
    QCOMPARE(socket.error(), QAbstractSocket::OperationError);
    QVERIFY(socket.bind(QHostAddress::LocalHost));
    QCOMPARE(socket.state(), QAbstractSocket::BoundState);
    QVERIFY(socket.localPort());
    QKcpSocket initiator;
    QVERIFY(initiator.connectToHost(QHostAddress::LocalHost, socket.localPort()));
    QVERIFY(initiator.localPort());
    QVERIFY(socket.acceptFromHost(QHostAddress::LocalHost, initiator.localPort()));
    QCOMPARE(socket.state(), QAbstractSocket::ConnectingState);
    QVERIFY(!socket.isOpen());
    QVERIFY(!socket.setMtu(1232));
    QVERIFY(!socket.setWindowSizes(128, 128));
    QTRY_VERIFY(initiator.isOpen());
    QCOMPARE(socket.state(), QAbstractSocket::ConnectedState);
    socket.close();
    QCOMPARE(socket.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(!socket.isOpen());
    QCOMPARE(socket.localPort(), quint16(0));
}

void tst_QKcpSocket::duplex_data()
{
    QTest::addColumn<QHostAddress>("address");
    QTest::newRow("IPv4") << QHostAddress(QHostAddress::LocalHost);
    QTest::newRow("IPv6") << QHostAddress(QHostAddress::LocalHostIPv6);
}

void tst_QKcpSocket::duplex()
{
    QFETCH(QHostAddress, address);
    QKcpSocket first;
    QKcpSocket second;
    if (!first.bind(address)) {
        if (address.protocol() == QAbstractSocket::IPv6Protocol)
            QSKIP("IPv6 loopback is not available");
        QFAIL(qPrintable(first.errorString()));
    }
    QVERIFY(second.bind(address));
    QSignalSpy firstConnected(&first, &QKcpSocket::connected);
    QVERIFY(second.acceptFromHost(address, first.localPort()));
    QVERIFY(first.connectToHost(address, second.localPort()));
    QTRY_COMPARE(firstConnected.size(), 1);
    QVERIFY(second.isOpen());

    QByteArray firstInput, secondInput;
    connect(&first, &QIODevice::readyRead, this, [&] { firstInput += first.readAll(); });
    connect(&second, &QIODevice::readyRead, this, [&] { secondInput += second.readAll(); });
    qint64 written = 0;
    connect(&first, &QIODevice::bytesWritten, this, [&](qint64 size) { written += size; });
    const QByteArray firstOutput = sampleData(1400000);
    const QByteArray secondOutput = sampleData(128001);
    QCOMPARE(first.write(firstOutput), firstOutput.size());
    QCOMPARE(second.write(secondOutput.first(100)), 100);
    QCOMPARE(second.write(secondOutput.sliced(100)), secondOutput.size() - 100);
    QTRY_COMPARE(secondInput, firstOutput);
    QTRY_COMPARE(firstInput, secondOutput);
    QCOMPARE(first.bytesToWrite(), 0);
    QCOMPARE(written, firstOutput.size());
}

void tst_QKcpSocket::nativePeer_data()
{
    QTest::addColumn<bool>("nativeInitiates");
    QTest::newRow("native-initiator") << true;
    QTest::newRow("native-responder") << false;
}

void tst_QKcpSocket::nativePeer()
{
    QFETCH(bool, nativeInitiates);
    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket qt;
    QUdpSocket udp;
    QVERIFY(qt.bind(loopback));
    QVERIFY(udp.bind(loopback));
    udp.connectToHost(loopback, qt.localPort());
    QCOMPARE(udp.state(), QAbstractSocket::ConnectedState);

    QElapsedTimer clock;
    clock.start();
    std::unique_ptr<ikcpcb, decltype(&ikcp_release)> native(nullptr, ikcp_release);
    const auto initialize = [&](quint32 id) {
        native.reset(ikcp_create(id, &udp));
        QVERIFY(native);
        ikcp_setoutput(native.get(), [](const char *bytes, int size, ikcpcb *, void *user) {
            return static_cast<QUdpSocket *>(user)->write(bytes, size) == size ? 0 : -1;
        });
        native->stream = 1;
    };

    QTimer timer;
    connect(&timer, &QTimer::timeout, this, [&] {
        if (native)
            ikcp_update(native.get(), IUINT32(clock.elapsed()));
    });
    connect(&udp, &QUdpSocket::readyRead, this, [&] {
        while (udp.hasPendingDatagrams()) {
            const auto payload = udp.receiveDatagram().data();
            if (!native) {
                QCOMPARE(payload.size(), 24); // Qt's standard, empty opening segment.
                initialize(ikcp_getconv(payload.constData()));
                QVERIFY(native);
            }
            QCOMPARE(ikcp_input(native.get(), payload.constData(), long(payload.size())), 0);
        }
    });

    timer.start(5);
    constexpr char nativeBytes[] = "native";
    if (nativeInitiates) {
        QVERIFY(qt.acceptFromHost(loopback, udp.localPort()));
        initialize(12345);
        QVERIFY(native);
        QCOMPARE(ikcp_send(native.get(), nativeBytes, 6), 6);
    } else {
        QVERIFY(qt.connectToHost(loopback, udp.localPort()));
    }
    QTRY_VERIFY(qt.isOpen());
    QVERIFY(native);
    if (!nativeInitiates) {
        char ignored;
        QCOMPARE(ikcp_recv(native.get(), &ignored, 0), 0);
        QCOMPARE(ikcp_send(native.get(), nativeBytes, 6), 6);
    }
    QTRY_COMPARE(qt.bytesAvailable(), 6);
    QCOMPARE(qt.readAll(), "native");

    QCOMPARE(qt.write("qt"), 2);
    QTRY_COMPARE(ikcp_peeksize(native.get()), 2);
    char buffer[2];
    QCOMPARE(ikcp_recv(native.get(), buffer, sizeof(buffer)), 2);
    QCOMPARE(QByteArrayView(buffer, sizeof(buffer)), QByteArrayView("qt"));
}

void tst_QKcpSocket::lossAndReordering()
{
    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket sender;
    QKcpSocket receiver;
    QUdpSocket relay;
    QUdpSocket unrelated;
    QVERIFY(sender.bind(loopback));
    QVERIFY(receiver.bind(loopback));
    QVERIFY(relay.bind(loopback));
    QVERIFY(unrelated.bind(loopback));
    const quint16 senderPort = sender.localPort();
    const quint16 receiverPort = receiver.localPort();
    QByteArray held;
    bool droppedOpening = false;
    bool droppedOpeningAck = false;
    bool allowOpening = false;
    bool forwardingData = false;
    int dataPackets = 0;
    QSignalSpy receiverConnected(&receiver, &QKcpSocket::connected);
    connect(&relay, &QUdpSocket::readyRead, this, [&] {
        while (relay.hasPendingDatagrams()) {
            const auto packet = relay.receiveDatagram();
            if (packet.senderPort() == receiverPort) {
                if (!std::exchange(droppedOpeningAck, true))
                    continue;
                relay.writeDatagram(packet.data(), loopback, senderPort);
            } else if (packet.senderPort() == senderPort) {
                if (!forwardingData) {
                    if (!std::exchange(droppedOpening, true)) {
                        unrelated.writeDatagram(packet.data(), loopback, receiverPort);
                        continue;
                    }
                    if (allowOpening)
                        relay.writeDatagram(packet.data(), loopback, receiverPort);
                    continue;
                }
                ++dataPackets;
                if (dataPackets == 1)
                    continue;
                if (dataPackets == 2) {
                    held = packet.data();
                    continue;
                }
                relay.writeDatagram(packet.data(), loopback, receiverPort);
                if (!held.isEmpty()) {
                    relay.writeDatagram(held, loopback, receiverPort);
                    held.clear();
                }
            }
        }
    });

    QVERIFY(receiver.acceptFromHost(loopback, relay.localPort()));
    QVERIFY(sender.connectToHost(loopback, relay.localPort()));
    QTRY_VERIFY(droppedOpening);
    QCOMPARE(receiverConnected.size(), 0);
    allowOpening = true;
    QTRY_VERIFY(sender.isOpen());
    QCOMPARE(receiverConnected.size(), 1);
    QVERIFY(droppedOpeningAck);
    QCOMPARE(receiver.bytesAvailable(), 0);
    forwardingData = true;
    QByteArray received;
    connect(&receiver, &QIODevice::readyRead, this, [&] { received += receiver.readAll(); });
    const QByteArray data = sampleData(150000);
    QCOMPARE(sender.write(data), data.size());
    QTRY_COMPARE(received, data);
    QVERIFY(dataPackets > 2);
}

void tst_QKcpSocket::backPressureAndReuse()
{
    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket sender;
    QKcpSocket receiver;
    QVERIFY(sender.bind(loopback));
    QVERIFY(receiver.bind(loopback));
    QVERIFY(receiver.acceptFromHost(loopback, sender.localPort()));
    QVERIFY(sender.connectToHost(loopback, receiver.localPort()));
    QTRY_VERIFY(sender.isOpen());
    const QByteArray data(5 * 1024 * 1024, 'x');
    QCOMPARE(sender.write(data), 4 * 1024 * 1024);
    QCOMPARE(sender.write("more"), 0);
    QCOMPARE(sender.bytesToWrite(), 4 * 1024 * 1024);
    // Close with data queued, then create a fresh conversation.

    sender.close();
    receiver.close();
    QCOMPARE(sender.bytesToWrite(), 0);
    QVERIFY(sender.bind(loopback));
    QVERIFY(receiver.bind(loopback));
    QVERIFY(receiver.acceptFromHost(loopback, sender.localPort()));
    QVERIFY(sender.connectToHost(loopback, receiver.localPort()));
    QTRY_VERIFY(sender.isOpen());
    QCOMPARE(sender.write("fresh"), 5);
    QTRY_COMPARE(receiver.bytesAvailable(), 5);
    QCOMPARE(receiver.readAll(), "fresh");
}

void tst_QKcpSocket::resumeAfterPausedReader()
{
    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket sender;
    QKcpSocket receiver;
    QVERIFY(sender.bind(loopback));
    QVERIFY(receiver.bind(loopback));
    QVERIFY(receiver.acceptFromHost(loopback, sender.localPort()));
    QVERIFY(sender.connectToHost(loopback, receiver.localPort()));
    QTRY_VERIFY(sender.isOpen());

    constexpr qsizetype readLimit = 1024 * 1024;
    const QByteArray data = sampleData(3 * readLimit);
    QCOMPARE(sender.write(data), data.size());
    QTRY_VERIFY(receiver.bytesAvailable() >= readLimit - receiver.mtu());
    QVERIFY(receiver.bytesAvailable() <= readLimit);
    QVERIFY(sender.bytesToWrite() > 0);

    QByteArray received = receiver.readAll();
    connect(&receiver, &QIODevice::readyRead, this, [&] { received += receiver.readAll(); });
    QTRY_COMPARE(received, data);
}

void tst_QKcpSocket::nestedEventLoop()
{
    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket sender;
    QKcpSocket receiver;
    QVERIFY(sender.bind(loopback));
    QVERIFY(receiver.bind(loopback));
    QVERIFY(receiver.acceptFromHost(loopback, sender.localPort()));
    QVERIFY(sender.connectToHost(loopback, receiver.localPort()));
    QTRY_VERIFY(sender.isOpen());

    QSignalSpy notifications(&receiver, &QIODevice::readyRead);
    connect(&receiver, &QIODevice::readyRead, this, [&] {
        if (notifications.size() != 1)
            return;
        QCOMPARE(receiver.readAll(), "first");
        QCOMPARE(sender.write("second"), 6);
        QTRY_COMPARE(receiver.bytesAvailable(), 6);
        QCOMPARE(notifications.size(), 1);
    });

    QCOMPARE(sender.write("first"), 5);
    QTRY_COMPARE(notifications.size(), 2);
    QCOMPARE(receiver.readAll(), "second");
}

#if QT_CONFIG(dtls)
void tst_QKcpSocket::encrypted_data()
{
    QTest::addColumn<bool>("validIdentity");
    QTest::newRow("verified-peer") << true;
    QTest::newRow("wrong-name") << false;
}

void tst_QKcpSocket::encrypted()
{
    QFETCH(bool, validIdentity);
    if (!QSslSocket::isProtocolSupported(QSsl::DtlsV1_2))
        QSKIP("The active TLS backend does not support DTLS");

    auto serverConfig = QSslConfiguration::defaultDtlsConfiguration();
    serverConfig.setPeerVerifyMode(QSslSocket::VerifyNone);
    serverConfig.setDtlsCookieVerificationEnabled(true);
    const auto certificates = QSslCertificate::fromPath(QStringLiteral(":/certs/bogus-server.crt"));
    QCOMPARE(certificates.size(), 1);
    serverConfig.setLocalCertificate(certificates.first());
    QFile key(QStringLiteral(":/certs/bogus-server.key"));
    QVERIFY(key.open(QIODevice::ReadOnly));
    serverConfig.setPrivateKey(QSslKey(&key, QSsl::Rsa));
    QVERIFY(!serverConfig.privateKey().isNull());

    auto clientConfig = QSslConfiguration::defaultDtlsConfiguration();
    clientConfig.setPeerVerifyMode(QSslSocket::VerifyPeer);
    clientConfig.setCaCertificates(QSslCertificate::fromPath(QStringLiteral(":/certs/bogus-ca.crt")));
    QCOMPARE(clientConfig.caCertificates().size(), 1);

    const QHostAddress loopback(QHostAddress::LocalHost);
    QKcpSocket server;
    QKcpSocket client;
    QUdpSocket relay;
    QVERIFY(server.bind(loopback));
    QVERIFY(client.bind(loopback));
    QVERIFY(relay.bind(loopback));
    const auto serverPort = server.localPort();
    const auto clientPort = client.localPort();
    const QByteArray marker = "known KCP application data that must not appear on the wire";
    bool sawPlaintext = false;
    bool droppedInitialHello = false;
    connect(&relay, &QUdpSocket::readyRead, this, [&] {
        while (relay.hasPendingDatagrams()) {
            const auto packet = relay.receiveDatagram();
            if (packet.senderPort() == clientPort) {
                if (validIdentity && !droppedInitialHello) {
                    droppedInitialHello = true;
                    continue;
                }
                sawPlaintext |= packet.data().contains(marker);
                relay.writeDatagram(packet.data(), loopback, serverPort);
            } else if (packet.senderPort() == serverPort) {
                relay.writeDatagram(packet.data(), loopback, clientPort);
            }
        }
    });
    QSignalSpy clientConnected(&client, &QKcpSocket::connected);
    QSignalSpy clientErrors(&client, &QKcpSocket::errorOccurred);
    QSignalSpy serverDisconnected(&server, &QKcpSocket::disconnected);

    QVERIFY(server.acceptFromHostEncrypted(loopback, relay.localPort(), serverConfig));
    const QString peerName = validIdentity ? QStringLiteral("Bogus Server") : QStringLiteral("wrong.example");
    QVERIFY(client.connectToHostEncrypted(loopback, relay.localPort(), clientConfig, peerName));
    QCOMPARE(client.state(), QAbstractSocket::ConnectingState);
    QVERIFY(!client.isOpen());
    if (!validIdentity) {
        QTRY_COMPARE(clientErrors.size(), 1);
        QCOMPARE(client.error(), QAbstractSocket::SslHandshakeFailedError);
        QCOMPARE(client.state(), QAbstractSocket::UnconnectedState);
        QVERIFY(clientConnected.isEmpty());
        QVERIFY(!client.isEncrypted());
        return;
    }

    QTRY_VERIFY2(client.isEncrypted() || !clientErrors.isEmpty(), qPrintable(client.errorString()));
    QVERIFY2(client.isEncrypted(), qPrintable(client.errorString()));
    QTRY_VERIFY(server.isEncrypted());
    QVERIFY(droppedInitialHello);
    QCOMPARE(clientConnected.size(), 1);
    QByteArray received;
    connect(&server, &QIODevice::readyRead, this, [&] { received += server.readAll(); });
    const auto payload = marker + sampleData(200000);
    QCOMPARE(client.write(payload), payload.size());
    QTRY_COMPARE(received, payload);
    QVERIFY(!sawPlaintext);
    client.close();
    QTRY_COMPARE(serverDisconnected.size(), 1);
    QVERIFY(!server.isEncrypted());
}
#endif

QTEST_GUILESS_MAIN(tst_QKcpSocket)

#include "tst_qkcpsocket.moc"
