#pragma once
#include "Store.h"
#include <functional>

// Top-level dialogs of the desktop. Each deletes itself on close and calls `changed` after applying.
namespace Dialogs {
void wallpaper(Store* store, std::function<void()> changed);
void openWith(Store* store, const QString& path);
void properties(Store* store, const QString& path, std::function<void()> changed);
}
