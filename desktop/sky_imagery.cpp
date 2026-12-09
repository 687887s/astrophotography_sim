#include "vulkan_renderer.hpp"
#include "sky_imagery.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#include <stb_image.h>

namespace astro_ui {

namespace {

constexpr double kPiD = 3.14159265358979323846;
constexpr double kDeg2RadD = kPiD / 180.0;
constexpr double kRad2DegD = 180.0 / kPiD;

inline star_core::EquatorialCoord unit_vec_to_eq(double x, double y, double z) {
    double ra = std::atan2(y, x) * (12.0 / kPiD);
    if (ra < 0.0) ra += 24.0;
    const double dec = std::clamp(std::atan2(z, std::sqrt(x * x + y * y)) * kRad2DegD, -89.95, 89.95);
    return {ra, dec};
}

inline void eq_to_unit(double ra_hours, double dec_deg, double& x, double& y, double& z) {
    const double ra = ra_hours * 15.0 * kDeg2RadD;
    const double dec = dec_deg * kDeg2RadD;
    const double cd = std::cos(dec);
    x = cd * std::cos(ra);
    y = cd * std::sin(ra);
    z = std::sin(dec);
}

inline Vec3 hz_to_vec(double az_deg, double alt_deg, float radius) {
    const double az = az_deg * kDeg2RadD;
    const double alt = alt_deg * kDeg2RadD;
    const double ca = std::cos(alt);
    return {
        static_cast<float>(radius * ca * std::sin(az)),
        static_cast<float>(radius * std::sin(alt)),
        static_cast<float>(-radius * ca * std::cos(az))};
}

bool http_get_binary(const std::string& url, std::vector<std::uint8_t>& out) {
#ifdef _WIN32
    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[1024]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return false;
    }
    HINTERNET hSession = WinHttpOpen(L"AstrographerSim/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 8000, 8000, 12000, 15000);
    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }
    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD status = 0;
        DWORD status_sz = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            out.clear();
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                const std::size_t prev = out.size();
                out.resize(prev + avail);
                DWORD read_bytes = 0;
                if (!WinHttpReadData(hRequest, out.data() + prev, avail, &read_bytes)) {
                    out.clear();
                    break;
                }
                out.resize(prev + read_bytes);
            }
            ok = !out.empty();
        }
    }
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
#else
    (void)url;
    (void)out;
    return false;
#endif
}

bool decode_memory_rgba(const std::uint8_t* data, std::size_t size, int& out_w, int& out_h, std::vector<std::uint8_t>& out_rgba) {
    if (!data || size == 0) return false;
    int ch = 0;
    stbi_uc* px = stbi_load_from_memory(data, static_cast<int>(size), &out_w, &out_h, &ch, 4);
    if (!px || out_w <= 0 || out_h <= 0) {
        if (px) stbi_image_free(px);
        return false;
    }
    const std::size_t bytes = static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4;
    out_rgba.assign(px, px + bytes);
    stbi_image_free(px);
    return true;
}

static const CuratedDsoDef kCuratedDsos[] = {
    // 經典星系 (Galaxies)
    {"M31",     "M31 仙女座大星系",     0.7123,  41.2688, 178.0f, 63.0f,  35.0f},
    {"M33",     "M33 三角座星系",       1.5641,  30.6602,  70.0f, 42.0f,  23.0f},
    {"M51",     "M51 渦狀星系",        13.4979,  47.1952,  14.0f, 10.0f, 163.0f},
    {"M63",     "M63 向日葵星系",      13.2637,  42.0294,  14.0f,  9.0f, 105.0f},
    {"M64",     "M64 黑眼星系",        12.9455,  21.6828,  12.0f,  7.0f, 115.0f},
    {"M74",     "M74 幻影星系",         1.6116,  15.7836,  12.0f, 11.0f,   0.0f},
    {"M81",     "M81 波德星系",         9.9259,  69.0653,  27.0f, 14.0f, 157.0f},
    {"M82",     "M82 雪茄星系",         9.9312,  69.6797,  13.0f,  6.0f,  65.0f},
    {"M83",     "M83 南風車星系",      13.6169, -29.8656,  15.0f, 13.0f,   0.0f},
    {"M101",    "M101 風車星系",       14.0535,  54.3489,  30.0f, 28.0f,   0.0f},
    {"M104",    "M104 闊邊帽星系",     12.6665, -11.6231,  11.0f,  6.0f,  90.0f},
    {"M106",    "M106 獵犬座螺旋星系", 12.3160,  47.3039,  20.0f,  9.0f, 150.0f},
    {"NGC253",  "NGC253 玉夫座星系",    0.7925, -25.2882,  29.0f,  8.0f,  52.0f},
    {"NGC891",  "NGC891 銀針星系",      2.3765,  42.3492,  14.0f,  4.0f,  22.0f},
    {"NGC4038", "NGC4038 觸鬚星系",    12.0315, -18.8675,   7.0f,  7.0f,   0.0f},
    {"NGC5128", "NGC5128 半人馬座 A",  13.4243, -43.0191,  28.0f, 22.0f,  35.0f},
    // 經典星雲與超新星殘骸 (Nebulae & SNR) + 具明顯反射星雲的昴宿星團
    {"M1",      "M1 蟹狀星雲",          5.5755,  22.0145,   8.0f,  6.0f, 130.0f},
    {"M8",      "M8 礁湖星雲",         18.0603, -24.3867,  90.0f, 40.0f,  90.0f},
    {"M16",     "M16 老鷹星雲",        18.3133, -13.7833,  35.0f, 28.0f,   0.0f},
    {"M17",     "M17 天鵝星雲",        18.3464, -16.1717,  24.0f, 20.0f,   0.0f},
    {"M20",     "M20 三裂星雲",        18.0439, -23.0300,  28.0f, 28.0f,   0.0f},
    {"M27",     "M27 啞鈴星雲",        19.9934,  22.7212,  10.0f,  8.0f,  35.0f},
    {"M42",     "M42 獵戶座大星雲",     5.5881,  -5.3911,  85.0f, 60.0f,  20.0f},
    {"M45",     "M45 昴宿星團 (反射星雲)", 3.7900, 24.1167, 110.0f,110.0f,  0.0f},
    {"M57",     "M57 環狀星雲",        18.8931,  33.0292,   3.0f,  3.0f,   0.0f},
    {"M78",     "M78 獵戶反射星雲",     5.7794,   0.0792,  10.0f,  8.0f,   0.0f},
    {"IC434",   "IC434 馬頭與火焰星雲", 5.6820,  -2.4580,  75.0f, 60.0f,   0.0f},
    {"IC1396",  "IC1396 象鼻星雲",     21.6517,  57.5000, 170.0f,140.0f,   0.0f},
    {"IC1805",  "IC1805 心臟星雲",      2.5450,  61.4500, 110.0f,110.0f,   0.0f},
    {"NGC281",  "NGC281 小精靈星雲",    0.8806,  56.6250,  35.0f, 30.0f,   0.0f},
    {"NGC2237", "NGC2237 玫瑰星雲",     6.5320,   4.9500,  90.0f, 90.0f,   0.0f},
    {"NGC3372", "NGC3372 船底座大星雲",10.7510, -59.8670, 120.0f,120.0f,   0.0f},
    {"NGC6888", "NGC6888 新月星雲",    20.2008,  38.3561,  22.0f, 16.0f,   0.0f},
    {"NGC6960", "NGC6960 西面紗星雲",  20.7611,  30.7167,  70.0f, 25.0f,   0.0f},
    {"NGC6992", "NGC6992 東面紗星雲",  20.9400,  31.7200,  75.0f, 40.0f,  25.0f},
    {"NGC7000", "NGC7000 北美洲星雲",  20.9800,  44.3300, 140.0f,110.0f,   0.0f},
    {"NGC7293", "NGC7293 螺旋星雲",    22.4940, -20.8372,  22.0f, 22.0f,   0.0f},
};

}  // namespace

