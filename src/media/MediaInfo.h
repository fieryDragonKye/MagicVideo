#pragma once

#include <QMetaType>
#include <QString>
#include <QtGlobal>

enum class FrameCountSource
{
    Unknown,
    Reported,
    Estimated,
    Scanned
};

struct MediaInfo
{
    QString filePath;
    QString containerFormat;
    QString videoCodec;
    QString audioCodec;
    int width = 0;
    int height = 0;
    double averageFps = 0.0;
    double referenceFps = 0.0;
    qint64 durationMs = 0;
    qint64 overallBitRate = 0;
    qint64 videoBitRate = 0;
    qint64 audioBitRate = 0;
    qint64 frameCount = -1;
    FrameCountSource frameCountSource = FrameCountSource::Unknown;
};

Q_DECLARE_METATYPE(MediaInfo)
