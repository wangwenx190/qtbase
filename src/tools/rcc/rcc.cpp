// Copyright (C) 2018 The Qt Company Ltd.
// Copyright (C) 2018 Intel Corporation.
// Copyright (C) 2024 Christoph Cullmann <christoph@cullmann.io>
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:significant reason:default

#include "rcc.h"
#include "../../corelib/io/qresourceformat_p.h"

#include <qbuffer.h>
#include <qbytearray.h>
#include <qcryptographichash.h>
#include <qdatetime.h>
#include <qdebug.h>
#include <qdir.h>
#include <qdirlisting.h>
#include <qendian.h>
#include <qfile.h>
#include <qiodevice.h>
#include <qlocale.h>
#include <qstack.h>
#include <qtemporaryfile.h>
#include <qxmlstream.h>

#include <algorithm>

// Note: A copy of this file is used in Qt Widgets Designer (qttools/src/designer/src/lib/shared/rcc.cpp)

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;
namespace RccV4 = QtPrivate::RccV4;

enum {
    CONSTANT_USENAMESPACE = 1,
    CONSTANT_COMPRESSLEVEL_DEFAULT = -1,
    CONSTANT_ZSTD_LEVEL_DEFAULT = 3,
    CONSTANT_COMPRESSTHRESHOLD_DEFAULT = 70
};

#ifndef QT_NO_COMPRESS
Q_CORE_EXPORT QByteArray qCompressZlib(const uchar* data, qsizetype nbytes, int compressionLevel);
Q_CORE_EXPORT QByteArray qUncompressZlib(const uchar* data, qsizetype nbytes);
Q_CORE_EXPORT QByteArray qCompressZstd(const uchar* data, qsizetype nbytes, int compressionLevel);
Q_CORE_EXPORT QByteArray qUncompressZstd(const uchar* data, qsizetype nbytes);
Q_CORE_EXPORT QByteArray qCompressLzma(const uchar* data, qsizetype nbytes, int compressionLevel);
Q_CORE_EXPORT QByteArray qUncompressLzma(const uchar* data, qsizetype nbytes);

template <bool CompactLzma>
static QByteArray compressLzmaWithSize(const uchar *data, qsizetype size, int level)
{
    QBuffer source;
    source.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(data), size));
    source.open(QIODevice::ReadOnly);

    QBuffer compressed;
    compressed.open(QIODevice::WriteOnly);
    char header[QtPrivate::RccV3DecodedSizeField];
    qToBigEndian(quint64(size), header);
    if (compressed.write(header, sizeof(header)) != sizeof(header)
        || !(CompactLzma ? QtPrivate::qCompressRccLzma(source, compressed, level)
                         : qCompressStream(source, compressed, QCompressionAlgorithm::Lzma2, level)))
        return {};
    return std::move(compressed.buffer());
}
#endif // QT_NO_COMPRESS

void RCCResourceLibrary::write(const char *str, int len)
{
    int n = m_out.size();
    m_out.resize(n + len);
    memcpy(m_out.data() + n, str, len);
}

void RCCResourceLibrary::writeByteArray(const QByteArray &other)
{
    if (m_format == Pass2) {
        m_outDevice->write(other);
    } else {
        m_out.append(other);
    }
}

static inline QString msgOpenReadFailed(const QString &fname, const QString &why)
{
    return QString::fromLatin1("Unable to open %1 for reading: %2\n").arg(fname, why);
}


///////////////////////////////////////////////////////////
//
// RCCFileInfo
//
///////////////////////////////////////////////////////////

class RCCFileInfo
{
public:
    enum Flags
    {
        // must match qresource.cpp
        NoFlags = 0x00,
        Compressed = 0x01,
        Directory = 0x02,
        CompressedZstd = 0x04,
        CompressedLzma = 0x08,
        CompressedLzma2 = QtPrivate::RccLzma2Flag,
        CompressedLzmaCompact = QtPrivate::RccCompactLzmaFlag
    };


    RCCFileInfo() = default;
    RCCFileInfo(const QString &name, const QFileInfo &fileInfo, QLocale::Language language,
                QLocale::Territory territory, uint flags,
                RCCResourceLibrary::CompressionAlgorithm compressAlgo, int compressLevel,
                int compressThreshold, bool isEmpty);

    ~RCCFileInfo();
    RCCFileInfo(const RCCFileInfo &) = delete;
    RCCFileInfo &operator=(const RCCFileInfo &) = delete;
    RCCFileInfo(RCCFileInfo &&) = default;
    RCCFileInfo &operator=(RCCFileInfo &&other) = delete;

    QString resourceName() const;

    struct DeduplicationKey {
        RCCResourceLibrary::CompressionAlgorithm compressAlgo;
        int compressLevel;
        int compressThreshold;
        QByteArray hash;

        bool operator==(const DeduplicationKey &other) const
        {
            return compressAlgo == other.compressAlgo &&
                   compressLevel == other.compressLevel &&
                   compressThreshold == other.compressThreshold &&
                   hash == other.hash;
        }
    };

    typedef QMultiHash<DeduplicationKey, RCCFileInfo*> DeduplicationMultiHash;

public:
    qint64 writeDataBlob(RCCResourceLibrary &lib,
                         qint64 offset,
                         DeduplicationMultiHash &dedupByContent,
                         QString *errorMessage);
    qint64 writeDataName(RCCResourceLibrary &, qint64 offset);
    void writeDataInfo(RCCResourceLibrary &lib);

    int m_flags = NoFlags;
    QLocale::Language m_language = QLocale::C;
    QLocale::Territory m_territory = QLocale::AnyTerritory;
    QString m_name;
    QFileInfo m_fileInfo;
    RCCFileInfo *m_parent = nullptr;
    QMultiHash<QString, RCCFileInfo *> m_children;

    RCCResourceLibrary::CompressionAlgorithm m_compressAlgo = RCCResourceLibrary::CompressionAlgorithm::Zstd;
    int m_compressLevel = CONSTANT_COMPRESSLEVEL_DEFAULT;
    int m_compressThreshold = CONSTANT_COMPRESSTHRESHOLD_DEFAULT;
    bool m_isEmpty = false;

    QList<RCCFileInfo *> m_sortedChildren;
    uint m_nameHash = 0;
    uint m_indexOffset = 0;
    qint64 m_nameOffset = 0;
    qint64 m_dataOffset = 0;
    qint64 m_childOffset = 0;
};

static size_t qHash(const RCCFileInfo::DeduplicationKey &key, size_t seed) noexcept
{
    return qHashMulti(seed, key.compressAlgo, key.compressLevel, key.compressThreshold, key.hash);
}

RCCFileInfo::RCCFileInfo(const QString &name, const QFileInfo &fileInfo, QLocale::Language language,
                         QLocale::Territory territory, uint flags,
                         RCCResourceLibrary::CompressionAlgorithm compressAlgo, int compressLevel,
                         int compressThreshold, bool isEmpty)
    : m_flags(flags),
      m_language(language),
      m_territory(territory),
      m_name(name),
      m_fileInfo(fileInfo),
      m_compressAlgo(compressAlgo),
      m_compressLevel(compressLevel),
      m_compressThreshold(compressThreshold),
      m_isEmpty(isEmpty)
{
}

RCCFileInfo::~RCCFileInfo()
{
    qDeleteAll(m_children);
}

QString RCCFileInfo::resourceName() const
{
    QString resource = m_name;
    for (RCCFileInfo *p = m_parent; p; p = p->m_parent)
        resource = resource.prepend(p->m_name + u'/');
    resource.prepend(u':');
    return resource;
}