std::vector<SkyPlateVertex> build_sky_plate_mesh(
    double center_ra_hours,
    double center_dec_deg,
    float w_arcmin,
    float h_arcmin,
    float pa_deg,
    float r,
    float g,
    float b,
    float alpha,
    int subdiv,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius) {
    std::vector<SkyPlateVertex> verts;
    const int n = std::clamp(subdiv, 1, 16);
    const double hw = static_cast<double>(w_arcmin) * 0.5 / 60.0 * kDeg2RadD;
    const double hh = static_cast<double>(h_arcmin) * 0.5 / 60.0 * kDeg2RadD;

    double cx = 0.0, cy = 0.0, cz = 0.0;
    eq_to_unit(center_ra_hours, center_dec_deg, cx, cy, cz);

    // North & East tangent unit vectors in equatorial frame
    const double ra_r = center_ra_hours * 15.0 * kDeg2RadD;
    const double dec_r = center_dec_deg * kDeg2RadD;
    const double north_x = -std::sin(dec_r) * std::cos(ra_r);
    const double north_y = -std::sin(dec_r) * std::sin(ra_r);
    const double north_z = std::cos(dec_r);
    const double east_x = -std::sin(ra_r);
    const double east_y = std::cos(ra_r);
    const double east_z = 0.0;

    // Rotate by PA (degrees East of North): Up (v=0) points along PA, Right (u=1) points West-of-North-ish (sky E->W)
    const double pa = static_cast<double>(pa_deg) * kDeg2RadD;
    const double cp = std::cos(pa), sp = std::sin(pa);
    const double up_x = cp * north_x + sp * east_x;
    const double up_y = cp * north_y + sp * east_y;
    const double up_z = cp * north_z + sp * east_z;
    // Right vector on sky (East at PA=0 is -u in standard astronomical image flipped? Keep East to the left when North is up -> Right = -East)
    const double rt_x = sp * north_x - cp * east_x;
    const double rt_y = sp * north_y - cp * east_y;
    const double rt_z = sp * north_z - cp * east_z;

    std::vector<Vec3> grid_pos(static_cast<std::size_t>((n + 1) * (n + 1)));
    for (int iy = 0; iy <= n; ++iy) {
        const double fy = 1.0 - 2.0 * (static_cast<double>(iy) / n);
        for (int ix = 0; ix <= n; ++ix) {
            const double fx = 2.0 * (static_cast<double>(ix) / n) - 1.0;
            const double vx = cx + fx * hw * rt_x + fy * hh * up_x;
            const double vy = cy + fx * hw * rt_y + fy * hh * up_y;
            const double vz = cz + fx * hw * rt_z + fy * hh * up_z;
            const auto eq = unit_vec_to_eq(vx, vy, vz);
            const auto hz = star_core::equatorial_to_horizontal(eq, obs, utc);
            grid_pos[static_cast<std::size_t>(iy * (n + 1) + ix)] = hz_to_vec(hz.azimuth_deg, hz.altitude_deg, sky_radius);
        }
    }

    verts.reserve(static_cast<std::size_t>(n * n * 6));
    for (int iy = 0; iy < n; ++iy) {
        const float v0 = static_cast<float>(iy) / n;
        const float v1 = static_cast<float>(iy + 1) / n;
        for (int ix = 0; ix < n; ++ix) {
            const float u0 = static_cast<float>(ix) / n;
            const float u1 = static_cast<float>(ix + 1) / n;
            const Vec3& p00 = grid_pos[static_cast<std::size_t>(iy * (n + 1) + ix)];
            const Vec3& p10 = grid_pos[static_cast<std::size_t>(iy * (n + 1) + ix + 1)];
            const Vec3& p01 = grid_pos[static_cast<std::size_t>((iy + 1) * (n + 1) + ix)];
            const Vec3& p11 = grid_pos[static_cast<std::size_t>((iy + 1) * (n + 1) + ix + 1)];
            verts.push_back({p00.x, p00.y, p00.z, u0, v0, r, g, b, alpha});
            verts.push_back({p10.x, p10.y, p10.z, u1, v0, r, g, b, alpha});
            verts.push_back({p11.x, p11.y, p11.z, u1, v1, r, g, b, alpha});
            verts.push_back({p00.x, p00.y, p00.z, u0, v0, r, g, b, alpha});
            verts.push_back({p11.x, p11.y, p11.z, u1, v1, r, g, b, alpha});
            verts.push_back({p01.x, p01.y, p01.z, u0, v1, r, g, b, alpha});
        }
    }
    return verts;
}

