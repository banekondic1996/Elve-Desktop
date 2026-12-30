#pragma once
#include <QString>
#include <QStringList>
#include <functional>

class QObject;

// File operations for the desktop. Nothing here ever overwrites an existing file.
namespace FileOps {
enum class Mode { Copy, Move, Link };

QString uniquePath(const QString& dir, const QString& name, bool isDir, const QStringList& reserved = {});
// Copies/moves/links `sources` into `destDir` on a worker thread, with a progress window for long jobs.
// done() gets the created paths and any error messages.
void transfer(QObject* ctx, const QStringList& sources, const QString& destDir, Mode mode,
              std::function<void(const QStringList& created, const QStringList& errors)> done);
void removePermanently(QObject* ctx, const QStringList& paths, std::function<void(const QStringList& errors)> done);
}
