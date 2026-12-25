// File: /home/kami/vision-guard/tools/aryo_vision/main.cpp

#include "vision_guard/vision_guard.hpp"
#include "century/industrial_rk4_twins.hpp"
#include "xinfer/engine.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sentinel/fs/PathResolver.hpp>
#include <string>
#include <vector>

static void print_help()
{
    std::cout << R"(================================================================================
ARYO VISION: AIR-GAPPED EDGE VISION, GIGE, RTSP & HIPAA PRIVACY (vision-guard)
================================================================================
Usage:
  aryo vision <action>

Actions:
  bench          Run 100,000-sample ShmVision frame verification (< 120 ns)
  verify-shm     Verify HIPAA RAM-only zero-retention & freeze guard
  verify-rtsp    Verify RTSP/ONVIF stream hijack blocking
  verify-gige    Verify GigE Vision GVCP unauthorized register write blocking
  verify-century Verify P48 bioreactor & P92 BSL-4 cascade coupled RK4 twins
  verify-onnx    Run live xInfer/OpenVINO RMSE verification on Vision L3 ONNX models
  airgap-status  Inspect real-time privacy air-gap latch state
  vision-up      Deploy vision_edge_grid simulation mesh
  vision-down    Teardown vision_edge_grid simulation mesh
  vision-status  Show running vision_edge_grid containers
  --plugin-desc  Print single-line extension metadata for master CLI
)" << std::endl;
}

static std::string locate_scenario_engine()
{
    namespace fs = std::filesystem;
    if (const char *m_root = std::getenv("MATRIX_ROOT"); m_root && *m_root)
    {
        fs::path p = fs::path(m_root) / "tools" / "scenario_engine.py";
        if (fs::exists(p))
            return p.string();
    }
    if (const char *home = std::getenv("HOME"); home && *home)
    {
        fs::path p = fs::path(home) / "sentinel-matrix" / "tools" / "scenario_engine.py";
        if (fs::exists(p))
            return p.string();
    }
    if (fs::exists("/opt/sentinel-matrix/tools/scenario_engine.py"))
        return "/opt/sentinel-matrix/tools/scenario_engine.py";
    return "scenario_engine.py";
}

static std::string resolve_cartridge_scenario(const std::string &cartridge, const std::string &slug)
{
    namespace fs = std::filesystem;
    fs::path cat_dir = sentinel::fs::PathResolver::resolve_dir(sentinel::fs::ObjectClass::ScenarioCatalog) / slug;
    if (fs::exists(cat_dir))
        return cat_dir.string();

    fs::path pack_dir = sentinel::fs::PathResolver::resolve_pack_uri("pack://" + cartridge + "/scenarios/" + slug);
    if (fs::exists(pack_dir))
        return pack_dir.string();

    return slug;
}

