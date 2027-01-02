// Copyright (C) 2018 The Qt Company Ltd.
// Copyright (C) 2018 Intel Corporation.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:insignificant reason:build-tool

#include <rcc.h>
#include "../../corelib/io/qresourceformat_p.h"

#include <qdebug.h>
#include <qdir.h>
#include <qendian.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qhashfunctions.h>
#include <qtextstream.h>
#include <qatomic.h>
#include <qglobal.h>
#include <qcoreapplication.h>
#include <qcommandlineoption.h>
#include <qcommandlineparser.h>
#include <qresource.h>
#include <qsavefile.h>

#ifdef Q_OS_WIN
#  include <fcntl.h>
#  include <io.h>
#  include <stdio.h>
#endif // Q_OS_WIN

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;
namespace RccV4 = QtPrivate::RccV4;

void dumpRecursive(const QDir &dir, QTextStream &out)
{
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot
                                                    | QDir::NoSymLinks);
    for (const QFileInfo &entry : entries) {
        if (entry.isDir()) {
            dumpRecursive(entry.filePath(), out);
        } else {
            out << "    <file>"_L1 << entry.filePath() << "</file>\n"_L1;
        }
    }
}

int createProject(const QString &outFileName)
{
    QDir currentDir = QDir::current();
    QString currentDirName = currentDir.dirName();
    if (currentDirName.isEmpty())
        currentDirName = "root"_L1;

    QFile file;
    bool isOk = false;
    if (outFileName.isEmpty()) {
        isOk = file.open(stdout, QFile::WriteOnly | QFile::Text);
    } else {
        file.setFileName(outFileName);
        isOk = file.open(QFile::WriteOnly | QFile::Text);
    }
    if (!isOk) {
        fprintf(stderr, "Unable to open %s: %s\n",
                outFileName.isEmpty() ? qPrintable(outFileName) : "standard output",
                qPrintable(file.errorString()));
        return 1;
    }

    QTextStream out(&file);
    out << "<!DOCTYPE RCC>\n"
           "<RCC version=\"1.0\">\n"
           "<qresource>\n"_L1;

    // use "." as dir to get relative file paths
    dumpRecursive(QDir("."_L1), out);

    out << "</qresource>\n"
           "</RCC>\n"_L1;

    return 0;
}

// Escapes a path for use in a Depfile (Makefile syntax)
QString makefileEscape(const QString &filepath)
{
    // Always use forward slashes
    QString result = QDir::cleanPath(filepath);
    // Spaces are escaped with a backslash
    result.replace(u' ', "\\ "_L1);
    // Pipes are escaped with a backslash
    result.replace(u'|', "\\|"_L1);
    // Dollars are escaped with a dollar
    result.replace(u'$', "$$"_L1);

    return result;
}

void writeDepFile(QIODevice &iodev, const QStringList &depsList, const QString &targetName)
{
    QTextStream out(&iodev);
    out << qPrintable(makefileEscape(targetName));
    out << QChar(u':');

    // Write depfile
    for (int i = 0; i < depsList.size(); ++i) {
        out << QChar(u' ');

        out << qPrintable(makefileEscape(depsList.at(i)));
    }

    out << QChar(u'\n');
}

