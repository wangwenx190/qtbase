// Copyright (C) 2012 Giuseppe D'Angelo <dangelog@gmail.com>
// Copyright (C) 2016 The Qt Company Ltd.
// Copyright (C) 2024 Intel Corporation.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QTest>
#include <QLibraryInfo>
#include <QtCore/QString>
#include <QtCore/QCoreApplication>
#include <QtCore/QByteArray>
#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QtEndian>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QDirIterator>
#include <QtCore/QMap>
#include <QtCore/QList>
#include <QtCore/QResource>
#include <QtCore/QScopeGuard>
#include <QtCore/QLocale>
#include <QtCore/QTemporaryDir>
#include <QtCore/QtGlobal>

#include <algorithm>

typedef QMap<QString, QString> QStringMap;
Q_DECLARE_METATYPE(QStringMap)

static QByteArray msgProcessStartFailed(const QProcess &p)
{
    const QString result = QLatin1String("Could not start \"")
        + QDir::toNativeSeparators(p.program()) + QLatin1String("\": ")
        + p.errorString();
    return result.toLocal8Bit();
}

static QByteArray msgProcessTimeout(const QProcess &p)
{
    return '"' + QDir::toNativeSeparators(p.program()).toLocal8Bit()
        + "\" timed out.";
}

static QByteArray msgProcessCrashed(QProcess &p)
{
    return '"' + QDir::toNativeSeparators(p.program()).toLocal8Bit()
        + "\" crashed.\n" + p.readAllStandardError();
}

static QByteArray msgProcessFailed(QProcess &p)
{
    return '"' + QDir::toNativeSeparators(p.program()).toLocal8Bit()
        + "\" returned " + QByteArray::number(p.exitCode()) + ":\n"
        + p.readAllStandardError();
}

class tst_rcc : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void rcc_data();
    void rcc();

    void binary_data();
    void binary();

    void streamingBinary_data();
    void streamingBinary();
    void indexedDirectory();
    void embeddedLzma_data();
    void embeddedLzma();

    void readback_data();
    void readback();

    void depFileGeneration_data();
    void depFileGeneration();

    void python();

    void cleanupTestCase();

private:
    QString m_rcc;
    QString m_dataPath;
};

void tst_rcc::initTestCase()
{
    m_rcc = QLibraryInfo::path(QLibraryInfo::LibraryExecutablesPath) + QLatin1String("/rcc");

    m_dataPath = QFINDTESTDATA("data");
    QVERIFY(!m_dataPath.isEmpty());
}


static inline bool isPythonComment(const QString &line)
{
    return line.startsWith(QLatin1Char('#'));
}

