// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

#include "qkcpsocket.h"

#include <QtCore/qelapsedtimer.h>
#include <QtCore/qendian.h>
#include <QtCore/qpointer.h>
#include <QtCore/qrandom.h>
#include <QtCore/qtimer.h>
#include <QtCore/private/qringbuffer_p.h>
#include <QtNetwork/qnetworkdatagram.h>
#include <QtNetwork/qnetworkproxy.h>
#include <QtNetwork/qudpsocket.h>
#if QT_CONFIG(dtls)
#  include <QtNetwork/qdtls.h>
#endif

#include "ikcp.h"

#include <utility>

QT_BEGIN_NAMESPACE

namespace {
constexpr int DefaultMtu = 1232; // IPv6 minimum link MTU minus IPv6 and UDP headers.
constexpr int MinimumMtu = 256;
constexpr int MaximumMtu = 16384;
constexpr int DtlsOverhead = 128;
constexpr int MaximumUdpPayload = MaximumMtu + DtlsOverhead;
constexpr int KcpHeaderSize = 24;
constexpr int KcpPushCommand = 81;
constexpr int ConnectTimeout = 30000;
constexpr int MaxSendFragments = 127; // ikcp_send() requires fewer than IKCP_WND_RCV.
constexpr int DefaultWindow = 256;
constexpr int DatagramBatchSize = 64;
constexpr qint64 WriteBufferLimit = 4 * 1024 * 1024;
constexpr qint64 ReadBufferLimit = 1024 * 1024;

struct KcpDeleter
{
    void operator()(ikcpcb *kcp) const { ikcp_release(kcp); }
};
}

class QKcpSocketPrivate
{
public:
    enum Role { Initiator, Responder };
    using Control = std::unique_ptr<ikcpcb, KcpDeleter>;

    explicit QKcpSocketPrivate(QKcpSocket *socket)
        : q(socket), udp(new QUdpSocket(socket)), timer(new QTimer(socket)),
          connectDeadline(new QTimer(socket))
    {
#ifndef QT_NO_NETWORKPROXY
        udp->setProxy(QNetworkProxy::NoProxy);
#endif
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        QObject::connect(udp, &QUdpSocket::readyRead, q, [this] {
            if (hasSession())
                schedule(0);
        });
        QObject::connect(timer, &QTimer::timeout, q, [this] { process(); });
        connectDeadline->setSingleShot(true);
        QObject::connect(connectDeadline, &QTimer::timeout, q, [this] {
#if QT_CONFIG(dtls)
            if (dtls && !dtls->isConnectionEncrypted()) {
                fail(QAbstractSocket::SslHandshakeFailedError,
                     QKcpSocket::tr("The DTLS handshake timed out"));
                return;
            }
#endif
            fail(QAbstractSocket::SocketTimeoutError,
                 QKcpSocket::tr("The KCP peer did not complete the connection"));
        });
    }

    QKcpSocket *const q;
    QUdpSocket *const udp;
    QTimer *const timer;
    QTimer *const connectDeadline;
    Control kcp;
    QRingBuffer readBuffer;
    QRingBuffer writeBuffer;
    QElapsedTimer clock;
    QHostAddress peer;
    quint16 peerPort = 0;
    Role role = Initiator;
    int mtu = DefaultMtu;
    int sendWindow = DefaultWindow;
    int receiveWindow = DefaultWindow;
    QAbstractSocket::SocketState state = QAbstractSocket::UnconnectedState;
    QAbstractSocket::SocketError lastError = QAbstractSocket::UnknownSocketError;
    QAbstractSocket::SocketError outputError = QAbstractSocket::UnknownSocketError;
    QString outputErrorString;
    quint64 generation = 0;
    qint64 pendingBytesWritten = 0;
    bool pendingReadyRead = false;
    bool emittingProgress = false;
    bool stopping = false;
#if QT_CONFIG(dtls)
    std::unique_ptr<QDtls> dtls;
    std::unique_ptr<QDtlsClientVerifier> verifier;
#endif

    bool reportError(QAbstractSocket::SocketError code, const QString &text)
    {
        lastError = code;
        q->setErrorString(text);
        emit q->errorOccurred(code);
        return false;
    }