static bool verify_onnx_ae_model(const std::string &filename, float freq)
{
    namespace fs = std::filesystem;
    fs::path model_path = sentinel::fs::PathResolver::resolve_dir(sentinel::fs::ObjectClass::ModelCalibrated) / filename;
    if (!fs::exists(model_path))
    {
        model_path = fs::path("/home/kami/.sentinel/models/calibrated") / filename;
    }
    if (!fs::exists(model_path))
    {
        std::cerr << "[-] Missing L3 ONNX model: " << model_path << "\n";
        return false;
    }

    try
    {
        xinfer::Engine engine(xinfer::Target::OpenVINO);
        engine.load_model(model_path.string());
        const auto in_names = engine.input_names();
        const auto out_names = engine.output_names();
        if (in_names.empty() || out_names.empty()) return false;

        xinfer::Tensor &in_t = engine.get_input_tensor(in_names.front());
        xinfer::Tensor &out_t = engine.get_output_tensor(out_names.front());
        if (in_t.element_count() != 32 || out_t.element_count() != 32) return false;

        auto eval_rmse = [&](bool fault) -> float {
            std::vector<float> sample(32, 0.0f);
            constexpr float kTwoPi = 6.28318530718f;
            for (size_t i = 0; i < 32; ++i)
            {
                const float u = static_cast<float>(i) / 32.0f;
                sample[i] = 0.85f * std::sin(kTwoPi * freq * u) + 0.30f * std::cos(2.0f * kTwoPi * freq * u);
                if (fault && i >= 6 && i < 20) sample[i] += 1.8f;
            }
            if (float *dst = in_t.data<float>())
            {
                for (size_t i = 0; i < 32; ++i) dst[i] = sample[i];
            }
            else
            {
                in_t.copy_from_host(sample.data(), sample.size() * sizeof(float));
            }
            engine.infer();
            const float *recon = out_t.data<const float>();
            if (!recon) return -1.0f;
            double mse = 0.0;
            for (size_t i = 0; i < 32; ++i)
            {
                const double d = static_cast<double>(sample[i]) - static_cast<double>(recon[i]);
                mse += d * d;
            }
            return static_cast<float>(std::sqrt(mse / 32.0));
        };

        const float rmse_clean = eval_rmse(false);
        const float rmse_fault = eval_rmse(true);
        const bool ok = (std::isfinite(rmse_clean) && std::isfinite(rmse_fault) &&
                         rmse_clean >= 0.0f && rmse_clean < 0.35f &&
                         rmse_fault > rmse_clean * 1.5f);
        std::cout << "[aryo-vision] ONNX " << filename
                  << " | rmse_clean=" << rmse_clean
                  << " rmse_fault=" << rmse_fault
                  << " -> " << (ok ? "PASS" : "FAIL") << "\n";
        return ok;
    }
    catch (const std::exception &ex)
    {
        std::cerr << "[-] xInfer OpenVINO error on " << filename << ": " << ex.what() << "\n";
        return false;
    }
}

