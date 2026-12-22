// File: /home/kami/vision-guard/src/protocols/shm_vision.cpp

#include "vision_guard/protocols/shm_vision.hpp"
#include <cmath>
#include <cstring>

namespace vision_guard::protocols {

GuardStatus ShmVisionValidator::validate_frame(
    std::span<const uint8_t> shm_payload,
    const VisionPolicy& policy) noexcept
{
    if (shm_payload.size() < sizeof(ShmVisionHeader)) {
        return GuardStatus::REJECT_MALFORMED_FRAME;
    }

    if (!std::isfinite(policy.min_entropy) || policy.min_entropy < 0.0f ||
        !std::isfinite(policy.max_saturation_pct) || policy.max_saturation_pct < 0.0f || policy.max_saturation_pct > 100.0f ||
        !std::isfinite(policy.alert_threshold) || policy.alert_threshold < 0.0f || policy.alert_threshold > 1.0f) {
        return GuardStatus::REJECT_MALFORMED_FRAME;
    }

    ShmVisionHeader hdr{};
    std::memcpy(&hdr, shm_payload.data(), sizeof(ShmVisionHeader));

    const bool valid_fmt = (hdr.pixel_format == 1U || hdr.pixel_format == 2U || hdr.pixel_format == 3U);
    if (hdr.magic != MAGIC_VIS1 || hdr.width == 0 || hdr.height == 0 || !valid_fmt ||
        !std::isfinite(hdr.entropy_score) || hdr.entropy_score < 0.0f ||
        !std::isfinite(hdr.saturation_pct) || hdr.saturation_pct < 0.0f || hdr.saturation_pct > 100.0f ||
        !std::isfinite(hdr.anomaly_score)) {
        return GuardStatus::REJECT_MALFORMED_FRAME;
    }

    if (policy.require_ram_only && hdr.ram_only_ephemeral != 1U) {
        return GuardStatus::REJECT_VISION_PRIVACY_RETENTION_VIOLATION;
    }

    if (initialized_ && hdr.frame_seq <= last_seq_) {
        return GuardStatus::REJECT_VISION_FRAME_FREEZE;
    }

    if (hdr.saturation_pct > policy.max_saturation_pct) {
        return GuardStatus::REJECT_VISION_OPTICAL_BLINDING;
    }

    if (hdr.entropy_score < policy.min_entropy) {
        return GuardStatus::REJECT_VISION_FRAME_FREEZE;
    }

    if (hdr.anomaly_score >= policy.alert_threshold) {
        return GuardStatus::REJECT_VISION_DEFECT_OR_BREACH;
    }

    last_seq_ = hdr.frame_seq;
    initialized_ = true;
    return GuardStatus::PASS;
}

void ShmVisionValidator::secure_zeroize_ephemeral_frame(std::span<uint8_t> frame_buf) noexcept {
    volatile uint8_t* p = frame_buf.data();
    for (size_t i = 0; i < frame_buf.size(); ++i) {
        p[i] = 0U;
    }
}

} // namespace vision_guard::protocols