static QString doCompare(const QStringList &actual, const QStringList &expected,
                         const QString &timeStampPath)
{
    if (actual.size() != expected.size()) {
        return QString("Length count different: actual: %1, expected: %2")
            .arg(actual.size()).arg(expected.size());
    }

    QByteArray ba;
    const bool isPython = isPythonComment(expected.constFirst());
    for (int i = 0, n = expected.size(); i != n; ++i) {
        QString expectedLine = expected.at(i);
        if (expectedLine.startsWith("IGNORE:"))
            continue;
        if (isPython && isPythonComment(expectedLine) && isPythonComment(actual.at(i)))
            continue;
        if (expectedLine.startsWith("TIMESTAMP:")) {
            const QString relativePath = expectedLine.mid(strlen("TIMESTAMP:"));
            const QFileInfo fi(timeStampPath + QLatin1Char('/') + relativePath);
            if (!fi.isFile()) {
                ba.append("File " + fi.absoluteFilePath().toUtf8() + " does not exist!");
                break;
            }
            const quint64 timeStamp = quint64(fi.lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
            expectedLine.clear();
            for (int shift = 56; shift >= 0; shift -= 8) {
                expectedLine.append(QLatin1String("0x"));
                expectedLine.append(QString::number(quint8(timeStamp >> shift), 16));
                expectedLine.append(QLatin1Char(','));
            }
        }
        if (expectedLine != actual.at(i)) {
            qDebug() << "LINES" << (i + 1) << "DIFFER";
            ba.append(
             "\n<<<<<< actual\n" + actual.at(i).toUtf8() + "\n======\n" + expectedLine.toUtf8()
                + "\n>>>>>> expected\n"
            );
        }
    }
    return ba;
}

void tst_rcc::rcc_data()
{
    QTest::addColumn<QString>("directory");
    QTest::addColumn<QString>("qrcfile");
    QTest::addColumn<QString>("expected");

    const QString imagesPath = m_dataPath + QLatin1String("/images");
    QTest::newRow("images") << imagesPath << "images.qrc" <<
                               (sizeof(size_t) == 8 ? "images.expected" : "images.expected32");

    const QString sizesPath = m_dataPath + QLatin1String("/sizes");
    QTest::newRow("size-0") << sizesPath << "size-0.qrc" << "size-0.expected";
    QTest::newRow("size-1") << sizesPath << "size-1.qrc" << "size-1.expected";
    QTest::newRow("size-2-0-35-1") << sizesPath << "size-2-0-35-1.qrc" <<
                                      (sizeof(size_t) == 8 ? "size-2-0-35-1.expected" : "size-2-0-35-1.expected32");

    QTest::newRow("legal") << m_dataPath + QLatin1StringView("/legal")
                               << "legal.qrc" << "rcc_legal.cpp";

    if (sizeof(size_t) == 8) {
        const QString deduplicationPath = m_dataPath + QLatin1String("/deduplication");
        QTest::newRow("deduplication") << deduplicationPath << "deduplication.qrc" << "deduplication.expected";
    }
}

static QStringList readLinesFromFile(const QString &fileName,
                                     Qt::SplitBehavior splitBehavior)
{
    QFile file(fileName);

    bool ok = file.open(QIODevice::ReadOnly | QIODevice::Text);
    if (!ok)
        qWarning() << "Could not open testdata file" << fileName << ":" << file.errorString();

    return QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), splitBehavior);
}

void tst_rcc::rcc()
{
    QFETCH(QString, directory);
    QFETCH(QString, qrcfile);
    QFETCH(QString, expected);

    // If the file expectedoutput.txt exists, compare the
    // console output with the content of that file

    // Launch; force no compression, otherwise the output would be different
    // depending on the compression algorithm we're using
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(m_rcc, { "-no-compress", qrcfile });
    QVERIFY2(process.waitForStarted(), msgProcessStartFailed(process).constData());
    if (!process.waitForFinished()) {
        process.kill();
        QFAIL(msgProcessTimeout(process).constData());
    }
    QVERIFY2(process.exitStatus() == QProcess::NormalExit,
             msgProcessCrashed(process).constData());
    QVERIFY2(process.exitCode() == 0,
             msgProcessFailed(process).constData());

    const QChar cr = QLatin1Char('\r');
    const QString err = QString::fromLocal8Bit(process.readAllStandardError()).remove(cr);
    const QString out = QString::fromLatin1(process.readAllStandardOutput()).remove(cr);

    if (!err.isEmpty()) {
        qDebug() << "UNEXPECTED STDERR CONTENTS: " << err;
        QFAIL("UNEXPECTED STDERR CONTENTS");
    }

    const QChar nl = QLatin1Char('\n');
    const QStringList actualLines = out.split(nl);

    const QStringList expectedLines =
        readLinesFromFile(directory + QLatin1Char('/') + expected, Qt::KeepEmptyParts);
    QVERIFY(!expectedLines.isEmpty());

    const QString diff = doCompare(actualLines, expectedLines, directory);
    if (diff.size())
        QFAIL(qPrintable(diff));
}

static QStringMap readExpectedFiles(const QString &fileName)
{
    QStringMap expectedFiles;

    const QStringList lines = readLinesFromFile(fileName, Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        QString resourceFileName = line.section(QLatin1Char(' '), 0, 0, QString::SectionSkipEmpty);
        QString actualFileName = line.section(QLatin1Char(' '), 1, 1, QString::SectionSkipEmpty);
        expectedFiles[resourceFileName] = actualFileName;
    }

    return expectedFiles;
}