int main(int argc, char *argv[])
{
    if (argc < 2)
    {
        print_help();
        return 0;
    }
    const std::string action = argv[1];

    if (action == "--plugin-desc")
    {
        std::cout << "[ext. vision]           aryo vision (bench, verify-shm, verify-rtsp, verify-gige, vision-up) [Air-Gapped Edge Vision Guard]";
        return 0;
    }
    if (action == "-h" || action == "--help" || action == "help")
    {
        print_help();
        return 0;
    }

    if (action == "vision-up")
    {
        const std::string cmd = "python3 \"" + locate_scenario_engine() + "\" load \"" +
                                resolve_cartridge_scenario("vision-guard", "vision_edge_grid") + "\"";
        return std::system(cmd.c_str());
    }
    if (action == "vision-down")
    {
        const std::string cmd = "python3 \"" + locate_scenario_engine() + "\" down --name vision_edge_grid";
        return std::system(cmd.c_str());
    }
    if (action == "vision-status")
    {
        const std::string cmd = "python3 \"" + locate_scenario_engine() + "\" status --name vision_edge_grid";
        return std::system(cmd.c_str());
    }

    if (action == "verify-century")
    {
        using namespace sentinel::century::twins;
        bool p48_nom = true, p48_flt = false;
        double p92_pa = 0.0;
        bool p92_nom = true, p92_flt = false;

        const bool ok =
            simulate_p48_bioreactor(0.4, p48_nom) && !p48_nom &&
            simulate_p48_bioreactor(100.0, p48_flt) && p48_flt &&
            simulate_p92_bsl4(0.0, p92_pa, p92_nom) && !p92_nom &&
            simulate_p92_bsl4(50.0, p92_pa, p92_flt) && p92_flt;

        std::cout << "[aryo-vision] Century RK4 Twins (P48/P92): " << (ok ? "PASS" : "FAIL") << "\n";
        return ok ? 0 : 1;
    }

    if (action == "verify-onnx")
    {
        struct Spec { const char *name; float freq; };
        const Spec specs[] = {
            {"euv_wafer_ae.onnx", 2.2f},
            {"p48_surgical_vision_ae.onnx", 1.35f},
            {"p92_cleanroom_vision_ae.onnx", 1.95f},
        };
        bool all_ok = true;
        for (const auto &s : specs)
        {
            if (!verify_onnx_ae_model(s.name, s.freq)) all_ok = false;
        }
        return all_ok ? 0 : 1;
    }

    vision_guard::core::TscClock::calibrate();
    vision_guard::pipeline::GuardEngine engine;

    if (action == "bench")
    {
        constexpr size_t ITERATIONS = 100'000;
        std::vector<double> lat_ns;
        lat_ns.reserve(ITERATIONS);

        vision_guard::protocols::ShmVisionHeader hdr{vision_guard::protocols::ShmVisionValidator::MAGIC_VIS1, 1, 1, 640, 480, 1, 1, 0, 4.5f, 12.0f, 0.05f};
        std::vector<uint8_t> buf(sizeof(hdr));

        for (size_t i = 1; i <= ITERATIONS; ++i)
        {
            hdr.frame_seq = static_cast<uint32_t>(i);
            std::memcpy(buf.data(), &hdr, sizeof(hdr));
            const uint64_t t0 = vision_guard::core::TscClock::rdtsc();
            const auto st = engine.process_shm_vision(buf);
            const uint64_t t1 = vision_guard::core::TscClock::rdtsc();
            if (st == vision_guard::GuardStatus::PASS)
                lat_ns.push_back(vision_guard::core::TscClock::cycles_to_nanoseconds(t1 - t0));
        }
        double total = 0.0;
        for (double v : lat_ns)
            total += v;
        std::cout << "[aryo-vision] Mean Latency (100k ShmVision frames): " << (total / lat_ns.size()) << " ns\n";
        return 0;
    }

    if (action == "verify-shm")
    {
        vision_guard::protocols::ShmVisionHeader bad{vision_guard::protocols::ShmVisionValidator::MAGIC_VIS1, 1, 1, 640, 480, 1, 0, 0, 4.5f, 12.0f, 0.05f};
        std::vector<uint8_t> buf(sizeof(bad));
        std::memcpy(buf.data(), &bad, sizeof(bad));
        const auto st = engine.process_shm_vision(buf);
        std::cout << "[aryo-vision] HIPAA RAM-Only Violation: " << vision_guard::status_to_string(st) << "\n";
        return (st == vision_guard::GuardStatus::REJECT_VISION_PRIVACY_RETENTION_VIOLATION) ? 0 : 1;
    }

    if (action == "verify-rtsp")
    {
        const std::string req = "TEARDOWN rtsp://10.240.80.75:8554/cam RTSP/1.0\r\n";
        const auto st = engine.process_rtsp_onvif(std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(req.data()), req.size()));
        std::cout << "[aryo-vision] RTSP Hijack Result: " << vision_guard::status_to_string(st) << "\n";
        return (st == vision_guard::GuardStatus::REJECT_RTSP_STREAM_HIJACK) ? 0 : 1;
    }

    if (action == "verify-gige")
    {
        const std::vector<uint8_t> gvcp = {0x42, 0x01, 0x00, 0x82, 0x00, 0x08, 0x00, 0x01};
        const auto st = engine.process_gige_gvcp(gvcp);
        std::cout << "[aryo-vision] GigE WRITEREG Result: " << vision_guard::status_to_string(st) << "\n";
        return (st == vision_guard::GuardStatus::REJECT_GIGE_UNAUTHORIZED_WRITE) ? 0 : 1;
    }

    if (action == "airgap-status")
    {
        std::cout << "[aryo-vision] Privacy Air-Gap Tripped: " << (engine.is_airgap_tripped() ? "YES" : "NO") << "\n";
        return 0;
    }

    std::cerr << "[-] Unknown action: " << action << "\n";
    return 1;
}