void RCCFileInfo::writeDataInfo(RCCResourceLibrary &lib)
{
    const bool text = lib.m_format == RCCResourceLibrary::C_Code;
    const bool pass1 = lib.m_format == RCCResourceLibrary::Pass1;
    const bool python = lib.m_format == RCCResourceLibrary::Python_Code;
    //some info
    if (text || pass1) {
        if (m_language != QLocale::C) {
            lib.writeString("  // ");
            lib.writeByteArray(resourceName().toLocal8Bit());
            lib.writeString(" [");
            lib.writeByteArray(QByteArray::number(m_territory));
            lib.writeString("::");
            lib.writeByteArray(QByteArray::number(m_language));
            lib.writeString("[\n  ");
        } else {
            lib.writeString("  // ");
            lib.writeByteArray(resourceName().toLocal8Bit());
            lib.writeString("\n  ");
        }
    }

    //pointer data
    if (m_flags & RCCFileInfo::Directory) {
        // name offset
        lib.writeNumber4(m_nameOffset);

        // flags
        lib.writeNumber2(m_flags);

        // child count
        lib.writeNumber4(m_children.size());

        // first child offset
        lib.writeNumber4(m_childOffset);
        if (lib.formatVersion() == RccV4::Version)
            lib.writeNumber4(m_indexOffset);
    } else {
        // name offset
        lib.writeNumber4(m_nameOffset);

        // flags
        lib.writeNumber2(m_flags);

        // locale
        lib.writeNumber2(m_territory);
        lib.writeNumber2(m_language);

        //data offset
        if (lib.formatVersion() == RccV4::Version)
            lib.writeNumber8(m_dataOffset);
        else
            lib.writeNumber4(m_dataOffset);
    }
    if (text || pass1)
        lib.writeChar('\n');
    else if (python)
        lib.writeString("\\\n");

    if (lib.formatVersion() >= 2) {
        // last modified time stamp
        const QDateTime lastModified = m_fileInfo.lastModified(QTimeZone::UTC);
        quint64 lastmod = quint64(lastModified.isValid() ? lastModified.toMSecsSinceEpoch() : 0);
        static const quint64 sourceDate = 1000 * qgetenv("QT_RCC_SOURCE_DATE_OVERRIDE").toULongLong();
        if (sourceDate != 0)
            lastmod = sourceDate;
        static const quint64 sourceDate2 = 1000 * qgetenv("SOURCE_DATE_EPOCH").toULongLong();
        if (sourceDate2 != 0)
            lastmod = sourceDate2;
        lib.writeNumber8(lastmod);
        if (text || pass1)
            lib.writeChar('\n');
        else if (python)
            lib.writeString("\\\n");
    }
}

qint64 RCCFileInfo::writeDataBlob(RCCResourceLibrary &lib,
                                  qint64 offset,
                                  DeduplicationMultiHash &dedupByContent,
                                  QString *errorMessage)
{
    const bool text = lib.m_format == RCCResourceLibrary::C_Code;
    const bool pass1 = lib.m_format == RCCResourceLibrary::Pass1;
    const bool pass2 = lib.m_format == RCCResourceLibrary::Pass2;
    const bool binary = lib.m_format == RCCResourceLibrary::Binary;
    const bool python = lib.m_format == RCCResourceLibrary::Python_Code;

    //capture the offset
    m_dataOffset = offset;
    QByteArray data;

    // determine compession algorithm & level early as used in de-duplication keys
    // this avoid corruption for the two pass variants (QTBUG-137546)
#ifndef QT_NO_COMPRESS
    using Compression = RCCResourceLibrary::CompressionAlgorithm;
    if (m_compressAlgo == RCCResourceLibrary::CompressionAlgorithm::Best) {
        m_compressAlgo = lib.m_formatVersion >= 3 ? Compression::Lzma2 : Compression::Lzma;
        m_compressLevel = 9;
    } else if (m_compressAlgo == Compression::Zstd && m_compressLevel == CONSTANT_COMPRESSLEVEL_DEFAULT) {
        m_compressLevel = CONSTANT_ZSTD_LEVEL_DEFAULT;
    }
    if (m_compressAlgo == Compression::Lzma2 && lib.m_formatVersion < 3) {
        *errorMessage = u"LZMA2 requires RCC format version 3 or later"_s;
        return 0;
    }
#endif

    if (!m_isEmpty) {
        // find the data to be written
        const QString absoluteFilePath = m_fileInfo.absoluteFilePath();
        QFile file(absoluteFilePath);
        if (!file.open(QFile::ReadOnly)) {
            *errorMessage = msgOpenReadFailed(absoluteFilePath, file.errorString());
            return 0;
        }
        data = file.readAll();

        // de-duplicate the same file content, we can re-use already written data
        // we only do that if we have the same compression settings
        const DeduplicationKey key{m_compressAlgo, m_compressLevel, m_compressThreshold,
                                   QCryptographicHash::hash(data, QCryptographicHash::Sha256)};
        const QList<RCCFileInfo *> potentialCandidates = dedupByContent.values(key);
        for (const RCCFileInfo *candidate : potentialCandidates) {
            // check real content, we can have collisions
            QFile candidateFile(candidate->m_fileInfo.absoluteFilePath());
            if (!candidateFile.open(QFile::ReadOnly)) {
                *errorMessage = msgOpenReadFailed(candidate->m_fileInfo.absoluteFilePath(),
                                                  candidateFile.errorString());
                return 0;
            }
            if (data != candidateFile.readAll())
                continue;
            // just remember the offset & flags with final compression state
            // of the already written data and be done
            m_dataOffset = candidate->m_dataOffset;
            m_flags = candidate->m_flags;
            return offset;
        }
        dedupByContent.insert(key, this);
    }

    // Check if compression is useful for this file
    if (data.size() != 0 && m_compressAlgo != RCCResourceLibrary::CompressionAlgorithm::None) {
#ifndef QT_NO_COMPRESS
        using qCompressPFN = QByteArray(*)(const uchar*, qsizetype, int);
        qCompressPFN qCompressPtr = nullptr;
        QString algoName{};
        int compressedFlag = 0;
        switch (m_compressAlgo) {
            case RCCResourceLibrary::CompressionAlgorithm::Zlib: {
                qCompressPtr = qCompressZlib;
                algoName = u"zlib"_s;
                compressedFlag = Compressed;
                break;
            }
            case RCCResourceLibrary::CompressionAlgorithm::Zstd: {
                qCompressPtr = qCompressZstd;
                algoName = u"zstd"_s;
                compressedFlag = CompressedZstd;
                break;
            }
            case RCCResourceLibrary::CompressionAlgorithm::Lzma: {
                const bool compact = lib.m_formatVersion >= 3;
                qCompressPtr = compact ? compressLzmaWithSize<true> : qCompressLzma;
                algoName = u"lzma"_s;
                compressedFlag = compact ? CompressedLzmaCompact : CompressedLzma;
                break;
            }
            case RCCResourceLibrary::CompressionAlgorithm::Lzma2:
                qCompressPtr = compressLzmaWithSize<false>;
                algoName = u"lzma2"_s;
                compressedFlag = CompressedLzma2;
                break;
            case RCCResourceLibrary::CompressionAlgorithm::None:
            case RCCResourceLibrary::CompressionAlgorithm::Best:
                Q_UNREACHABLE();
        }
        Q_ASSERT(qCompressPtr);
        Q_ASSERT(!algoName.isEmpty());
        Q_ASSERT(compressedFlag > 0);
        QByteArray compressed =
                    qCompressPtr(reinterpret_cast<uchar *>(data.data()), data.size(), m_compressLevel);
        int compressRatio = int(100.0 * (data.size() - compressed.size()) / data.size());
        if (!compressed.isEmpty() && compressRatio >= m_compressThreshold) {
            if (lib.verbose()) {
                QString msg = QString::fromLatin1("%1: note: compressed using %2 (%3 -> %4)\n")
                        .arg(m_name).arg(algoName).arg(data.size()).arg(compressed.size());
                lib.m_errorDevice->write(msg.toUtf8());
            }
            data = std::move(compressed);
            lib.m_overallFlags |= compressedFlag;
            m_flags |= compressedFlag;
        } else if (lib.verbose()) {
            QString msg = QString::fromLatin1("%1: note: not compressed\n").arg(m_name);
            lib.m_errorDevice->write(msg.toUtf8());
        }
#endif // QT_NO_COMPRESS
    }

    // some info
    if (text || pass1) {
        lib.writeString("  // ");
        lib.writeByteArray(m_fileInfo.fileName().toLocal8Bit());
        lib.writeString("\n  ");
    }

    // write the length
    if (text || binary || pass2 || python)
        lib.writeNumber4(data.size());
    if (text || pass1)
        lib.writeString("\n  ");
    else if (python)
        lib.writeString("\\\n");
    offset += 4;

    // write the payload
    const char *p = data.constData();
    if (text || python) {
        for (int i = data.size(), j = 0; --i >= 0; --j) {
            lib.writeHex(*p++);
            if (j == 0) {
                if (text)
                    lib.writeString("\n  ");
                else
                    lib.writeString("\\\n");
                j = 16;
            }
        }
    } else if (binary || pass2) {
        lib.writeByteArray(data);
    }
    offset += data.size();

    // done
    if (text || pass1)
        lib.writeString("\n  ");
    else if (python)
        lib.writeString("\\\n");

    return offset;
}