bool load_image_file_rgba(const std::filesystem::path& path, int& out_w, int& out_h, std::vector<std::uint8_t>& out_rgba) {
    int ch = 0;
    const std::string pstr = path.string();
    stbi_uc* px = stbi_load(pstr.c_str(), &out_w, &out_h, &ch, 4);
    if (!px || out_w <= 0 || out_h <= 0) {
        if (px) stbi_image_free(px);
        return false;
    }
    const std::size_t bytes = static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 4;
    out_rgba.assign(px, px + bytes);
    stbi_image_free(px);
    return true;
}

std::int64_t healpix_ang2pix_nest(int order, double ra_hours, double dec_deg) {
    const std::int64_t nside = 1ll << std::clamp(order, 0, 12);
    const double phi = std::fmod(ra_hours * 15.0 * kDeg2RadD + 2.0 * kPiD, 2.0 * kPiD);
    const double z = std::sin(std::clamp(dec_deg, -89.9999, 89.9999) * kDeg2RadD);
    const double za = std::abs(z);
    const double tt = phi / (0.5 * kPiD);  // [0, 4)

    std::int64_t face_num = 0;
    std::int64_t ix = 0;
    std::int64_t iy = 0;

    if (za <= 2.0 / 3.0) {
        const double temp1 = nside * (0.5 + tt);
        const double temp2 = nside * (z * 0.75);
        const std::int64_t jp = static_cast<std::int64_t>(temp1 - temp2);
        const std::int64_t jm = static_cast<std::int64_t>(temp1 + temp2);
        const std::int64_t ifp = jp >> order;
        const std::int64_t ifm = jm >> order;
        if (ifp == ifm) {
            face_num = ifp | 4;
        } else if (ifp < ifm) {
            face_num = ifp;
        } else {
            face_num = ifm + 8;
        }
        ix = jm & (nside - 1);
        iy = nside - 1 - (jp & (nside - 1));
    } else {
        int ntt = static_cast<int>(tt);
        if (ntt >= 4) ntt = 3;
        const double tp = tt - ntt;
        const double tmp = nside * std::sqrt(3.0 * (1.0 - za));
        std::int64_t jp = static_cast<std::int64_t>(tp * tmp);
        std::int64_t jm = static_cast<std::int64_t>((1.0 - tp) * tmp);
        jp = std::min(jp, nside - 1);
        jm = std::min(jm, nside - 1);
        if (z >= 0.0) {
            face_num = ntt;
            ix = nside - 1 - jm;
            iy = nside - 1 - jp;
        } else {
            face_num = ntt + 8;
            ix = jp;
            iy = jm;
        }
    }

    std::int64_t ipf = 0;
    for (int b = 0; b < order; ++b) {
        ipf |= ((ix >> b) & 1ll) << (2 * b);
        ipf |= ((iy >> b) & 1ll) << (2 * b + 1);
    }
    return (face_num << (2 * order)) + ipf;
}

namespace {

void healpix_face_xy_to_eq(int face_num, double xr, double yr, star_core::EquatorialCoord& out_eq) {
    static constexpr int jrll[12] = {2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4};
    static constexpr int jpll[12] = {1, 3, 5, 7, 0, 2, 4, 6, 1, 3, 5, 7};
    const double jr = static_cast<double>(jrll[face_num]) - xr - yr;

    double z = 0.0;
    double phi = 0.0;
    if (jr < 1.0) {
        z = 1.0 - (jr * jr) / 3.0;
        const double base_q = static_cast<double>(jpll[face_num] - 1) * 0.5;
        const double frac = (jr > 1e-9) ? ((1.0 - yr) / jr) : 0.5;
        phi = (0.5 * kPiD) * (base_q + frac);
    } else if (jr > 3.0) {
        const double tmp = 4.0 - jr;
        z = -(1.0 - (tmp * tmp) / 3.0);
        const double base_q = static_cast<double>(jpll[face_num] - 1) * 0.5;
        const double frac = (tmp > 1e-9) ? (xr / tmp) : 0.5;
        phi = (0.5 * kPiD) * (base_q + frac);
    } else {
        z = (2.0 - jr) * (2.0 / 3.0);
        const double jp = static_cast<double>(jpll[face_num]) + xr - yr;
        phi = (0.25 * kPiD) * jp;
    }

    phi = std::fmod(phi + 4.0 * kPiD, 2.0 * kPiD);
    double ra = phi * (12.0 / kPiD);
    if (ra >= 24.0) ra -= 24.0;
    const double dec = std::clamp(std::asin(std::clamp(z, -1.0, 1.0)) * kRad2DegD, -89.95, 89.95);
    out_eq = {ra, dec};
}

void healpix_decode_nest(int order, std::int64_t ipix, int& out_face, std::int64_t& out_ix, std::int64_t& out_iy) {
    out_face = static_cast<int>(ipix >> (2 * order));
    const std::int64_t ipf = ipix & ((1ll << (2 * order)) - 1ll);
    out_ix = 0;
    out_iy = 0;
    for (int b = 0; b < order; ++b) {
        out_ix |= ((ipf >> (2 * b)) & 1ll) << b;
        out_iy |= ((ipf >> (2 * b + 1)) & 1ll) << b;
    }
}

}  // namespace

void healpix_pix_corners_nest(int order, std::int64_t ipix, star_core::EquatorialCoord out_corners[4]) {
    int face = 0;
    std::int64_t ix = 0, iy = 0;
    healpix_decode_nest(order, ipix, face, ix, iy);
    const double inv_nside = 1.0 / static_cast<double>(1ll << order);
    const double x0 = static_cast<double>(ix) * inv_nside;
    const double y0 = static_cast<double>(iy) * inv_nside;
    const double x1 = static_cast<double>(ix + 1) * inv_nside;
    const double y1 = static_cast<double>(iy + 1) * inv_nside;
    healpix_face_xy_to_eq(face, x0, y0, out_corners[0]);
    healpix_face_xy_to_eq(face, x1, y0, out_corners[1]);
    healpix_face_xy_to_eq(face, x1, y1, out_corners[2]);
    healpix_face_xy_to_eq(face, x0, y1, out_corners[3]);
}

