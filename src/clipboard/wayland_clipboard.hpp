#pragma once

#include <QByteArray>

enum class ClipboardResult { Ok = 0, Empty = 1, Error = 2, Unavailable = 3 };

ClipboardResult readWaylandClipboard(QByteArray &kind, QByteArray &payload);
ClipboardResult copyWaylandClipboard(const QByteArray &payload, bool image,
                                     const QByteArray &expected, bool notifyReady);
