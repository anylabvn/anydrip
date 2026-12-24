#include "anydrip/network/errors.hpp"

namespace anydrip {
std::string netError(CURLcode code) {
    switch (code) {
    case CURLE_OK:
        return "";
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
        return "dns";
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
        return "tls";
    case CURLE_OPERATION_TIMEDOUT:
        return "timeout";
    case CURLE_COULDNT_CONNECT:
        return "connect";
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
        return "reset";
    case CURLE_PARTIAL_FILE:
        return "truncated";
    case CURLE_GOT_NOTHING:
        return "empty";
    case CURLE_PROXY:
        return "proxy";
    case CURLE_ABORTED_BY_CALLBACK:
        return "cancelled";
    default:
        return "transport_" + std::to_string(int(code));
    }
}

} // namespace anydrip