std::vector<SkyPlateVertex> build_healpix_tile_mesh(
    int order,
    std::int64_t ipix,
    float brightness,
    int subdiv,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius) {
    int face = 0;
    std::int64_t ix = 0, iy = 0;
    healpix_decode_nest(order, ipix, face, ix, iy);
    const double inv_nside = 1.0 / static_cast<double>(1ll << order);
    const int n = std::clamp(subdiv, 1, 8);

    std::vector<Vec3> grid_pos(static_cast<std::size_t>((n + 1) * (n + 1)));
    for (int v = 0; v <= n; ++v) {
        const double yr = (static_cast<double>(iy) + static_cast<double>(v) / n) * inv_nside;
        for (int u = 0; u <= n; ++u) {
            const double xr = (static_cast<double>(ix) + static_cast<double>(u) / n) * inv_nside;
            star_core::EquatorialCoord eq{};
            healpix_face_xy_to_eq(face, xr, yr, eq);
            const auto hz = star_core::equatorial_to_horizontal(eq, obs, utc);
            grid_pos[static_cast<std::size_t>(v * (n + 1) + u)] = hz_to_vec(hz.azimuth_deg, hz.altitude_deg, sky_radius);
        }
    }

    // IVOA HiPS 1.0 JPEG 規範：stbi_load_from_memory 為 Top-Down 載入 (row 0 在頂部 tv=0)，
    // 故 JPEG 橫軸 tu 對應 yr，縱軸 tv 對應 xr (非 1 - xr)
    std::vector<SkyPlateVertex> verts;
    verts.reserve(static_cast<std::size_t>(n * n * 6));
    for (int v = 0; v < n; ++v) {
        const float tu0 = static_cast<float>(v) / n;
        const float tu1 = static_cast<float>(v + 1) / n;
        for (int u = 0; u < n; ++u) {
            const float tv0 = static_cast<float>(u) / n;
            const float tv1 = static_cast<float>(u + 1) / n;
            const Vec3& p00 = grid_pos[static_cast<std::size_t>(v * (n + 1) + u)];
            const Vec3& p10 = grid_pos[static_cast<std::size_t>(v * (n + 1) + u + 1)];
            const Vec3& p01 = grid_pos[static_cast<std::size_t>((v + 1) * (n + 1) + u)];
            const Vec3& p11 = grid_pos[static_cast<std::size_t>((v + 1) * (n + 1) + u + 1)];
            verts.push_back({p00.x, p00.y, p00.z, tu0, tv0, 1.0f, 1.0f, 1.0f, brightness});
            verts.push_back({p10.x, p10.y, p10.z, tu0, tv1, 1.0f, 1.0f, 1.0f, brightness});
            verts.push_back({p11.x, p11.y, p11.z, tu1, tv1, 1.0f, 1.0f, 1.0f, brightness});
            verts.push_back({p00.x, p00.y, p00.z, tu0, tv0, 1.0f, 1.0f, 1.0f, brightness});
            verts.push_back({p11.x, p11.y, p11.z, tu1, tv1, 1.0f, 1.0f, 1.0f, brightness});
            verts.push_back({p01.x, p01.y, p01.z, tu1, tv0, 1.0f, 1.0f, 1.0f, brightness});
        }
    }
    return verts;
}

DsoPlateManager::~DsoPlateManager() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void DsoPlateManager::init_catalog() {
    entries_.clear();
    entries_.reserve(std::size(kCuratedDsos));
    for (const auto& d : kCuratedDsos) {
        entries_.push_back(PlateEntry{d, 0, false});
    }
    scanned_disk_ = false;
}

std::string DsoPlateManager::status_text() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return status_msg_;
}

std::size_t DsoPlateManager::loaded_gpu_count() const {
    std::size_t cnt = 0;
    for (const auto& e : entries_) {
        if (e.tex_id != 0) ++cnt;
    }
    return cnt;
}

void DsoPlateManager::clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir) {
    cancel_download_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    cancel_download_ = false;
    downloading_ = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ready_queue_.clear();
        status_msg_ = "已清除精選深空實景快取";
    }
    for (auto& e : entries_) {
        if (e.tex_id != 0) {
            renderer.destroy_sky_texture(e.tex_id);
            e.tex_id = 0;
        }
        e.failed = false;
    }
    std::error_code ec;
    std::filesystem::remove_all(data_dir / "cache_dso_tex", ec);
    scanned_disk_ = true;  // 避免立即又自動重抓，待使用者點擊下載或重啟再抓
}

void DsoPlateManager::start_download_all(const std::filesystem::path& data_dir) {
    if (downloading_.load()) return;
    if (worker_.joinable()) worker_.join();
    cancel_download_ = false;
    downloading_ = true;
    progress_ = 0.02f;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        status_msg_ = "正在下載精選深空實景影像 (CDS DSS2)...";
    }
    worker_ = std::thread([this, data_dir]() {
        const std::filesystem::path cache_dir = data_dir / "cache_dso_tex";
        std::error_code ec;
        std::filesystem::create_directories(cache_dir, ec);
        {
            std::ofstream mfs(cache_dir / ".v2_rot0", std::ios::trunc);
            mfs << "v2_rot0_sq115\n";
        }
        const std::size_t total = entries_.size();
        int ok_count = 0;
        for (std::size_t i = 0; i < total; ++i) {
            if (cancel_download_.load()) break;
            const auto& d = entries_[i].def;
            const std::filesystem::path fpath = cache_dir / (std::string(d.id) + ".jpg");
            std::vector<std::uint8_t> raw;
            if (std::filesystem::exists(fpath, ec) && std::filesystem::file_size(fpath, ec) > 512) {
                std::ifstream ifs(fpath, std::ios::binary | std::ios::ate);
                if (ifs.is_open()) {
                    raw.resize(static_cast<std::size_t>(ifs.tellg()));
                    ifs.seekg(0, std::ios::beg);
                    ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                }
            } else {
                const double ra_deg = d.ra_hours * 15.0;
                const double fov_d = std::max(0.05, static_cast<double>(std::max(d.w_arcmin, d.h_arcmin)) * 1.15 / 60.0);
                char url[512];
                std::snprintf(
                    url, sizeof(url),
                    "https://alasky.cds.unistra.fr/hips-image-services/hips2fits?hips=CDS/P/DSS2/color&width=512&height=512&fov=%.4f&ra=%.5f&dec=%.5f&rotation_angle=0.0&format=jpg",
                    fov_d, ra_deg, d.dec_deg);
                if (http_get_binary(url, raw)) {
                    std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
                    ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                }
            }
            int w = 0, h = 0;
            std::vector<std::uint8_t> rgba;
            if (decode_memory_rgba(raw.data(), raw.size(), w, h, rgba)) {
                ++ok_count;
                std::lock_guard<std::mutex> lk(mtx_);
                ready_queue_.push_back({i, w, h, std::move(rgba)});
            }
            progress_ = static_cast<float>(i + 1) / static_cast<float>(std::max<std::size_t>(1, total));
        }
        {
            std::lock_guard<std::mutex> lk(mtx_);
            status_msg_ = "已就緒 " + std::to_string(ok_count) + " / " + std::to_string(total) + " 張深空實景影像";
        }
        downloading_ = false;
    });
}