/*
    The following test looks for all *.qrc files under data/binary/. For each
    .qrc file found, these files are processed (assuming the file found is
    called "base.qrc"):

    - base.qrc : processed by rcc; creates base.rcc
    - base.locale : (optional) list of locales to test, one per line
    - base.expected : list of pairs (file path in resource, path to real file),
        one per line; the pair separated by a whitespace; the paths to real files
        relative to data/binary/ (for testing the C locale)
    - base.localeName.expected : for each localeName in the base.locale file,
        as the above .expected file
*/

void tst_rcc::binary_data()
{
    QTest::addColumn<QString>("resourceFile");
    QTest::addColumn<QLocale>("locale");
    QTest::addColumn<QString>("baseDirectory");
    QTest::addColumn<QStringMap>("expectedFiles");

    QString dataPath = m_dataPath + QLatin1String("/binary/");

    QDirIterator iter(dataPath, QStringList() << QLatin1String("*.qrc"));
    while (iter.hasNext())
    {
        QFileInfo qrcFileInfo = iter.nextFileInfo();
        QString absoluteBaseName = QFileInfo(qrcFileInfo.absolutePath(), qrcFileInfo.baseName()).absoluteFilePath();
        QString rccFileName = absoluteBaseName + QLatin1String(".rcc");

        // same as above: force no compression
        QProcess rccProcess;
        rccProcess.setWorkingDirectory(dataPath);
        rccProcess.start(m_rcc, { "-binary", "-no-compress", "-o", rccFileName, qrcFileInfo.absoluteFilePath() });
        QVERIFY2(rccProcess.waitForStarted(), msgProcessStartFailed(rccProcess).constData());
        if (!rccProcess.waitForFinished()) {
            rccProcess.kill();
            QFAIL(msgProcessTimeout(rccProcess).constData());
        }
        QVERIFY2(rccProcess.exitStatus() == QProcess::NormalExit,
                 msgProcessCrashed(rccProcess).constData());
        QVERIFY2(rccProcess.exitCode() == 0,
                 msgProcessFailed(rccProcess).constData());

        QByteArray output = rccProcess.readAllStandardOutput();
        if (!output.isEmpty())
            qWarning("rcc stdout: %s", output.constData());

        output = rccProcess.readAllStandardError();
        if (!output.isEmpty())
            qWarning("rcc stderr: %s", output.constData());

        QString localeFileName = absoluteBaseName + QLatin1String(".locale");
        QFile localeFile(localeFileName);
        if (localeFile.exists()) {
            const QStringList locales = readLinesFromFile(localeFileName, Qt::SkipEmptyParts);
            for (const QString &locale : locales) {
                QString expectedFileName = QString::fromLatin1("%1.%2.%3").arg(absoluteBaseName, locale, QLatin1String("expected"));
                QStringMap expectedFiles = readExpectedFiles(expectedFileName);
                QTest::newRow(qPrintable(qrcFileInfo.baseName() + QLatin1Char('_') + locale)) << rccFileName
                                                                                              << QLocale(locale)
                                                                                              << dataPath
                                                                                              << expectedFiles;
            }
        }

        // always test for the C locale as well
        QString expectedFileName = absoluteBaseName + QLatin1String(".expected");
        QStringMap expectedFiles = readExpectedFiles(expectedFileName);
        QTest::newRow(qPrintable(qrcFileInfo.baseName() + QLatin1String("_C"))) << rccFileName
                                                                                << QLocale::c()
                                                                                << dataPath
                                                                                << expectedFiles;
    }
}

