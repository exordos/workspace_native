#pragma once

#include <QtGlobal>

#ifdef Q_OS_LINUX
#include <QFile>
#include <QStandardPaths>
#include <sys/stat.h>

namespace workspace {

inline bool configureLinuxAudioBackend()
{
    // Qt Multimedia 6.10.2 can crash while enumerating PipeWire device
    // formats (#889). Keep explicit overrides and PipeWire-only sessions.
    if (qEnvironmentVariableIsSet("QT_AUDIO_BACKEND") || qstrcmp(qVersion(), "6.10.2") != 0)
        return false;

    const auto runtime = qEnvironmentVariable("PULSE_RUNTIME_PATH");
    const auto socket = runtime.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/pulse/native"
        : runtime + "/native";
    struct stat endpoint {};
    if (!qEnvironmentVariableIsEmpty("PULSE_SERVER")
        || (::stat(QFile::encodeName(socket).constData(), &endpoint) == 0 && S_ISSOCK(endpoint.st_mode))) {
        return qputenv("QT_AUDIO_BACKEND", "pulseaudio");
    }
    return false;
}

} // namespace workspace
#endif
