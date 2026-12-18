#include "unzipwoker.h"

#include <QProcess>
#include <QDebug>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>
#include <net/helper/transferhepler.h>
#include <utils/transferutil.h>

#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <zip.h>

namespace {
bool safeRelativePath(const QString &raw, QString *cleanOut = nullptr)
{
    if (raw.isEmpty() || raw.contains(QChar('\0')) || raw.contains('\\'))
        return false;
    if (raw.startsWith('/') || (raw.size() >= 2 && raw.at(1) == ':'))
        return false;
    const QStringList parts = raw.split('/', Qt::KeepEmptyParts);
    for (const QString &part : parts) {
        if (part == ".." || part == ".")
            return false;
        if (part.isEmpty() && &part != &parts.last())
            continue;
    }
    const QString clean = QDir::cleanPath(raw);
    if (clean == "." || clean == ".." || clean.startsWith("../") || clean.startsWith("/" )
        || clean.contains("/../") || clean.endsWith("/.."))
        return false;
    if (cleanOut)
        *cleanOut = clean;
    return true;
}

bool insideRoot(const QString &root, const QString &candidate)
{
    const QString cleanRoot = QDir::cleanPath(QDir(root).absolutePath());
    const QString cleanCandidate = QDir::cleanPath(QFileInfo(candidate).absoluteFilePath());
    if (cleanCandidate == cleanRoot)
        return true;
    const QString prefix = cleanRoot.endsWith('/') ? cleanRoot : cleanRoot + '/';
    return cleanCandidate.startsWith(prefix);
}
}

inline constexpr char datajson[] { "transfer.json" };

UnzipWorker::UnzipWorker(QString filepath)
    : filepath(filepath)
{
    DLOG << "UnzipWorker constructor called with file:" << filepath.toStdString();
    QFileInfo fileInfo(filepath);
    QString base = fileInfo.baseName();
    if (base.isEmpty() || base == "." || base == ".." || base.contains('/') || base.contains('\\'))
        base = QStringLiteral("transfer_extract");
    targetDir = QDir::cleanPath(QDir(QDir::homePath()).absoluteFilePath(base));
    while (QFile::exists(targetDir)) {
        targetDir = targetDir + "tmp";
    }
    if (!insideRoot(QDir::homePath(), targetDir))
        targetDir = QDir::cleanPath(QDir(QDir::homePath()).absoluteFilePath("transfer_extract"));
    count = getNumFiles(filepath);
    timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this]() {
        speed = currentTotal - previousTotal + 1;
        previousTotal = currentTotal;
    });

    //Calculate transmission speed
    timer->start(500);
}

UnzipWorker::~UnzipWorker()
{
    DLOG << "UnzipWorker destructor called";
}

void UnzipWorker::run()
{
    DLOG << "UnzipWorker::run started";
    //decompression
    extract();

    //configuration
    TransferHelper::instance()->setting(targetDir + "/");
    DLOG << "UnzipWorker::run completed";
}

int UnzipWorker::getNumFiles(QString filepath)
{
    LOG << "UnzipWorker::getNumFiles started with file:" << filepath.toStdString();
    const char *zipFilePath = filepath.toLocal8Bit().constData();
    struct zip *archive = zip_open(zipFilePath, 0, NULL);

    if (archive) {
        int fileCount = zip_get_num_files(archive);
        LOG << "Number of files in ZIP file:" << fileCount;
        DLOG << "Successfully opened ZIP file and got file count:" << fileCount;

        zip_close(archive);
        return fileCount;
    } else {
        LOG << "Unable to open ZIP file";
        DLOG << "Failed to open ZIP file:" << filepath.toStdString();
        return 0;
    }
}

bool UnzipWorker::isValid(QString filepath)
{
    LOG << "UnzipWorker::isValid started with file:" << filepath.toStdString();
    const char *zipFilePath = filepath.toLocal8Bit().constData();
    struct zip *z = zip_open(zipFilePath, 0, nullptr);

    if (!z) {
        WLOG << "Unable to open ZIP file";
        return false;
    }

    const char *jsonfile = "transfer.json";

    zip_int64_t fileIndex = zip_name_locate(z, jsonfile, 0);
    if (fileIndex < 0) {
        WLOG << "Failed to locate specific file in zip\n";
        zip_close(z);
        return false;
    }

    struct zip_file *file = zip_fopen_index(z, static_cast<zip_uint64_t>(fileIndex), 0);
    if (file == nullptr) {
        WLOG << "Failed to open file in zip\n";
        zip_close(z);
        return 1;
    }

    // 读取json文件数据
    char buffer[1024];
    zip_int64_t bytesRead;

    QString tempfile = QDir::homePath() + "/Downloads/transfer.json";
    FILE *outputFile = fopen(tempfile.toLocal8Bit().constData(), "wb");
    while (((bytesRead = zip_fread(file, buffer, sizeof(buffer))) > 0)) {
        fwrite(buffer, 1, static_cast<size_t>(bytesRead), outputFile);
    }
    fclose(outputFile);

    zip_close(z);
    bool res = TransferUtil::checkSize(tempfile);
    QFile::remove(tempfile);
    LOG << "UnzipWorker::isValid validation result:" << res;
    return res;
}

