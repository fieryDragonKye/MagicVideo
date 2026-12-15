#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QDataStream>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace VideoMagicFiles
{
inline QByteArray fileStamp(const QString &path)
{
#ifdef Q_OS_WIN
    const QString canonical = QFileInfo(path).canonicalFilePath();
    if (canonical.isEmpty()) return {};
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(canonical.utf16()),
        FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    FILE_ID_INFO identity{};
    FILE_BASIC_INFO basic{};
    FILE_STANDARD_INFO standard{};
    wchar_t fileSystem[32]{};
    const bool valid = GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity))
        && GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic))
        && GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard))
        && GetVolumeInformationByHandleW(handle, nullptr, 0, nullptr, nullptr, nullptr,
            fileSystem, 32)
        && (QString::fromWCharArray(fileSystem) == QStringLiteral("NTFS")
            || QString::fromWCharArray(fileSystem) == QStringLiteral("ReFS"))
        && !standard.Directory && basic.ChangeTime.QuadPart > 0;
    CloseHandle(handle);
    if (!valid) return {};
    QByteArray stamp;
    QDataStream output(&stamp, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_0);
    output << canonical.toCaseFolded() << quint64(identity.VolumeSerialNumber)
        << qint64(standard.EndOfFile.QuadPart) << qint64(basic.CreationTime.QuadPart)
        << qint64(basic.LastWriteTime.QuadPart) << qint64(basic.ChangeTime.QuadPart);
    output.writeRawData(reinterpret_cast<const char *>(identity.FileId.Identifier), 16);
    return stamp;
#else
    Q_UNUSED(path);
    return {};
#endif
}

inline QByteArray stableFileFingerprint(const QString &path)
{
    const QByteArray before = fileStamp(path);
    if (before.isEmpty()) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const qint64 size = file.size();
    constexpr qint64 sampleBytes = 64 * 1024;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(before);
    for (qint64 offset : {qint64(0), qMax<qint64>(0, size / 2 - sampleBytes / 2),
                         qMax<qint64>(0, size - sampleBytes)}) {
        if (!file.seek(offset)) return {};
        const QByteArray sample = file.read(sampleBytes);
        if (sample.size() != qMin(sampleBytes, size - offset)) return {};
        hash.addData(sample);
    }
    return fileStamp(path) == before ? hash.result() : QByteArray();
}
}