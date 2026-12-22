// File: /home/kami/vision-guard/tests/test_wifi_csi_privacy_c2_c3.cpp

#include "vision_guard/protocols/dms_gaze.hpp"
#include "vision_guard/protocols/rtsp_onvif.hpp"
#include "vision_guard/protocols/shm_vision.hpp"
#include "vision_guard/protocols/wifi_csi_sanitizer.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] Line " << __LINE__ << ": " #cond << std::endl;   \
            return 1;                                                              \
        }                                                                          \
    } while (0)

int main() {
    using namespace vision_guard;
    using namespace vision_guard::protocols;

    std::cout << "========================================================\n"
              << "  VISION-GUARD PACKAGES C2 & C3 VERIFICATION SUITE\n"
              << "========================================================\n";

    // 1. Package C2: 64-subcarrier Wi-Fi CSI biometric DC removal & guard masking
    std::array<float, 64> raw_csi{};
    std::array<float, 64> clean_csi{};
    for (size_t k = 0; k < 64; ++k) {
        raw_csi[k] = 50.0f + 5.0f * std::sin(static_cast<float>(k) * 0.25f);
    }
    REQUIRE(WifiCsiSanitizer::sanitize_64(raw_csi, clean_csi) == CsiSanitizeStatus::PASS);
    REQUIRE(clean_csi[0] == 0.0f && clean_csi[27] == 0.0f && clean_csi[37] == 0.0f);

    double mean_after = 0.0;
    size_t active = 0;
    for (size_t k = 0; k < 64; ++k) {
        if (!WifiCsiSanitizer::is_masked_subcarrier(k)) {
            mean_after += clean_csi[k];
            ++active;
        }
    }
    REQUIRE(active == 52);
    REQUIRE(std::abs(mean_after / static_cast<double>(active)) < 1e-4);

    // Wideband RF jamming ceiling & flatline rejection
    auto jam_csi = raw_csi;
    jam_csi[10] = 5000.0f;
    REQUIRE(WifiCsiSanitizer::sanitize_64(jam_csi, clean_csi) == CsiSanitizeStatus::REJECT_RF_JAMMING_SATURATION);

    std::array<float, 64> flat_csi{};
    flat_csi.fill(10.0f);
    REQUIRE(WifiCsiSanitizer::sanitize_64(flat_csi, clean_csi) == CsiSanitizeStatus::REJECT_RF_JAMMING_SATURATION);

    // NaN rejection & volatile raw CSI zeroization
    auto nan_csi = raw_csi;
    nan_csi[5] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(WifiCsiSanitizer::sanitize_64(nan_csi, clean_csi) == CsiSanitizeStatus::REJECT_INVALID_SIGNAL);

    WifiCsiSanitizer::secure_zeroize_raw_csi(raw_csi);
    for (float v : raw_csi) REQUIRE(v == 0.0f);
    std::cout << "[PASS] Package C2: 64-subcarrier Wi-Fi CSI biometric sanitization & jamming guards verified.\n";

    // 2. Package C3: ShmVision policy/format hardening & volatile RAM wipe
    ShmVisionValidator vis;
    ShmVisionHeader hdr{ShmVisionValidator::MAGIC_VIS1, 1, 1, 640, 480, 1, 1, 0, 4.5f, 10.0f, 0.05f};
    std::vector<uint8_t> buf(sizeof(hdr));
    std::memcpy(buf.data(), &hdr, sizeof(hdr));

    VisionPolicy nan_pol{};
    nan_pol.max_saturation_pct = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(vis.validate_frame(buf, nan_pol) == GuardStatus::REJECT_MALFORMED_FRAME);

    auto bad_fmt = hdr;
    bad_fmt.pixel_format = 0;
    std::memcpy(buf.data(), &bad_fmt, sizeof(bad_fmt));
    REQUIRE(vis.validate_frame(buf) == GuardStatus::REJECT_MALFORMED_FRAME);

    std::vector<uint8_t> raw_frame(256, 0xAB);
    ShmVisionValidator::secure_zeroize_ephemeral_frame(raw_frame);
    for (uint8_t b : raw_frame) REQUIRE(b == 0U);
    std::cout << "[PASS] Package C3: ShmVision policy hardening & volatile RAM scrubbing verified.\n";

    // 3. DMS NaN power & case-insensitive ONVIF hijack rejection
    DmsGazeFrame dm{DmsGazeValidator::MAGIC_DMS1, 1, 8.0f, 0.29f, 0.28f, 2.0f, 1.0f, 0.1f,
                    std::numeric_limits<float>::quiet_NaN()};
    std::vector<uint8_t> dbuf(sizeof(dm));
    std::memcpy(dbuf.data(), &dm, sizeof(dm));
    REQUIRE(DmsGazeValidator::validate_dms(dbuf) == GuardStatus::REJECT_MALFORMED_FRAME);

    constexpr std::string_view onvif_cmd = "<soap>setSystemFactoryDefault</soap>";
    REQUIRE(RtspOnvifValidator::validate_packet(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(onvif_cmd.data()), onvif_cmd.size()))
        == GuardStatus::REJECT_RTSP_STREAM_HIJACK);
    std::cout << "[PASS] DMS NaN power & case-insensitive RTSP/ONVIF hijack guards verified.\n";

    return 0;
}