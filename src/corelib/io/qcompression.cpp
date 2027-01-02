// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qbytearray.h"

#ifndef QT_NO_COMPRESS

#include "qbuffer.h"
#include "qendian.h"
#include "qiodevice.h"
#include "qresourceformat_p.h"
#include "qscopeguard.h"
#include "qstring.h"

#include "../../3rdparty/zlib/lzma/7zCrc.h"
#include "../../3rdparty/zlib/lzma/Alloc.h"
#include "../../3rdparty/zlib/lzma/LzmaDec.h"
#include "../../3rdparty/zlib/lzma/LzmaEnc.h"
#include "../../3rdparty/zlib/lzma/XzCrc64.h"
#include "../../3rdparty/zlib/lzma/XzEnc.h"
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

#include <algorithm>
#include <array>
#include <limits>

QT_BEGIN_NAMESPACE

namespace {

constexpr qsizetype ChunkSize = 64 * 1024;
constexpr qsizetype LzmaHeaderSize = LZMA_PROPS_SIZE + sizeof(quint64);
constexpr quint64 UnknownLzmaSize = std::numeric_limits<quint64>::max();
constexpr quint32 MaxLzmaDictionarySize = 1u << 28;

struct CodecDevices
{
    QIODevice &source;
    QIODevice &destination;
    QString *errorMessage;
    bool failed = false;

    bool error(const QString &message)
    {
        failed = true;
        if (errorMessage)
            *errorMessage = message;
        return false;
    }

    bool validate()
    {
        if (errorMessage)
            errorMessage->clear();
        if (&source == &destination)
            return error(QStringLiteral("Source and destination must be different devices"));
        if (!source.isReadable() || !destination.isWritable())
            return error(QStringLiteral("Source must be open for reading and destination for writing"));
        if (source.isTextModeEnabled() || destination.isTextModeEnabled())
            return error(QStringLiteral("Source and destination must be open in binary mode"));
        return true;
    }

    qint64 read(char *data, qint64 size)
    {
        const qint64 n = source.read(data, size);
        if (n < 0) {
            error(QStringLiteral("Could not read the source: %1").arg(source.errorString()));
        } else if (n == 0 && !source.atEnd()) {
            error(QStringLiteral("Source read made no progress before end of input"));
            return -1;
        }
        return n;
    }

    bool write(const char *data, qint64 size)
    {
        while (size > 0) {
            const qint64 n = destination.write(data, size);
            if (n < 0)
                return error(QStringLiteral("Could not write the destination: %1")
                                     .arg(destination.errorString()));
            if (n == 0)
                return error(QStringLiteral("Destination write made no progress"));
            data += n;
            size -= n;
        }
        return true;
    }

