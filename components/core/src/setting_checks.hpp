#pragma once
#include "anydrip/core/settings.hpp"

namespace anydrip::setting_checks {
// Throws SettingsError naming spec["key"] when the value does not fit the schema entry.
void value(const J &spec, const J &value);
// Cross-field rules, evaluated on a complete set of values.
void rules(const J &rules, const J &values);

} // namespace anydrip::setting_checks
