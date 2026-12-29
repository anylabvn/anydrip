#include "anydrip/storage/settings_store.hpp"

namespace anydrip {
namespace {
constexpr auto current = "settings", previous = "config";
constexpr auto preset = "preset:", presetBackup = "legacy:preset:";

// A value the new bounds refuse is dropped on its own so one bad row cannot block startup.
Settings accept(const J &migrated, J &dropped) {
    auto result = Settings::defaults();
    try {
        return result.with(migrated);
    } catch (const SettingsError &) {
    }
    for (const auto &[key, value] : migrated.items())
        try {
            result = result.with(J{{key, value}});
        } catch (const SettingsError &) {
            dropped.push_back(key);
        }
    return result;
}

// Old keys whose value in use differs after conversion: an old default gave way to the new one,
// or the stored value no longer fits the bounds.
// A stored config also used the old default of a key it did not name; a preset did not.
J changedValues(const J &old, const Settings &converted, bool wholeConfig) {
    J changed = J::array();
    for (const auto &spec : Settings::schema().at("settings")) {
        const auto key = spec.at("key").get<std::string>(), legacy = spec.value("legacy", "");
        if (legacy.empty() || old.contains(key))
            continue;
        J before;
        if (old.contains(legacy))
            before = old[legacy];
        else if (wholeConfig && spec.contains("legacyDefault"))
            before = spec["legacyDefault"];
        else
            continue;
        const J &after = converted.values().at(key);
        if (before != after)
            changed.push_back({{"key", key}, {"old", before}, {"new", after}});
    }
    return changed;
}

void applyRetention(Database &db, const Settings &settings) {
    db.retention(settings.integer("system.eventMaxRows"),
                 settings.integer("system.eventRetentionDays"));
}
} // namespace

Settings loadSettings(Database &db) {
    J stored = db.get(current, nullptr);
    J dropped = J::array();
    if (stored.is_null()) {
        const J old = db.get(previous, nullptr);
        db.transaction([&] {
            const auto converted = accept(Settings::migrate(old), dropped);
            db.put(current, converted.overrides());
            J changed = old.is_object() ? changedValues(old, converted, true) : J::array();
            const J presets = db.all(preset);
            for (const auto &[name, value] : presets.items()) {
                db.put(presetBackup + name, value);
                db.put(preset + name, Settings::migrate(value));
                if (value.is_object()) {
                    const auto applied = accept(Settings::migrate(value), dropped);
                    for (auto row : changedValues(value, applied, false)) {
                        row["preset"] = name;
                        changed.push_back(std::move(row));
                    }
                }
            }
            if (!changed.empty())
                db.event({{"area", "system"}, {"level", "info"}, {"event", "settings_migrated"},
                          {"changed", changed}});
        });
        stored = db.get(current);
    }
    const auto settings = accept(Settings::migrate(stored), dropped);
    applyRetention(db, settings);
    if (!dropped.empty())
        db.event({{"area", "system"}, {"level", "error"}, {"event", "settings_dropped"},
                  {"keys", dropped}});
    return settings;
}

void saveSettings(Database &db, const Settings &settings) {
    db.transaction([&] {
        db.put(current, settings.overrides());
        applyRetention(db, settings);
    });
}

} // namespace anydrip