static int extractResource(const QString &archive, const QString &resourcePath,
                           const QString &output, const QLocale &locale)
{
    auto fail = [](const QString &message) {
        fprintf(stderr, "rcc: %s\n", qPrintable(message));
        return 1;
    };
    if (!resourcePath.startsWith(":/"_L1) || resourcePath.size() <= 2
        || QDir::cleanPath(resourcePath.mid(1)) != resourcePath.mid(1)) {
        return fail(u"Specify a resource file path such as :/prefix/file"_s);
    }

    QFile input(archive);
    if (!input.open(QIODevice::ReadOnly))
        return fail(u"Unable to open %1: %2"_s.arg(archive, input.errorString()));
    const QByteArray header = input.peek(8);
    if (header.size() != 8 || !header.startsWith("qres")
        || qFromBigEndian<quint32>(header.constData() + 4) != RccV4::Version) {
        return fail(u"--extract requires a binary RCC v4 bundle"_s);
    }

    const QString mount = u"/__rcc_extract__"_s;
    if (!QResource::registerResource(archive, mount))
        return fail(u"Unable to register RCC v4 bundle %1"_s.arg(archive));
    // Let the resource release its reference before unregistering the archive.
    const int result = [&] {
        QResource resource(u':' + mount + resourcePath.mid(1), locale);
        QString error;
        if (output.isEmpty() || output == "-"_L1) {
#ifdef Q_OS_WIN
            _setmode(_fileno(stdout), _O_BINARY);
#endif
            QFile out;
            if (!out.open(stdout, QIODevice::WriteOnly))
                return fail(out.errorString());
            if (!resource.writeUncompressed(out, &error))
                return fail(error);
            return out.flush() ? 0 : fail(out.errorString());
        }
        if (QFileInfo(output).canonicalFilePath() == QFileInfo(archive).canonicalFilePath())
            return fail(u"The extraction output cannot be the input bundle"_s);
#if QT_CONFIG(temporaryfile)
        QSaveFile out(output);
        if (!out.open(QIODevice::WriteOnly))
            return fail(u"Unable to open %1: %2"_s.arg(output, out.errorString()));
        if (!resource.writeUncompressed(out, &error))
            return fail(error);
        return out.commit() ? 0 : fail(u"Unable to save %1: %2"_s.arg(output, out.errorString()));
#else
        return fail(u"Named extraction output requires temporary file support in this build"_s);
#endif
    }();
    QResource::unregisterResource(archive, mount);
    return result;
}

