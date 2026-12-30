// File: /home/kami/vision-guard/tests/formal/cbmc_vision_proof.c
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__CPROVER__) || defined(CB_FORMAL_CBMC)
// Bypass glibc 2.43 <math.h> C11 _Generic/__builtin_isfinite and provide exact IEEE-754 finiteness
#define _MATH_H 1
#define _BITS_MATHCALLS_H 1
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))
static inline bool cbmc_isfinite(double x) {
    return (x - x) == 0.0;
}
#define isfinite(x) cbmc_isfinite((double)(x))
extern uint8_t nondet_uint8(void);
extern uint32_t nondet_uint32(void);
extern size_t nondet_size_t(void);
extern float nondet_float(void);
extern bool nondet_bool(void);
#else
#include <assert.h>
#include <math.h>
#define __CPROVER_assume(x) do { if (!(x)) return 0; } while (0)
#define __CPROVER_assert(x, msg) assert(x)
static uint8_t nondet_uint8(void) { return 0; }
static uint32_t nondet_uint32(void) { return 0; }
static size_t nondet_size_t(void) { return 64; }
static float nondet_float(void) { return 1.0f; }
static bool nondet_bool(void) { return false; }
#endif

typedef enum {
    VIS_PASS = 0,
    VIS_REJECT_MALFORMED = 1,
    VIS_REJECT_FREEZE = 2,
    VIS_REJECT_BLINDING = 3,
    VIS_REJECT_PRIVACY_RETENTION = 4,
    VIS_REJECT_DEFECT = 5,
    VIS_REJECT_RTSP_HIJACK = 6,
    VIS_REJECT_GIGE_WRITE = 7
} vis_status_t;

typedef struct {
    uint32_t magic;
    uint32_t camera_id;
    uint32_t frame_seq;
    uint16_t width;
    uint16_t height;
    uint8_t  pixel_format;
    uint8_t  ram_only_ephemeral;
    uint16_t reserved;
    float    entropy_score;
    float    saturation_pct;
    float    anomaly_score;
} shm_vision_header_t;

typedef char shm_hdr_size_check[(sizeof(shm_vision_header_t) == 32U) ? 1 : -1];

// Faithful C11 model of ShmVisionValidator::validate_frame & secure_zeroize_ephemeral_frame
static vis_status_t verify_shm_vision(
    const uint8_t *buf,
    size_t len,
    bool require_ram_only,
    uint32_t *last_seq,
    bool *initialized)
{
    if (buf == NULL || len < sizeof(shm_vision_header_t)) {
        return VIS_REJECT_MALFORMED;
    }
    shm_vision_header_t hdr;
    memcpy(&hdr, buf, sizeof(hdr));
    const bool valid_fmt = (hdr.pixel_format == 1U || hdr.pixel_format == 2U || hdr.pixel_format == 3U);
    if (hdr.magic != 0x56495331U || hdr.width == 0U || hdr.height == 0U || !valid_fmt ||
        !isfinite(hdr.entropy_score) || hdr.entropy_score < 0.0f ||
        !isfinite(hdr.saturation_pct) || hdr.saturation_pct < 0.0f || hdr.saturation_pct > 100.0f ||
        !isfinite(hdr.anomaly_score)) {
        return VIS_REJECT_MALFORMED;
    }
    if (require_ram_only && hdr.ram_only_ephemeral != 1U) {
        return VIS_REJECT_PRIVACY_RETENTION;
    }
    if (*initialized && hdr.frame_seq <= *last_seq) {
        return VIS_REJECT_FREEZE;
    }
    if (hdr.saturation_pct > 85.0f) {
        return VIS_REJECT_BLINDING;
    }
    if (hdr.entropy_score < 0.35f) {
        return VIS_REJECT_FREEZE;
    }
    if (hdr.anomaly_score >= 0.85f) {
        return VIS_REJECT_DEFECT;
    }
    *last_seq = hdr.frame_seq;
    *initialized = true;
    return VIS_PASS;
}