    void fail(QAbstractSocket::SocketError code, const QString &text)
    {
        const QPointer<QKcpSocket> guard(q);
        const quint64 next = generation + 1;
        lastError = code;
        q->setErrorString(text);
        stop();
        if (guard && generation == next && state == QAbstractSocket::UnconnectedState)
            emit q->errorOccurred(code);
    }

    void resetError()
    {
        lastError = QAbstractSocket::UnknownSocketError;
        q->setErrorString({});
    }

    bool hasSession() const
    {
        return state == QAbstractSocket::ConnectingState || state == QAbstractSocket::ConnectedState;
    }

    Control createControl(quint32 id, int packetMtu)
    {
        Control control(ikcp_create(id, this));
        if (!control || ikcp_setmtu(control.get(), packetMtu) < 0)
            return {};
        ikcp_setoutput(control.get(), transmit);
        ikcp_nodelay(control.get(), 1, 10, 2, 1); // Upstream Turbo mode.
        ikcp_wndsize(control.get(), sendWindow, receiveWindow);
        control->rx_minrto = 10;
        return control;
    }

    bool prepare(const QHostAddress &address, quint16 port, Role sessionRole, int packetMtu)
    {
        if (hasSession() || stopping) {
            return reportError(QAbstractSocket::OperationError,
                               QKcpSocket::tr("A KCP session is already active"));
        }
        if (!port || address.isNull() || address.isMulticast() || address.isBroadcast()
            || address == QHostAddress::Any || address == QHostAddress::AnyIPv4
            || address == QHostAddress::AnyIPv6) {
            return reportError(QAbstractSocket::OperationError,
                               QKcpSocket::tr("KCP requires a unicast peer address and a nonzero port"));
        }

        Control control;
        if (sessionRole == Initiator) {
            control = createControl(QRandomGenerator::global()->generate(), packetMtu);
            // In message mode, a zero-byte write queues a reliable KCP PUSH.
            // It introduces the conversation without exposing a byte to the stream.
            if (!control || ikcp_send(control.get(), nullptr, 0) < 0) {
                return reportError(QAbstractSocket::SocketResourceError,
                                   QKcpSocket::tr("Could not initialize the KCP control block"));
            }
            control->stream = 1;
        }
        const auto protocol = address.protocol();
        if (udp->state() != QAbstractSocket::BoundState) {
            const auto any = protocol == QAbstractSocket::IPv6Protocol
                    ? QHostAddress::AnyIPv6 : QHostAddress::AnyIPv4;
            if (!udp->bind(QHostAddress(any), 0))
                return reportError(udp->error(), udp->errorString());
        } else {
            const auto localProtocol = udp->localAddress().protocol();
            if (localProtocol != QAbstractSocket::AnyIPProtocol && localProtocol != protocol) {
                return reportError(QAbstractSocket::UnsupportedSocketOperationError,
                                   QKcpSocket::tr("The UDP binding and KCP peer use different address families"));
            }
        }

        kcp = std::move(control);
        peer = address;
        peerPort = port;
        role = sessionRole;
        ++generation;
        clock.start();
        resetError();
        return true;
    }

    bool begin()
    {
        const QPointer<QKcpSocket> guard(q);
        const quint64 session = generation;
        state = QAbstractSocket::ConnectingState;
        if (role == Initiator)
            connectDeadline->start(ConnectTimeout);
        if (role == Initiator || udp->hasPendingDatagrams())
            schedule(0);
        emit q->stateChanged(state);
        return guard && generation == session;
    }

    bool activate()
    {
        connectDeadline->stop();
#if QT_CONFIG(dtls)
        verifier.reset();
#endif
        const QPointer<QKcpSocket> guard(q);
        const quint64 session = generation;
        q->QIODevice::open(QIODevice::ReadWrite | QIODevice::Unbuffered);
        state = QAbstractSocket::ConnectedState;
        if (udp->hasPendingDatagrams())
            schedule(0);
        emit q->stateChanged(state);
        if (!guard || generation != session)
            return false;
        emit q->connected();
        return guard && generation == session;
    }