void DsoPlateManager::tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir, bool auto_fetch_if_empty) {
    if (!scanned_disk_) {
        scanned_disk_ = true;
        const std::filesystem::path cache_dir = data_dir / "cache_dso_tex";
        const std::filesystem::path v2_marker = cache_dir / ".v2_rot0";
        std::error_code ec;
        if (std::filesystem::exists(cache_dir, ec) && !std::filesystem::exists(v2_marker, ec)) {
            std::filesystem::remove_all(cache_dir, ec);
        }
        if (!std::filesystem::exists(v2_marker, ec)) {
            std::filesystem::create_directories(cache_dir, ec);
            std::ofstream mfs(v2_marker, std::ios::trunc);
            mfs << "v2_rot0_sq115\n";
        }
        int loaded_cnt = 0;
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            const std::filesystem::path fpath = cache_dir / (std::string(entries_[i].def.id) + ".jpg");
            if (std::filesystem::exists(fpath, ec) && std::filesystem::file_size(fpath, ec) > 512) {
                int w = 0, h = 0;
                std::vector<std::uint8_t> rgba;
                if (load_image_file_rgba(fpath, w, h, rgba)) {
                    entries_[i].tex_id = renderer.upload_sky_texture(w, h, rgba.data(), true);
                    ++loaded_cnt;
                }
            }
        }
        if (loaded_cnt > 0) {
            std::lock_guard<std::mutex> lk(mtx_);
            status_msg_ = "已從本地快取載入 " + std::to_string(loaded_cnt) + " / " + std::to_string(entries_.size()) + " 張代表性深空實景";
        }
        if (auto_fetch_if_empty && loaded_cnt < static_cast<int>(entries_.size())) {
            start_download_all(data_dir);
        }
    }

    std::vector<DecodedPlate> batch;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!ready_queue_.empty()) {
            batch.swap(ready_queue_);
        }
    }
    for (const auto& dp : batch) {
        if (dp.index < entries_.size()) {
            if (entries_[dp.index].tex_id != 0) {
                renderer.destroy_sky_texture(entries_[dp.index].tex_id);
            }
            entries_[dp.index].tex_id = renderer.upload_sky_texture(dp.w, dp.h, dp.rgba.data(), true);
        }
    }
}

void DsoPlateManager::shutdown(VulkanRenderer& renderer) {
    if (worker_.joinable()) {
        worker_.join();
    }
    for (auto& e : entries_) {
        if (e.tex_id != 0) {
            renderer.destroy_sky_texture(e.tex_id);
            e.tex_id = 0;
        }
    }
}

HipsSurveyStreamer::~HipsSurveyStreamer() {
    stop_worker_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
}

void HipsSurveyStreamer::ensure_worker(const std::filesystem::path& data_dir) {
    if (worker_.joinable()) return;
    cache_root_ = data_dir / "cache_hips";
    stop_worker_ = false;
    worker_ = std::thread([this]() {
        while (!stop_worker_.load()) {
            TileKey key{};
            bool has_job = false;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (!request_queue_.empty()) {
                    key = request_queue_.back();
                    request_queue_.pop_back();
                    has_job = true;
                }
            }
            if (!has_job) {
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                continue;
            }
            std::error_code ec;
            const std::filesystem::path dir_path = cache_root_ / ("Norder" + std::to_string(key.order));
            std::filesystem::create_directories(dir_path, ec);
            const std::filesystem::path file_path = dir_path / ("Npix" + std::to_string(key.ipix) + ".jpg");
            std::vector<std::uint8_t> raw;
            if (std::filesystem::exists(file_path, ec) && std::filesystem::file_size(file_path, ec) > 256) {
                std::ifstream ifs(file_path, std::ios::binary | std::ios::ate);
                if (ifs.is_open()) {
                    raw.resize(static_cast<std::size_t>(ifs.tellg()));
                    ifs.seekg(0, std::ios::beg);
                    ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                }
            } else {
                const std::int64_t dir_idx = (key.ipix / 10000) * 10000;
                char url[256];
                std::snprintf(
                    url, sizeof(url),
                    "https://alasky.cds.unistra.fr/DSS/DSSColor/Norder%d/Dir%lld/Npix%lld.jpg",
                    key.order, static_cast<long long>(dir_idx), static_cast<long long>(key.ipix));
                if (http_get_binary(url, raw)) {
                    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
                    ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                }
            }
            int w = 0, h = 0;
            std::vector<std::uint8_t> rgba;
            if (decode_memory_rgba(raw.data(), raw.size(), w, h, rgba)) {
                std::lock_guard<std::mutex> lk(mtx_);
                decoded_queue_.push_back({key, w, h, std::move(rgba)});
            }
        }
    });
}

std::size_t HipsSurveyStreamer::pending_count() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return request_queue_.size();
}

void HipsSurveyStreamer::tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir) {
    ensure_worker(data_dir);
    for (int up = 0; up < 4; ++up) {
        DecodedTile dt{};
        bool got = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (!decoded_queue_.empty()) {
                dt = std::move(decoded_queue_.back());
                decoded_queue_.pop_back();
                got = true;
            }
        }
        if (!got) break;
        const uint64_t tid = renderer.upload_sky_texture(dt.w, dt.h, dt.rgba.data(), true);
        if (tid != 0) {
            gpu_cache_[dt.key] = {tid, frame_counter_};
        }
    }
    while (gpu_cache_.size() > 160) {
        auto oldest = gpu_cache_.begin();
        for (auto it = gpu_cache_.begin(); it != gpu_cache_.end(); ++it) {
            if (it->second.last_used_frame < oldest->second.last_used_frame) {
                oldest = it;
            }
        }
        renderer.destroy_sky_texture(oldest->second.tex_id);
        inflight_or_failed_.erase(oldest->first);
        gpu_cache_.erase(oldest);
    }
}