qint64 RCCFileInfo::writeDataName(RCCResourceLibrary &lib, qint64 offset)
{
    const bool text = lib.m_format == RCCResourceLibrary::C_Code;
    const bool pass1 = lib.m_format == RCCResourceLibrary::Pass1;
    const bool python = lib.m_format == RCCResourceLibrary::Python_Code;

    // capture the offset
    m_nameOffset = offset;

    // some info
    if (text || pass1) {
        lib.writeString("  // ");
        lib.writeByteArray(m_name.toLocal8Bit());
        lib.writeString("\n  ");
    }

    // write the length
    lib.writeNumber2(m_name.size());
    if (text || pass1)
        lib.writeString("\n  ");
    else if (python)
        lib.writeString("\\\n");
    offset += 2;

    // write the hash
    lib.writeNumber4(m_nameHash);
    if (text || pass1)
        lib.writeString("\n  ");
    else if (python)
        lib.writeString("\\\n");
    offset += 4;

    // write the m_name
    const QChar *unicode = m_name.unicode();
    for (int i = 0; i < m_name.size(); ++i) {
        lib.writeNumber2(unicode[i].unicode());
        if ((text || pass1) && i % 16 == 0)
            lib.writeString("\n  ");
        else if (python && i % 16 == 0)
            lib.writeString("\\\n");
    }
    offset += m_name.size()*2;

    // done
    if (text || pass1)
        lib.writeString("\n  ");
    else if (python)
        lib.writeString("\\\n");

    return offset;
}


///////////////////////////////////////////////////////////
//
// RCCResourceLibrary
//
///////////////////////////////////////////////////////////

RCCResourceLibrary::Strings::Strings() :
   TAG_RCC("RCC"_L1),
   TAG_RESOURCE("qresource"_L1),
   TAG_FILE("file"_L1),
   ATTRIBUTE_LANG("lang"_L1),
   ATTRIBUTE_PREFIX("prefix"_L1),
   ATTRIBUTE_ALIAS("alias"_L1),
   ATTRIBUTE_EMPTY("empty"_L1),
   ATTRIBUTE_THRESHOLD("threshold"_L1),
   ATTRIBUTE_COMPRESS("compress"_L1),
   ATTRIBUTE_COMPRESSALGO(QStringLiteral("compression-algorithm"))
{
}

RCCResourceLibrary::RCCResourceLibrary(quint8 formatVersion)
  : m_root(nullptr),
    m_format(C_Code),
    m_verbose(false),
#ifdef QT_NO_COMPRESS
    m_compressionAlgo(CompressionAlgorithm::None),
#else
    m_compressionAlgo(CompressionAlgorithm::Zstd),
#endif
    m_compressLevel(CONSTANT_COMPRESSLEVEL_DEFAULT),
    m_compressThreshold(CONSTANT_COMPRESSTHRESHOLD_DEFAULT),
    m_treeOffset(0),
    m_namesOffset(0),
    m_dataOffset(0),
    m_overallFlags(0),
    m_useNameSpace(CONSTANT_USENAMESPACE),
    m_errorDevice(nullptr),
    m_outDevice(nullptr),
    m_formatVersion(formatVersion)
{
    if (formatVersion != RccV4::Version)
        m_out.reserve(30 * 1000 * 1000);
}

RCCResourceLibrary::~RCCResourceLibrary()
{
    delete m_root;
}

enum RCCXmlTag {
    RccTag,
    ResourceTag,
    FileTag
};
Q_DECLARE_TYPEINFO(RCCXmlTag, Q_PRIMITIVE_TYPE);

static bool parseBoolean(QStringView value, QString *errorMsg)
{
    if (value.compare("true"_L1, Qt::CaseInsensitive) == 0)
        return true;
    if (value.compare("false"_L1, Qt::CaseInsensitive) == 0)
        return false;

    *errorMsg = QString::fromLatin1("Invalid value for boolean attribute: '%1'").arg(value);
    return false;
}

bool RCCResourceLibrary::interpretResourceFile(QIODevice *inputDevice,
    const QString &fname, QString currentPath, bool listMode)
{
    Q_ASSERT(m_errorDevice);
    const QChar slash = u'/';
    if (!currentPath.isEmpty() && !currentPath.endsWith(slash))
        currentPath += slash;

    QXmlStreamReader reader(inputDevice);
    QStack<RCCXmlTag> tokens;

    QString prefix;
    QLocale::Language language = QLocale::c().language();
    QLocale::Territory territory = QLocale::c().territory();
    QString alias;
    bool empty = false;
    auto compressAlgo = m_compressionAlgo;
    int compressLevel = m_compressLevel;
    int compressThreshold = m_compressThreshold;

    while (!reader.atEnd()) {
        QXmlStreamReader::TokenType t = reader.readNext();
        switch (t) {
        case QXmlStreamReader::StartElement:
            if (reader.name() == m_strings.TAG_RCC) {
                if (!tokens.isEmpty())
                    reader.raiseError("expected <RCC> tag"_L1);
                else
                    tokens.push(RccTag);
            } else if (reader.name() == m_strings.TAG_LEGAL) {
                if (tokens.isEmpty() || tokens.top() != RccTag) {
                    reader.raiseError("unexpected <legal> tag"_L1);
                } else {
                    m_legal = reader.readElementText().trimmed();
                }
            } else if (reader.name() == m_strings.TAG_RESOURCE) {
                if (tokens.isEmpty() || tokens.top() != RccTag) {
                    reader.raiseError("unexpected <RESOURCE> tag"_L1);
                } else {
                    tokens.push(ResourceTag);

                    QXmlStreamAttributes attributes = reader.attributes();
                    language = QLocale::c().language();
                    territory = QLocale::c().territory();

                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_LANG)) {
                        QString attribute = attributes.value(m_strings.ATTRIBUTE_LANG).toString();
                        QLocale lang = QLocale(attribute);
                        language = lang.language();
                        if (2 == attribute.size()) {
                            // Language only
                            territory = QLocale::AnyTerritory;
                        } else {
                            territory = lang.territory();
                        }
                    }

                    prefix.clear();
                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_PREFIX))
                        prefix = attributes.value(m_strings.ATTRIBUTE_PREFIX).toString();
                    if (!prefix.startsWith(slash))
                        prefix.prepend(slash);
                    if (!prefix.endsWith(slash))
                        prefix += slash;
                }
            } else if (reader.name() == m_strings.TAG_FILE) {
                if (tokens.isEmpty() || tokens.top() != ResourceTag) {
                    reader.raiseError("unexpected <FILE> tag"_L1);
                } else {
                    tokens.push(FileTag);

                    QXmlStreamAttributes attributes = reader.attributes();
                    alias.clear();
                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_ALIAS))
                        alias = attributes.value(m_strings.ATTRIBUTE_ALIAS).toString();

                    compressAlgo = m_compressionAlgo;
                    compressLevel = m_compressLevel;
                    compressThreshold = m_compressThreshold;

                    QString errorString;
                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_EMPTY))
                        empty = parseBoolean(attributes.value(m_strings.ATTRIBUTE_EMPTY), &errorString);
                    else
                        empty = false;

                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_COMPRESSALGO))
                        compressAlgo = parseCompressionAlgorithm(attributes.value(m_strings.ATTRIBUTE_COMPRESSALGO), &errorString);
                    if (errorString.isEmpty() && attributes.hasAttribute(m_strings.ATTRIBUTE_COMPRESS)) {
                        QString value = attributes.value(m_strings.ATTRIBUTE_COMPRESS).toString();
                        compressLevel = parseCompressionLevel(compressAlgo, value, &errorString);
                    }

                    // Special case for -no-compress
                    if (m_compressLevel == -2)
                        compressAlgo = CompressionAlgorithm::None;

                    if (attributes.hasAttribute(m_strings.ATTRIBUTE_THRESHOLD))
                        compressThreshold = attributes.value(m_strings.ATTRIBUTE_THRESHOLD).toString().toInt();

                    if (!errorString.isEmpty())
                        reader.raiseError(errorString);
                }
            } else {
                reader.raiseError("unexpected tag: %1"_L1.arg(reader.name().toString()));
            }
            break;

        case QXmlStreamReader::EndElement:
            if (reader.name() == m_strings.TAG_RCC) {
                if (!tokens.isEmpty() && tokens.top() == RccTag)
                    tokens.pop();
                else
                    reader.raiseError("unexpected closing tag"_L1);
            } else if (reader.name() == m_strings.TAG_RESOURCE) {
                if (!tokens.isEmpty() && tokens.top() == ResourceTag)
                    tokens.pop();
                else
                    reader.raiseError("unexpected closing tag"_L1);
            } else if (reader.name() == m_strings.TAG_FILE) {
                if (!tokens.isEmpty() && tokens.top() == FileTag)
                    tokens.pop();
                else
                    reader.raiseError("unexpected closing tag"_L1);
            }
            break;

        case QXmlStreamReader::Characters:
            if (reader.isWhitespace())
                break;
            if (tokens.isEmpty() || tokens.top() != FileTag) {
                reader.raiseError("unexpected text"_L1);
            } else {
                QString fileName = reader.text().toString();
                if (fileName.isEmpty()) {
                    const QString msg = QString::fromLatin1("RCC: Warning: Null node in XML of '%1'\n").arg(fname);
                    m_errorDevice->write(msg.toUtf8());
                }

                if (alias.isNull())
                    alias = fileName;

                alias = QDir::cleanPath(alias);
                while (alias.startsWith("../"_L1))
                    alias.remove(0, 3);
                alias = QDir::cleanPath(m_resourceRoot) + prefix + alias;

                QString absFileName = fileName;
                if (QDir::isRelativePath(absFileName))
                    absFileName.prepend(currentPath);
                QFileInfo file(absFileName);
                if (file.isDir()) {
                    if (!alias.endsWith(slash))
                        alias += slash;

                    QStringList filePaths;
                    using F = QDirListing::IteratorFlag;
                    constexpr auto flags = F::FollowDirSymlinks | F::Recursive;
                    for (const auto &entry : QDirListing(file.filePath(), flags)) {
                        const QString &fileName = entry.fileName();
                        if (fileName == "."_L1 || fileName == ".."_L1)
                            continue;
                        filePaths.emplace_back(entry.filePath());
                    }

                    // make rcc output deterministic
                    std::sort(filePaths.begin(), filePaths.end());

                    for (const QString &filePath : filePaths) {
                        QFileInfo child(filePath);
                        const bool arc =
                                addFile(alias + child.fileName(),
                                        RCCFileInfo(child.fileName(), child, language, territory,
                                                    child.isDir() ? RCCFileInfo::Directory
                                                                  : RCCFileInfo::NoFlags,
                                                    compressAlgo, compressLevel, compressThreshold,
                                                    empty), listMode);
                        if (!arc)
                            m_failedResources.push_back(child.fileName());
                    }
                } else if (listMode || file.isFile()) {
                    const bool arc =
                        addFile(alias,
                                RCCFileInfo(alias.section(slash, -1),
                                            file,
                                            language,
                                            territory,
                                            RCCFileInfo::NoFlags,
                                            compressAlgo,
                                            compressLevel,
                                            compressThreshold,
                                            empty),
                                listMode);
                    if (!arc)
                        m_failedResources.push_back(absFileName);
                } else if (file.exists()) {
                    m_failedResources.push_back(absFileName);
                    const QString msg = QString::fromLatin1("RCC: Error in '%1': Entry '%2' is neither a file nor a directory\n")
                                        .arg(fname, fileName);
                    m_errorDevice->write(msg.toUtf8());
                    return false;
                } else {
                    m_failedResources.push_back(absFileName);
                    const QString msg = QString::fromLatin1("RCC: Error in '%1': Cannot find file '%2'\n")
                                        .arg(fname, fileName);
                    m_errorDevice->write(msg.toUtf8());
                    return false;
                }
            }
            break;

        default:
            break;
        }
    }

    if (reader.hasError()) {
        int errorLine = reader.lineNumber();
        int errorColumn = reader.columnNumber();
        QString errorMessage = reader.errorString();
        QString msg = QString::fromLatin1("RCC Parse Error: '%1' Line: %2 Column: %3 [%4]\n").arg(fname).arg(errorLine).arg(errorColumn).arg(errorMessage);
        m_errorDevice->write(msg.toUtf8());
        return false;
    }

    if (m_root == nullptr) {
        const QString msg = QString::fromLatin1("RCC: Warning: No resources in '%1'.\n").arg(fname);
        m_errorDevice->write(msg.toUtf8());
        if (!listMode && m_format == Binary) {
            // create dummy entry, otherwise loading with QResource will crash
            m_root = new RCCFileInfo{};
            m_root->m_flags = RCCFileInfo::Directory;
        }
    }

    return true;
}