    void stop()
    {
        if (stopping || state == QAbstractSocket::UnconnectedState)
            return;

        stopping = true;
        ++generation;
        timer->stop();
        connectDeadline->stop();
#if QT_CONFIG(dtls)
        if (dtls && dtls->isConnectionEncrypted())
            dtls->shutdown(udp);
        verifier.reset();
        dtls.reset();
#endif
        kcp.reset();
        udp->close();
        readBuffer.clear();
        writeBuffer.clear();
        peer.clear();
        peerPort = 0;
        pendingBytesWritten = 0;
        pendingReadyRead = false;
        outputError = QAbstractSocket::UnknownSocketError;
        outputErrorString.clear();

        const bool wasConnected = state == QAbstractSocket::ConnectedState;
        state = QAbstractSocket::UnconnectedState;
        const QPointer<QKcpSocket> guard(q);
        if (wasConnected)
            q->QIODevice::close();
        if (!guard)
            return;
        stopping = false;
        const quint64 session = generation;
        emit q->stateChanged(state);
        if (guard && generation == session && state == QAbstractSocket::UnconnectedState && wasConnected)
            emit q->disconnected();
    }

    void schedule(int delay)
    {
        if (!timer->isActive() || timer->remainingTime() > delay)
            timer->start(delay);
    }

    static int transmit(const char *data, int size, ikcpcb *, void *user)
    {
        auto *d = static_cast<QKcpSocketPrivate *>(user);
#if QT_CONFIG(dtls)
        if (d->dtls) {
            const auto written = d->dtls->writeDatagramEncrypted(d->udp, QByteArray::fromRawData(data, size));
            const auto error = d->dtls->dtlsError();
            if (error == QDtlsError::TlsFatalError || error == QDtlsError::RemoteClosedConnectionError) {
                d->outputError = QAbstractSocket::SslInternalError;
                d->outputErrorString = d->dtls->dtlsErrorString();
            } else if (error == QDtlsError::UnderlyingSocketError) {
                d->checkUdpOutputError();
            }
            return written == size ? 0 : -1;
        }
#endif
        if (d->udp->writeDatagram(data, size, d->peer, d->peerPort) == size)
            return 0;
        d->checkUdpOutputError();
        return -1;
    }

    void checkUdpOutputError()
    {
        // Transient errors are handled like a lost datagram. KCP retransmits it.
        const auto error = udp->error();
        if (error == QAbstractSocket::DatagramTooLargeError
            || error == QAbstractSocket::SocketAccessError
            || error == QAbstractSocket::UnsupportedSocketOperationError) {
            outputError = error;
            outputErrorString = udp->errorString();
        }
    }

    void pullReceive()
    {
        while (readBuffer.size() < ReadBufferLimit) {
            const int size = ikcp_peeksize(kcp.get());
            if (size < 0 || (!readBuffer.isEmpty() && readBuffer.size() + size > ReadBufferLimit))
                break;
            if (size == 0) {
                char dummy;
                ikcp_recv(kcp.get(), &dummy, 0);
            } else {
                QByteArray chunk(size, Qt::Uninitialized);
                if (ikcp_recv(kcp.get(), chunk.data(), size) != size)
                    break;
                readBuffer.append(std::move(chunk));
            }
        }
    }

    qint64 pushSend()
    {
        qint64 written = 0;
        while (!writeBuffer.isEmpty()) {
            const int freeSegments = sendWindow - ikcp_waitsnd(kcp.get());
            if (freeSegments <= 0)
                break;
            const int limit = qMin(freeSegments, MaxSendFragments) * int(kcp->mss);
            const int size = int(qMin<qint64>(writeBuffer.nextDataBlockSize(), limit));
            const int sent = ikcp_send(kcp.get(), writeBuffer.readPointer(), size);
            if (sent <= 0)
                break;
            writeBuffer.free(sent);
            written += sent;
        }
        return written;
    }

    int packetMtu() const
    {
#if QT_CONFIG(dtls)
        if (dtls)
            return mtu - DtlsOverhead;
#endif
        return mtu;
    }

