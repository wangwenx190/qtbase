// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: BSD-3-Clause

#include <QKcpSocket>

//! [plain]
// The two peers know each other's UDP ports. Here they run on loopback.
auto *sender = new QKcpSocket(this);
auto *receiver = new QKcpSocket(this);
connect(sender, &QKcpSocket::connected, this, [sender] {
    sender->write("hello");
});
connect(receiver, &QIODevice::readyRead, this, [receiver] {
    const QByteArray bytes = receiver->readAll();
    // Append bytes to the application protocol's input buffer.
});

if (receiver->bind(QHostAddress::LocalHost, 45454)
    && sender->bind(QHostAddress::LocalHost, 45455)
    && receiver->acceptFromHost(QHostAddress::LocalHost, 45455)) {
    sender->connectToHost(QHostAddress::LocalHost, 45454);
}
//! [plain]

//! [dtls]
auto *encryptedSocket = new QKcpSocket(this);
auto config = QSslConfiguration::defaultDtlsConfiguration();
config.setPeerVerifyMode(QSslSocket::VerifyPeer);
// For a private CA, add its certificate to config before starting the handshake.
connect(encryptedSocket, &QKcpSocket::connected, this, [encryptedSocket] {
    encryptedSocket->write("hello over DTLS");
});
connect(encryptedSocket, &QKcpSocket::errorOccurred, this, [encryptedSocket] {
    qWarning() << encryptedSocket->errorString();
});
if (encryptedSocket->bind(QHostAddress::Any, clientPort)) {
    encryptedSocket->connectToHostEncrypted(peerAddress, peerPort, config,
                                            QStringLiteral("kcp.example.com"));
}
//! [dtls]

//! [dtls-server]
auto *serverSocket = new QKcpSocket(this);
auto serverConfig = QSslConfiguration::defaultDtlsConfiguration();
serverConfig.setLocalCertificate(serverCertificate);
serverConfig.setPrivateKey(serverKey);
// The peer's endpoint is already known, for example from authenticated signaling.
if (serverSocket->bind(QHostAddress::Any, serverPort)) {
    serverSocket->acceptFromHostEncrypted(peerAddress, peerPort, serverConfig);
}
//! [dtls-server]
