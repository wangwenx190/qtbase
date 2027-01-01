// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtCore/QBuffer>
#include <QtCore/QIODevice>
#include <QtCore/QRandomGenerator>
#include <QtTest/QTest>

#include <algorithm>
#include <cstring>

QT_BEGIN_NAMESPACE
Q_CORE_EXPORT QByteArray qCompressLzma(const uchar *data, qsizetype size, int level);
QT_END_NAMESPACE

class SequentialSource : public QIODevice
{
public:
    SequentialSource(QByteArrayView bytes, qsizetype chunk)
        : bytes(bytes), chunk(chunk)
    {
        open(ReadOnly | Unbuffered);
    }

    bool isSequential() const override { return true; }
    bool atEnd() const override { return !stalled && offset == bytes.size(); }
    bool stalled = false;
    bool failed = false;

protected:
    qint64 readData(char *data, qint64 size) override
    {
        if (failed) {
            setErrorString(QStringLiteral("test read error"));
            return -1;
        }
        if (stalled)
            return 0;
        const auto n = qsizetype(std::min({size, qint64(chunk), qint64(bytes.size() - offset)}));
        if (n > 0) {
            std::memcpy(data, bytes.data() + offset, size_t(n));
            offset += n;
        }
        return n;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    QByteArrayView bytes;
    qsizetype chunk;
    qsizetype offset = 0;
};

class ShortDestination : public QIODevice
{
public:
    explicit ShortDestination(qint64 chunk) : chunk(chunk) { open(WriteOnly | Unbuffered); }
    bool isSequential() const override { return true; }
    QByteArray bytes;

protected:
    qint64 readData(char *, qint64) override { return -1; }
    qint64 writeData(const char *data, qint64 size) override
    {
        if (chunk < 0) {
            setErrorString(QStringLiteral("test write error"));
            return -1;
        }
        const auto n = std::min(size, chunk);
        bytes.append(data, n);
        return n;
    }

private:
    qint64 chunk;
};

class tst_QCompression : public QObject
{
    Q_OBJECT

private slots:
    void roundTrip_data();
    void roundTrip();
    void zstdCompatibility();
    void lzmaCompatibility();
    void xzCompatibility();
    void oneShotLzma_data();
    void oneShotLzma();
    void oneShotArguments();
    void rejectsTruncatedInput_data();
    void rejectsTruncatedInput();
    void deviceErrors_data();
    void deviceErrors();
    void invalidArguments();
};

static QByteArray sampleData()
{
    QByteArray data(256 * 1024 + 73, 'x');
    QRandomGenerator generator(42);
    for (qsizetype i = data.size() / 2; i < data.size(); ++i)
        data[i] = char(generator.generate() & 0xff);
    return data;
}

void tst_QCompression::roundTrip_data()
{
    QTest::addColumn<QCompressionAlgorithm>("algorithm");
    QTest::addColumn<QByteArray>("data");
    QTest::newRow("zstd-empty") << QCompressionAlgorithm::Zstd << QByteArray();
    QTest::newRow("zstd-multi-chunk") << QCompressionAlgorithm::Zstd << sampleData();
    QTest::newRow("lzma-empty") << QCompressionAlgorithm::Lzma << QByteArray();
    QTest::newRow("lzma-multi-chunk") << QCompressionAlgorithm::Lzma << sampleData();
    QTest::newRow("xz-empty") << QCompressionAlgorithm::Lzma2 << QByteArray();
    QTest::newRow("xz-multi-chunk") << QCompressionAlgorithm::Lzma2 << sampleData();
}

void tst_QCompression::roundTrip()
{
    QFETCH(QCompressionAlgorithm, algorithm);
    QFETCH(QByteArray, data);
    SequentialSource source(data, 233);
    ShortDestination compressed(37);
    QString error = QStringLiteral("previous error");
    QVERIFY2(qCompressStream(source, compressed, algorithm, 1, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QVERIFY(!compressed.bytes.isEmpty());
    QVERIFY(source.isOpen());
    QVERIFY(compressed.isOpen());

    // One-byte reads split both the frame header and the compressed payload.
    SequentialSource encoded(compressed.bytes, 1);
    ShortDestination decoded(97);
    error = QStringLiteral("previous error");
    QVERIFY2(qUncompressStream(encoded, decoded, algorithm, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(decoded.bytes, data);
}

void tst_QCompression::zstdCompatibility()
{
    const QByteArray first = sampleData();
    const QByteArray second("another frame");
    const QByteArray combined = qCompress(first, 1) + qCompress(second, 1);
    SequentialSource source(combined, 27);
    ShortDestination decoded(1024);
    QVERIFY(qUncompressStream(source, decoded));
    QCOMPARE(decoded.bytes, first + second);

    QBuffer seekable;
    seekable.setData("prefix" + first);
    QVERIFY(seekable.open(QIODevice::ReadOnly));
    QVERIFY(seekable.seek(6));
    QBuffer encoded;
    QVERIFY(encoded.open(QIODevice::WriteOnly));
    QVERIFY(qCompressStream(seekable, encoded, QCompressionAlgorithm::Zstd, 1));
    QCOMPARE(qUncompress(encoded.data()), first);
}

void tst_QCompression::lzmaCompatibility()
{
    const QByteArray data = sampleData();
    // The existing one-shot encoder writes a known size and omits the end marker.
    const QByteArray old = qCompressLzma(reinterpret_cast<const uchar *>(data.constData()),
                                        data.size(), 1);
    QVERIFY(!old.isEmpty());
    SequentialSource source(old, 9);
    ShortDestination decoded(127);
    QString error;
    QVERIFY2(qUncompressStream(source, decoded, QCompressionAlgorithm::Lzma, &error),
             qPrintable(error));
    QCOMPARE(decoded.bytes, data);

    const QByteArray withTail = old + "tail";
    SequentialSource trailing(withTail, 9);
    QVERIFY(!qUncompressStream(trailing, decoded, QCompressionAlgorithm::Lzma, &error));
    QVERIFY(!error.isEmpty());
}

void tst_QCompression::xzCompatibility()
{
    // Generated with XZ Utils: xz --check=sha256 --x86 --lzma2=preset=1 --stdout
    const QByteArray frame = QByteArray::fromHex(
            "fd377a585a00000ae1fb0ca104c1181404002101100000000000000013cf"
            "01ec01001345787465726e616c20585a20666978747572652e00f2404154"
            "4489a42af004baff222bbd97df8a3e6f271b3dd66212c50651428f2d0001"
            "4c145f619066189b4b9a01000000000a595a");
    const QByteArray padded = frame + QByteArray(4, '\0');
    const QByteArray concatenated = padded + frame;
    SequentialSource source(concatenated, 29);
    ShortDestination decoded(5);
    QString error;
    QVERIFY2(qUncompressStream(source, decoded, QCompressionAlgorithm::Lzma2, &error),
             qPrintable(error));
    QCOMPARE(decoded.bytes, "External XZ fixture.External XZ fixture.");
    QCOMPARE(qUncompress(concatenated, QCompressionAlgorithm::Lzma2), decoded.bytes);

    QByteArray damaged = frame;
    damaged[45] = char(damaged[45] ^ 1); // Change an uncompressed byte; SHA-256 must fail.
    const QByteArray trailing = frame + "tail";
    for (QByteArrayView invalid : {QByteArrayView(damaged), QByteArrayView(trailing)}) {
        SequentialSource broken(invalid, 29);
        QVERIFY(!qUncompressStream(broken, decoded, QCompressionAlgorithm::Lzma2, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(qUncompress(reinterpret_cast<const uchar *>(invalid.data()), invalid.size(),
                            QCompressionAlgorithm::Lzma2).isNull());
    }
}

void tst_QCompression::oneShotLzma_data()
{
    QTest::addColumn<QCompressionAlgorithm>("algorithm");
    QTest::addColumn<QByteArray>("data");
    QTest::newRow("lzma-empty") << QCompressionAlgorithm::Lzma << QByteArray();
    QTest::newRow("lzma-small") << QCompressionAlgorithm::Lzma << QByteArray("x");
    QTest::newRow("xz-empty") << QCompressionAlgorithm::Lzma2 << QByteArray();
    QTest::newRow("xz-multi-chunk") << QCompressionAlgorithm::Lzma2 << sampleData();
}

void tst_QCompression::oneShotLzma()
{
    QFETCH(QCompressionAlgorithm, algorithm);
    QFETCH(QByteArray, data);
    const QByteArray frame = qCompress(data, algorithm);
    QVERIFY(!frame.isEmpty());
    if (algorithm == QCompressionAlgorithm::Lzma2)
        QVERIFY(frame.startsWith(QByteArrayView("\xfd" "7zXZ\0", 6)));
    const QByteArray decoded = qUncompress(frame, algorithm);
    QVERIFY(!decoded.isNull());
    QCOMPARE(decoded, data);

    SequentialSource source(frame, 29);
    ShortDestination streamDecoded(97);
    QVERIFY(qUncompressStream(source, streamDecoded, algorithm));
    QCOMPARE(streamDecoded.bytes, data);

    const auto *raw = reinterpret_cast<const uchar *>(data.constData());
    const QByteArray rawFrame = qCompress(raw, data.size(), algorithm, 1);
    QVERIFY(!rawFrame.isEmpty());
    const auto *rawCompressed = reinterpret_cast<const uchar *>(rawFrame.constData());
    QCOMPARE(qUncompress(rawCompressed, rawFrame.size(), algorithm), data);
    QVERIFY(qUncompress(rawCompressed, rawFrame.size() - 1, algorithm).isNull());
}

void tst_QCompression::oneShotArguments()
{
    constexpr auto xz = QCompressionAlgorithm::Lzma2;
    const QByteArray data("compressed data");
    const auto *raw = reinterpret_cast<const uchar *>(data.constData());
    QVERIFY(qCompress(nullptr, 1, xz).isNull());
    QVERIFY(qCompress(raw, -1, xz).isNull());
    QVERIFY(qCompress(data, xz, 10).isNull());
    QVERIFY(qUncompress(nullptr, 1, xz).isNull());
    QVERIFY(qUncompress(raw, -1, xz).isNull());
    QVERIFY(qUncompress(QByteArray(), xz).isNull());
    QVERIFY(qUncompress(qCompress(data), xz).isNull());

    const QByteArray zstd = qCompress(data, 1);
    QCOMPARE(qCompress(data, QCompressionAlgorithm::Zstd, 1), zstd);
    QCOMPARE(qUncompress(zstd, QCompressionAlgorithm::Zstd), data);
    QCOMPARE(qUncompress(zstd), data);
}

void tst_QCompression::rejectsTruncatedInput_data()
{
    QTest::addColumn<QCompressionAlgorithm>("algorithm");
    QTest::newRow("zstd") << QCompressionAlgorithm::Zstd;
    QTest::newRow("lzma") << QCompressionAlgorithm::Lzma;
    QTest::newRow("xz") << QCompressionAlgorithm::Lzma2;
}

void tst_QCompression::rejectsTruncatedInput()
{
    QFETCH(QCompressionAlgorithm, algorithm);
    const QByteArray data = sampleData();
    SequentialSource source(data, 1024);
    QBuffer compressed;
    QVERIFY(compressed.open(QIODevice::WriteOnly));
    QVERIFY(qCompressStream(source, compressed, algorithm, 1));

    const QByteArray &frame = compressed.data();
    for (qsizetype length : {qsizetype(0), qsizetype(1), frame.size() / 2, frame.size() - 1}) {
        SequentialSource broken(QByteArrayView(frame).first(length), 431);
        QBuffer decoded;
        QVERIFY(decoded.open(QIODevice::WriteOnly));
        QString error;
        QVERIFY(!qUncompressStream(broken, decoded, algorithm, &error));
        QVERIFY(!error.isEmpty());
    }
}

void tst_QCompression::deviceErrors_data()
{
    rejectsTruncatedInput_data();
}

void tst_QCompression::deviceErrors()
{
    QFETCH(QCompressionAlgorithm, algorithm);
    const QByteArray data = sampleData();
    QString error;
    QBuffer destination;
    QVERIFY(destination.open(QIODevice::WriteOnly));
    {
        SequentialSource source(data, 4096);
        source.failed = true;
        QVERIFY(!qCompressStream(source, destination, algorithm, 1, &error));
        QVERIFY(error.contains(QStringLiteral("test read error")));
    }
    {
        SequentialSource source(data, 4096);
        source.stalled = true;
        QVERIFY(!qCompressStream(source, destination, algorithm, 1, &error));
        QVERIFY(!error.isEmpty());
    }
    for (qint64 writeSize : {-1, 0}) {
        SequentialSource source(data, 4096);
        ShortDestination broken(writeSize);
        QVERIFY(!qCompressStream(source, broken, algorithm, 1, &error));
        QVERIFY(!error.isEmpty());
    }
    {
        SequentialSource source(data, 4096);
        QBuffer compressed;
        QVERIFY(compressed.open(QIODevice::WriteOnly));
        QVERIFY(qCompressStream(source, compressed, algorithm, 1));
        SequentialSource encoded(compressed.data(), 833);
        ShortDestination broken(0);
        QVERIFY(!qUncompressStream(encoded, broken, algorithm, &error));
        QVERIFY(!error.isEmpty());
    }
}

void tst_QCompression::invalidArguments()
{
    QBuffer source;
    source.setData("data");
    QBuffer destination;
    QVERIFY(destination.open(QIODevice::WriteOnly));
    QString error;
    QVERIFY(!qUncompressStream(source, destination, QCompressionAlgorithm::Zstd, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(source.open(QIODevice::ReadWrite | QIODevice::Text));
    QVERIFY(!qCompressStream(source, destination));
    source.setTextModeEnabled(false);
    QVERIFY(!qCompressStream(source, source));
    QVERIFY(!qCompressStream(source, destination, QCompressionAlgorithm::Zstd, 23));
    QVERIFY(!qCompressStream(source, destination, QCompressionAlgorithm::Lzma, 10));
    QVERIFY(!qCompressStream(source, destination, QCompressionAlgorithm::Lzma2, 10));
    QVERIFY(!qUncompressStream(source, destination, static_cast<QCompressionAlgorithm>(99)));
    QVERIFY(destination.data().isEmpty());
    QCOMPARE(source.pos(), 0);
}

QTEST_APPLESS_MAIN(tst_QCompression)
#include "tst_qcompression.moc"