bool RCCResourceLibrary::addFile(const QString &alias, RCCFileInfo file, bool listMode)
{
    Q_ASSERT(m_errorDevice);
    if (!listMode && m_formatVersion != RccV4::Version && !file.m_isEmpty
        && !(file.m_flags & RCCFileInfo::Directory) && file.m_fileInfo.size() > 0xffffffff) {
        const QString msg = u"File too big: %1 (use --binary --format-version 4)\n"_s
                                    .arg(file.m_fileInfo.absoluteFilePath());
        m_errorDevice->write(msg.toUtf8());
        return false;
    }
    if (!m_root) {
        m_root = new RCCFileInfo{};
        m_root->m_flags = RCCFileInfo::Directory;
    }

    RCCFileInfo *parent = m_root;
    const QStringList nodes = alias.split(u'/');
    for (int i = 1; i < nodes.size()-1; ++i) {
        const QString node = nodes.at(i);
        if (node.isEmpty())
            continue;
        if (!parent->m_children.contains(node)) {
            RCCFileInfo *s = new RCCFileInfo{};
            s->m_name = node;
            s->m_flags = RCCFileInfo::Directory;
            s->m_parent = parent;
            parent->m_children.insert(node, s);
            parent = s;
        } else {
            parent = *parent->m_children.constFind(node);
        }
    }

    const QString filename = nodes.at(nodes.size()-1);
    RCCFileInfo *s = new RCCFileInfo(std::move(file));
    s->m_parent = parent;
    auto cbegin = parent->m_children.constFind(filename);
    auto cend = parent->m_children.constEnd();
    for (auto it = cbegin; it != cend; ++it) {
        if (it.key() == filename && it.value()->m_language == s->m_language &&
            it.value()->m_territory == s->m_territory) {
            for (const QString &name : std::as_const(m_fileNames)) {
                qWarning("%s: Warning: potential duplicate alias detected: '%s'",
                qPrintable(name), qPrintable(filename));
            }
            break;
        }
    }
    parent->m_children.insert(filename, s);
    return true;
}

void RCCResourceLibrary::reset()
{
     if (m_root) {
        delete m_root;
        m_root = nullptr;
    }
    m_errorDevice = nullptr;
    m_failedResources.clear();
}


bool RCCResourceLibrary::readFiles(bool listMode, QIODevice &errorDevice)
{
    reset();
    m_errorDevice = &errorDevice;
    //read in data
    if (m_verbose) {
        const QString msg = QString::fromLatin1("Processing %1 files [listMode=%2]\n")
            .arg(m_fileNames.size()).arg(static_cast<int>(listMode));
        m_errorDevice->write(msg.toUtf8());
    }
    for (int i = 0; i < m_fileNames.size(); ++i) {
        QFile fileIn;
        QString fname = m_fileNames.at(i);
        QString pwd;
        if (fname == "-"_L1) {
            fname = "(stdin)"_L1;
            pwd = QDir::currentPath();
            fileIn.setFileName(fname);
            if (!fileIn.open(stdin, QIODevice::ReadOnly)) {
                m_errorDevice->write(msgOpenReadFailed(fname, fileIn.errorString()).toUtf8());
                return false;
            }
        } else {
            pwd = QFileInfo(fname).path();
            fileIn.setFileName(fname);
            if (!fileIn.open(QIODevice::ReadOnly)) {
                m_errorDevice->write(msgOpenReadFailed(fname, fileIn.errorString()).toUtf8());
                return false;
            }
        }
        if (m_verbose) {
            const QString msg = QString::fromLatin1("Interpreting %1\n").arg(fname);
            m_errorDevice->write(msg.toUtf8());
        }

        if (!interpretResourceFile(&fileIn, fname, std::move(pwd), listMode))
            return false;
    }
    return listMode || m_failedResources.isEmpty();
}

QStringList RCCResourceLibrary::dataFiles() const
{
    QStringList ret;
    QStack<RCCFileInfo*> pending;

    if (!m_root)
        return ret;
    pending.push(m_root);
    while (!pending.isEmpty()) {
        RCCFileInfo *file = pending.pop();
        for (auto it = file->m_children.begin();
            it != file->m_children.end(); ++it) {
            RCCFileInfo *child = it.value();
            if (child->m_flags & RCCFileInfo::Directory)
                pending.push(child);
            else
                ret.append(child->m_fileInfo.filePath());
        }
    }
    return ret;
}