static void verify_zeroize_ephemeral(uint8_t *buf, size_t len) {
    volatile uint8_t *p = buf;
    for (size_t i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static unsigned char ascii_tolower(unsigned char c) {
    if (c >= 'A' && c <= 'Z') {
        return (unsigned char)(c + ('a' - 'A'));
    }
    return c;
}

static bool contains_icase_bounded(const uint8_t *hay, size_t hlen, const char *needle, size_t nlen) {
    if (nlen == 0U || nlen > hlen) {
        return false;
    }
    const size_t limit = hlen - nlen;
    for (size_t i = 0U; i <= limit; ++i) {
        bool match = true;
        for (size_t j = 0U; j < nlen; ++j) {
            if (ascii_tolower(hay[i + j]) != ascii_tolower((unsigned char)needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

// Faithful C11 model of RtspOnvifValidator::validate_packet
static vis_status_t verify_rtsp_onvif(const uint8_t *buf, size_t len, bool allow_mutations) {
    if (buf == NULL || len < 8U) {
        return VIS_REJECT_MALFORMED;
    }
    if (!allow_mutations) {
        if (contains_icase_bounded(buf, len, "TEARDOWN ", 9U) ||
            contains_icase_bounded(buf, len, "SET_PARAMETER ", 14U) ||
            contains_icase_bounded(buf, len, "RECORD ", 7U) ||
            contains_icase_bounded(buf, len, "SystemReboot", 12U) ||
            contains_icase_bounded(buf, len, "SetSystemFactoryDefault", 23U)) {
            return VIS_REJECT_RTSP_HIJACK;
        }
    }
    return VIS_PASS;
}

// Faithful C11 model of GigeVisionValidator::validate_gvcp
static vis_status_t verify_gige_gvcp(const uint8_t *buf, size_t len, bool allow_reg_writes) {
    if (buf == NULL || len < 8U || buf[0] != 0x42U) {
        return VIS_REJECT_MALFORMED;
    }
    const uint16_t cmd = (uint16_t)(((uint32_t)buf[2] << 8U) | (uint32_t)buf[3]);
    if (!allow_reg_writes && (cmd == 0x0082U || cmd == 0x0086U)) {
        return VIS_REJECT_GIGE_WRITE;
    }
    return VIS_PASS;
}

// Faithful C11 model of DmsGazeValidator::validate_v4l2_yuyv
static vis_status_t verify_v4l2_yuyv(const uint8_t *buf, size_t len) {
    if (buf == NULL || len < 128U) {
        return VIS_REJECT_MALFORMED;
    }
    const size_t stride = (len / 64U) & ~((size_t)1U);
    const size_t step = (stride >= 2U) ? stride : 2U;
    uint32_t sum_y = 0U;
    size_t samples = 0U;
    for (size_t off = 0U; off < len && samples < 64U; off += step) {
        sum_y += (uint32_t)buf[off];
        samples++;
    }
    const uint32_t mean_y = (samples > 0U) ? (sum_y / (uint32_t)samples) : 0U;
    if (mean_y > 248U) {
        return VIS_REJECT_BLINDING;
    }
    if (mean_y < 8U) {
        return VIS_REJECT_FREEZE;
    }
    return VIS_PASS;
}

static inline bool csi_is_masked(size_t k) {
    return (k == 0U || (k >= 27U && k <= 37U));
}

// Faithful C11 model of WifiCsiSanitizer::sanitize_64 (algebraic var >= min_std^2 check without libm sqrt)
static bool verify_wifi_csi_sanitize(const float *raw_amp, float *out_san, bool mask_dc, float max_amp, float min_std) {
    if (!isfinite(max_amp) || max_amp <= 0.0f || !isfinite(min_std) || min_std < 0.0f) {
        for (size_t k = 0U; k < 64U; ++k) out_san[k] = 0.0f;
        return false;
    }
    double sum = 0.0;
    double sum_sq = 0.0;
    size_t active = 0U;
    for (size_t k = 0U; k < 64U; ++k) {
        const float v = raw_amp[k];
        if (!isfinite(v) || v < 0.0f || v > max_amp) {
            for (size_t j = 0U; j < 64U; ++j) out_san[j] = 0.0f;
            return false;
        }
        if (mask_dc && csi_is_masked(k)) {
            out_san[k] = 0.0f;
            continue;
        }
        const double vd = (double)v;
        sum += vd;
        sum_sq += vd * vd;
        active++;
    }
    if (active == 0U) {
        for (size_t j = 0U; j < 64U; ++j) out_san[j] = 0.0f;
        return false;
    }
    const double inv_n = 1.0 / (double)active;
    const double mean = sum * inv_n;
    const double var = (sum_sq * inv_n) - (mean * mean);
    const double min_var = (double)min_std * (double)min_std;
    if (!isfinite(var) || var <= 0.0 || var < min_var) {
        for (size_t j = 0U; j < 64U; ++j) out_san[j] = 0.0f;
        return false;
    }
    for (size_t k = 0U; k < 64U; ++k) {
        if (mask_dc && csi_is_masked(k)) {
            out_san[k] = 0.0f;
        } else {
            out_san[k] = (float)((double)raw_amp[k] - mean);
        }
    }
    return true;
}

int main(void) {
    size_t len = nondet_size_t();
    __CPROVER_assume(len <= 64U);

    uint8_t buf[64];
    for (size_t i = 0U; i < 64U; ++i) {
        buf[i] = nondet_uint8();
    }

    // 1. ShmVision privacy retention & zeroize post-condition
    uint32_t last_seq = 0U;
    bool vis_init = false;
    vis_status_t vst = verify_shm_vision(buf, len, true, &last_seq, &vis_init);
    if (len < 32U) {
        __CPROVER_assert(vst == VIS_REJECT_MALFORMED, "Short SHM frame must reject");
    }
    if (vst == VIS_PASS) {
        shm_vision_header_t h;
        memcpy(&h, buf, sizeof(h));
        __CPROVER_assert(h.ram_only_ephemeral == 1U, "RAM-only ephemeral flag required on PASS");
    }

    size_t zlen = nondet_size_t();
    __CPROVER_assume(zlen <= 64U);
    verify_zeroize_ephemeral(buf, zlen);
    for (size_t i = 0U; i < 64U; ++i) {
        if (i < zlen) {
            __CPROVER_assert(buf[i] == 0U, "Zeroized ephemeral buffer must be all zeros");
        }
    }

    // 2. RTSP/ONVIF hijack bounds (len <= 32 keeps nested loop <= 32*23 cleanly within unwind 66)
    size_t rlen = nondet_size_t();
    __CPROVER_assume(rlen <= 32U);
    uint8_t rbuf[32];
    for (size_t i = 0U; i < 32U; ++i) {
        rbuf[i] = nondet_uint8();
    }
    vis_status_t rst = verify_rtsp_onvif(rbuf, rlen, false);
    if (rlen < 8U) {
        __CPROVER_assert(rst == VIS_REJECT_MALFORMED, "Short RTSP frame must reject");
    }

    // 3. GigE Vision GVCP write block
    bool allow_wr = nondet_bool();
    vis_status_t gst = verify_gige_gvcp(buf, len, allow_wr);
    if (len >= 8U && buf[0] == 0x42U && !allow_wr) {
        uint16_t cmd = (uint16_t)(((uint32_t)buf[2] << 8U) | (uint32_t)buf[3]);
        if (cmd == 0x0082U || cmd == 0x0086U) {
            __CPROVER_assert(gst == VIS_REJECT_GIGE_WRITE, "Unauthorized GVCP write must reject");
        }
    }

    // 4. V4L2 YUYV strided luma sampler (128 bytes filled in 64 pairs -> unwind 66 clean)
    uint8_t yuyv[128];
    for (size_t i = 0U; i < 64U; ++i) {
        yuyv[2U * i] = nondet_uint8();
        yuyv[2U * i + 1U] = nondet_uint8();
    }
    size_t ylen = nondet_size_t();
    __CPROVER_assume(ylen <= 128U);
    vis_status_t yst = verify_v4l2_yuyv(yuyv, ylen);
    if (ylen < 128U) {
        __CPROVER_assert(yst == VIS_REJECT_MALFORMED, "Short YUYV frame must reject");
    }

    // 5. Wi-Fi CSI 64-subcarrier guard/DC masking & zero-on-reject
    float csi_in[64];
    float csi_out[64];
    for (size_t k = 0U; k < 64U; ++k) {
        csi_in[k] = nondet_float();
        csi_out[k] = 1.0f;
    }
    bool csi_ok = verify_wifi_csi_sanitize(csi_in, csi_out, true, 1000.0f, 1e-4f);
    for (size_t k = 0U; k < 64U; ++k) {
        if (!csi_ok || csi_is_masked(k)) {
            __CPROVER_assert(csi_out[k] == 0.0f, "Rejected or masked CSI subcarrier must be zero");
        }
    }

    return 0;
}