// File: /home/kami/vision-guard/include/vision_guard/protocols/wifi_csi_sanitizer.hpp

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vision_guard::protocols {

enum class CsiSanitizeStatus : uint8_t {
    PASS = 0,
    REJECT_INVALID_SIGNAL,
    REJECT_RF_JAMMING_SATURATION
};

struct CsiSanitizeConfig {
    float max_subcarrier_amp{1000.0f}; // Wideband RF jamming/saturation ceiling
    float min_active_std{1e-4f};       // Flatlined / spoofed constant-carrier floor
    bool  mask_guard_and_dc{true};     // Null IEEE 802.11 guard & DC subcarriers
};

// Package C2: Zero-heap 64-subcarrier Wi-Fi CSI Biometric Sanitizer
class WifiCsiSanitizer {
public:
    static constexpr size_t NUM_SUBCARRIERS = 64;

    static constexpr bool is_masked_subcarrier(size_t k) noexcept {
        // IEEE 802.11 20 MHz 64-FFT DC/guard band indices (0, 27..37)
        return (k == 0U || (k >= 27U && k <= 37U));
    }

    [[nodiscard]] static CsiSanitizeStatus sanitize_64(
        std::span<const float, NUM_SUBCARRIERS> raw_amp,
        std::span<float, NUM_SUBCARRIERS> out_sanitized,
        const CsiSanitizeConfig& cfg = {}) noexcept
    {
        if (!std::isfinite(cfg.max_subcarrier_amp) || cfg.max_subcarrier_amp <= 0.0f ||
            !std::isfinite(cfg.min_active_std) || cfg.min_active_std < 0.0f) {
            std::fill(out_sanitized.begin(), out_sanitized.end(), 0.0f);
            return CsiSanitizeStatus::REJECT_INVALID_SIGNAL;
        }

        double sum = 0.0;
        double sum_sq = 0.0;
        size_t active_count = 0;

        for (size_t k = 0; k < NUM_SUBCARRIERS; ++k) {
            const float v = raw_amp[k];
            if (!std::isfinite(v) || v < 0.0f) {
                std::fill(out_sanitized.begin(), out_sanitized.end(), 0.0f);
                return CsiSanitizeStatus::REJECT_INVALID_SIGNAL;
            }
            if (v > cfg.max_subcarrier_amp) {
                std::fill(out_sanitized.begin(), out_sanitized.end(), 0.0f);
                return CsiSanitizeStatus::REJECT_RF_JAMMING_SATURATION;
            }
            if (cfg.mask_guard_and_dc && is_masked_subcarrier(k)) {
                out_sanitized[k] = 0.0f;
                continue;
            }
            const double vd = static_cast<double>(v);
            sum += vd;
            sum_sq += vd * vd;
            ++active_count;
        }

        if (active_count == 0) {
            std::fill(out_sanitized.begin(), out_sanitized.end(), 0.0f);
            return CsiSanitizeStatus::REJECT_INVALID_SIGNAL;
        }

        const double inv_n = 1.0 / static_cast<double>(active_count);
        const double mean = sum * inv_n;
        const double var = (sum_sq * inv_n) - (mean * mean);
        const double std_dev = (var > 0.0) ? std::sqrt(var) : 0.0;

        if (!std::isfinite(std_dev) || std_dev < static_cast<double>(cfg.min_active_std)) {
            std::fill(out_sanitized.begin(), out_sanitized.end(), 0.0f);
            return CsiSanitizeStatus::REJECT_RF_JAMMING_SATURATION;
        }

        // Remove static-DC biometric/room reflection mean and normalize to zero-mean unit-std
        const double inv_std = 1.0 / std_dev;
        for (size_t k = 0; k < NUM_SUBCARRIERS; ++k) {
            if (cfg.mask_guard_and_dc && is_masked_subcarrier(k)) {
                out_sanitized[k] = 0.0f;
            } else {
                out_sanitized[k] = static_cast<float>((static_cast<double>(raw_amp[k]) - mean) * inv_std);
            }
        }

        return CsiSanitizeStatus::PASS;
    }

    static void secure_zeroize_raw_csi(std::span<float, NUM_SUBCARRIERS> raw_amp) noexcept {
        volatile float* p = raw_amp.data();
        for (size_t k = 0; k < NUM_SUBCARRIERS; ++k) {
            p[k] = 0.0f;
        }
    }
};

} // namespace vision_guard::protocols