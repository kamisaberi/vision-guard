// File: /home/kami/vision-guard/src/protocols/rtsp_onvif.cpp

#include "vision_guard/protocols/rtsp_onvif.hpp"
#include <cctype>
#include <string_view>

namespace vision_guard::protocols {

namespace {
    // Zero-heap ASCII case-insensitive substring match
    bool contains_icase(std::string_view haystack, std::string_view needle) noexcept {
        if (needle.empty() || needle.size() > haystack.size()) return false;
        const size_t limit = haystack.size() - needle.size();
        for (size_t i = 0; i <= limit; ++i) {
            bool match = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                const unsigned char hc = static_cast<unsigned char>(haystack[i + j]);
                const unsigned char nc = static_cast<unsigned char>(needle[j]);
                if (std::tolower(hc) != std::tolower(nc)) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
        return false;
    }
} // namespace

GuardStatus RtspOnvifValidator::validate_packet(
    std::span<const uint8_t> payload,
    bool allow_control_mutations) noexcept
{
    if (payload.size() < 8) {
        return GuardStatus::REJECT_MALFORMED_FRAME;
    }

    const std::string_view sv(reinterpret_cast<const char*>(payload.data()), payload.size());
    if (!allow_control_mutations) {
        if (contains_icase(sv, "TEARDOWN ") ||
            contains_icase(sv, "SET_PARAMETER ") ||
            contains_icase(sv, "RECORD ") ||
            contains_icase(sv, "SystemReboot") ||
            contains_icase(sv, "SetSystemFactoryDefault")) {
            return GuardStatus::REJECT_RTSP_STREAM_HIJACK;
        }
    }

    return GuardStatus::PASS;
}

} // namespace vision_guard::protocols