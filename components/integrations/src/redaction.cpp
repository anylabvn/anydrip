#include "anydrip/integrations/redaction.hpp"

namespace anydrip {
bool secretName(std::string key) {
    key = lower(key);
    for (auto w : {"secret", "token", "password", "credential", "apikey", "api_key", "authorization",
                   "cookie", "headers", "fingerprint", "privatekey", "session", "hardwareid",
                   "installationid", "clientid", "accountid"})
        if (key.find(w) != std::string::npos)
            return true;
    return false;
}

void clean(J &j) {
    if (j.is_array()) {
        for (auto &v : j)
            clean(v);
        return;
    }
    if (j.is_object())
        for (auto i = j.begin(); i != j.end();) {
            std::string k = lower(i.key());
            if (secretName(k) || k == "lasterror" || k == "error" || k == "email" || k == "raw" ||
                k == "message" || k == "providerspecificdata") {
                i = j.erase(i);
                continue;
            }
            clean(i.value());
            ++i;
        }
    if (j.is_string()) {
        auto v = j.get<std::string>();
        if (v.find("://") != std::string::npos && v.find_first_of("@?#") != std::string::npos)
            j = "[redacted]";
    }
}

void safeConfig(const J &j) {
    if (j.is_object())
        for (auto &[k, v] : j.items()) {
            require(!secretName(k), "Use keyEnv, never store a secret");
            safeConfig(v);
        }
    else if (j.is_array())
        for (auto &v : j)
            safeConfig(v);
    else if (j.is_string()) {
        auto s = j.get<std::string>();
        if (s.find("://") != std::string::npos)
            require(safeURL(s), "Use a URL without credentials or query");
        require(!s.starts_with("sk-") && !lower(s).starts_with("bearer "), "Use keyEnv");
    }
}

} // namespace anydrip
