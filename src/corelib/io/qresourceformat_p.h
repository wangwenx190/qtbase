// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QRESOURCEFORMAT_P_H
#define QRESOURCEFORMAT_P_H

#include <QtCore/qglobal.h>
#include <QtCore/qmath.h>

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API. It exists purely as an
// implementation detail. This header file may change from version to
// version without notice, or even be removed.
//
// We mean it.
//

QT_BEGIN_NAMESPACE

class QIODevice;
class QString;

namespace QtPrivate {

// In v3, both of these codecs store a big-endian u64 decoded size before the
// compressed payload. V4 already has that size in the common payload header.
// LZMA2 stores a complete XZ stream. Compact LZMA1 stores the dictionary code
// followed by the model properties byte, then a raw LZMA1 stream.
inline constexpr quint16 RccLzma2Flag = 0x10;
inline constexpr quint16 RccCompactLzmaFlag = 0x20;
inline constexpr int RccV3DecodedSizeField = sizeof(quint64);
inline constexpr int RccCompactLzmaProperties = 2;
inline constexpr int RccCompactLzmaMinimumSize = RccCompactLzmaProperties + 5;
inline constexpr int RccXzMinimumSize = 32; // headers and index of an empty XZ stream

#ifndef QT_NO_COMPRESS
Q_CORE_EXPORT bool qCompressRccLzma(QIODevice &source, QIODevice &destination, int level,
                                  QString *error = nullptr);
Q_CORE_EXPORT bool qUncompressRccLzma(QIODevice &source, QIODevice &destination, qint64 decodedSize,
                                    QString *error);
#endif

}

namespace QtPrivate::RccV4 {

// All integers are big-endian. The three sections are stored in data, names,
// tree order. The legacy name table and child indexes are unchanged.
inline constexpr int Version = 4;
inline constexpr int HeaderSize = 36; // magic, version, three u64 offsets, flags
inline constexpr int NodeSize = 26; // v3 node with four additional bytes
inline constexpr int TimestampOffset = 18;
inline constexpr int PayloadHeaderSize = 16; // stored size, decoded size

// Large directories can use the reserved word at +14 as a nonzero
// offset into the names section. Each slot holds a one-based relative
// child index for the first occurrence of a hash, or zero for an empty slot.
inline constexpr int IndexOffset = 14;
inline constexpr uint MinIndexedChildren = 64;
inline uint indexSize(uint count) { return qNextPowerOfTwo(2 * count - 1); }
inline uint indexBucket(uint hash, uint mask)
{
    // qt_hash has very similar low bits for names with a common suffix.
    hash ^= hash >> 16;
    hash *= 0x7feb352du;
    return (hash ^ (hash >> 15)) & mask;
}

} // namespace QtPrivate::RccV4

QT_END_NAMESPACE

#endif // QRESOURCEFORMAT_P_H