// Determine map of resource identifier (':/newPrefix/images/p1.png') to file via recursion
static void resourceDataFileMapRecursion(const RCCFileInfo *m_root, const QString &path, RCCResourceLibrary::ResourceDataFileMap &m)
{
    const QChar slash = u'/';
    const auto cend = m_root->m_children.constEnd();
    for (auto it = m_root->m_children.constBegin(); it != cend; ++it) {
        const RCCFileInfo *child = it.value();
        const QString childName = path + slash + child->m_name;
        if (child->m_flags & RCCFileInfo::Directory) {
            resourceDataFileMapRecursion(child, childName, m);
        } else {
            m.insert(childName, child->m_fileInfo.filePath());
        }
    }
}

RCCResourceLibrary::ResourceDataFileMap RCCResourceLibrary::resourceDataFileMap() const
{
    ResourceDataFileMap rc;
    if (m_root)
        resourceDataFileMapRecursion(m_root, QString(u':'),  rc);
    return rc;
}

RCCResourceLibrary::CompressionAlgorithm RCCResourceLibrary::parseCompressionAlgorithm(QStringView value, QString *errorMsg)
{
    if (value == "best"_L1)
        return CompressionAlgorithm::Best;
    if (value == "zlib"_L1) {
#ifdef QT_NO_COMPRESS
        *errorMsg = "zlib support not compiled in"_L1;
#else
        return CompressionAlgorithm::Zlib;
#endif
    } else if (value == "zstd"_L1) {
#ifdef QT_NO_COMPRESS
        *errorMsg = "Zstandard support not compiled in"_L1;
#else
        return CompressionAlgorithm::Zstd;
#endif
    } else if (value == "lzma"_L1) {
#ifdef QT_NO_COMPRESS
        *errorMsg = "LZMA support not compiled in"_L1;
#else
        return CompressionAlgorithm::Lzma;
#endif
    } else if (value == "lzma2"_L1) {
#ifdef QT_NO_COMPRESS
        *errorMsg = "LZMA2 support not compiled in"_L1;
#else
        return CompressionAlgorithm::Lzma2;
#endif
    } else if (value != "none"_L1) {
        *errorMsg = QString::fromLatin1("Unknown compression algorithm '%1'").arg(value);
    }

    return CompressionAlgorithm::None;
}

int RCCResourceLibrary::parseCompressionLevel(CompressionAlgorithm algo, const QString &level, QString *errorMsg)
{
    bool ok;
    int c = level.toInt(&ok);
    if (ok) {
        switch (algo) {
        case CompressionAlgorithm::None:
        case CompressionAlgorithm::Best:
            return 0;
        case CompressionAlgorithm::Zlib:
            if (c >= 1 && c <= 9)
                return c;
            break;
        case CompressionAlgorithm::Zstd:
            if (c >= 0 && c <= 22)
                return c;
            break;
        case CompressionAlgorithm::Lzma:
        case CompressionAlgorithm::Lzma2:
            if (c >= 0 && c <= 9)
                return c;
            break;
        }
    }

    *errorMsg = QString::fromLatin1("invalid compression level '%1'").arg(level);
    return 0;
}

bool RCCResourceLibrary::output(QIODevice &outDevice, QIODevice &tempDevice, QIODevice &errorDevice)
{
    m_errorDevice = &errorDevice;

    if (m_formatVersion == RccV4::Version)
        return outputLargeBinary(outDevice);

    if (m_format == Pass2) {
        const char pattern[] = { 'Q', 'R', 'C', '_', 'D', 'A', 'T', 'A' };
        bool foundSignature = false;

        while (true) {
            char c;
            for (int i = 0; i < 8; ) {
                if (!tempDevice.getChar(&c)) {
                    if (foundSignature)
                        return true;
                    m_errorDevice->write("No data signature found\n");
                    return false;
                }

                if (c != pattern[i]) {
                    for (int k = 0; k < i; ++k)
                        outDevice.putChar(pattern[k]);
                    i = 0;
                }

                if (c == pattern[i]) {
                    ++i;
                } else {
                    outDevice.putChar(c);
                }
            }

            m_outDevice = &outDevice;
            quint64 start = outDevice.pos();
            writeDataBlobs();
            quint64 len = outDevice.pos() - start;

            tempDevice.seek(tempDevice.pos() + len - 8);
            foundSignature = true;
        }
    }

    //write out
    if (m_verbose)
        m_errorDevice->write("Outputting code\n");
    if (!writeHeader()) {
        m_errorDevice->write("Could not write header\n");
        return false;
    }
    if (m_root) {
        if (!writeDataBlobs()) {
            m_errorDevice->write("Could not write data blobs.\n");
            return false;
        }
        if (!writeDataNames()) {
            m_errorDevice->write("Could not write file names\n");
            return false;
        }
        if (!writeDataStructure()) {
            m_errorDevice->write("Could not write data tree\n");
            return false;
        }
    }
    if (!writeInitializer()) {
        m_errorDevice->write("Could not write footer\n");
        return false;
    }
    outDevice.write(m_out.constData(), m_out.size());
    return true;
}

static bool writeAll(QIODevice &out, QByteArrayView data)
{
    while (!data.isEmpty()) {
        const qint64 n = out.write(data.data(), data.size());
        if (n <= 0)
            return false;
        data = data.sliced(n);
    }
    return true;
}

bool RCCResourceLibrary::outputLargeBinary(QIODevice &out)
{
    auto fail = [this](const QString &message) {
        m_errorDevice->write((message + u'\n').toUtf8());
        return false;
    };
    auto writeError = [&] {
        return fail(u"Could not write RCC v4 output: %1"_s.arg(out.errorString()));
    };
    if (m_format != Binary || out.isSequential() || out.pos() != 0 || !m_root)
        return fail(u"RCC v4 requires binary output to a seekable file"_s);
    if (!writeAll(out, QByteArray(RccV4::HeaderSize, '\0')))
        return writeError();

    m_overallFlags = 0;
    QByteArray copyBuffer(64 * 1024, Qt::Uninitialized);
    QStack<RCCFileInfo *> pending;
    pending.push(m_root);
    while (!pending.isEmpty()) {
        RCCFileInfo *directory = pending.pop();
        for (RCCFileInfo *file : std::as_const(directory->m_children)) {
            if (file->m_flags & RCCFileInfo::Directory) {
                pending.push(file);
                continue;
            }

            const QString path = file->m_fileInfo.absoluteFilePath();
            QFile source(path);
            if (!file->m_isEmpty && !source.open(QIODevice::ReadOnly))
                return fail(u"Unable to open %1: %2"_s.arg(path, source.errorString()));
            const qint64 originalSize = file->m_isEmpty ? 0 : source.size();
            QIODevice *payload = &source;
            qint64 storedSize = originalSize;
            auto algorithm = file->m_compressAlgo;
            const bool best = algorithm == CompressionAlgorithm::Best;
            if (best)
                algorithm = CompressionAlgorithm::Lzma2;
            if (algorithm == CompressionAlgorithm::Zlib)
                return fail(u"%1: RCC v4 supports zstd, lzma, lzma2 or no compression"_s.arg(path));
            file->m_flags = RCCFileInfo::NoFlags;
#if !defined(QT_NO_COMPRESS) && QT_CONFIG(temporaryfile)
            QTemporaryFile compressed;
            if (originalSize > 0 && algorithm != CompressionAlgorithm::None) {
                if (!compressed.open())
                    return fail(u"Could not open temporary file for %1: %2"_s
                                        .arg(path, compressed.errorString()));
                const bool lzma = algorithm == CompressionAlgorithm::Lzma;
                const bool lzma2 = algorithm == CompressionAlgorithm::Lzma2;
                const auto codec = lzma2 ? QCompressionAlgorithm::Lzma2 : QCompressionAlgorithm::Zstd;
                int level = file->m_compressLevel;
                if (best)
                    level = 9;
                else if (!lzma && !lzma2 && level == CONSTANT_COMPRESSLEVEL_DEFAULT)
                    level = CONSTANT_ZSTD_LEVEL_DEFAULT;
                QString error;
                const bool ok = lzma
                        ? QtPrivate::qCompressRccLzma(source, compressed, level, &error)
                        : qCompressStream(source, compressed, codec, level, &error);
                if (!ok)
                    return fail(u"Could not compress %1: %2"_s.arg(path, error));
                if (source.pos() != originalSize || source.size() != originalSize)
                    return fail(u"Input size changed while reading %1"_s.arg(path));

                const qint64 compressedSize = compressed.pos();
                const double saving = 100.0 * double(originalSize - compressedSize)
                        / double(originalSize);
                if (saving >= file->m_compressThreshold) {
                    if (!compressed.seek(0))
                        return fail(u"Could not rewind compressed data for %1"_s.arg(path));
                    payload = &compressed;
                    storedSize = compressedSize;
                    file->m_flags = lzma2 ? RCCFileInfo::CompressedLzma2
                            : lzma ? RCCFileInfo::CompressedLzmaCompact : RCCFileInfo::CompressedZstd;
                } else if (!source.seek(0)) {
                    return fail(u"Could not rewind input %1"_s.arg(path));
                }
            }
#else
            if (originalSize > 0 && algorithm != CompressionAlgorithm::None)
                return fail(u"RCC v4 compression is not available in this build"_s);
#endif
            m_overallFlags |= file->m_flags;
            if (m_verbose) {
                m_errorDevice->write(u"%1: %2 bytes stored from %3 bytes\n"_s
                                             .arg(path).arg(storedSize).arg(originalSize).toUtf8());
            }
            file->m_dataOffset = out.pos() - RccV4::HeaderSize;
            writeNumber8(storedSize);
            writeNumber8(originalSize);
            if (!writeAll(out, m_out))
                return writeError();
            m_out.clear();

            for (qint64 remaining = storedSize; remaining > 0;) {
                const qint64 n = payload->read(copyBuffer.data(),
                                               qMin(remaining, qint64(copyBuffer.size())));
                if (n <= 0)
                    return fail(u"Could not read the expected data for %1"_s.arg(path));
                if (!writeAll(out, QByteArrayView(copyBuffer.constData(), n)))
                    return writeError();
                remaining -= n;
            }
            if (!file->m_isEmpty && source.size() != originalSize)
                return fail(u"Input size changed while reading %1"_s.arg(path));
        }
    }

    const qint64 namesOffset = out.pos();
    if (!writeDataNames())
        return false;
    if (!writeAll(out, m_out))
        return writeError();
    m_out.clear();

    const qint64 treeOffset = out.pos();
    if (!writeDataStructure())
        return false;
    if (!writeAll(out, m_out))
        return writeError();
    m_out.clear();
    const qint64 end = out.pos();

    writeString("qres");
    writeNumber4(RccV4::Version);
    writeNumber8(treeOffset);
    writeNumber8(RccV4::HeaderSize);
    writeNumber8(namesOffset);
    writeNumber4(m_overallFlags);
    Q_ASSERT(m_out.size() == RccV4::HeaderSize);
    if (!out.seek(0) || !writeAll(out, m_out) || !out.seek(end))
        return writeError();
    return true;
}

