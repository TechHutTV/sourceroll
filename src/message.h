#pragma once

#include <QString>

// A failure is one text: what went wrong on its first line, and the log behind it, if any,
// below. The window, the bar and notifications show the first line; the window and the bar
// keep the rest behind Details.
inline QString withDetails(const QString &message, const QString &log) {
    const QString details = log.trimmed();
    return details.isEmpty() ? message : message + '\n' + details;
}
inline QString firstLine(const QString &message) { return message.section('\n', 0, 0); }