void tst_rcc::binary()
{
    QFETCH(QString, baseDirectory);
    QFETCH(QString, resourceFile);
    QFETCH(QLocale, locale);
    QFETCH(QStringMap, expectedFiles);

    const QString rootPrefix = QLatin1String("/test_root/");
    const QString resourceRootPrefix = QLatin1Char(':') + rootPrefix;

    const auto restoreLocale = qScopeGuard([prior = QLocale()]() {
        QLocale::setDefault(prior);
    });
    QLocale::setDefault(locale);
    QVERIFY(QFile::exists(resourceFile));
    QVERIFY(QResource::registerResource(resourceFile, rootPrefix));
    const auto unregister = qScopeGuard([resourceFile, rootPrefix]() {
        QVERIFY(QResource::unregisterResource(resourceFile, rootPrefix));
    });

    { // need to destroy the iterators on the resource, in order to be able to unregister it

    // read all the files inside the resources
    QDirIterator iter(resourceRootPrefix, QDir::Files, QDirIterator::Subdirectories);
    QList<QString> filesFound;
    while (iter.hasNext())
        filesFound << iter.next();

    // add the test root prefix to the expected file names
    QList<QString> expectedFileNames = expectedFiles.keys();
    for (QList<QString>::iterator i = expectedFileNames.begin(); i < expectedFileNames.end(); ++i) {
        // poor man's canonicalPath, which doesn't work with resources
        if ((*i).startsWith(QLatin1Char('/')))
            (*i).remove(0, 1);
        *i = resourceRootPrefix + *i;
    }

    // check that we have all (and only) the expected files
    std::sort(filesFound.begin(), filesFound.end());
    std::sort(expectedFileNames.begin(), expectedFileNames.end());
    QCOMPARE(filesFound, expectedFileNames);

    // now actually check the file contents
    QDir directory(baseDirectory);
    for (auto i = expectedFiles.constBegin(); i != expectedFiles.constEnd(); ++i) {
        QString resourceFileName = i.key();
        QString actualFileName = i.value();

        QFile resourceFile(resourceRootPrefix + resourceFileName);
        QVERIFY(resourceFile.open(QIODevice::ReadOnly));
        QByteArray resourceData = resourceFile.readAll();
        resourceFile.close();

        QFile actualFile(QFileInfo(directory, actualFileName).absoluteFilePath());
        QVERIFY(actualFile.open(QIODevice::ReadOnly));
        QByteArray actualData = actualFile.readAll();
        actualFile.close();
        QCOMPARE(resourceData, actualData);
    }

    }
}

void tst_rcc::streamingBinary_data()
{
    QTest::addColumn<QString>("version");
    QTest::addColumn<QStringList>("options");
    QTest::addColumn<int>("compression");
    QTest::newRow("v4-uncompressed") << QString("4") << QStringList{"--no-compress"}
                                    << int(QResource::NoCompression);
#ifndef QT_NO_COMPRESS
    for (const char *version : {"1", "2", "3", "4"}) {
        QTest::addRow("v%s-default", version) << QString::fromLatin1(version) << QStringList{}
                                             << int(QResource::ZstdCompression);
        QTest::addRow("v%s-lzma", version) << QString::fromLatin1(version)
                << QStringList{"--compress-algo", "lzma", "--compress", "0"}
                << int(QResource::LzmaCompression);
    }
    for (const char *version : {"3", "4"}) {
        QTest::addRow("v%s-lzma2", version) << QString::fromLatin1(version)
                << QStringList{"--compress-algo", "lzma2", "--compress", "0"}
                << int(QResource::Lzma2Compression);
    }
    QTest::newRow("v4-threshold") << QString("4") << QStringList{"--threshold", "100"}
                                 << int(QResource::NoCompression);
#endif
}

void tst_rcc::indexedDirectory()
{
#if !QT_CONFIG(temporaryfile) || !(defined(Q_OS_WIN) || (defined(Q_OS_UNIX) && !defined(Q_OS_INTEGRITY)))
    QSKIP("Requires temporary files and memory mapping");
#else
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto write = [&](const QString &name, const QByteArray &data) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    QVERIFY(write("a", "alpha"));
    QVERIFY(write("b", "beta"));
    QByteArray xml = "<RCC><qresource prefix=\"/indexed/sub\">";
    for (int i = 0; i < 512; ++i)
        xml += "<file alias=\"item" + QByteArray::number(i) + "\">a</file>";
    // Aa and BQ share the RCC hash. Also keep all locales of one name.
    xml += "<file alias=\"Aa\">a</file><file alias=\"BQ\">b</file></qresource>"
           "<qresource prefix=\"/indexed/sub\" lang=\"de\"><file alias=\"Aa\">b</file>"
           "</qresource></RCC>";
    QVERIFY(write("test.qrc", xml));
    const QString bundle = dir.filePath("test.rcc");
    QProcess rcc;
    rcc.start(m_rcc, { "--binary", "--format-version", "4", "--no-compress",
                       "-o", bundle, dir.filePath("test.qrc") });
    QVERIFY(rcc.waitForFinished());
    QCOMPARE(rcc.exitCode(), 0);
    QVERIFY(QResource::registerResource(bundle));
    const auto cleanup = qScopeGuard([&] { QResource::unregisterResource(bundle); });
    const QString base = ":/indexed/sub/";
    for (int i = 0; i < 512; ++i)
        QCOMPARE(QResource(base + "item" + QString::number(i)).uncompressedData(), "alpha");
    QCOMPARE(QResource(base + "Aa", QLocale::c()).uncompressedData(), "alpha");
    QCOMPARE(QResource(base + "Aa", QLocale(QLocale::German)).uncompressedData(), "beta");
    QCOMPARE(QResource(base + "BQ").uncompressedData(), "beta");
    QVERIFY(!QResource(base + "absent").isValid());
    for (int pass = 0; pass < 2; ++pass)
        QCOMPARE(QDir(base).entryList(QDir::Files).size(), 514);
#endif
}