void RCCResourceLibrary::writeDecimal(int value)
{
    Q_ASSERT(m_format != RCCResourceLibrary::Binary);
    char buf[std::numeric_limits<int>::digits10 + 2];
    int n = snprintf(buf, sizeof(buf), "%d", value);
    write(buf, n);
}

static const char hexDigits[] = "0123456789abcdef";

inline void RCCResourceLibrary::write2HexDigits(quint8 number)
{
    writeChar(hexDigits[number >> 4]);
    writeChar(hexDigits[number & 0xf]);
}

void RCCResourceLibrary::writeHex(quint8 tmp)
{
    switch (m_format) {
    case RCCResourceLibrary::Python_Code:
        if (tmp >= 32 && tmp < 127 && tmp != '"' && tmp != '\\') {
            writeChar(char(tmp));
        } else {
            writeChar('\\');
            writeChar('x');
            write2HexDigits(tmp);
        }
        break;
    default:
        writeChar('0');
        writeChar('x');
        if (tmp < 16)
            writeChar(hexDigits[tmp]);
        else
            write2HexDigits(tmp);
        writeChar(',');
        break;
    }
}

void RCCResourceLibrary::writeNumber2(quint16 number)
{
    if (m_format == RCCResourceLibrary::Binary) {
        writeChar(number >> 8);
        writeChar(number);
    } else {
        writeHex(number >> 8);
        writeHex(number);
    }
}

void RCCResourceLibrary::writeNumber4(quint32 number)
{
    if (m_format == RCCResourceLibrary::Pass2) {
        m_outDevice->putChar(char(number >> 24));
        m_outDevice->putChar(char(number >> 16));
        m_outDevice->putChar(char(number >> 8));
        m_outDevice->putChar(char(number));
    } else if (m_format == RCCResourceLibrary::Binary) {
        writeChar(number >> 24);
        writeChar(number >> 16);
        writeChar(number >> 8);
        writeChar(number);
    } else {
        writeHex(number >> 24);
        writeHex(number >> 16);
        writeHex(number >> 8);
        writeHex(number);
    }
}

void RCCResourceLibrary::writeNumber8(quint64 number)
{
    if (m_format == RCCResourceLibrary::Pass2) {
        m_outDevice->putChar(char(number >> 56));
        m_outDevice->putChar(char(number >> 48));
        m_outDevice->putChar(char(number >> 40));
        m_outDevice->putChar(char(number >> 32));
        m_outDevice->putChar(char(number >> 24));
        m_outDevice->putChar(char(number >> 16));
        m_outDevice->putChar(char(number >> 8));
        m_outDevice->putChar(char(number));
    } else if (m_format == RCCResourceLibrary::Binary) {
        writeChar(number >> 56);
        writeChar(number >> 48);
        writeChar(number >> 40);
        writeChar(number >> 32);
        writeChar(number >> 24);
        writeChar(number >> 16);
        writeChar(number >> 8);
        writeChar(number);
    } else {
        writeHex(number >> 56);
        writeHex(number >> 48);
        writeHex(number >> 40);
        writeHex(number >> 32);
        writeHex(number >> 24);
        writeHex(number >> 16);
        writeHex(number >> 8);
        writeHex(number);
    }
}

bool RCCResourceLibrary::writeHeader()
{
    auto writeCopyright = [this](QByteArrayView prefix) {
        const QStringList lines = m_legal.split(u'\n', Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            write(prefix.data(), prefix.size());
            writeString(line.toUtf8().trimmed());
            writeChar('\n');
        }
    };
    switch (m_format) {
    case C_Code:
    case Pass1:
        writeString("/****************************************************************************\n");
        writeString("** Resource object code\n");
        writeCopyright("** ");
        writeString("**\n");
        writeString("** Created by: The Resource Compiler for Qt version ");
        writeByteArray(QT_VERSION_STR);
        writeString("\n**\n");
        writeString("** WARNING! All changes made in this file will be lost!\n");
        writeString( "*****************************************************************************/\n\n");
        writeString("#ifdef _MSC_VER\n"
                    "// disable informational message \"function ... selected for automatic inline expansion\"\n"
                    "#pragma warning (disable: 4711)\n"
                    "#endif\n\n");
        break;
    case Python_Code:
        writeString("# Resource object code (Python 3)\n");
        writeCopyright("# ");
        writeString("# Created by: object code\n");
        writeString("# Created by: The Resource Compiler for Qt version ");
        writeByteArray(QT_VERSION_STR);
        writeString("\n");
        writeString("# WARNING! All changes made in this file will be lost!\n\n");
        writeString("from PySide");
        writeByteArray(QByteArray::number(QT_VERSION_MAJOR));
        writeString(" import QtCore\n\n");
        break;
    case Binary:
        writeString("qres");
        writeNumber4(0);
        writeNumber4(0);
        writeNumber4(0);
        writeNumber4(0);
        if (m_formatVersion >= 3)
            writeNumber4(m_overallFlags);
        break;
    default:
        break;
    }
    return true;
}