    bool input(const QByteArray &packet)
    {
        if (packet.size() < KcpHeaderSize || packet.size() > MaximumMtu)
            return false;
        const quint32 id = ikcp_getconv(packet.constData());
        if (kcp) {
            return id == kcp->conv
                    && ikcp_input(kcp.get(), packet.constData(), long(packet.size())) == 0;
        }

        // A responder adopts the ID only from an opening PUSH (sequence zero).
        // This can be the empty Qt opener or actual data from a native KCP peer.
        if (packet[4] != KcpPushCommand || packet[5] != 0
            || qFromLittleEndian<quint32>(packet.constData() + 12) != 0) {
            return false;
        }
        auto candidate = createControl(id, packetMtu());
        if (!candidate)
            return false;
        candidate->stream = 1;
        if (ikcp_input(candidate.get(), packet.constData(), long(packet.size())) != 0
            || candidate->rcv_nxt == 0) {
            return false;
        }
        kcp = std::move(candidate);
        return true;
    }

#if QT_CONFIG(dtls)
    bool startEncrypted(const QHostAddress &address, quint16 port, Role sessionRole,
                        const QSslConfiguration &configuration, const QString &peerVerificationName)
    {
        const auto mode = sessionRole == Initiator ? QSslSocket::SslClientMode : QSslSocket::SslServerMode;
        auto transport = std::make_unique<QDtls>(mode);
        if (!transport->setDtlsConfiguration(configuration)
            || !transport->setPeer(address, port, peerVerificationName)) {
            const QString text = transport->dtlsErrorString();
            return reportError(QAbstractSocket::SslHandshakeFailedError,
                               text.isEmpty()
                                       ? QKcpSocket::tr("DTLS is not available or the configuration is invalid")
                                       : text);
        }
        // QDtls's OpenSSL backend reports zero network-header overhead to OpenSSL.
        transport->setMtuHint(quint16(mtu));
        if (!prepare(address, port, sessionRole, mtu - DtlsOverhead))
            return false;

        transport->setParent(q);
        dtls = std::move(transport);
        if (sessionRole == Responder && configuration.dtlsCookieVerificationEnabled())
            verifier = std::make_unique<QDtlsClientVerifier>(q);
        const quint64 session = generation;
        QObject::connect(dtls.get(), &QDtls::handshakeTimeout, q, [this, session] {
            if (generation == session && state == QAbstractSocket::ConnectingState
                && !dtls->isConnectionEncrypted() && !dtls->handleTimeout(udp)
                && dtls->dtlsError() != QDtlsError::NoError) {
                fail(QAbstractSocket::SslHandshakeFailedError, dtls->dtlsErrorString());
            }
        }, Qt::QueuedConnection);
        return begin();
    }

    bool advanceHandshake(const QByteArray &datagram)
    {
        QByteArray hello;
        if (verifier) {
            if (!verifier->verifyClient(udp, datagram, peer, peerPort))
                return true; // A cookie challenge or an unrelated/malformed datagram.
            hello = verifier->verifiedHello();
            verifier.reset();
        }
        if (role == Responder && !connectDeadline->isActive())
            connectDeadline->start(ConnectTimeout);
        if (!dtls->doHandshake(udp, hello.isEmpty() ? datagram : hello)) {
            const QString text = dtls->dtlsErrorString();
            fail(QAbstractSocket::SslHandshakeFailedError,
                 text.isEmpty() ? QKcpSocket::tr("Could not start or continue the DTLS handshake") : text);
            return false;
        }
        return true;
    }
#endif

    void notifyProgress()
    {
        // A slot can run a nested event loop. Keep transporting datagrams in
        // that loop, but defer the QIODevice notifications until it returns.
        if (emittingProgress)
            return;

        const QPointer<QKcpSocket> guard(q);
        const quint64 session = generation;
        emittingProgress = true;
        if (const qint64 written = std::exchange(pendingBytesWritten, 0)) {
            emit q->bytesWritten(written);
            if (guard && generation == session)
                emit q->channelBytesWritten(0, written);
        }
        if (guard && generation == session && std::exchange(pendingReadyRead, false)
            && !readBuffer.isEmpty()) {
            emit q->readyRead();
            if (guard && generation == session)
                emit q->channelReadyRead(0);
        }
        if (!guard)
            return;
        emittingProgress = false;
        if (pendingBytesWritten || pendingReadyRead)
            schedule(0);
    }

