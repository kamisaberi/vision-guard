// File: /home/kami/vision-guard/benchmarks/bench_apples_to_apples.cpp

#include "vision_guard/vision_guard.hpp"
#include "vision_guard/protocols/wifi_csi_sanitizer.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <span>
#include <vector>

namespace {

inline void escape_u64(uint64_t val) noexcept {
    asm volatile("" : : "r"(val) : "memory");
}

// Minimal syntax/bounds ShmVision header decoder (no RAM-only, blinding, freeze, or seq policy)
__attribute__((noinline)) uint8_t minimal_shm_syntax_parse(
    std::span<const uint8_t> buf,
    uint32_t& out_seq) noexcept
{
    if (buf.size() < 32U) return 1U;
    uint32_t magic = 0U;
    std::memcpy(&magic, buf.data(), 4U);
    if (magic != 0x56495331U) return 1U;
    std::memcpy(&out_seq, buf.data() + 8U, 4U);
    return 0U;
}

// Minimal syntax/bounds GVCP header decoder (no unauthorized WRITEREG/WRITEMEM block)
__attribute__((noinline)) uint8_t minimal_gvcp_syntax_parse(
    std::span<const uint8_t> buf,
    uint16_t& out_cmd) noexcept
{
    if (buf.size() < 8U || buf[0] != 0x42U) return 1U;
    out_cmd = static_cast<uint16_t>((static_cast<uint16_t>(buf[2]) << 8U) | buf[3]);
    return 0U;
}

// Minimal 64-float copy loop (no IEEE-754 finiteness, DC/guard masking, or normalization)
__attribute__((noinline)) uint8_t minimal_csi_copy(
    std::span<const float, 64> raw_amp,
    std::span<float, 64> out_san) noexcept
{
    for (size_t k = 0U; k < 64U; ++k) {
        out_san[k] = raw_amp[k];
    }
    return 0U;
}

struct BenchStats {
    double wall_ms{0.0};
    double mean_ns{0.0};
    double mpps{0.0};
    double p50_ns{0.0};
    double p95_ns{0.0};
    double p99_ns{0.0};
    uint64_t rejects{0};
};

template <typename Fn>
BenchStats run_bench(size_t n_corpus, Fn&& fn) {
    constexpr size_t WARMUP = 10'000;
    constexpr size_t WALL_ITERS = 1'000'000;
    constexpr size_t PCT_ITERS = 100'000;

    for (size_t i = 0; i < WARMUP; ++i) {
        escape_u64(fn(i & (n_corpus - 1U), i));
    }

    uint64_t rejects = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < WALL_ITERS; ++i) {
        const uint64_t r = fn(i & (n_corpus - 1U), i);
        if (r != 0ULL) ++rejects;
        escape_u64(r);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double wall_ns = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());

    std::vector<double> samples;
    samples.reserve(PCT_ITERS);
    for (size_t i = 0; i < PCT_ITERS; ++i) {
        const uint64_t c0 = vision_guard::core::TscClock::rdtsc();
        const uint64_t r = fn(i & (n_corpus - 1U), i);
        const uint64_t c1 = vision_guard::core::TscClock::rdtsc();
        escape_u64(r);
        samples.push_back(vision_guard::core::TscClock::cycles_to_nanoseconds(c1 - c0));
    }
    std::sort(samples.begin(), samples.end());

    BenchStats st{};
    st.wall_ms = wall_ns / 1e6;
    st.mean_ns = wall_ns / static_cast<double>(WALL_ITERS);
    st.mpps = (static_cast<double>(WALL_ITERS) / (wall_ns / 1e9)) / 1e6;
    st.p50_ns = samples[(samples.size() * 50U) / 100U];
    st.p95_ns = samples[(samples.size() * 95U) / 100U];
    st.p99_ns = samples[(samples.size() * 99U) / 100U];
    st.rejects = rejects;
    return st;
}

std::vector<uint8_t> make_shm(uint32_t seq, uint8_t ram_only, float entropy, float sat, float anom, bool bad_magic = false) {
    vision_guard::protocols::ShmVisionHeader h{
        bad_magic ? 0xDEADBEEFU : vision_guard::protocols::ShmVisionValidator::MAGIC_VIS1,
        1U, seq, 640U, 480U, 1U, ram_only, 0U, entropy, sat, anom
    };
    std::vector<uint8_t> b(sizeof(h));
    std::memcpy(b.data(), &h, sizeof(h));
    return b;
}