void tst_rcc::streamingBinary()
{
#if !QT_CONFIG(temporaryfile) || !(defined(Q_OS_WIN) || (defined(Q_OS_UNIX) && !defined(Q_OS_INTEGRITY)))
    QSKIP("RCC v4 round trips require temporary files and memory mapping");
#else
    QFETCH(QString, version);
    QFETCH(QStringList, options);
    QFETCH(int, compression);

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray contents = QByteArray("streaming resource\n").repeated(50000);
    const QString qrc = directory.filePath("assets.qrc");
    const QString bundle = directory.filePath("assets.rcc");
    const QString extracted = directory.filePath("extracted");

    auto writeFile = [](const QString &path, const QByteArray &data) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
    };
    QVERIFY(writeFile(directory.filePath("payload"), contents));
    QVERIFY(writeFile(directory.filePath("other"), "other"));
    QVERIFY(writeFile(qrc,
                      "<RCC><qresource prefix=\"/assets\">"
                      "<file alias=\"nested/payload\">payload</file>"
                      "<file alias=\"empty\" empty=\"true\">other</file>"
                      "<file>other</file></qresource>"
                      "<qresource prefix=\"/assets\" lang=\"de\">"
                      "<file alias=\"nested/payload\">other</file></qresource></RCC>"));
    QProcess rcc;
    auto run = [&](const QStringList &arguments) {
        rcc.start(m_rcc, arguments);
        return rcc.waitForFinished() && rcc.exitStatus() == QProcess::NormalExit;
    };
    QVERIFY(run(QStringList{"--binary", "--format-version", version, "-o", bundle, qrc} + options));
    QVERIFY2(rcc.exitCode() == 0, msgProcessFailed(rcc).constData());
    const QString mount = "/streaming";
    QVERIFY(QResource::registerResource(bundle, mount));
    auto unregister = qScopeGuard([&] { QResource::unregisterResource(bundle, mount); });
    {
        QResource resource(":/streaming/assets/nested/payload", QLocale::c());
        QVERIFY(resource.isValid());
        if (version == "4")
            QVERIFY(!QResource(":/assets/nested/payload", QLocale::c()).isValid());
        QCOMPARE(resource.compressionAlgorithm(), QResource::Compression(compression));
        QCOMPARE(resource.uncompressedSize(), contents.size());
        QCOMPARE(resource.uncompressedData(), contents);
        if (version != "1")
            QCOMPARE(resource.lastModified().toMSecsSinceEpoch(),
                     QFileInfo(directory.filePath("payload")).lastModified().toMSecsSinceEpoch());
        if (compression == QResource::Lzma2Compression) {
            const auto payload = QByteArrayView(reinterpret_cast<const char *>(resource.data()),
                                                resource.size());
            QVERIFY(payload.startsWith(QByteArrayView("\xfd" "7zXZ\0", 6)));
        }
#ifndef QT_NO_COMPRESS
        if (compression == QResource::LzmaCompression) {
            const uchar *payload = resource.data();
            if (version == "1" || version == "2") {
                QVERIFY(resource.size() >= 13);
                QCOMPARE(qFromLittleEndian<quint64>(payload + 5), quint64(contents.size()));
            } else {
                // Reframe the raw LZMA1 payload as a standalone .lzma stream.
                // This checks the byte order and that RCC did not store an XZ
                // stream or another copy of the decoded size in the payload.
                QVERIFY(resource.size() >= 7);
                QVERIFY(payload[0] <= 32);
                QCOMPARE(payload[1], 0x5d); // lc=3, lp=0, pb=2
                const quint32 dictionary = (2u | (payload[0] & 1u)) << (payload[0] / 2 + 11);
                QByteArray standalone(13, Qt::Uninitialized);
                standalone[0] = char(payload[1]);
                qToLittleEndian(dictionary, standalone.data() + 1);
                qToLittleEndian(quint64(contents.size()), standalone.data() + 5);
                standalone.append(reinterpret_cast<const char *>(payload + 2), resource.size() - 2);
                QBuffer input(&standalone);
                QBuffer output;
                QVERIFY(input.open(QIODevice::ReadOnly));
                QVERIFY(output.open(QIODevice::WriteOnly));
                QVERIFY(qUncompressStream(input, output, QCompressionAlgorithm::Lzma));
                QCOMPARE(output.data(), contents);
            }
        }
#endif
        QFile viaFile(resource.absoluteFilePath());
        QVERIFY(viaFile.open(QIODevice::ReadOnly));
        QCOMPARE(viaFile.readAll(), contents);
        QBuffer output;
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY(resource.writeUncompressed(output));
        QCOMPARE(output.data(), contents);
    }
    QVERIFY(QResource::unregisterResource(bundle, mount));
    unregister.dismiss();

    if (version != "4") {
#ifndef QT_NO_COMPRESS
        if (version != "3") {
            QVERIFY(run({"--binary", "--format-version", version, "--compress-algo", "lzma2",
                         "-o", bundle, qrc}));
            QVERIFY(rcc.exitCode() != 0);
            QVERIFY(rcc.readAllStandardError().contains("LZMA2 requires RCC format version 3"));
        }
#endif
        return;
    }

    QVERIFY(run({"--extract", ":/assets/nested/payload", "--locale", "C", "-o", extracted, bundle}));
    QVERIFY2(rcc.exitCode() == 0, msgProcessFailed(rcc).constData());
    QFile file(extracted);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), contents);
    file.close();

    QVERIFY(run({"--extract", ":/assets/nested/payload", "--locale", "de", bundle}));
    QVERIFY2(rcc.exitCode() == 0, msgProcessFailed(rcc).constData());
    QCOMPARE(rcc.readAllStandardOutput(), "other");

    QVERIFY(run({"--extract", ":/assets/empty", bundle}));
    QVERIFY2(rcc.exitCode() == 0, msgProcessFailed(rcc).constData());
    QVERIFY(rcc.readAllStandardOutput().isEmpty());

    QVERIFY(run({"--extract", ":/assets/missing", "-o", extracted, bundle}));
    QVERIFY(rcc.exitCode() != 0);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), contents);
    file.close();

    QFile rccFile(bundle);
    QVERIFY(rccFile.open(QIODevice::ReadOnly));
    const QByteArray packed = rccFile.readAll();
    rccFile.close();
    QVERIFY(packed.size() >= 36);
    QVERIFY(!QResource::registerResource(reinterpret_cast<const uchar *>(packed.constData()), mount));
    const QString invalid = directory.filePath("invalid.rcc");
    QVERIFY(writeFile(invalid, packed.chopped(1)));
    QVERIFY(!QResource::registerResource(invalid, mount));

    if (compression != QResource::NoCompression) {
        // Change just the declared decoded length of compressed entries.
        // The metadata is still structurally valid but extraction must fail.
        QByteArray mismatch = packed;
        const quint64 tree = qFromBigEndian<quint64>(mismatch.constData() + 8);
        const quint64 data = qFromBigEndian<quint64>(mismatch.constData() + 16);
        for (quint64 node = tree; node < quint64(mismatch.size()); node += 26) {
            const quint16 flags = qFromBigEndian<quint16>(mismatch.constData() + node + 4);
            if (flags != 4 && flags != 16 && flags != 32)
                continue;
            const quint64 offset = qFromBigEndian<quint64>(mismatch.constData() + node + 10);
            qToBigEndian<quint64>(contents.size() - 1, mismatch.data() + data + offset + 8);
        }
        QVERIFY(writeFile(invalid, mismatch));
        QVERIFY(QResource::registerResource(invalid, mount));
        QVERIFY(QResource::unregisterResource(invalid, mount));
        QVERIFY(run({"--extract", ":/assets/nested/payload", "--locale", "C", "-o",
                     extracted, invalid}));
        QVERIFY(rcc.exitCode() != 0);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), contents);
        file.close();

        if (compression == QResource::LzmaCompression) {
            auto checkProperties = [&](int property, char invalidValue) {
                QByteArray damaged = packed;
                for (quint64 node = tree; node < quint64(damaged.size()); node += 26) {
                    if (qFromBigEndian<quint16>(damaged.constData() + node + 4) != 32)
                        continue;
                    const quint64 offset = qFromBigEndian<quint64>(damaged.constData() + node + 10);
                    damaged[data + offset + 16 + property] = invalidValue;
                }
                QVERIFY(writeFile(invalid, damaged));
                QVERIFY(QResource::registerResource(invalid, mount));
                const auto unmount = qScopeGuard([&] { QResource::unregisterResource(invalid, mount); });
                const QResource resource(":/streaming/assets/nested/payload", QLocale::c());
                QBuffer output;
                QVERIFY(output.open(QIODevice::WriteOnly));
                QVERIFY(!resource.writeUncompressed(output));
                QVERIFY(output.data().isEmpty());
            };
            checkProperties(0, 41); // Unknown dictionary code
            checkProperties(1, 0x5f); // lc=5, lp=0, pb=2 (lc + lp > 4)
        }
    }

    QVERIFY(run({"--binary", "--format-version", "4", "--compress-algo", "zlib", "-o", bundle, qrc}));
    QVERIFY(rcc.exitCode() != 0);
    QVERIFY(rccFile.open(QIODevice::ReadOnly));
    QCOMPARE(rccFile.readAll(), packed);