void HipsSurveyStreamer::update_and_draw(
    VulkanRenderer& renderer,
    const BasicUbo& basic_ubo,
    const std::filesystem::path& data_dir,
    double cam_ra_hours,
    double cam_dec_deg,
    float fov_deg,
    float aspect,
    float brightness,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius) {
    ensure_worker(data_dir);
    ++frame_counter_;

    // 2. Choose HEALPix order based on FOV (DSSColor supports up to order 9)
    int order = 3;
    if (fov_deg <= 0.6f) order = 8;
    else if (fov_deg <= 1.8f) order = 7;
    else if (fov_deg <= 4.5f) order = 6;
    else if (fov_deg <= 15.0f) order = 5;
    else if (fov_deg <= 42.0f) order = 4;
    else if (fov_deg > 90.0f) order = 2;
    last_order_ = order;

    // 3. Collect visible HEALPix tiles
    double cx = 0.0, cy = 0.0, cz = 0.0;
    eq_to_unit(cam_ra_hours, cam_dec_deg, cx, cy, cz);
    std::unordered_set<std::int64_t> visible_ipix;
    if (order <= 3) {
        const std::int64_t total_pix = 12ll * (1ll << (2 * order));
        const double cos_cone = std::cos(std::min(175.0, static_cast<double>(fov_deg) * 0.72 + 12.0) * kDeg2RadD);
        for (std::int64_t ipix = 0; ipix < total_pix; ++ipix) {
            int face = 0;
            std::int64_t ix = 0, iy = 0;
            healpix_decode_nest(order, ipix, face, ix, iy);
            const double inv_nside = 1.0 / static_cast<double>(1ll << order);
            star_core::EquatorialCoord ceq{};
            healpix_face_xy_to_eq(face, (static_cast<double>(ix) + 0.5) * inv_nside, (static_cast<double>(iy) + 0.5) * inv_nside, ceq);
            double px = 0.0, py = 0.0, pz = 0.0;
            eq_to_unit(ceq.ra_hours, ceq.dec_deg, px, py, pz);
            if (px * cx + py * cy + pz * cz >= cos_cone) {
                visible_ipix.insert(ipix);
            }
        }
    } else {
        const double ra_r = cam_ra_hours * 15.0 * kDeg2RadD;
        const double dec_r = cam_dec_deg * kDeg2RadD;
        const double nx = -std::sin(dec_r) * std::cos(ra_r);
        const double ny = -std::sin(dec_r) * std::sin(ra_r);
        const double nz = std::cos(dec_r);
        const double ex = -std::sin(ra_r);
        const double ey = std::cos(ra_r);
        const double ez = 0.0;

        const double span_y = std::tan(std::min(72.0, static_cast<double>(fov_deg) * 0.62) * kDeg2RadD);
        const double span_x = std::tan(std::min(78.0, static_cast<double>(fov_deg) * std::max(1.0, static_cast<double>(aspect)) * 0.62) * kDeg2RadD);
        constexpr int kGrid = 14;
        for (int gy = -kGrid; gy <= kGrid; ++gy) {
            const double dy = (static_cast<double>(gy) / kGrid) * span_y;
            for (int gx = -kGrid; gx <= kGrid; ++gx) {
                const double dx = (static_cast<double>(gx) / kGrid) * span_x;
                const double vx = cx + dx * ex + dy * nx;
                const double vy = cy + dx * ey + dy * ny;
                const double vz = cz + dx * ez + dy * nz;
                const auto eq = unit_vec_to_eq(vx, vy, vz);
                visible_ipix.insert(healpix_ang2pix_nest(order, eq.ra_hours, eq.dec_deg));
            }
        }
    }

    // 4. Queue missing tiles & draw cached tiles
    const int subdiv = (order <= 3) ? 8 : (order <= 5 ? 6 : 4);
    std::vector<TileKey> to_request;
    for (std::int64_t ipix : visible_ipix) {
        const TileKey key{order, ipix};
        auto git = gpu_cache_.find(key);
        if (git != gpu_cache_.end()) {
            git->second.last_used_frame = frame_counter_;
            const auto mesh = build_healpix_tile_mesh(order, ipix, brightness, subdiv, obs, utc, sky_radius);
            renderer.draw_sky_plate_mesh(basic_ubo, git->second.tex_id, mesh.data(), mesh.size(), true);
        } else if (inflight_or_failed_.find(key) == inflight_or_failed_.end()) {
            inflight_or_failed_[key] = true;
            to_request.push_back(key);
        }
    }
    if (!to_request.empty()) {
        std::lock_guard<std::mutex> lk(mtx_);
        for (const auto& k : to_request) {
            if (request_queue_.size() < 48) {
                request_queue_.push_back(k);
            }
        }
    }
}

void HipsSurveyStreamer::clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir) {
    stop_worker_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        request_queue_.clear();
        decoded_queue_.clear();
    }
    for (auto& kv : gpu_cache_) {
        if (kv.second.tex_id != 0) {
            renderer.destroy_sky_texture(kv.second.tex_id);
        }
    }
    gpu_cache_.clear();
    inflight_or_failed_.clear();
    std::error_code ec;
    std::filesystem::remove_all(data_dir / "cache_hips", ec);
}

void HipsSurveyStreamer::shutdown(VulkanRenderer& renderer) {
    stop_worker_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    for (auto& kv : gpu_cache_) {
        if (kv.second.tex_id != 0) {
            renderer.destroy_sky_texture(kv.second.tex_id);
        }
    }
    gpu_cache_.clear();
}

MilkyWayPanorama::~MilkyWayPanorama() {
    cancel_download_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::string MilkyWayPanorama::status_text() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return status_msg_;
}