bool RCCResourceLibrary::writeDataBlobs()
{
    Q_ASSERT(m_errorDevice);
    switch (m_format) {
    case C_Code:
        writeString("static constexpr const unsigned char qt_resource_data[] = {\n");
        break;
    case Python_Code:
        writeString("qt_resource_data = b\"\\\n");
        break;
    case Binary:
        m_dataOffset = m_out.size();
        break;
    default:
        break;
    }

    if (!m_root)
        return false;

    QStack<RCCFileInfo*> pending;
    pending.push(m_root);
    qint64 offset = 0;
    RCCFileInfo::DeduplicationMultiHash dedupByContent;
    QString errorMessage;
    while (!pending.isEmpty()) {
        RCCFileInfo *file = pending.pop();
        for (auto it = file->m_children.cbegin(); it != file->m_children.cend(); ++it) {
            RCCFileInfo *child = it.value();
            if (child->m_flags & RCCFileInfo::Directory)
                pending.push(child);
            else {
                offset = child->writeDataBlob(*this, offset,
                                              dedupByContent, &errorMessage);
                if (offset == 0) {
                    m_errorDevice->write(errorMessage.toUtf8());
                    return false;
                }
            }
        }
    }
    switch (m_format) {
    case C_Code:
        writeString("\n};\n\n");
        break;
    case Python_Code:
        writeString("\"\n\n");
        break;
    case Pass1:
        if (offset < 8)
            offset = 8;
        writeString("\nstatic constexpr const unsigned char qt_resource_data[");
        writeByteArray(QByteArray::number(offset));
        writeString("] = { 'Q', 'R', 'C', '_', 'D', 'A', 'T', 'A' };\n\n");
        break;
    default:
        break;
    }
    return true;
}

bool RCCResourceLibrary::writeDataNames()
{
    switch (m_format) {
    case C_Code:
    case Pass1:
        writeString("static constexpr const unsigned char qt_resource_name[] = {\n");
        break;
    case Python_Code:
        writeString("qt_resource_name = b\"\\\n");
        break;
    case Binary:
        m_namesOffset = m_out.size();
        break;
    default:
        break;
    }

    QHash<QString, int> names;
    QStack<RCCFileInfo*> pending;

    if (!m_root)
        return false;

    pending.push(m_root);
    qint64 offset = 0;
    while (!pending.isEmpty()) {
        RCCFileInfo *file = pending.pop();
        for (auto it = file->m_children.cbegin(); it != file->m_children.cend(); ++it) {
            RCCFileInfo *child = it.value();
            if (child->m_flags & RCCFileInfo::Directory)
                pending.push(child);
            child->m_nameHash = qt_hash(child->m_name);
            const auto name = names.tryEmplace(child->m_name, int(offset));
            if (!name.inserted) {
                child->m_nameOffset = name.iterator.value();
            } else {
                if (m_formatVersion == RccV4::Version
                    && (child->m_name.size() > std::numeric_limits<quint16>::max()
                        || offset + 6 + 2 * child->m_name.size() > std::numeric_limits<int>::max())) {
                    m_errorDevice->write("RCC v4 name table is too large\n");
                    return false;
                }
                offset = child->writeDataName(*this, offset);
            }
        }
        auto &children = file->m_sortedChildren;
        children = file->m_children.values();
        std::sort(children.begin(), children.end(), [](const auto *a, const auto *b) {
            return a->m_nameHash < b->m_nameHash;
        });
        if (m_formatVersion == RccV4::Version && children.size() >= RccV4::MinIndexedChildren) {
            const uint size = RccV4::indexSize(uint(children.size()));
            // Indexes are optional. Leave space for subsequent names.
            if (offset + 4LL * size > std::numeric_limits<int>::max() / 2)
                continue;
            file->m_indexOffset = uint(offset);
            QList<uint> table(size, 0);
            for (qsizetype i = 0; i < children.size(); ++i) {
                const uint hash = children.at(i)->m_nameHash;
                if (i && children.at(i - 1)->m_nameHash == hash)
                    continue;
                uint slot = RccV4::indexBucket(hash, size - 1);
                while (table.at(slot))
                    slot = (slot + 1) & (size - 1);
                table[slot] = uint(i + 1);
            }
            for (uint entry : std::as_const(table))
                writeNumber4(entry);
            offset += 4LL * size;
        }
    }
    switch (m_format) {
    case C_Code:
    case Pass1:
        writeString("\n};\n\n");
        break;
    case Python_Code:
        writeString("\"\n\n");
        break;
    default:
        break;
    }
    return true;
}

bool RCCResourceLibrary::writeDataStructure()
{
    switch (m_format) {
    case C_Code:
    case Pass1:
        writeString("static constexpr const unsigned char qt_resource_struct[] = {\n");
        break;
    case Python_Code:
        writeString("qt_resource_struct = b\"\\\n");
        break;
    case Binary:
        m_treeOffset = m_out.size();
        break;
    default:
        break;
    }

    QStack<RCCFileInfo*> pending;

    if (!m_root)
        return false;

    //calculate the child offsets (flat)
    pending.push(m_root);
    int offset = 1;
    while (!pending.isEmpty()) {
        RCCFileInfo *file = pending.pop();
        file->m_childOffset = offset;

        for (auto *child : std::as_const(file->m_sortedChildren)) {
            if (m_formatVersion == RccV4::Version
                && offset >= std::numeric_limits<int>::max() / RccV4::NodeSize) {
                m_errorDevice->write("RCC v4 resource tree is too large\n");
                return false;
            }
            ++offset;
            if (child->m_flags & RCCFileInfo::Directory)
                pending.push(child);
        }
    }

    //write out the structure (ie iterate again!)
    pending.push(m_root);
    m_root->writeDataInfo(*this);
    while (!pending.isEmpty()) {
        RCCFileInfo *file = pending.pop();

        for (auto *child : std::as_const(file->m_sortedChildren)) {
            child->writeDataInfo(*this);
            if (child->m_flags & RCCFileInfo::Directory)
                pending.push(child);
        }
    }
    switch (m_format) {
    case C_Code:
    case Pass1:
        writeString("\n};\n\n");
        break;
    case Python_Code:
        writeString("\"\n\n");
        break;
    default:
        break;
    }

    return true;
}

void RCCResourceLibrary::writeMangleNamespaceFunction(const QByteArray &name)
{
    if (m_useNameSpace) {
        writeString("QT_RCC_MANGLE_NAMESPACE(");
        writeByteArray(name);
        writeChar(')');
    } else {
        writeByteArray(name);
    }
}

void RCCResourceLibrary::writeAddNamespaceFunction(const QByteArray &name)
{
    if (m_useNameSpace) {
        writeString("QT_RCC_PREPEND_NAMESPACE(");
        writeByteArray(name);
        writeChar(')');
    } else {
        writeByteArray(name);
    }
}