    void process()
    {
        if (!hasSession())
            return;

#if QT_CONFIG(dtls)
        if (dtls && role == Initiator && dtls->handshakeState() == QDtls::HandshakeNotStarted
            && !advanceHandshake({})) {
            return;
        }
        if (kcp && (!dtls || dtls->isConnectionEncrypted()))
#else
        if (kcp)
#endif
            ikcp_update(kcp.get(), IUINT32(clock.elapsed()));
        bool flush = false;

        for (int i = 0; i < DatagramBatchSize && udp->hasPendingDatagrams(); ++i) {
            const auto datagram = udp->receiveDatagram(MaximumUdpPayload + 1);
            if (!datagram.isValid())
                break;
            const auto sender = datagram.senderAddress();
            if (datagram.senderPort() != peerPort
                || !sender.isEqual(peer, QHostAddress::ConvertV4MappedToIPv4)) {
                continue;
            }
            const auto scope = peer.scopeId();
            if (!scope.isEmpty() && scope != sender.scopeId()
                && scope != QString::number(datagram.interfaceIndex()))
                continue;

            QByteArray packet = datagram.data();
            if (packet.isEmpty() || packet.size() > MaximumUdpPayload)
                continue;
#if QT_CONFIG(dtls)
            if (dtls) {
                if (!dtls->isConnectionEncrypted()) {
                    if (!advanceHandshake(packet))
                        return;
                    continue;
                }
                packet = dtls->decryptDatagram(udp, packet);
                if (dtls->dtlsError() == QDtlsError::RemoteClosedConnectionError) {
                    stop();
                    return;
                }
                if (dtls->dtlsError() == QDtlsError::TlsFatalError) {
                    fail(QAbstractSocket::SslInternalError, dtls->dtlsErrorString());
                    return;
                }
                if (dtls->dtlsError() != QDtlsError::NoError)
                    continue;
            }
#endif
            flush |= input(packet);
        }

        if (udp->hasPendingDatagrams())
            schedule(0);
#if QT_CONFIG(dtls)
        if (dtls && !dtls->isConnectionEncrypted())
            return;
#endif
        if (!kcp)
            return;

        const qint64 oldSize = readBuffer.size();
        pullReceive();
        if (!kcp->updated)
            ikcp_update(kcp.get(), IUINT32(clock.elapsed()));
        const qint64 written = pushSend();
        if (flush || written || kcp->probe)
            ikcp_flush(kcp.get());

        if (outputError != QAbstractSocket::UnknownSocketError) {
            const auto text = outputErrorString.isEmpty()
                    ? QKcpSocket::tr("The KCP transport could not send a datagram") : outputErrorString;
            fail(outputError, text);
            return;
        }
        if (kcp->state == IUINT32(-1)) {
            fail(QAbstractSocket::SocketTimeoutError,
                 QKcpSocket::tr("The KCP peer did not acknowledge retransmitted data"));
            return;
        }
        if (ikcp_waitsnd(kcp.get()) > 0 || !writeBuffer.isEmpty() || kcp->ackcount || kcp->probe) {
            const auto current = IUINT32(clock.elapsed());
            schedule(qMax(0, qint32(ikcp_check(kcp.get(), current) - current)));
        }
        pendingBytesWritten += written;
        pendingReadyRead |= readBuffer.size() > oldSize;
        if (state == QAbstractSocket::ConnectingState) {
            if ((role == Initiator && ikcp_waitsnd(kcp.get()) > 0) || !activate())
                return;
        }
        notifyProgress();
    }
};