    qint64 knownInputSize() const
    {
        if (source.isSequential())
            return -1;
        const qint64 size = source.size();
        const qint64 offset = source.pos();
        // Some special files report zero size despite having readable data.
        return size > offset && offset >= 0 ? size - offset : -1;
    }
};

static bool zstdError(CodecDevices &io, size_t result)
{
    return io.error(QStringLiteral("Zstandard: %1")
                            .arg(QLatin1StringView(ZSTD_getErrorName(result))));
}

static bool compressZstd(CodecDevices &io, int level)
{
    auto *context = ZSTD_createCCtx();
    if (!context)
        return io.error(QStringLiteral("Could not allocate a Zstandard compression context"));
    const auto release = qScopeGuard([&] { ZSTD_freeCCtx(context); });

    size_t result = ZSTD_CCtx_setParameter(context, ZSTD_c_compressionLevel, level);
    if (ZSTD_isError(result))
        return zstdError(io, result);
    const qint64 size = io.knownInputSize();
    const auto params = ZSTD_getCParams(level, size > 0 ? quint64(size) : ZSTD_CONTENTSIZE_UNKNOWN,
                                        0);
    // At high levels the default window can exceed the streaming decoder's limit.
    if (params.windowLog > ZSTD_WINDOWLOG_LIMIT_DEFAULT) {
        result = ZSTD_CCtx_setParameter(context, ZSTD_c_windowLog, ZSTD_WINDOWLOG_LIMIT_DEFAULT);
        if (ZSTD_isError(result))
            return zstdError(io, result);
    }
    if (size > 0) {
        result = ZSTD_CCtx_setPledgedSrcSize(context, size);
        if (ZSTD_isError(result))
            return zstdError(io, result);
    }

    QByteArray input(ChunkSize, Qt::Uninitialized);
    QByteArray output(ChunkSize, Qt::Uninitialized);
    for (;;) {
        const qint64 n = io.read(input.data(), input.size());
        if (n < 0)
            return false;
        const auto mode = n == 0 ? ZSTD_e_end : ZSTD_e_continue;
        ZSTD_inBuffer in = {input.constData(), size_t(n), 0};
        do {
            ZSTD_outBuffer out = {output.data(), size_t(output.size()), 0};
            result = ZSTD_compressStream2(context, &out, &in, mode);
            if (ZSTD_isError(result))
                return zstdError(io, result);
            if (!io.write(output.constData(), qint64(out.pos)))
                return false;
        } while (in.pos < in.size || (mode == ZSTD_e_end && result != 0));
        if (mode == ZSTD_e_end)
            return true;
    }
}

static bool uncompressZstd(CodecDevices &io)
{
    auto *context = ZSTD_createDCtx();
    if (!context)
        return io.error(QStringLiteral("Could not allocate a Zstandard decompression context"));
    const auto release = qScopeGuard([&] { ZSTD_freeDCtx(context); });

    QByteArray input(ChunkSize, Qt::Uninitialized);
    QByteArray output(ChunkSize, Qt::Uninitialized);
    ZSTD_inBuffer in = {input.constData(), 0, 0};
    size_t remaining = 1;
    bool eof = false;
    for (;;) {
        if (in.pos == in.size && !eof) {
            const qint64 n = io.read(input.data(), input.size());
            if (n < 0)
                return false;
            in.pos = 0;
            in.size = size_t(n);
            eof = n == 0;
        }
        if (eof && remaining == 0)
            return true;

        const size_t oldPos = in.pos;
        ZSTD_outBuffer out = {output.data(), size_t(output.size()), 0};
        remaining = ZSTD_decompressStream(context, &out, &in);
        if (ZSTD_isError(remaining))
            return zstdError(io, remaining);
        if (remaining != 0 && in.pos == oldPos && out.pos == 0)
            return io.error(QStringLiteral("Incomplete Zstandard frame"));
        if (!io.write(output.constData(), qint64(out.pos)))
            return false;
    }
}

static bool lzmaError(CodecDevices &io, SRes result)
{
    return io.error(QStringLiteral("LZMA codec error (%1)").arg(result));
}

struct LzmaSource : ISeqInStream
{
    explicit LzmaSource(CodecDevices &io) : ISeqInStream{read}, io(io) {}
    CodecDevices &io;

    static SRes read(ISeqInStreamPtr stream, void *data, size_t *size)
    {
        if (*size == 0)
            return SZ_OK;
        auto &io = static_cast<const LzmaSource *>(stream)->io;
        const qint64 n = io.read(static_cast<char *>(data), qint64(std::min(*size, size_t(ChunkSize))));
        *size = n < 0 ? 0 : size_t(n);
        return n < 0 ? SZ_ERROR_READ : SZ_OK;
    }
};

struct LzmaDestination : ISeqOutStream
{
    explicit LzmaDestination(CodecDevices &io) : ISeqOutStream{write}, io(io) {}
    CodecDevices &io;