void print_row(const char* name, const BenchStats& st) {
    std::cout << "  " << std::left << std::setw(42) << name
              << std::right << std::fixed
              << std::setw(8) << std::setprecision(3) << st.wall_ms << " ms | "
              << std::setw(6) << std::setprecision(2) << st.mean_ns << " ns | "
              << std::setw(7) << std::setprecision(2) << st.mpps << " Mpps | "
              << std::setw(5) << std::setprecision(1) << st.p50_ns << " / "
              << std::setw(5) << std::setprecision(1) << st.p95_ns << " / "
              << std::setw(5) << std::setprecision(1) << st.p99_ns << " ns | "
              << "rej=" << st.rejects << "\n";
}

} // namespace

int main() {
    using vision_guard::GuardStatus;
    using vision_guard::pipeline::GuardEngine;
    using vision_guard::protocols::CsiSanitizeStatus;
    using vision_guard::protocols::GigeVisionValidator;
    using vision_guard::protocols::ShmVisionValidator;
    using vision_guard::protocols::WifiCsiSanitizer;

    vision_guard::core::TscClock::calibrate();
    const float qnan = std::numeric_limits<float>::quiet_NaN();

    const std::vector<std::vector<uint8_t>> shm_corpus = {
        make_shm(1U, 1U, 4.5f, 12.0f, 0.05f),
        make_shm(2U, 1U, 4.2f, 15.0f, 0.10f),
        make_shm(3U, 0U, 4.2f, 15.0f, 0.10f),   // privacy violation (ram_only=0)
        make_shm(4U, 1U, 4.5f, 95.0f, 0.10f),   // optical blinding (sat > 85)
        make_shm(5U, 1U, 0.10f, 10.0f, 0.10f),  // freeze (entropy < 0.35)
        make_shm(6U, 1U, 4.5f, 12.0f, 0.92f),   // defect/breach (>= 0.85)
        make_shm(7U, 1U, qnan, 12.0f, 0.05f),   // NaN entropy
        make_shm(8U, 1U, 4.5f, 12.0f, 0.05f, true), // bad magic
        std::vector<uint8_t>(16U, 0U),          // truncated < 32B
        make_shm(10U, 1U, 5.1f, 20.0f, 0.04f),
        make_shm(11U, 1U, 5.2f, 18.0f, 0.03f),
        make_shm(12U, 1U, 4.9f, 22.0f, 0.08f),
        make_shm(13U, 1U, 4.7f, 19.0f, 0.07f),
        make_shm(14U, 1U, 4.6f, 14.0f, 0.06f),
        make_shm(15U, 1U, 4.8f, 11.0f, 0.05f),
        make_shm(16U, 1U, 5.0f, 13.0f, 0.02f)
    };

    const std::vector<std::vector<uint8_t>> gvcp_corpus = {
        {0x42U, 0x01U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x01U}, // discovery
        {0x42U, 0x01U, 0x00U, 0x80U, 0x00U, 0x04U, 0x00U, 0x02U}, // READREG
        {0x42U, 0x01U, 0x00U, 0x82U, 0x00U, 0x08U, 0x00U, 0x03U}, // blocked WRITEREG
        {0x42U, 0x01U, 0x00U, 0x86U, 0x00U, 0x08U, 0x00U, 0x04U}, // blocked WRITEMEM
        {0x41U, 0x01U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x05U}, // bad magic
        {0x42U, 0x01U, 0x00U, 0x02U},                             // truncated < 8B
        {0x42U, 0x01U, 0x00U, 0x84U, 0x00U, 0x04U, 0x00U, 0x06U}, // READMEM
        {0x42U, 0x01U, 0x00U, 0x80U, 0x00U, 0x04U, 0x00U, 0x07U}
    };

    std::array<float, 64> csi_good{}, csi_flat{}, csi_jam{}, csi_out{};
    for (size_t k = 0U; k < 64U; ++k) {
        csi_good[k] = 10.0f + static_cast<float>(k % 17U) * 0.75f;
        csi_flat[k] = 5.0f;
        csi_jam[k] = (k == 12U) ? 2500.0f : 10.0f;
    }
    std::array<std::array<float, 64>, 4> csi_corpus = {csi_good, csi_good, csi_flat, csi_jam};

    const auto shm_min = run_bench(shm_corpus.size(), [&shm_corpus](size_t s, size_t) noexcept -> uint64_t {
        uint32_t seq = 0U;
        const uint8_t st = minimal_shm_syntax_parse(shm_corpus[s], seq);
        escape_u64(seq);
        return st;
    });
    ShmVisionValidator sval;
    const auto shm_val = run_bench(shm_corpus.size(), [&shm_corpus, &sval](size_t s, size_t idx) noexcept -> uint64_t {
        if (s == 0U || idx == 0U) sval.reset();
        const GuardStatus st = sval.validate_frame(shm_corpus[s]);
        return (st == GuardStatus::PASS) ? 0ULL : static_cast<uint64_t>(st);
    });
    GuardEngine veng;
    const auto shm_eng = run_bench(shm_corpus.size(), [&shm_corpus, &veng](size_t s, size_t idx) noexcept -> uint64_t {
        if (s == 0U || idx == 0U) veng.reset_airgap();
        const GuardStatus st = veng.process_shm_vision(shm_corpus[s]);
        if (st != GuardStatus::PASS) {
            veng.reset_airgap();
            return static_cast<uint64_t>(st);
        }
        return 0ULL;
    });

    const auto gvcp_min = run_bench(gvcp_corpus.size(), [&gvcp_corpus](size_t s, size_t) noexcept -> uint64_t {
        uint16_t cmd = 0U;
        const uint8_t st = minimal_gvcp_syntax_parse(gvcp_corpus[s], cmd);
        escape_u64(cmd);
        return st;
    });
    const auto gvcp_val = run_bench(gvcp_corpus.size(), [&gvcp_corpus](size_t s, size_t) noexcept -> uint64_t {
        const GuardStatus st = GigeVisionValidator::validate_gvcp(gvcp_corpus[s]);
        return (st == GuardStatus::PASS) ? 0ULL : static_cast<uint64_t>(st);
    });

    const auto csi_min = run_bench(csi_corpus.size(), [&csi_corpus, &csi_out](size_t s, size_t) noexcept -> uint64_t {
        const uint8_t r = minimal_csi_copy(csi_corpus[s], csi_out);
        uint32_t bits = 0U;
        std::memcpy(&bits, &csi_out[1], 4U);
        escape_u64(bits);
        return r;
    });
    const auto csi_san = run_bench(csi_corpus.size(), [&csi_corpus, &csi_out](size_t s, size_t) noexcept -> uint64_t {
        const CsiSanitizeStatus st = WifiCsiSanitizer::sanitize_64(csi_corpus[s], csi_out);
        uint32_t bits = 0U;
        std::memcpy(&bits, &csi_out[1], 4U);
        escape_u64(bits);
        return (st == CsiSanitizeStatus::PASS) ? 0ULL : static_cast<uint64_t>(st);
    });

    std::cout << "======================================================================================================\n";
    std::cout << "  VISION-GUARD APPLES-TO-APPLES IN-MEMORY MICROBENCHMARK (1,000,000 MIXED CALLS @ -O3 -march=native)\n";
    std::cout << "  TSC Frequency: " << std::fixed << std::setprecision(3) << vision_guard::core::TscClock::ghz() << " GHz\n";
    std::cout << "  Note: Minimal baselines perform syntax/copy only (no privacy/blinding/jamming rules);\n";
    std::cout << "        vision-guard executes full policies across libvision_guard.so.\n";
    std::cout << "======================================================================================================\n";
    print_row("ShmVision Minimal Syntax-Only (noinline)", shm_min);
    print_row("vision-guard ShmVisionValidator::validate", shm_val);
    print_row("vision-guard GuardEngine::process_shm", shm_eng);
    std::cout << "------------------------------------------------------------------------------------------------------\n";
    print_row("GigE GVCP Minimal Syntax-Only (noinline)", gvcp_min);
    print_row("vision-guard GigeVisionValidator::validate", gvcp_val);
    std::cout << "------------------------------------------------------------------------------------------------------\n";
    print_row("Wi-Fi CSI 64f Raw Copy Baseline (noinline)", csi_min);
    print_row("vision-guard WifiCsiSanitizer::sanitize_64", csi_san);
    std::cout << "======================================================================================================\n";
    return 0;
}