int runRcc(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationVersion(QStringLiteral(QT_VERSION_STR));

    // Note that rcc isn't translated.
    // If you use this code as an example for a translated app, make sure to translate the strings.
    QCommandLineParser parser;
    parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
    parser.setApplicationDescription("Qt Resource Compiler version " QT_VERSION_STR ""_L1);
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption outputOption(QStringList() << QStringLiteral("o") << QStringLiteral("output"));
    outputOption.setDescription(QStringLiteral("Write output to <file> rather than stdout."));
    outputOption.setValueName(QStringLiteral("file"));
    parser.addOption(outputOption);

    QCommandLineOption tempOption(QStringList() << QStringLiteral("t") << QStringLiteral("temp"));
    tempOption.setDescription(QStringLiteral("Use temporary <file> for big resources."));
    tempOption.setValueName(QStringLiteral("file"));
    parser.addOption(tempOption);

    QCommandLineOption nameOption(QStringLiteral("name"), QStringLiteral("Create an external initialization function with <name>."), QStringLiteral("name"));
    parser.addOption(nameOption);

    QCommandLineOption rootOption(QStringLiteral("root"), QStringLiteral("Prefix resource access path with root path."), QStringLiteral("path"));
    parser.addOption(rootOption);

    const QString &algoDescription =
            QStringLiteral("Compress using <algo> (zstd, lzma, lzma2, zlib, best, none). "
                           "Default: zstd. LZMA2 requires format v3 or later; zlib is not supported in v4.");
    QCommandLineOption compressionAlgoOption(QStringLiteral("compress-algo"), algoDescription, QStringLiteral("algo"));
    parser.addOption(compressionAlgoOption);

    QCommandLineOption compressOption(QStringLiteral("compress"), QStringLiteral("Compress input files by <level>."), QStringLiteral("level"));
    parser.addOption(compressOption);

    QCommandLineOption nocompressOption(u"no-compress"_s,
                                        u"Disable all compression, including per-file overrides."_s);
    parser.addOption(nocompressOption);

    QCommandLineOption thresholdOption(QStringLiteral("threshold"), QStringLiteral("Threshold to consider compressing files."), QStringLiteral("level"));
    parser.addOption(thresholdOption);

    QCommandLineOption binaryOption(QStringLiteral("binary"), QStringLiteral("Output a binary file for use as a dynamic resource."));
    parser.addOption(binaryOption);

    QCommandLineOption extractOption(u"extract"_s,
                                     u"Extract one resource from an RCC v4 bundle."_s, u"path"_s);
    parser.addOption(extractOption);
    QCommandLineOption localeOption(u"locale"_s, u"Select the locale when extracting a resource."_s,
                                    u"locale"_s);
    parser.addOption(localeOption);

    QCommandLineOption generatorOption(QStringList{QStringLiteral("g"), QStringLiteral("generator")});
    generatorOption.setDescription(QStringLiteral("Select generator."));
    generatorOption.setValueName(QStringLiteral("cpp|python|python2"));
    parser.addOption(generatorOption);

    QCommandLineOption passOption(QStringLiteral("pass"), QStringLiteral("Pass number for big resources"), QStringLiteral("number"));
    parser.addOption(passOption);

    QCommandLineOption namespaceOption(QStringLiteral("namespace"), QStringLiteral("Turn off namespace macros."));
    parser.addOption(namespaceOption);

    QCommandLineOption verboseOption(QStringLiteral("verbose"), QStringLiteral("Enable verbose mode."));
    parser.addOption(verboseOption);

    QCommandLineOption listOption(QStringLiteral("list"), QStringLiteral("Only list .qrc file entries, do not generate code."));
    parser.addOption(listOption);

    QCommandLineOption mapOption(QStringLiteral("list-mapping"),
                                 QStringLiteral("Only output a mapping of resource paths to file system paths defined in the .qrc file, do not generate code."));
    parser.addOption(mapOption);

    QCommandLineOption depFileOption(QStringList{QStringLiteral("d"), QStringLiteral("depfile")},
                                     QStringLiteral("Write a depfile with the .qrc dependencies to <file>."), QStringLiteral("file"));
    parser.addOption(depFileOption);

    QCommandLineOption projectOption(QStringLiteral("project"), QStringLiteral("Output a resource file containing all files from the current directory."));
    parser.addOption(projectOption);

    QCommandLineOption formatVersionOption(u"format-version"_s,
                                           u"The RCC format version to write (default: 3). "
                                           "Version 4 requires --binary and a named output file."_s,
                                           u"number"_s);
    parser.addOption(formatVersionOption);

    parser.addPositionalArgument(u"inputs"_s, u"Input files (*.qrc), or one *.rcc with --extract."_s);


    //parse options
    parser.process(app);

    const QStringList filenamesIn = parser.positionalArguments();
    const QString outFilename = parser.value(outputOption);
    if (parser.isSet(extractOption)) {
        for (const QString &option : parser.optionNames()) {
            if (option != "extract"_L1 && option != "locale"_L1
                && !outputOption.names().contains(option)) {
                fprintf(stderr, "rcc: --extract cannot be combined with --%s\n", qPrintable(option));
                return 1;
            }
        }
        if (filenamesIn.size() != 1 || filenamesIn.constFirst() == "-"_L1) {
            fprintf(stderr, "rcc: --extract requires exactly one input bundle file\n");
            return 1;
        }
        const QLocale locale = parser.isSet(localeOption) ? QLocale(parser.value(localeOption))
                                                          : QLocale();
        return extractResource(filenamesIn.constFirst(), parser.value(extractOption),
                               outFilename, locale);
    }

    QString errorMsg;

    uint formatVersion = 3;
    if (parser.isSet(formatVersionOption)) {
        bool ok = false;
        formatVersion = parser.value(formatVersionOption).toUInt(&ok);
        if (!ok) {
            errorMsg = "Invalid format version specified"_L1;
        } else if (formatVersion < 1 || formatVersion > RccV4::Version) {
            errorMsg = "Unsupported format version specified"_L1;
        }
    }

    RCCResourceLibrary library(errorMsg.isEmpty() ? formatVersion : 3);
    if (parser.isSet(nameOption))
        library.setInitName(parser.value(nameOption));
    if (parser.isSet(rootOption)) {
        library.setResourceRoot(QDir::cleanPath(parser.value(rootOption)));
        if (library.resourceRoot().isEmpty() || library.resourceRoot().at(0) != u'/')
            errorMsg = "Root must start with a /"_L1;
    }

    if (parser.isSet(compressionAlgoOption))
        library.setCompressionAlgorithm(RCCResourceLibrary::parseCompressionAlgorithm(parser.value(compressionAlgoOption), &errorMsg));
    if (parser.isSet(nocompressOption)) {
        library.setCompressionAlgorithm(RCCResourceLibrary::CompressionAlgorithm::None);
        library.setCompressLevel(-2);
    } else if (parser.isSet(compressOption) && errorMsg.isEmpty()) {
        int level = library.parseCompressionLevel(library.compressionAlgorithm(), parser.value(compressOption), &errorMsg);
        library.setCompressLevel(level);
    }
    if (parser.isSet(thresholdOption))
        library.setCompressThreshold(parser.value(thresholdOption).toInt());
    if (parser.isSet(binaryOption))
        library.setFormat(RCCResourceLibrary::Binary);
    if (parser.isSet(generatorOption)) {
        auto value = parser.value(generatorOption);
        if (value == "cpp"_L1) {
            library.setFormat(RCCResourceLibrary::C_Code);
        } else if (value == "python"_L1) {
            library.setFormat(RCCResourceLibrary::Python_Code);
        } else if (value == "python2"_L1) { // ### fixme Qt 7: remove
            qWarning("Format python2 is no longer supported, defaulting to python.");
            library.setFormat(RCCResourceLibrary::Python_Code);
        } else {
            errorMsg = "Invalid generator: "_L1 + value;
        }
    }

    if (parser.isSet(passOption)) {
        if (parser.value(passOption) == "1"_L1)
            library.setFormat(RCCResourceLibrary::Pass1);
        else if (parser.value(passOption) == "2"_L1)
            library.setFormat(RCCResourceLibrary::Pass2);
        else
            errorMsg = "Pass number must be 1 or 2"_L1;
    }
    if (parser.isSet(namespaceOption))
        library.setUseNameSpace(!library.useNameSpace());
    if (parser.isSet(verboseOption))
        library.setVerbose(true);

    const bool list = parser.isSet(listOption);
    const bool map = parser.isSet(mapOption);
    const bool projectRequested = parser.isSet(projectOption);
    const bool largeBinary = formatVersion == RccV4::Version && !list && !map && !projectRequested;
    if (largeBinary && (library.format() != RCCResourceLibrary::Binary
                        || outFilename.isEmpty() || outFilename == "-"_L1)) {
        errorMsg = u"RCC v4 requires --binary and a named output file (-o)"_s;
    }
    if (largeBinary && parser.isSet(tempOption))
        errorMsg = u"--temp is not used by RCC v4 (temporary files are managed automatically)"_s;
#if !QT_CONFIG(temporaryfile)
    if (largeBinary)
        errorMsg = u"RCC v4 output requires temporary file support in this build"_s;
#endif
    if (parser.isSet(localeOption))
        errorMsg = u"--locale requires --extract"_s;

    for (const QString &file : filenamesIn) {
        if (file == "-"_L1)
            continue;
        else if (!QFile::exists(file)) {
            qWarning("%s: File does not exist '%s'", argv[0], qPrintable(file));
            return 1;
        }
    }

    QString tempFilename = parser.value(tempOption);
    QString depFilename = parser.value(depFileOption);

    if (projectRequested) {
        return createProject(outFilename);
    }

    if (filenamesIn.isEmpty())
        errorMsg = QStringLiteral("No input files specified.");

    if (!errorMsg.isEmpty()) {
        fprintf(stderr, "%s: %s\n", argv[0], qPrintable(errorMsg));
        parser.showHelp(1);
        return 1;
    }
    QFile errorDevice;
    if (!errorDevice.open(stderr, QIODevice::WriteOnly|QIODevice::Text))
        return 1;

    if (library.verbose())
        errorDevice.write("Qt resource compiler\n");

    library.setInputFiles(filenamesIn);

    if (!library.readFiles(list || map, errorDevice))
        return 1;

    QFile out;
#if QT_CONFIG(temporaryfile)
    QSaveFile binary(outFilename);
#endif

    // open output
    QIODevice::OpenMode mode = QIODevice::NotOpen;
    switch (library.format()) {
        case RCCResourceLibrary::C_Code:
        case RCCResourceLibrary::Pass1:
        case RCCResourceLibrary::Python_Code:
            mode = QIODevice::WriteOnly | QIODevice::Text;
            break;
        case RCCResourceLibrary::Pass2:
        case RCCResourceLibrary::Binary:
            mode = QIODevice::WriteOnly;
            break;
    }


    if (largeBinary) {
#if QT_CONFIG(temporaryfile)
        if (!binary.open(QIODevice::WriteOnly)) {
            errorDevice.write(u"Unable to open %1 for writing: %2\n"_s
                                      .arg(outFilename, binary.errorString()).toUtf8());
            return 1;
        }
#else
        Q_UNREACHABLE();
#endif
    } else if (outFilename.isEmpty() || outFilename == "-"_L1) {
#ifdef Q_OS_WIN
        // Make sure fwrite to stdout doesn't do LF->CRLF
        if (library.format() == RCCResourceLibrary::Binary)
            _setmode(_fileno(stdout), _O_BINARY);
        // Make sure QIODevice does not do LF->CRLF,
        // otherwise we'll end up in CRCRLF instead of
        // CRLF.
        mode &= ~QIODevice::Text;
#endif // Q_OS_WIN
        // using this overload close() only flushes.
        if (!out.open(stdout, mode)) {
            const QString msg = QString::fromLatin1("Unable to open standard output for writing: %1\n")
                                    .arg(out.errorString());
            errorDevice.write(msg.toUtf8());
            return 1;
        }
    } else {
        out.setFileName(outFilename);
        if (!out.open(mode)) {
            const QString msg = QString::fromLatin1("Unable to open %1 for writing: %2\n")
                                .arg(outFilename, out.errorString());
            errorDevice.write(msg.toUtf8());
            return 1;
        }
    }

    // do the task
    if (list) {
        const QStringList data = library.dataFiles();
        for (int i = 0; i < data.size(); ++i) {
            out.write(qPrintable(QDir::cleanPath(data.at(i))));
            out.write("\n");
        }
        return 0;
    }

    if (map) {
        const RCCResourceLibrary::ResourceDataFileMap data = library.resourceDataFileMap();
        for (auto it = data.begin(), end = data.end(); it != end; ++it) {
            out.write(qPrintable(it.key()));
            out.write("\t");
            out.write(qPrintable(QDir::cleanPath(it.value())));
            out.write("\n");
        }
        return 0;
    }

    // Write depfile
    if (!depFilename.isEmpty()) {
        QFile depout;
        depout.setFileName(depFilename);

        if (outFilename.isEmpty() || outFilename == "-"_L1) {
            const QString msg = QString::fromUtf8("Unable to write depfile when outputting to stdout!\n");
            errorDevice.write(msg.toUtf8());
            return 1;
        }

        if (!depout.open(QIODevice::WriteOnly | QIODevice::Text)) {
            const QString msg = QString::fromUtf8("Unable to open depfile %1 for writing: %2\n")
                    .arg(depout.fileName(), depout.errorString());
            errorDevice.write(msg.toUtf8());
            return 1;
        }

        writeDepFile(depout, library.dataFiles(), outFilename);
        depout.close();
    }

    QFile temp;
#if QT_CONFIG(temporaryfile)
    if (largeBinary) {
        if (!library.output(binary, temp, errorDevice))
            return 1;
        if (!binary.commit()) {
            errorDevice.write(u"Unable to save %1: %2\n"_s
                                      .arg(outFilename, binary.errorString()).toUtf8());
            return 1;
        }
        return 0;
    }
#endif
    if (!tempFilename.isEmpty()) {
        temp.setFileName(tempFilename);
        if (!temp.open(QIODevice::ReadOnly)) {
            const QString msg = QString::fromUtf8("Unable to open temporary file %1 for reading: %2\n")
                    .arg(tempFilename, out.errorString());
            errorDevice.write(msg.toUtf8());
            return 1;
        }
    }
    bool success = library.output(out, temp, errorDevice);
    if (!success) {
        // erase the output file if we failed
        out.remove();
        return 1;
    }
    return 0;
}

QT_END_NAMESPACE

int main(int argc, char *argv[])
{
    // rcc uses a QHash to store files in the resource system.
    // we must force a certain hash order when testing or tst_rcc will fail, see QTBUG-25078
    // similar requirements exist for reproducibly builds.
    QHashSeed::setDeterministicGlobalSeed();

    return QT_PREPEND_NAMESPACE(runRcc)(argc, argv);
}