    static size_t write(ISeqOutStreamPtr stream, const void *data, size_t size)
    {
        auto &io = static_cast<const LzmaDestination *>(stream)->io;
        return io.write(static_cast<const char *>(data), qint64(size)) ? size : 0;
    }
};

// LZMA SDK: lzma-specification.txt, "The new scheme to encode LZMA properties".
constexpr quint32 lzmaDictionarySize(Byte code)
{
    return code == 40 ? std::numeric_limits<quint32>::max()
                      : (quint32(2) | (code & 1)) << (code / 2 + 11);
}

static bool compressLzma(CodecDevices &io, int level, bool compact = false)
{
    const auto encoder = LzmaEnc_Create(&g_Alloc);
    if (!encoder)
        return io.error(QStringLiteral("Could not allocate an LZMA encoder"));
    const auto release = qScopeGuard([&] { LzmaEnc_Destroy(encoder, &g_Alloc, &g_Alloc); });

    CLzmaEncProps props;
    LzmaEncProps_Init(&props);
    props.level = level;
    props.writeEndMark = 1;
    props.numThreads = 1; // The SDK must call the QIODevice callbacks in the caller's thread.
    if (const qint64 size = io.knownInputSize(); size > 0)
        props.reduceSize = size;
    SRes result = LzmaEnc_SetProps(encoder, &props);
    if (result != SZ_OK)
        return lzmaError(io, result);

    std::array<Byte, LzmaHeaderSize> header;
    SizeT propsSize = LZMA_PROPS_SIZE;
    result = LzmaEnc_WriteProperties(encoder, header.data(), &propsSize);
    if (result != SZ_OK)
        return lzmaError(io, result);
    if (compact) {
        // Use the smallest representable dictionary at least as large as the
        // encoder's window. The model stays at the SDK defaults (lc + lp = 3).
        const quint32 dict = qFromLittleEndian<quint32>(header.data() + 1);
        if (dict > MaxLzmaDictionarySize)
            return io.error(QStringLiteral("LZMA dictionary exceeds 256 MiB"));
        Byte code = 0;
        while (lzmaDictionarySize(code) < dict)
            ++code;
        const Byte properties[] = {code, header[0]};
        static_assert(sizeof(properties) == QtPrivate::RccCompactLzmaProperties);
        if (!io.write(reinterpret_cast<const char *>(properties), sizeof(properties)))
            return false;
    } else {
        // LZMA-Alone: properties and an unknown decoded size; RCC compact
        // streams keep the decoded size in the resource metadata instead.
        qToLittleEndian(UnknownLzmaSize, header.data() + LZMA_PROPS_SIZE);
        if (!io.write(reinterpret_cast<const char *>(header.data()), header.size()))
            return false;
    }

    LzmaSource source(io);
    LzmaDestination destination(io);
    result = LzmaEnc_Encode(encoder, &destination, &source, nullptr, &g_Alloc, &g_Alloc);
    if (io.failed)
        return false;
    return result == SZ_OK || lzmaError(io, result);
}

static bool uncompressLzma(CodecDevices &io, qint64 decodedSize = -1)
{
    const bool compact = decodedSize >= 0;
    const qsizetype headerSize = compact ? QtPrivate::RccCompactLzmaProperties : LzmaHeaderSize;
    std::array<Byte, LzmaHeaderSize> header;
    for (qint64 offset = 0; offset < headerSize;) {
        const qint64 n = io.read(reinterpret_cast<char *>(header.data()) + offset,
                                 headerSize - offset);
        if (n < 0)
            return false;
        if (n == 0)
            return io.error(QStringLiteral("Incomplete LZMA header"));
        offset += n;
    }
    if (compact) {
        const Byte code = header[0];
        const Byte model = header[1];
        if (code > 40 || model >= 9 * 5 * 5 || (model % 9) + (model / 9 % 5) > 4)
            return io.error(QStringLiteral("Invalid compact LZMA properties"));
        header[0] = model;
        qToLittleEndian(lzmaDictionarySize(code), header.data() + 1);
    }
    if (qFromLittleEndian<quint32>(header.data() + 1) > MaxLzmaDictionarySize)
        return io.error(QStringLiteral("LZMA dictionary exceeds 256 MiB"));
    quint64 remaining = compact ? quint64(decodedSize)
                                : qFromLittleEndian<quint64>(header.data() + LZMA_PROPS_SIZE);
    const bool sizeKnown = remaining != UnknownLzmaSize;

    CLzmaDec decoder;
    LzmaDec_Construct(&decoder);
    const auto release = qScopeGuard([&] { LzmaDec_Free(&decoder, &g_Alloc); });
    const SRes allocation = LzmaDec_Allocate(&decoder, header.data(), LZMA_PROPS_SIZE, &g_Alloc);
    if (allocation != SZ_OK)
        return lzmaError(io, allocation);
    LzmaDec_Init(&decoder);

    QByteArray input(ChunkSize, Qt::Uninitialized);
    QByteArray output(ChunkSize, Qt::Uninitialized);
    size_t pos = 0;
    size_t inputSize = 0;
    bool eof = false;
    for (;;) {
        if (pos == inputSize && !eof) {
            const qint64 n = io.read(input.data(), input.size());
            if (n < 0)
                return false;
            pos = 0;
            inputSize = size_t(n);
            eof = n == 0;
        }
        SizeT consumed = inputSize - pos;
        SizeT produced = size_t(std::min(remaining, quint64(output.size())));
        const auto mode = sizeKnown && remaining <= quint64(output.size())
                ? LZMA_FINISH_END : LZMA_FINISH_ANY;
        ELzmaStatus status;
        const SRes result = LzmaDec_DecodeToBuf(
                &decoder, reinterpret_cast<Byte *>(output.data()), &produced,
                reinterpret_cast<const Byte *>(input.constData() + pos), &consumed, mode, &status);
        if (result != SZ_OK)
            return lzmaError(io, result);
        pos += consumed;
        if (sizeKnown)
            remaining -= produced;

        const bool finished = status == LZMA_STATUS_FINISHED_WITH_MARK
                || (sizeKnown && remaining == 0 && status == LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK);
        if (finished && sizeKnown && remaining != 0)
            return io.error(QStringLiteral("Decoded LZMA size does not match the header"));
        if (!io.write(output.constData(), qint64(produced)))
            return false;
        if (finished) {
            if (pos != inputSize)
                return io.error(QStringLiteral("Trailing data after the LZMA stream"));
            const qint64 tail = io.read(input.data(), 1);
            if (tail < 0)
                return false;
            return tail == 0 || io.error(QStringLiteral("Trailing data after the LZMA stream"));
        }
        if (consumed == 0 && produced == 0)
            return io.error(QStringLiteral("Incomplete LZMA stream"));
    }
}

static void initializeXzChecks()
{
    static const bool initialized = [] {
        CrcGenerateTable();
        Crc64GenerateTable();
        Sha256Prepare();
        return true;
    }();
    Q_UNUSED(initialized);
}

static bool xzError(CodecDevices &io, SRes result)
{
    return io.error(QStringLiteral("XZ codec error (%1)").arg(result));
}

static bool compressXz(CodecDevices &io, int level)
{
    initializeXzChecks();
    const auto encoder = XzEnc_Create(&g_Alloc, &g_Alloc);
    if (!encoder)
        return io.error(QStringLiteral("Could not allocate an XZ encoder"));
    const auto release = qScopeGuard([&] { XzEnc_Destroy(encoder); });

    CXzProps props;
    XzProps_Init(&props);
    props.checkId = XZ_CHECK_CRC64;
    props.numTotalThreads = 1;
    props.lzma2Props.lzmaProps.level = level;
    if (const qint64 size = io.knownInputSize(); size > 0) {
        props.reduceSize = size;
        XzEnc_SetDataSize(encoder, size);
    }

    SRes result = XzEnc_SetProps(encoder, &props);
    if (result != SZ_OK)
        return xzError(io, result);
    LzmaSource source(io);
    LzmaDestination destination(io);
    result = XzEnc_Encode(encoder, &destination, &source, nullptr);
    return !io.failed && (result == SZ_OK || xzError(io, result));
}

static bool uncompressXz(CodecDevices &io)
{
    initializeXzChecks();
    // The SDK allocates the decoded LZMA2 dictionary through this allocator.
    // Bound a dictionary allocation even when the stream is malformed.
    struct DecoderAllocator : ISzAlloc
    {
        mutable bool limitExceeded = false;
        DecoderAllocator() : ISzAlloc{allocate, g_Alloc.Free} {}

        static void *allocate(ISzAllocPtr allocator, size_t size)
        {
            if (size > MaxLzmaDictionarySize) {
                static_cast<const DecoderAllocator *>(allocator)->limitExceeded = true;
                return nullptr;
            }
            return ISzAlloc_Alloc(&g_Alloc, size);
        }
    } allocator;
    CXzUnpacker decoder;
    XzUnpacker_Construct(&decoder, &allocator);
    const auto release = qScopeGuard([&] { XzUnpacker_Free(&decoder); });
    XzUnpacker_Init(&decoder);

    QByteArray input(ChunkSize, Qt::Uninitialized);
    QByteArray output(ChunkSize, Qt::Uninitialized);
    size_t pos = 0;
    size_t inputSize = 0;
    bool eof = false;
    for (;;) {
        if (pos == inputSize && !eof) {
            const qint64 n = io.read(input.data(), input.size());
            if (n < 0)
                return false;
            pos = 0;
            inputSize = size_t(n);
            eof = n == 0;
        }

        SizeT consumed = inputSize - pos;
        SizeT produced = size_t(output.size());
        ECoderStatus status;
        const SRes result = XzUnpacker_Code(
                &decoder, reinterpret_cast<Byte *>(output.data()), &produced,
                reinterpret_cast<const Byte *>(input.constData() + pos), &consumed, eof,
                CODER_FINISH_ANY, &status);
        if (allocator.limitExceeded)
            return io.error(QStringLiteral("LZMA2 dictionary exceeds 256 MiB"));
        if (result != SZ_OK)
            return xzError(io, result);
        if (!io.write(output.constData(), qint64(produced)))
            return false;
        pos += consumed;
        if (eof && XzUnpacker_IsStreamWasFinished(&decoder))
            return true;
        if (consumed == 0 && produced == 0)
            return io.error(QStringLiteral("Incomplete XZ stream"));
    }
}

class ByteArrayOutput final : public QIODevice
{
public:
    ByteArrayOutput() { open(WriteOnly | Unbuffered); }
    bool isSequential() const override { return true; }
    QByteArray bytes = QByteArrayLiteral("");

private:
    qint64 readData(char *, qint64) override { return -1; }
    qint64 writeData(const char *data, qint64 size) override
    {
        if (size > QByteArray::maxSize() - bytes.size())
            return -1;
        bytes.append(data, qsizetype(size));
        return size;
    }
};

template <typename Transform>
QByteArray transformByteArray(const uchar *data, qsizetype size, Transform transform)
{
    if (size < 0 || size > QByteArray::maxSize() || (!data && size != 0))
        return {};
    QBuffer source;
    source.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(data), size));
    if (!source.open(QIODevice::ReadOnly))
        return {};
    ByteArrayOutput destination;
    if (!transform(source, destination))
        return {};
    return std::move(destination.bytes);
}

} // unnamed namespace