/*!
    \class QKcpSocket
    \inmodule QtNetwork
    \ingroup network
    \since 6.14
    \brief The QKcpSocket class provides a reliable, ordered byte stream over UDP.

    QKcpSocket uses KCP to acknowledge and retransmit data. It requires a running
    event loop in its thread. Use it as a sequential QIODevice: call write() to
    queue bytes, and read() or readAll() in response to readyRead(). The stream does
    not preserve write boundaries; applications that send messages must supply
    their own framing. Blocking wait functions are not provided.

    Each socket serves one known UDP peer. One end calls connectToHost() and the
    other calls acceptFromHost(). The initiating socket chooses a conversation
    ID automatically and sends an empty KCP segment. The accepting socket learns
    the ID from the first data segment, and the initiating socket waits for its
    acknowledgment. No separate exchange of IDs is needed. Wait for connected()
    before reading or writing.

    Use bind() to reserve a local port known to the other peer. The accepting
    socket is not a listener for arbitrary peers and does not multiplex peers.
    The transport sends UDP datagrams directly, without a network proxy.

    \snippet code/src_network_socket_qkcpsocket.cpp plain

    A native KCP peer should use stream mode and a suitable MTU. A native
    initiator can choose the ID and start by sending data. A native responder
    can read the ID from the opening segment and feed it to KCP to acknowledge
    it; the empty opening segment carries no application data.

    The default uses KCP's Turbo settings: a 10 ms update interval, fast
    retransmission after two later acknowledgments, no congestion window, and
    a 10 ms minimum retransmission timeout. These settings favor latency at the
    cost of more retransmissions and less fairness on congested links. The send
    and receive windows still apply. The Qt write queue is also bounded: if
    write() accepts fewer bytes than requested (including zero), retain the
    unwritten bytes and retry after bytesWritten(). That signal reports data
    handed to KCP, not data acknowledged by the peer.

    \section1 Encrypting the stream

    If Qt is built with DTLS support, use connectToHostEncrypted() and
    acceptFromHostEncrypted() to wrap KCP datagrams in QDtls. The conversation
    starts after the DTLS handshake, and there is no automatic fallback to
    plaintext. A KCP acknowledgment does not authenticate the peer. On untrusted
    networks use DTLS and configure certificate verification for the peer you expect.

    \snippet code/src_network_socket_qkcpsocket.cpp dtls

    The accepting peer uses the DTLS server role and provides its certificate and
    corresponding private key:

    \snippet code/src_network_socket_qkcpsocket.cpp dtls-server

    \sa QIODevice, QUdpSocket, QDtls, QSslConfiguration
*/

/*!
    Creates an unbound, closed KCP socket with the given \a parent.
*/
QKcpSocket::QKcpSocket(QObject *parent)
    : QIODevice(parent), d(std::make_unique<QKcpSocketPrivate>(this))
{
}

/*! Destroys the socket and discards any pending data. */
QKcpSocket::~QKcpSocket() = default;

/*!
    Binds the UDP transport to \a address and \a port with the specified bind
    \a mode. A zero port selects a port automatically; call localPort() to
    retrieve it. Returns \c true on success and otherwise emits errorOccurred().

    This function does not start a KCP session.
    \sa connectToHost(), acceptFromHost(), localAddress(), localPort()
*/
bool QKcpSocket::bind(const QHostAddress &address, quint16 port, QAbstractSocket::BindMode mode)
{
    if (d->state != QAbstractSocket::UnconnectedState || d->stopping)
        return d->reportError(QAbstractSocket::OperationError, tr("The KCP socket is already bound"));
    if (!d->udp->bind(address, port, mode))
        return d->reportError(d->udp->error(), d->udp->errorString());
    d->resetError();
    d->state = QAbstractSocket::BoundState;
    emit stateChanged(d->state);
    return true;
}

/*!
    Starts a plaintext KCP connection to \a address and \a port. If the socket
    is not bound, it selects an ephemeral local port. Returns \c true if the
    connection attempt was started. Wait for connected() before writing.
    The attempt times out after 30 seconds if the peer does not acknowledge
    the opening segment.
    \sa bind(), acceptFromHost(), connectToHostEncrypted(), connected()
*/
bool QKcpSocket::connectToHost(const QHostAddress &address, quint16 port)
{
    return d->prepare(address, port, QKcpSocketPrivate::Initiator, d->mtu) && d->begin();
}

