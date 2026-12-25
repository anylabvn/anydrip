#pragma once
#include "anydrip/core/base.hpp"

// Every tunable lives in config/settings.schema.json, embedded at build time.
// Settings is an immutable snapshot: a change produces a new validated instance.
namespace anydrip {
struct SettingsError : std::invalid_argument {
    SettingsError(std::string key_, const std::string &message)
        : std::invalid_argument(message), key(std::move(key_)) {}
    std::string key;
};

class Settings {
  public:
    static Settings defaults();
    // Stored or imported values: legacy keys are migrated, obsolete keys are ignored.
    static Settings from(const J &stored);
    // Legacy keys renamed to current ones; obsolete keys and nulls dropped. Not validated.
    static J migrate(const J &stored);
    static const J &schema();

    // Strict update. A null value resets the key to its default.
    Settings with(const J &patch) const;

    // Unknown key or wrong accessor type throws SettingsError.
    int integer(std::string_view key) const;
    bool flag(std::string_view key) const;
    std::string text(std::string_view key) const; // string, url and enum
    const J &json(std::string_view key) const;    // any type, used for set and map

    const J &values() const { return current; }
    J overrides() const; // only the values that differ from the defaults

  private:
    explicit Settings(J values) : current(std::move(values)) {}
    J current;
};

using SettingsPtr = std::shared_ptr<const Settings>;

} // namespace anydrip