bool QtPrivate::qCompressRccLzma(QIODevice &source, QIODevice &destination, int level,
                                QString *error)
{
    CodecDevices io{source, destination, error};
    if (!io.validate())
        return false;
    if (level < -1 || level > 9)
        return io.error(QStringLiteral("Invalid LZMA compression level"));
    return compressLzma(io, level == -1 ? 5 : level, true);
}

bool QtPrivate::qUncompressRccLzma(QIODevice &source, QIODevice &destination, qint64 decodedSize,
                                  QString *error)
{
    CodecDevices io{source, destination, error};
    return io.validate() && decodedSize >= 0 && uncompressLzma(io, decodedSize);
}

QByteArray qCompress(const uchar *data, qsizetype nbytes, QCompressionAlgorithm algorithm,
                     int compressionLevel)
{
    if (algorithm == QCompressionAlgorithm::Zstd)
        return qCompress(data, nbytes, compressionLevel);
    return transformByteArray(data, nbytes, [&](QIODevice &source, QIODevice &destination) {
        return qCompressStream(source, destination, algorithm, compressionLevel);
    });
}

QByteArray qUncompress(const uchar *data, qsizetype nbytes, QCompressionAlgorithm algorithm)
{
    if (algorithm == QCompressionAlgorithm::Zstd)
        return qUncompress(data, nbytes);
    return transformByteArray(data, nbytes, [&](QIODevice &source, QIODevice &destination) {
        return qUncompressStream(source, destination, algorithm);
    });
}

