#pragma once

#ifdef VIDEOMAGIC_USE_LIBMPV
#include <QMetaType>

namespace PlaybackTypes
{
enum PlaybackState { StoppedState, PlayingState, PausedState };
enum MediaStatus {
    NoMedia = 1, LoadingMedia, LoadedMedia, StalledMedia,
    BufferingMedia, BufferedMedia, EndOfMedia, InvalidMedia
};
enum Error { NoError, ResourceError, FormatError, NetworkError, AccessDeniedError };
}

Q_DECLARE_METATYPE(PlaybackTypes::PlaybackState)
Q_DECLARE_METATYPE(PlaybackTypes::MediaStatus)
Q_DECLARE_METATYPE(PlaybackTypes::Error)
#else
#include <QMediaPlayer>
using PlaybackTypes = QMediaPlayer;
#endif