void MilkyWayPanorama::start_download(const std::filesystem::path& data_dir) {
    if (downloading_.load()) return;
    if (worker_.joinable()) {
        worker_.join();
    }
    downloading_ = true;
    cancel_download_ = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        status_msg_ = "正在下載 Mellinger 全天銀河實景全景圖...";
    }
    worker_ = std::thread([this, data_dir]() {
        const std::filesystem::path cache_dir = data_dir / "cache_milkyway";
        std::error_code ec;
        std::filesystem::create_directories(cache_dir, ec);
        std::filesystem::remove(cache_dir / "mellinger_2048x1024.jpg", ec);
        const std::filesystem::path fpath = cache_dir / "mellinger_gal_4096x2048.jpg";
        std::vector<std::uint8_t> raw;
        if (std::filesystem::exists(fpath, ec) && std::filesystem::file_size(fpath, ec) > 4096) {
            std::ifstream ifs(fpath, std::ios::binary | std::ios::ate);
            if (ifs.is_open()) {
                raw.resize(static_cast<std::size_t>(ifs.tellg()));
                ifs.seekg(0, std::ios::beg);
                ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            }
        } else {
            const char* url =
                "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"
                "?hips=CDS/P/Mellinger/color&width=4096&height=2048&fov=360"
                "&ra=0.0&dec=0.0&projection=CAR&coordsys=icrs&format=jpg";
            if (!cancel_download_.load() && http_get_binary(url, raw)) {
                std::ofstream ofs(fpath, std::ios::binary | std::ios::trunc);
                ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
            }
        }
        int w = 0, h = 0;
        std::vector<std::uint8_t> rgba;
        if (!cancel_download_.load() && decode_memory_rgba(raw.data(), raw.size(), w, h, rgba)) {
            // 高斯參考軟性去星點：保留暗塵埃與雲氣原始 4K 紋理，僅將高於局部高斯背景的銳利星點平滑融入鄰域，消除形態學方塊塗抹痕跡
            const std::size_t n_px = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
            std::vector<std::uint8_t> tmp(n_px * 4);
            std::vector<std::uint8_t> bg = rgba;
            auto gauss5_1d = [&](const std::vector<std::uint8_t>& src, std::vector<std::uint8_t>& dst, bool horiz) {
                static constexpr int kW[5] = {1, 4, 6, 4, 1};
                for (int y = 0; y < h; ++y) {
                    if (cancel_download_.load()) return;
                    for (int x = 0; x < w; ++x) {
                        int acc[3] = {0, 0, 0};
                        for (int k = -2; k <= 2; ++k) {
                            const int sx = horiz ? ((x + k + w) % w) : x;
                            const int sy = horiz ? y : std::clamp(y + k, 0, h - 1);
                            const std::size_t si = (static_cast<std::size_t>(sy) * w + sx) * 4;
                            const int wt = kW[k + 2];
                            acc[0] += src[si + 0] * wt;
                            acc[1] += src[si + 1] * wt;
                            acc[2] += src[si + 2] * wt;
                        }
                        const std::size_t di = (static_cast<std::size_t>(y) * w + x) * 4;
                        dst[di + 0] = static_cast<std::uint8_t>((acc[0] + 8) >> 4);
                        dst[di + 1] = static_cast<std::uint8_t>((acc[1] + 8) >> 4);
                        dst[di + 2] = static_cast<std::uint8_t>((acc[2] + 8) >> 4);
                        dst[di + 3] = 255;
                    }
                }
            };
            // 兩輪 5-tap 高斯等效約 9x9 圓對稱柔和背景
            gauss5_1d(bg, tmp, true);
            gauss5_1d(tmp, bg, false);
            gauss5_1d(bg, tmp, true);
            gauss5_1d(tmp, bg, false);

            for (std::size_t i = 0; i < n_px; ++i) {
                const std::size_t p = i * 4;
                const float lum_o = 0.299f * rgba[p + 0] + 0.587f * rgba[p + 1] + 0.114f * rgba[p + 2];
                const float lum_b = 0.299f * bg[p + 0] + 0.587f * bg[p + 1] + 0.114f * bg[p + 2];
                const float diff = lum_o - lum_b;
                if (diff > 6.0f) {
                    const float t = std::clamp((diff - 6.0f) / 22.0f, 0.0f, 1.0f);
                    const float w_blend = t * t * (3.0f - 2.0f * t);
                    for (int c = 0; c < 3; ++c) {
                        const float v = static_cast<float>(rgba[p + c]) * (1.0f - w_blend) + static_cast<float>(bg[p + c]) * w_blend;
                        rgba[p + c] = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f));
                    }
                }
            }
            if (!cancel_download_.load()) {
                std::lock_guard<std::mutex> lk(mtx_);
                decoded_w_ = w;
                decoded_h_ = h;
                decoded_rgba_ = std::move(rgba);
                has_decoded_ = true;
                status_msg_ = "Mellinger 4K 銀河雲氣全景已就緒 (4096x2048)";
            }
        } else {
            std::lock_guard<std::mutex> lk(mtx_);
            status_msg_ = "全天銀河全景圖下載失敗";
        }
        downloading_ = false;
    });
}

void MilkyWayPanorama::tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir, bool auto_fetch_if_empty) {
    if (!scanned_disk_) {
        scanned_disk_ = true;
        const std::filesystem::path fpath = data_dir / "cache_milkyway" / "mellinger_gal_4096x2048.jpg";
        std::error_code ec;
        if ((std::filesystem::exists(fpath, ec) && std::filesystem::file_size(fpath, ec) > 4096) || auto_fetch_if_empty) {
            start_download(data_dir);
        }
    }

    bool ready = false;
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (has_decoded_) {
            has_decoded_ = false;
            ready = true;
            w = decoded_w_;
            h = decoded_h_;
            rgba = std::move(decoded_rgba_);
        }
    }
    if (ready && w > 0 && h > 0 && !rgba.empty()) {
        if (tex_id_ != 0) {
            renderer.destroy_sky_texture(tex_id_);
        }
        tex_id_ = renderer.upload_sky_texture(w, h, rgba.data(), true);
    }
}