/*!
    Waits for a plaintext KCP connection from the specified peer \a address
    and \a port. Returns \c true if the socket started waiting. Use bind() to
    reserve your local port in advance; otherwise an ephemeral port is selected.
    The socket ignores other endpoints, and emits connected() when it accepts
    the peer's opening segment. Call close() to stop waiting.
    \sa bind(), connectToHost(), acceptFromHostEncrypted(), connected()
*/
bool QKcpSocket::acceptFromHost(const QHostAddress &address, quint16 port)
{
    return d->prepare(address, port, QKcpSocketPrivate::Responder, d->mtu) && d->begin();
}

#if QT_CONFIG(dtls)
/*!
    Starts an encrypted connection to \a address and \a port, using the DTLS
    client role and the specified \a configuration. If \a peerVerificationName
    is not empty, it is used to verify the peer's certificate.

    Returns \c true if the connection attempt was started. The socket emits
    connected() after DTLS succeeds and the peer acknowledges the KCP opening
    segment. If establishment fails or takes more than 30 seconds, the socket
    closes and emits errorOccurred(). No KCP data is exchanged in plaintext.

    \note This function requires a TLS backend that implements DTLS.
    \sa acceptFromHostEncrypted(), connectToHost(), isEncrypted()
*/
bool QKcpSocket::connectToHostEncrypted(const QHostAddress &address, quint16 port,
                                       const QSslConfiguration &configuration,
                                       const QString &peerVerificationName)
{
    return d->startEncrypted(address, port, QKcpSocketPrivate::Initiator,
                             configuration, peerVerificationName);
}

/*!
    Waits for an encrypted connection from the specified peer \a address and
    \a port. Uses the DTLS server role; provide its certificate and private key
    in \a configuration. If you request client certificate verification,
    \a peerVerificationName can specify the expected name.

    Returns \c true if the socket started waiting. If DTLS cookie verification
    is enabled, the server verifies the cookie before starting the handshake.
    After the handshake starts, the peer has 30 seconds to establish the
    encrypted KCP stream. The socket emits connected() when the stream is ready.
    \sa connectToHostEncrypted(), acceptFromHost(), isEncrypted()
*/
bool QKcpSocket::acceptFromHostEncrypted(const QHostAddress &address, quint16 port,
                                        const QSslConfiguration &configuration,
                                        const QString &peerVerificationName)
{
    return d->startEncrypted(address, port, QKcpSocketPrivate::Responder,
                             configuration, peerVerificationName);
}

/*! Returns \c true if the stream is open and protected by DTLS. */
bool QKcpSocket::isEncrypted() const
{
    return isOpen() && d->dtls && d->dtls->isConnectionEncrypted();
}
#endif

/*!
    Closes the stream and releases its UDP binding. Queued and unacknowledged
    bytes are discarded. Plaintext peers are not notified by KCP. For a live
    DTLS session, an encrypted close alert is sent on a best-effort basis.
    If the application needs delivery confirmation before closing, exchange
    that confirmation in the application protocol.
*/
void QKcpSocket::close()
{
    d->stop();
}

/*!
    \property QKcpSocket::state
    \brief the current state of the KCP socket

    The socket is initially \c QAbstractSocket::UnconnectedState. An explicit
    bind() sets \c BoundState. Connection establishment uses \c ConnectingState.
    The device can read and write in \c ConnectedState.
*/
QAbstractSocket::SocketState QKcpSocket::state() const { return d->state; }

/*! Returns the most recently reported socket error. \sa errorString(), errorOccurred() */
QAbstractSocket::SocketError QKcpSocket::error() const { return d->lastError; }

/*! Returns the bound UDP address, or a null address if unbound. */
QHostAddress QKcpSocket::localAddress() const { return d->udp->localAddress(); }

/*! Returns the bound UDP port, or zero if unbound. */
quint16 QKcpSocket::localPort() const { return d->udp->localPort(); }

/*! Returns the current peer address, or a null address if no peer is configured. */
QHostAddress QKcpSocket::peerAddress() const { return d->peer; }

/*! Returns the current peer port, or zero if no peer is configured. */
quint16 QKcpSocket::peerPort() const { return d->peerPort; }

