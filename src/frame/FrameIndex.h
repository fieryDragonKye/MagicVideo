#pragma once

#include <QMetaType>
#include <QString>
#include <QVector>
#include <QtGlobal>

#include <algorithm>
#include <limits>

struct FrameIndex
{
    QString filePath;
    QVector<qint64> frameTimesUs;
    qint64 sourceFirstFrameTimeUs = 0;
    qint64 playbackOffsetUs = 0;
    qint64 mediaDurationUs = 0;
    bool isComplete = false;
};

inline qint64 toUiFrameNumber(qint64 internalFrameIndex)
{
    if (internalFrameIndex < 0
        || internalFrameIndex == std::numeric_limits<qint64>::max()) {
        return 0;
    }

    return internalFrameIndex + 1;
}

inline qint64 toInternalFrameIndex(qint64 uiFrameNumber)
{
    return uiFrameNumber > 0 ? uiFrameNumber - 1 : -1;
}

inline bool isValidUiFrameNumber(qint64 uiFrameNumber,
                                 const FrameIndex &frameIndex)
{
    return frameIndex.isComplete
        && !frameIndex.frameTimesUs.isEmpty()
        && uiFrameNumber >= 1
        && uiFrameNumber
            <= static_cast<qint64>(frameIndex.frameTimesUs.size());
}

inline qint64 frameTimeUsAtUiFrame(const FrameIndex &frameIndex,
                                   qint64 uiFrameNumber)
{
    if (!isValidUiFrameNumber(uiFrameNumber, frameIndex)) {
        return -1;
    }

    const qint64 internalFrameIndex = toInternalFrameIndex(uiFrameNumber);
    return frameIndex.frameTimesUs.at(
        static_cast<qsizetype>(internalFrameIndex));
}

inline qint64 frameTimeMsAtUiFrame(const FrameIndex &frameIndex,
                                   qint64 uiFrameNumber)
{
    const qint64 frameTimeUs = frameTimeUsAtUiFrame(frameIndex,
                                                    uiFrameNumber);
    if (frameTimeUs < 0) {
        return -1;
    }

    const qint64 wholeMilliseconds = frameTimeUs / 1000;
    const qint64 remainingMicroseconds = frameTimeUs % 1000;
    return wholeMilliseconds + (remainingMicroseconds > 0 ? 1 : 0);
}

inline qint64 findInternalFrameAtTime(const FrameIndex &frameIndex,
                                      qint64 positionUs)
{
    if (!frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()) {
        return -1;
    }

    qint64 indexTimeUs = positionUs;
    if (frameIndex.playbackOffsetUs > 0
        && positionUs
            > std::numeric_limits<qint64>::max()
                - frameIndex.playbackOffsetUs) {
        indexTimeUs = std::numeric_limits<qint64>::max();
    } else if (frameIndex.playbackOffsetUs < 0
               && positionUs
                   < std::numeric_limits<qint64>::min()
                       - frameIndex.playbackOffsetUs) {
        indexTimeUs = std::numeric_limits<qint64>::min();
    } else {
        indexTimeUs += frameIndex.playbackOffsetUs;
    }

    const auto upperFrame = std::upper_bound(
        frameIndex.frameTimesUs.cbegin(),
        frameIndex.frameTimesUs.cend(),
        indexTimeUs);
    if (upperFrame == frameIndex.frameTimesUs.cbegin()) {
        return 0;
    }

    if (upperFrame == frameIndex.frameTimesUs.cend()) {
        return static_cast<qint64>(frameIndex.frameTimesUs.size()) - 1;
    }

    return static_cast<qint64>(
        upperFrame - frameIndex.frameTimesUs.cbegin() - 1);
}

Q_DECLARE_METATYPE(FrameIndex)