/*!
    \enum QCompressionAlgorithm
    \relates QByteArray
    \since 6.14

    Selects the format used by qCompressStream() and qUncompressStream().

    \value Zstd The Zstandard frame format.
    \value Lzma The LZMA-Alone format (\c{.lzma}), not an XZ or 7z archive.
    \value Lzma2 The XZ container format (\c{.xz}) with LZMA2 compression.
*/

/*!
    \relates QByteArray
    \since 6.14

    Compresses bytes from the current position of \a source through end of
    input and writes a complete stream to \a destination. The input and
    output are transferred in chunks; the complete input and output are
    not held in memory. An empty source produces a valid compressed stream.

    \a algorithm selects Zstandard (the default), LZMA-Alone, or LZMA2 in
    an XZ stream with a CRC64 integrity check. A Zstandard frame includes
    the uncompressed size when it can be obtained from the source. Neither
    LZMA format requires the uncompressed size in advance.

    For Zstandard, \a compressionLevel can be 0 through 22 (0 lets Zstandard
    choose its default), or -1 to use 14. For LZMA and LZMA2 it can be 0 through 9, or
    -1 to use 5. Higher levels can use substantially more time and memory.
    Invalid levels return \c false.

    Open \a source for reading and \a destination for writing, in binary
    mode. They must be distinct devices. This is a synchronous operation:
    the devices must make progress on read and write calls, and an
    end-of-input read must return zero. The function does not wait for
    asynchronous devices or close either device.

    Returns \c true on success. On failure it returns \c false and, if
    \a errorMessage is not null, sets it to a description of the failure.
    On success \a errorMessage is cleared. The destination may contain
    partial output on failure. Use QSaveFile and commit only on success
    to avoid replacing an existing file with partial output.

    \code
    QFile source("data.bin");
    QSaveFile destination("data.bin.zst");
    QString error;
    const bool saved = source.open(QIODevice::ReadOnly)
            && destination.open(QIODevice::WriteOnly)
            && qCompressStream(source, destination, QCompressionAlgorithm::Zstd, -1, &error)
            && destination.commit();
    \endcode

    \sa qUncompressStream(), qCompress()
*/
bool qCompressStream(QIODevice &source, QIODevice &destination, QCompressionAlgorithm algorithm,
                     int compressionLevel, QString *errorMessage)
{
    CodecDevices io{source, destination, errorMessage};
    if (!io.validate())
        return false;
    switch (algorithm) {
    case QCompressionAlgorithm::Zstd:
        if (compressionLevel < -1 || compressionLevel > ZSTD_maxCLevel())
            return io.error(QStringLiteral("Invalid Zstandard compression level"));
        return compressZstd(io, compressionLevel == -1 ? 14 : compressionLevel);
    case QCompressionAlgorithm::Lzma:
        if (compressionLevel < -1 || compressionLevel > 9)
            return io.error(QStringLiteral("Invalid LZMA compression level"));
        return compressLzma(io, compressionLevel == -1 ? 5 : compressionLevel);
    case QCompressionAlgorithm::Lzma2:
        if (compressionLevel < -1 || compressionLevel > 9)
            return io.error(QStringLiteral("Invalid LZMA2 compression level"));
        return compressXz(io, compressionLevel == -1 ? 5 : compressionLevel);
    }
    return io.error(QStringLiteral("Unknown compression algorithm"));
}