#endif
}

void tst_rcc::embeddedLzma_data()
{
    QTest::addColumn<QString>("path");
    QTest::addColumn<QResource::Compression>("algorithm");
    QTest::newRow("compact-lzma") << QString(":/embedded-lzma/compressme.txt")
                                << QResource::LzmaCompression;
    QTest::newRow("lzma2") << QString(":/embedded-lzma2/compressme.txt")
                         << QResource::Lzma2Compression;
}

void tst_rcc::embeddedLzma()
{
    QFETCH(QString, path);
    QFETCH(QResource::Compression, algorithm);
    const QResource resource(path);
    QVERIFY(resource.isValid());
    QCOMPARE(resource.compressionAlgorithm(), algorithm);

    QFile source(m_dataPath + QStringLiteral("/binary/aliasdir/compressme.txt"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(resource.uncompressedSize(), source.size());
    QCOMPARE(resource.uncompressedData(), source.readAll());
}

void tst_rcc::readback_data()
{
    QTest::addColumn<QString>("resourceName");
    QTest::addColumn<QString>("fileSystemName");

    QTest::newRow("data-0")   << ":data/data-0.txt"            << "sizes/data/data-0.txt";
    QTest::newRow("data-1")   << ":data/data-1.txt"            << "sizes/data/data-1.txt";
    QTest::newRow("data-2")   << ":data/data-2.txt"            << "sizes/data/data-2.txt";
    QTest::newRow("data-35")  << ":data/data-35.txt"           << "sizes/data/data-35.txt";
    QTest::newRow("circle")   << ":images/circle.png"          << "images/images/circle.png";
    QTest::newRow("square")   << ":images/square.png"          << "images/images/square.png";
    QTest::newRow("triangle") << ":images/subdir/triangle.png"
                                  << "images/images/subdir/triangle.png";
}

void tst_rcc::readback()
{
    QFETCH(QString, resourceName);
    QFETCH(QString, fileSystemName);

    QFile resourceFile(resourceName);
    QVERIFY(resourceFile.open(QIODevice::ReadOnly));
    QByteArray resourceData = resourceFile.readAll();
    resourceFile.close();

    QFile fileSystemFile(m_dataPath + QLatin1Char('/') + fileSystemName);
    QVERIFY(fileSystemFile.open(QIODevice::ReadOnly));
    QByteArray fileSystemData = fileSystemFile.readAll();
    fileSystemFile.close();

    QCOMPARE(resourceData, fileSystemData);
}

void tst_rcc::depFileGeneration_data()
{
    QTest::addColumn<QString>("qrcfile");
    QTest::addColumn<QString>("depfile");
    QTest::addColumn<QString>("expected");

    QTest::newRow("simple") << "simple.qrc" << "simple.d"
                            << (sizeof(size_t) == 8 ? "simple.d.expected" : "simple.d.expected32");
    QTest::newRow("specialchar") << "specialchar.qrc" << "specialchar.d" << "specialchar.d.expected";
}

void tst_rcc::depFileGeneration()
{
    QFETCH(QString, qrcfile);
    QFETCH(QString, depfile);
    QFETCH(QString, expected);
    const QString directory = m_dataPath + QLatin1String("/depfile");

    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(m_rcc, { "-d", depfile, "-o", qrcfile + ".cpp", qrcfile });
    QVERIFY2(process.waitForStarted(), msgProcessStartFailed(process).constData());
    if (!process.waitForFinished()) {
        process.kill();
        QFAIL(msgProcessTimeout(process).constData());
    }
    QVERIFY2(process.exitStatus() == QProcess::NormalExit,
             msgProcessCrashed(process).constData());
    QVERIFY2(process.exitCode() == 0,
             msgProcessFailed(process).constData());

    QFile depFileOutput(directory + QLatin1String("/") + depfile);
    QVERIFY(depFileOutput.open(QIODevice::ReadOnly | QIODevice::Text));
    QByteArray depFileData = depFileOutput.readAll();
    depFileOutput.close();

    QFile depFileExpected(directory + QLatin1String("/") + expected);
    QVERIFY(depFileExpected.open(QIODevice::ReadOnly | QIODevice::Text));
    QByteArray expectedData = depFileExpected.readAll();
    depFileExpected.close();

    QCOMPARE(depFileData, expectedData);
}

void tst_rcc::python()
{
    const QString path = m_dataPath + QLatin1String("/sizes");
    const QString testFileRoot = path + QLatin1String("/size-2-0-35-1");
    const QString qrcFile = testFileRoot + QLatin1String(".qrc");
    QString expectedFile = testFileRoot + QLatin1String("_python.expected");
    if (sizeof(size_t) == 4)
        expectedFile += QLatin1String("32");
    const QString actualFile = testFileRoot + QLatin1String(".rcc");

    QProcess process;
    process.setWorkingDirectory(path);
    process.start(m_rcc, { "-g", "python", "-o", actualFile, qrcFile});
    QVERIFY2(process.waitForStarted(), msgProcessStartFailed(process).constData());
    if (!process.waitForFinished()) {
        process.kill();
        QFAIL(msgProcessTimeout(process).constData());
    }
    QVERIFY2(process.exitStatus() == QProcess::NormalExit,
             msgProcessCrashed(process).constData());
    QVERIFY2(process.exitCode() == 0,
             msgProcessFailed(process).constData());

    const auto actualLines = readLinesFromFile(actualFile, Qt::KeepEmptyParts);
    QVERIFY(!actualLines.isEmpty());
    const auto expectedLines = readLinesFromFile(expectedFile, Qt::KeepEmptyParts);
    QVERIFY(!expectedLines.isEmpty());
    const QString diff = doCompare(actualLines, expectedLines, path);
    if (!diff.isEmpty())
        QFAIL(qPrintable(diff));
}

void tst_rcc::cleanupTestCase()
{
    QDir dataDir(m_dataPath + QLatin1String("/binary"));
    QFileInfoList entries = dataDir.entryInfoList(QStringList() << QLatin1String("*.rcc"));
    QDir dataDepDir(m_dataPath + QLatin1String("/depfile"));
    entries += dataDepDir.entryInfoList({QLatin1String("*.d"), QLatin1String("*.qrc.cpp")});
    for (const QFileInfo &entry : std::as_const(entries))
        QFile::remove(entry.absoluteFilePath());
}

QTEST_MAIN(tst_rcc)

#include "tst_rcc.moc"