/*! Returns the configured UDP payload budget in bytes. \sa setMtu() */
int QKcpSocket::mtu() const { return d->mtu; }

/*! Returns the maximum number of KCP segments in the local send window. \sa setWindowSizes() */
int QKcpSocket::sendWindowSize() const { return d->sendWindow; }

/*! Returns the configured KCP receive window in segments. \sa setWindowSizes() */
int QKcpSocket::receiveWindowSize() const { return d->receiveWindow; }

/*!
    Sets the outgoing UDP payload budget to \a bytes, excluding IP and UDP
    headers. Valid values are 256 through 16384; the default is 1232, which
    fits the IPv6 minimum link MTU. Encrypted sessions reserve 128 bytes of
    this budget for DTLS overhead.

    KCP does not discover the path MTU. A larger value can improve throughput
    if the network supports it, but can otherwise cause fragmentation or loss.
    Returns \c false if the value is invalid or a session is already active.
    \sa mtu()
*/
bool QKcpSocket::setMtu(int bytes)
{
    if (d->hasSession() || bytes < MinimumMtu || bytes > MaximumMtu)
        return false;
    d->mtu = bytes;
    return true;
}

/*!
    Sets the local send and receive windows to \a sendWindow and \a receiveWindow
    KCP segments. The default is 256 segments in each direction. The effective
    send window is also limited by the peer's advertised receive window. Larger
    windows can improve throughput on high-bandwidth, high-delay paths but
    increase memory usage.

    Returns \c false if a session is active, if the send window is outside
    1 through 65535, or if the receive window is outside 128 through 65535.
    \sa sendWindowSize(), receiveWindowSize()
*/
bool QKcpSocket::setWindowSizes(int sendWindow, int receiveWindow)
{
    if (d->hasSession() || sendWindow < 1 || sendWindow > 65535
        || receiveWindow < 128 || receiveWindow > 65535) {
        return false;
    }
    d->sendWindow = sendWindow;
    d->receiveWindow = receiveWindow;
    return true;
}

bool QKcpSocket::open(OpenMode)
{
    return false;
}

/*! \reimp */
bool QKcpSocket::isSequential() const
{
    return true;
}

/*! \reimp */
qint64 QKcpSocket::bytesAvailable() const
{
    return QIODevice::bytesAvailable() + d->readBuffer.size();
}

/*!
    Returns the number of bytes still in the local Qt write queue. It does not
    include bytes already handed to KCP that have not yet been acknowledged.
    The local queue holds at most 4 MiB.
    \sa QIODevice::bytesWritten()
*/
qint64 QKcpSocket::bytesToWrite() const
{
    return d->writeBuffer.size();
}

/*! \reimp */
qint64 QKcpSocket::readData(char *data, qint64 maxSize)
{
    const qint64 result = d->readBuffer.read(data, maxSize);
    if (result > 0 && d->kcp) {
        d->pullReceive();
        if (d->kcp->probe)
            d->schedule(0);
    }
    return result;
}

/*! \reimp */
qint64 QKcpSocket::writeData(const char *data, qint64 size)
{
    if (!d->kcp || d->state != QAbstractSocket::ConnectedState)
        return -1;
    const auto accepted = qMin(size, WriteBufferLimit - d->writeBuffer.size());
    if (accepted > 0) {
        d->writeBuffer.append(data, accepted);
        d->schedule(0);
    }
    return accepted;
}

/*!
    \fn void QKcpSocket::connected()

    Emitted when the byte stream is ready for reading and writing. For an
    encrypted connection, this also means the DTLS handshake succeeded.
*/

/*!
    \fn void QKcpSocket::disconnected()

    Emitted when an open stream closes, including on a KCP retransmission
    timeout or after the peer sends a DTLS close alert.
*/

/*!
    \fn void QKcpSocket::stateChanged(QAbstractSocket::SocketState state)

    Emitted when the socket enters \a state.
*/

/*!
    \fn void QKcpSocket::errorOccurred(QAbstractSocket::SocketError error)

    Emitted when \a error occurs. Use errorString() for a description.
*/

QT_END_NAMESPACE