bool RCCResourceLibrary::writeInitializer()
{
    if (m_format == C_Code || m_format == Pass1) {
        //write("\nQT_BEGIN_NAMESPACE\n");
        QString initNameStr = m_initName;
        if (!initNameStr.isEmpty()) {
            initNameStr.prepend(u'_');
            auto isAsciiLetterOrNumber = [] (QChar c) -> bool {
                ushort ch = c.unicode();
                return (ch >= '0' && ch <= '9') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        (ch >= 'a' && ch <= 'z') ||
                        ch == '_';
            };
            for (QChar &c : initNameStr) {
                if (!isAsciiLetterOrNumber(c))
                    c = u'_';
            }
        }
        QByteArray initName = initNameStr.toLatin1();

        //init
        if (m_useNameSpace) {
            writeString("#ifdef QT_NAMESPACE\n"
                        "#  define QT_RCC_PREPEND_NAMESPACE(name) ::QT_NAMESPACE::name\n"
                        "#  define QT_RCC_MANGLE_NAMESPACE0(x) x\n"
                        "#  define QT_RCC_MANGLE_NAMESPACE1(a, b) a##_##b\n"
                        "#  define QT_RCC_MANGLE_NAMESPACE2(a, b) QT_RCC_MANGLE_NAMESPACE1(a,b)\n"
                        "#  define QT_RCC_MANGLE_NAMESPACE(name) QT_RCC_MANGLE_NAMESPACE2( \\\n"
                        "        QT_RCC_MANGLE_NAMESPACE0(name), QT_RCC_MANGLE_NAMESPACE0(QT_NAMESPACE))\n"
                        "#else\n"
                        "#   define QT_RCC_PREPEND_NAMESPACE(name) name\n"
                        "#   define QT_RCC_MANGLE_NAMESPACE(name) name\n"
                        "#endif\n\n");

            writeString("#if defined(QT_INLINE_NAMESPACE)\n"
                        "inline namespace QT_NAMESPACE {\n"
                        "#elif defined(QT_NAMESPACE)\n"
                        "namespace QT_NAMESPACE {\n"
                        "#endif\n\n");
        }

        if (m_root) {
            writeString("bool qRegisterResourceData"
                "(int, const unsigned char *, "
                "const unsigned char *, const unsigned char *);\n");
            writeString("bool qUnregisterResourceData"
                "(int, const unsigned char *, "
                "const unsigned char *, const unsigned char *);\n\n");

            if (m_overallFlags & (RCCFileInfo::Compressed | RCCFileInfo::CompressedZstd
                                  | RCCFileInfo::CompressedLzma | RCCFileInfo::CompressedLzma2
                                  | RCCFileInfo::CompressedLzmaCompact)) {
                // use variable relocations with ELF and Mach-O
                writeString("#if defined(__ELF__) || defined(__APPLE__)\n");
                if (m_overallFlags & RCCFileInfo::Compressed) {
                    writeString("static inline unsigned char qResourceFeatureZlib()\n"
                                "{\n"
                                "    extern const unsigned char qt_resourceFeatureZlib;\n"
                                "    return qt_resourceFeatureZlib;\n"
                                "}\n");
                }
                if (m_overallFlags & RCCFileInfo::CompressedZstd) {
                    writeString("static inline unsigned char qResourceFeatureZstd()\n"
                                "{\n"
                                "    extern const unsigned char qt_resourceFeatureZstd;\n"
                                "    return qt_resourceFeatureZstd;\n"
                                "}\n");
                }
                if (m_overallFlags & RCCFileInfo::CompressedLzma) {
                    writeString("static inline unsigned char qResourceFeatureLzma()\n"
                                "{\n"
                                "    extern const unsigned char qt_resourceFeatureLzma;\n"
                                "    return qt_resourceFeatureLzma;\n"
                                "}\n");
                }
                if (m_overallFlags & RCCFileInfo::CompressedLzma2) {
                    writeString("static inline unsigned char qResourceFeatureLzma2()\n"
                                "{\n"
                                "    extern const unsigned char qt_resourceFeatureLzma2;\n"
                                "    return qt_resourceFeatureLzma2;\n"
                                "}\n");
                }
                if (m_overallFlags & RCCFileInfo::CompressedLzmaCompact) {
                    writeString("static inline unsigned char qResourceFeatureLzmaCompact()\n"
                                "{\n"
                                "    extern const unsigned char qt_resourceFeatureLzmaCompact;\n"
                                "    return qt_resourceFeatureLzmaCompact;\n"
                                "}\n");
                }
                writeString("#else\n");
                if (m_overallFlags & RCCFileInfo::Compressed)
                    writeString("unsigned char qResourceFeatureZlib();\n");
                if (m_overallFlags & RCCFileInfo::CompressedZstd)
                    writeString("unsigned char qResourceFeatureZstd();\n");
                if (m_overallFlags & RCCFileInfo::CompressedLzma)
                    writeString("unsigned char qResourceFeatureLzma();\n");
                if (m_overallFlags & RCCFileInfo::CompressedLzma2)
                    writeString("unsigned char qResourceFeatureLzma2();\n");
                if (m_overallFlags & RCCFileInfo::CompressedLzmaCompact)
                    writeString("unsigned char qResourceFeatureLzmaCompact();\n");
                writeString("#endif\n\n");
            }
        }

        if (m_useNameSpace)
            writeString("#ifdef QT_NAMESPACE\n}\n#endif\n\n");

        QByteArray initResources = "qInitResources";
        initResources += initName;

        // Work around -Wmissing-declarations warnings.
        writeString("int ");
        writeMangleNamespaceFunction(initResources);
        writeString("();\n");

        writeString("int ");
        writeMangleNamespaceFunction(initResources);
        writeString("()\n{\n");

        if (m_root) {
            writeString("    int version = ");
            writeDecimal(m_formatVersion);
            writeString(";\n    ");
            writeAddNamespaceFunction("qRegisterResourceData");
            writeString("\n        (version, qt_resource_struct, "
                        "qt_resource_name, qt_resource_data);\n");
        }
        writeString("    return 1;\n");
        writeString("}\n\n");

        //cleanup
        QByteArray cleanResources = "qCleanupResources";
        cleanResources += initName;

        // Work around -Wmissing-declarations warnings.
        writeString("int ");
        writeMangleNamespaceFunction(cleanResources);
        writeString("();\n");

        writeString("int ");
        writeMangleNamespaceFunction(cleanResources);
        writeString("()\n{\n");
        if (m_root) {
            writeString("    int version = ");
            writeDecimal(m_formatVersion);
            writeString(";\n    ");

            // ODR-use certain symbols from QtCore if we require optional features
            if (m_overallFlags & RCCFileInfo::Compressed) {
                writeString("version += ");
                writeAddNamespaceFunction("qResourceFeatureZlib()");
                writeString(";\n    ");
            }
            if (m_overallFlags & RCCFileInfo::CompressedZstd) {
                writeString("version += ");
                writeAddNamespaceFunction("qResourceFeatureZstd()");
                writeString(";\n    ");
            }
            if (m_overallFlags & RCCFileInfo::CompressedLzma) {
                writeString("version += ");
                writeAddNamespaceFunction("qResourceFeatureLzma()");
                writeString(";\n    ");
            }
            if (m_overallFlags & RCCFileInfo::CompressedLzma2) {
                writeString("version += ");
                writeAddNamespaceFunction("qResourceFeatureLzma2()");
                writeString(";\n    ");
            }
            if (m_overallFlags & RCCFileInfo::CompressedLzmaCompact) {
                writeString("version += ");
                writeAddNamespaceFunction("qResourceFeatureLzmaCompact()");
                writeString(";\n    ");
            }

            writeAddNamespaceFunction("qUnregisterResourceData");
            writeString("\n       (version, qt_resource_struct, "
                      "qt_resource_name, qt_resource_data);\n");
        }
        writeString("    return 1;\n");
        writeString("}\n\n");

        // -Wexit-time-destructors was added to clang 3.0.0 in 2011.
        writeString("#ifdef __clang__\n"
                    "#   pragma clang diagnostic push\n"
                    "#   pragma clang diagnostic ignored \"-Wexit-time-destructors\"\n"
                    "#endif\n\n");

        writeString("namespace {\n"
                    "   struct initializer {\n");

        if (m_useNameSpace) {
            writeByteArray("       initializer() { QT_RCC_MANGLE_NAMESPACE(" + initResources + ")(); }\n"
                           "       ~initializer() { QT_RCC_MANGLE_NAMESPACE(" + cleanResources + ")(); }\n");
        } else {
            writeByteArray("       initializer() { " + initResources + "(); }\n"
                           "       ~initializer() { " + cleanResources + "(); }\n");
        }
        writeString("   } dummy;\n"
                    "}\n\n");

        writeString("#ifdef __clang__\n"
                    "#   pragma clang diagnostic pop\n"
                    "#endif\n");


    } else if (m_format == Binary) {
        int i = 4;
        char *p = m_out.data();
        p[i++] = 0;
        p[i++] = 0;
        p[i++] = 0;
        p[i++] = m_formatVersion;

        p[i++] = (m_treeOffset >> 24) & 0xff;
        p[i++] = (m_treeOffset >> 16) & 0xff;
        p[i++] = (m_treeOffset >>  8) & 0xff;
        p[i++] = (m_treeOffset >>  0) & 0xff;

        p[i++] = (m_dataOffset >> 24) & 0xff;
        p[i++] = (m_dataOffset >> 16) & 0xff;
        p[i++] = (m_dataOffset >>  8) & 0xff;
        p[i++] = (m_dataOffset >>  0) & 0xff;

        p[i++] = (m_namesOffset >> 24) & 0xff;
        p[i++] = (m_namesOffset >> 16) & 0xff;
        p[i++] = (m_namesOffset >>  8) & 0xff;
        p[i++] = (m_namesOffset >>  0) & 0xff;

        if (m_formatVersion >= 3) {
            p[i++] = (m_overallFlags >> 24) & 0xff;
            p[i++] = (m_overallFlags >> 16) & 0xff;
            p[i++] = (m_overallFlags >>  8) & 0xff;
            p[i++] = (m_overallFlags >>  0) & 0xff;
        }
    } else if (m_format == Python_Code) {
        writeString("def qInitResources():\n");
        writeString("    QtCore.qRegisterResourceData(0x");
        write2HexDigits(m_formatVersion);
        writeString(", qt_resource_struct, qt_resource_name, qt_resource_data)\n\n");
        writeString("def qCleanupResources():\n");
        writeString("    QtCore.qUnregisterResourceData(0x");
        write2HexDigits(m_formatVersion);
        writeString(", qt_resource_struct, qt_resource_name, qt_resource_data)\n\n");
        writeString("qInitResources()\n");
    }
    return true;
}

QT_END_NAMESPACE
