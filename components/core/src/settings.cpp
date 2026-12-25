#include "anydrip/core/settings.hpp"
#include "setting_checks.hpp"
#include "settings_schema.hpp"

namespace anydrip {
namespace {
const J &index() {
    static const J byKey = [] {
        J result = J::object();
        for (const auto &spec : Settings::schema().at("settings"))
            result[spec.at("key").get<std::string>()] = spec;
        return result;
    }();
    return byKey;
}

const J &specOf(const std::string &key) {
    const auto found = index().find(key);
    if (found == index().end())
        throw SettingsError(key, "Không có thiết lập " + tag(key) + ".");
    return *found;
}

const J &defaultValues() {
    static const J values = [] {
        J result = J::object();
        for (const auto &[key, spec] : index().items()) {
            setting_checks::value(spec, spec.at("default"));
            result[key] = spec.at("default");
        }
        setting_checks::rules(Settings::schema().at("rules"), result);
        return result;
    }();
    return values;
}

// A renamed setting whose old values differ, keyed by the old value's JSON text.
J converted(const J &spec, const J &old) {
    const auto table = spec.find("legacyValues");
    return table == spec.end() ? old : table->value(dump(old), old);
}

const J &typed(const J &values, std::string_view key, std::initializer_list<const char *> types) {
    const std::string name(key);
    const auto type = specOf(name).at("type").get<std::string>();
    if (std::none_of(types.begin(), types.end(), [&](const char *t) { return type == t; }))
        throw SettingsError(name, "Thiết lập " + name + " không phải kiểu được yêu cầu.");
    return values.at(name);
}
} // namespace

const J &Settings::schema() {
    static const J document = J::parse(bundled::settingsSchema);
    return document;
}

Settings Settings::defaults() {
    return Settings(defaultValues());
}

J Settings::migrate(const J &stored) {
    J result = J::object();
    if (!stored.is_object())
        return result;
    for (const auto &[key, spec] : index().items()) {
        const auto legacy = spec.value("legacy", "");
        if (stored.contains(key) && !stored[key].is_null())
            result[key] = stored[key];
        // The old file stored every value, so one equal to the old default was never chosen.
        else if (!legacy.empty() && stored.contains(legacy) && !stored[legacy].is_null() &&
                 !(spec.contains("legacyDefault") && stored[legacy] == spec["legacyDefault"]))
            result[key] = converted(spec, stored[legacy]);
    }
    return result;
}

Settings Settings::from(const J &stored) {
    return defaults().with(migrate(stored));
}

Settings Settings::with(const J &patch) const {
    if (!patch.is_object())
        throw SettingsError("", "Thiết lập phải là một đối tượng.");
    J next = current;
    for (const auto &[key, value] : patch.items()) {
        const J &spec = specOf(key);
        if (value.is_null())
            next[key] = spec.at("default");
        else {
            setting_checks::value(spec, value);
            next[key] = value;
        }
    }
    setting_checks::rules(schema().at("rules"), next);
    return Settings(std::move(next));
}

int Settings::integer(std::string_view key) const {
    return typed(current, key, {"integer"}).get<int>();
}

bool Settings::flag(std::string_view key) const {
    return typed(current, key, {"boolean"}).get<bool>();
}

std::string Settings::text(std::string_view key) const {
    return typed(current, key, {"string", "url", "enum"}).get<std::string>();
}

const J &Settings::json(std::string_view key) const {
    const std::string name(key);
    specOf(name);
    return current.at(name);
}

J Settings::overrides() const {
    J result = J::object();
    for (const auto &[key, value] : current.items())
        if (value != defaultValues().at(key))
            result[key] = value;
    return result;
}

} // namespace anydrip