void MilkyWayPanorama::draw(
    VulkanRenderer& renderer,
    const BasicUbo& basic_ubo,
    float brightness,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius,
    bool edge_feather) {
    if (tex_id_ == 0 || brightness <= 0.005f) return;

    const double time_key = (((utc.year * 12 + utc.month) * 31 + utc.day) * 86400.0)
        + utc.hour * 3600.0 + utc.minute * 60.0 + utc.second;
    const bool cache_valid = !cached_verts_.empty()
        && std::abs(obs.latitude_deg - cached_lat_) < 1e-4
        && std::abs(obs.longitude_deg - cached_lon_) < 1e-4
        && std::abs(time_key - cached_time_key_) < 2.0
        && std::abs(brightness - cached_brightness_) < 0.005f
        && (edge_feather == cached_edge_feather_);

    if (cache_valid) {
        BasicUbo mw_ubo = basic_ubo;
        mw_ubo.pad0 = 2.0f;
        renderer.draw_sky_plate_mesh(mw_ubo, tex_id_, cached_verts_.data(), cached_verts_.size(), true);
        return;
    }

    // 貼圖為 ICRS 赤道座標 CAR (中心 RA=0° 對應 tu=0.5)；各頂點精確計算銀緯 b 做可選盤面羽化
    constexpr double kRaNgp = 192.85948 * kDeg2RadD;
    constexpr double kDecNgp = 27.12825 * kDeg2RadD;
    constexpr double kMaxB = 40.0;
    constexpr double kFullB = 14.0;
    constexpr int kRings = 36;
    constexpr int kSegs = 96;

    const double sd_ngp = std::sin(kDecNgp);
    const double cd_ngp = std::cos(kDecNgp);

    std::vector<Vec3> grid(static_cast<std::size_t>((kRings + 1) * (kSegs + 1)));
    std::vector<float> grid_alpha(static_cast<std::size_t>((kRings + 1) * (kSegs + 1)), 0.0f);
    for (int r = 0; r <= kRings; ++r) {
        const double tv = static_cast<double>(r) / kRings;
        const double dec_deg = std::clamp(90.0 - 180.0 * tv, -89.9, 89.9);
        const double dec_rad = dec_deg * kDeg2RadD;
        const double sd = std::sin(dec_rad);
        const double cd = std::cos(dec_rad);

        for (int s = 0; s <= kSegs; ++s) {
            const double dra_deg = -180.0 + 360.0 * (static_cast<double>(s) / kSegs);
            const double ra_deg = std::fmod(dra_deg + 360.0, 360.0);
            const double ra_rad = ra_deg * kDeg2RadD;

            const std::size_t idx = static_cast<std::size_t>(r * (kSegs + 1) + s);
            if (edge_feather) {
                const double sin_b = std::clamp(sd * sd_ngp + cd * cd_ngp * std::cos(ra_rad - kRaNgp), -1.0, 1.0);
                const double ab = std::abs(std::asin(sin_b) * kRad2DegD);
                const double t = std::clamp((kMaxB - ab) / (kMaxB - kFullB), 0.0, 1.0);
                const double s_env = t * t * (3.0 - 2.0 * t);
                grid_alpha[idx] = static_cast<float>(s_env * s_env) * brightness;
            } else {
                grid_alpha[idx] = brightness;
            }

            const auto hz = star_core::equatorial_to_horizontal({ra_deg / 15.0, dec_deg}, obs, utc);
            grid[idx] = hz_to_vec(hz.azimuth_deg, hz.altitude_deg, sky_radius);
        }
    }

    std::vector<SkyPlateVertex> verts;
    verts.reserve(static_cast<std::size_t>(kRings * kSegs * 6));
    for (int r = 0; r < kRings; ++r) {
        const float tv0 = static_cast<float>(r) / kRings;
        const float tv1 = static_cast<float>(r + 1) / kRings;
        for (int s = 0; s < kSegs; ++s) {
            const std::size_t i00 = static_cast<std::size_t>(r * (kSegs + 1) + s);
            const std::size_t i10 = static_cast<std::size_t>((r + 1) * (kSegs + 1) + s);
            const std::size_t i01 = static_cast<std::size_t>(r * (kSegs + 1) + s + 1);
            const std::size_t i11 = static_cast<std::size_t>((r + 1) * (kSegs + 1) + s + 1);
            const float a00 = grid_alpha[i00], a10 = grid_alpha[i10], a01 = grid_alpha[i01], a11 = grid_alpha[i11];
            if (a00 <= 0.001f && a10 <= 0.001f && a01 <= 0.001f && a11 <= 0.001f) continue;

            const float tu0 = 1.0f - static_cast<float>(s) / kSegs;
            const float tu1 = 1.0f - static_cast<float>(s + 1) / kSegs;
            const Vec3& p00 = grid[i00];
            const Vec3& p10 = grid[i10];
            const Vec3& p01 = grid[i01];
            const Vec3& p11 = grid[i11];
            verts.push_back({p00.x, p00.y, p00.z, tu0, tv0, 1.0f, 1.0f, 1.0f, a00});
            verts.push_back({p10.x, p10.y, p10.z, tu0, tv1, 1.0f, 1.0f, 1.0f, a10});
            verts.push_back({p11.x, p11.y, p11.z, tu1, tv1, 1.0f, 1.0f, 1.0f, a11});
            verts.push_back({p00.x, p00.y, p00.z, tu0, tv0, 1.0f, 1.0f, 1.0f, a00});
            verts.push_back({p11.x, p11.y, p11.z, tu1, tv1, 1.0f, 1.0f, 1.0f, a11});
            verts.push_back({p01.x, p01.y, p01.z, tu1, tv0, 1.0f, 1.0f, 1.0f, a01});
        }
    }
    if (verts.empty()) return;
    cached_verts_ = std::move(verts);
    cached_lat_ = obs.latitude_deg;
    cached_lon_ = obs.longitude_deg;
    cached_time_key_ = time_key;
    cached_brightness_ = brightness;
    cached_edge_feather_ = edge_feather;

    BasicUbo mw_ubo = basic_ubo;
    mw_ubo.pad0 = 2.0f;  // 銀河氣體與塵埃專用著色模式
    renderer.draw_sky_plate_mesh(mw_ubo, tex_id_, cached_verts_.data(), cached_verts_.size(), true);
}

void MilkyWayPanorama::clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir) {
    cancel_download_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    if (tex_id_ != 0) {
        renderer.destroy_sky_texture(tex_id_);
        tex_id_ = 0;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        has_decoded_ = false;
        decoded_rgba_.clear();
        status_msg_ = "已清除全天銀河實景快取";
    }
    scanned_disk_ = false;
    std::error_code ec;
    std::filesystem::remove_all(data_dir / "cache_milkyway", ec);
}

void MilkyWayPanorama::shutdown(VulkanRenderer& renderer) {
    cancel_download_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    if (tex_id_ != 0) {
        renderer.destroy_sky_texture(tex_id_);
        tex_id_ = 0;
    }
}

}  // namespace astro_ui