/*!
    \relates QByteArray
    \since 6.14

    Decompresses data from the current position of \a source through end of
    input, writing the decoded bytes to \a destination as they become
    available. Select the input format with \a algorithm; it is not
    detected automatically.

    The Zstandard decoder accepts standard frames with or without a
    declared content size, including data produced by qCompress().
    Concatenated Zstandard frames are decoded in order. The LZMA decoder
    accepts a single LZMA-Alone stream with either a known size or an
    end marker. The LZMA2 decoder accepts XZ streams, including concatenated
    streams, and verifies their integrity checks. The maximum supported window
    or dictionary size is 128 MiB for Zstandard and 256 MiB for LZMA and LZMA2.

    The devices must be distinct and already open in binary mode, with
    \a source readable and \a destination writable. As with
    qCompressStream(), the devices must support synchronous reads and
    writes; neither device is closed by this function.

    Returns \c true on success. Invalid or incomplete input and device
    errors return \c false, even if some bytes have already been written.
    If \a errorMessage is not null, it is cleared on success and set to
    a description on failure.

    \sa qCompressStream(), qUncompress()
*/
bool qUncompressStream(QIODevice &source, QIODevice &destination, QCompressionAlgorithm algorithm,
                       QString *errorMessage)
{
    CodecDevices io{source, destination, errorMessage};
    if (!io.validate())
        return false;
    switch (algorithm) {
    case QCompressionAlgorithm::Zstd:
        return uncompressZstd(io);
    case QCompressionAlgorithm::Lzma:
        return uncompressLzma(io);
    case QCompressionAlgorithm::Lzma2:
        return uncompressXz(io);
    }
    return io.error(QStringLiteral("Unknown compression algorithm"));
}

QT_END_NAMESPACE

#endif // QT_NO_COMPRESS