bool UnzipWorker::validateArchive(const QString &filepath, QString *error)
{
    int err = 0;
    zip_t *z = zip_open(QFile::encodeName(filepath).constData(), 0, &err);
    if (!z) {
        if (error) *error = QStringLiteral("unable to open zip archive");
        return false;
    }
    const zip_int64_t count = zip_get_num_entries(z, 0);
    for (zip_int64_t i = 0; i < count; ++i) {
        const char *rawName = zip_get_name(z, static_cast<zip_uint64_t>(i), 0);
        if (!rawName) {
            if (error) *error = QStringLiteral("invalid archive entry name");
            zip_close(z);
            return false;
        }
        const QString name = QString::fromUtf8(rawName);
        if (!safeRelativePath(name)) {
            if (error) *error = QStringLiteral("unsafe archive entry: ") + name;
            zip_close(z);
            return false;
        }
        zip_stat_t st;
        zip_stat_index(z, static_cast<zip_uint64_t>(i), 0, &st);
        zip_uint8_t opsys = 0;
        zip_uint32_t attr = 0;
        if (zip_file_get_external_attributes(z, static_cast<zip_uint64_t>(i), 0, &opsys, &attr) == 0
            && opsys == ZIP_OPSYS_UNIX && ((attr >> 16) & 0xF000) == 0xA000) {
            if (error) *error = QStringLiteral("symlink archive entry: ") + name;
            zip_close(z);
            return false;
        }
    }
    zip_close(z);
    return true;
}

bool UnzipWorker::extract()
{
    LOG << "UnzipWorker::extract started with file:" << filepath.toStdString();
    QString error;
    if (!validateArchive(filepath, &error)) {
        WLOG << "UnzipWorker::extract rejected archive: " << error.toStdString();
        emit TransferHelper::instance()->transferContent(tr("Decompressing"), error, 100, -1);
        return false;
    }
    if (!insideRoot(QDir::homePath(), targetDir)) {
        WLOG << "UnzipWorker::extract rejected target dir";
        return false;
    }
    if (!QDir().mkpath(targetDir))
        return false;
    QStringList arguments;
    arguments << "-O"
              << "utf-8"
              << filepath
              << "-d"
              << targetDir;

    QProcess process;
    process.setReadChannel(QProcess::StandardOutput);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    process.setProcessChannelMode(QProcess::SeparateChannels);
#else
    process.setReadChannelMode(QProcess::SeparateChannels);
#endif
    process.start("unzip", arguments);

    //    LOG << process.arguments().toStdList();

    emit TransferHelper::instance()->transferContent(tr("Decompressing"), targetDir, 0, 0);

    while (process.waitForReadyRead(100000)) {
        QByteArray output = process.readAllStandardOutput();
        QString outputText = QString::fromLocal8Bit(output);
        if (outputText.startsWith("  inflating: ")) {
            outputText = outputText.mid(outputText.indexOf("inflating:") + QString("inflating:").length() + 1);
            currentTotal++;
            double value = static_cast<double>(currentTotal) / count;
            int progressbar = static_cast<int>(value * 100) - 1;
            int estimatedtime = (count - currentTotal) / speed / 2 + 1;
            emit TransferHelper::instance()->transferContent(tr("Decompressing"), outputText, progressbar, estimatedtime);
            LOG << value << outputText.toStdString();
        }
    }
    if (process.exitCode() != 0)
        LOG << "Error message:" << process.errorString().toStdString();
    process.waitForFinished();
    LOG << "UnzipWorker::extract extraction result:" << process.exitCode();
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

bool UnzipWorker::set()
{
    LOG << "UnzipWorker::set started with file:" << filepath.toStdString();
    QFile file(targetDir + "/" + datajson);
    if (!file.open(QIODevice::ReadOnly)) {
        WLOG << "could not open datajson file";
        return false;
    }
    QByteArray jsonData = file.readAll();
    file.close();

    QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonData);
    if (jsonDoc.isNull()) {
        WLOG << "Parsing JSON data failed";
        return false;
    }
    QJsonObject jsonObj = jsonDoc.object();

    //Place the file in the corresponding user directory
    setUesrFile(jsonObj);

    DLOG << "UnzipWorker::set finished with result true";
    return true;
}

bool UnzipWorker::setUesrFile(QJsonObject jsonObj)
{
    DLOG << "UnzipWorker::setUesrFile started with jsonObj";
    QJsonValue userFileValue = jsonObj["user_file"];
    if (!userFileValue.isArray())
        return true;
    DLOG << "user_file is an array";
    const QJsonArray &userFileArray = userFileValue.toArray();
    bool allOk = true;
    for (const auto &value : userFileArray) {
        QString clean;
        const QString file = value.toString();
        if (!safeRelativePath(file, &clean) || clean.isEmpty()) {
            WLOG << "Rejected unsafe user_file path: " << file.toStdString();
            allOk = false;
            continue;
        }
        const QString targetFile = QDir::cleanPath(QDir(QDir::homePath()).absoluteFilePath(clean));
        const QString sourcePath = QDir::cleanPath(QDir(targetDir).absoluteFilePath(clean));
        if (!insideRoot(QDir::homePath(), targetFile) || !insideRoot(targetDir, sourcePath)) {
            WLOG << "Rejected user_file escaping destination/source root: " << file.toStdString();
            allOk = false;
            continue;
        }
        const bool success = QFile::rename(sourcePath, targetFile);
        LOG << sourcePath.toStdString() << success;
        if (!success)
            allOk = false;
    }
    return allOk;
}
