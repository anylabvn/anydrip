#include "metrics.hpp"

namespace anydrip::tunnel {
J Metrics::Dials::json() const {
    return {{"attempts", attempts}, {"ready", ready}, {"failed", failed}, {"cancelled", cancelled},
            {"pending", attempts - ready - failed - cancelled}};
}

J Metrics::totals() const {
    const Dials all{foreground.attempts + background.attempts, foreground.ready + background.ready,
                    foreground.failed + background.failed, foreground.cancelled + background.cancelled};
    return {{"requests", requests}, {"accepted", accepted}, {"rejected", rejected}, {"opened", opened},
            {"failed", failed}, {"completed", completed}, {"cleanClosed", cleanClosed},
            {"cancelled", cancelled}, {"shutdownSessions", shutdownSessions},
            {"sessionFailures", sessionFailures}, {"warmHits", warmHits}, {"racedWins", racedWins},
            {"cooldownSkipped", cooldownSkipped}, {"bytesUp", bytesUp}, {"bytesDown", bytesDown},
            {"refilled", refilled}, {"retired", retired}, {"routeTrips", routeTrips},
            {"peakSessions", peakSessions}, {"candidates", all.json()},
            {"foreground", foreground.json()}, {"background", background.json()}};
}
} // namespace anydrip::tunnel
