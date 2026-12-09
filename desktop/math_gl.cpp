#include "math_gl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace astro_ui {

Vec3 normalize_vec3(const Vec3& v) {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-6f) {
        return {0.0f, 0.0f, 0.0f};
    }
    return {v.x / len, v.y / len, v.z / len};
}

Vec3 cross_vec3(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x};
}

float dot_vec3(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Mat4 make_perspective(float fov_y_deg, float aspect, float z_near, float z_far) {
    const float tan_half = std::tan((fov_y_deg * kDegToRad) * 0.5f);
    Mat4 res{};
    res.m[0] = 1.0f / (aspect * tan_half);
    res.m[5] = 1.0f / tan_half;
    res.m[10] = -(z_far + z_near) / (z_far - z_near);
    res.m[11] = -1.0f;
    res.m[14] = -(2.0f * z_far * z_near) / (z_far - z_near);
    return res;
}

Mat4 make_look_at(const Vec3& eye, const Vec3& center, const Vec3& up) {
    const Vec3 f = normalize_vec3({center.x - eye.x, center.y - eye.y, center.z - eye.z});
    const Vec3 s = normalize_vec3(cross_vec3(f, up));
    const Vec3 u = cross_vec3(s, f);

    Mat4 res{};
    res.m[0] = s.x;
    res.m[4] = s.y;
    res.m[8] = s.z;
    res.m[12] = -dot_vec3(s, eye);

    res.m[1] = u.x;
    res.m[5] = u.y;
    res.m[9] = u.z;
    res.m[13] = -dot_vec3(u, eye);

    res.m[2] = -f.x;
    res.m[6] = -f.y;
    res.m[10] = -f.z;
    res.m[14] = dot_vec3(f, eye);

    res.m[15] = 1.0f;
    return res;
}

Mat4 multiply_mat4(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

Vec3 horizontal_to_cartesian(double az_deg, double alt_deg, float radius) {
    const float az = static_cast<float>(az_deg) * kDegToRad;
    const float alt = static_cast<float>(alt_deg) * kDegToRad;
    const float cos_alt = std::cos(alt);
    return {
        radius * cos_alt * std::sin(az),
        radius * std::sin(alt),
        -radius * cos_alt * std::cos(az)};
}

bool project_to_screen(
    const Vec3& world,
    const Mat4& view,
    const Mat4& proj,
    int proj_mode,
    float stereo_scale,
    float aspect,
    int fb_w,
    int fb_h,
    ImVec2& out_pos) {
    const float vx = view.m[0] * world.x + view.m[4] * world.y + view.m[8] * world.z + view.m[12];
    const float vy = view.m[1] * world.x + view.m[5] * world.y + view.m[9] * world.z + view.m[13];
    const float vz = view.m[2] * world.x + view.m[6] * world.y + view.m[10] * world.z + view.m[14];

    float ndc_x = 0.0f;
    float ndc_y = 0.0f;
    if (proj_mode == 0) {
        const float dist = std::sqrt(vx * vx + vy * vy + vz * vz);
        if (dist < 0.001f) {
            return false;
        }
        const float ux = vx / dist;
        const float uy = vy / dist;
        const float uz = vz / dist;
        if (uz > 0.96f) {
            return false;
        }
        const float denom = 1.0f - uz;
        ndc_x = (ux / denom) * stereo_scale / aspect;
        ndc_y = (uy / denom) * stereo_scale;
    } else {
        const float cx = proj.m[0] * vx + proj.m[4] * vy + proj.m[8] * vz + proj.m[12];
        const float cy = proj.m[1] * vx + proj.m[5] * vy + proj.m[9] * vz + proj.m[13];
        const float cw = proj.m[3] * vx + proj.m[7] * vy + proj.m[11] * vz + proj.m[15];
        if (cw <= 0.001f) {
            return false;
        }
        ndc_x = cx / cw;
        ndc_y = cy / cw;
    }

    if (ndc_x < -1.15f || ndc_x > 1.15f || ndc_y < -1.15f || ndc_y > 1.15f) {
        return false;
    }
    out_pos.x = (ndc_x * 0.5f + 0.5f) * static_cast<float>(fb_w);
    out_pos.y = (1.0f - (ndc_y * 0.5f + 0.5f)) * static_cast<float>(fb_h);
    return true;
}

std::string format_ra_hms(double ra_hours) {
    double h_val = std::fmod(ra_hours, 24.0);
    if (h_val < 0.0) {
        h_val += 24.0;
    }
    const int hh = static_cast<int>(std::floor(h_val));
    const double rem_m = (h_val - hh) * 60.0;
    const int mm = static_cast<int>(std::floor(rem_m));
    const double ss = (rem_m - mm) * 60.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02dh%02dm%04.1fs", hh, mm, ss);
    return buf;
}

std::string format_dec_dms(double dec_deg) {
    const char sign = (dec_deg >= 0.0) ? '+' : '-';
    const double abs_d = std::abs(dec_deg);
    const int dd = static_cast<int>(std::floor(abs_d));
    const double mm = (abs_d - dd) * 60.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%c%02d°%04.1f'", sign, dd, mm);
    return buf;
}

void bv_to_rgb(float bv, float& r, float& g, float& b) {
    const float t = std::clamp((bv + 0.3f) / 2.1f, 0.0f, 1.0f);
    if (t < 0.35f) {
        const float k = t / 0.35f;
        r = 0.70f + 0.28f * k;
        g = 0.82f + 0.16f * k;
        b = 1.00f;
    } else if (t < 0.65f) {
        const float k = (t - 0.35f) / 0.30f;
        r = 0.98f + 0.02f * k;
        g = 0.98f - 0.08f * k;
        b = 1.00f - 0.25f * k;
    } else {
        const float k = (t - 0.65f) / 0.35f;
        r = 1.00f;
        g = 0.90f - 0.28f * k;
        b = 0.75f - 0.35f * k;
    }
}

const char* twilight_label(star_core::TwilightPhase phase) {
    switch (phase) {
        case star_core::TwilightPhase::Day: return "白天";
        case star_core::TwilightPhase::Civil: return "民用暮光";
        case star_core::TwilightPhase::Nautical: return "航海暮光";
        case star_core::TwilightPhase::Astronomical: return "天文暮光";
        case star_core::TwilightPhase::Night: return "天文黑夜";
    }
    return "天文黑夜";
}

void eq_to_unit_vec(double ra_hours, double dec_deg, float& ux, float& uy, float& uz) {
    const double ra_r = ra_hours * (3.14159265358979323846 / 12.0);
    const double dec_r = dec_deg * (3.14159265358979323846 / 180.0);
    const double cd = std::cos(dec_r);
    ux = static_cast<float>(cd * std::cos(ra_r));
    uy = static_cast<float>(cd * std::sin(ra_r));
    uz = static_cast<float>(std::sin(dec_r));
}

std::filesystem::path find_project_root() {
    namespace fs = std::filesystem;
    fs::path cur = fs::current_path();
    for (int i = 0; i < 4; ++i) {
        if (fs::exists(cur / "scripts" / "dem_to_bin.py")) {
            return cur;
        }
        if (!cur.has_parent_path()) {
            break;
        }
        cur = cur.parent_path();
    }
    return fs::current_path();
}

float parse_percent_from_line(const char* line) {
    if (!line) return -1.0f;
    const char* pct = std::strchr(line, '%');
    while (pct) {
        const char* p = pct;
        while (p > line && (*(p - 1) == ' ' || *(p - 1) == '.' || (*(p - 1) >= '0' && *(p - 1) <= '9'))) {
            --p;
        }
        if (p < pct) {
            char* endp = nullptr;
            const double val = std::strtod(p, &endp);
            if (endp > p && val >= 0.0 && val <= 100.0) {
                return static_cast<float>(val / 100.0);
            }
        }
        pct = std::strchr(pct + 1, '%');
    }
    return -1.0f;
}

}  // namespace astro_ui
