// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

#ifndef QKCPSOCKET_H
#define QKCPSOCKET_H

#include <QtNetwork/qabstractsocket.h>
#include <QtNetwork/qhostaddress.h>
#include <QtNetwork/qtnetworkglobal.h>

#if QT_CONFIG(dtls)
#  include <QtNetwork/qsslconfiguration.h>
#endif

#include <memory>

QT_BEGIN_NAMESPACE

#if QT_CONFIG(udpsocket)

class QKcpSocketPrivate;

class Q_NETWORK_EXPORT QKcpSocket : public QIODevice
{
    Q_OBJECT
    Q_PROPERTY(QAbstractSocket::SocketState state READ state NOTIFY stateChanged)

public:
    explicit QKcpSocket(QObject *parent = nullptr);
    ~QKcpSocket() override;

    bool bind(const QHostAddress &address = QHostAddress(QHostAddress::Any), quint16 port = 0,
              QAbstractSocket::BindMode mode = QAbstractSocket::DefaultForPlatform);
    bool connectToHost(const QHostAddress &address, quint16 port);
    bool acceptFromHost(const QHostAddress &address, quint16 port);

#if QT_CONFIG(dtls)
    bool connectToHostEncrypted(const QHostAddress &address, quint16 port,
                                const QSslConfiguration &configuration =
                                        QSslConfiguration::defaultDtlsConfiguration(),
                                const QString &peerVerificationName = {});
    bool acceptFromHostEncrypted(const QHostAddress &address, quint16 port,
                                 const QSslConfiguration &configuration,
                                 const QString &peerVerificationName = {});
    bool isEncrypted() const;
#endif

    void close() override;
    QAbstractSocket::SocketState state() const;
    QAbstractSocket::SocketError error() const;

    QHostAddress localAddress() const;
    quint16 localPort() const;
    QHostAddress peerAddress() const;
    quint16 peerPort() const;

    int mtu() const;
    bool setMtu(int bytes);
    int sendWindowSize() const;
    int receiveWindowSize() const;
    bool setWindowSizes(int sendWindow, int receiveWindow);

    bool isSequential() const override;
    qint64 bytesAvailable() const override;
    qint64 bytesToWrite() const override;

Q_SIGNALS:
    void connected();
    void disconnected();
    void stateChanged(QAbstractSocket::SocketState state);
    void errorOccurred(QAbstractSocket::SocketError error);

protected:
    qint64 readData(char *data, qint64 maxSize) override;
    qint64 writeData(const char *data, qint64 size) override;

private:
    bool open(OpenMode mode) override;
    Q_DISABLE_COPY_MOVE(QKcpSocket)
    friend class QKcpSocketPrivate;
    const std::unique_ptr<QKcpSocketPrivate> d;
};

#endif // QT_CONFIG(udpsocket)

QT_END_NAMESPACE

#endif // QKCPSOCKET_H
