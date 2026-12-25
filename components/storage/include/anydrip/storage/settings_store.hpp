#pragma once
#include "anydrip/core/settings.hpp"
#include "anydrip/storage/database.hpp"

namespace anydrip {
// Stored settings (only values changed from the defaults), with event retention applied.
// The first load converts the previous "config" row and presets in one transaction;
// the previous rows are kept, never overwritten.
Settings loadSettings(Database &db);
void saveSettings(Database &db, const Settings &settings);

} // namespace anydrip
