#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include "star_core/astro_math.hpp"
#include "star_core/dem_horizon.hpp"
#include "star_core/photo_planner.hpp"
#include "star_core/star_catalog.hpp"
#include "star_core/weather_types.hpp"

using namespace emscripten;

namespace {

/// 從 JS Uint8Array 載入 SDEM 二進位高程資料至 DemGrid（透過 Emscripten MEMFS 複用 load_dem_binary）
bool load_dem_from_uint8_array(const val& uint8_array, star_core::DemGrid& out_grid) {
    const auto bytes = vecFromJSArray<std::uint8_t>(uint8_array);
    const std::string mem_path = "/tmp_dem_input.bin";
    {
        std::ofstream ofs(mem_path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!ofs.good()) {
            return false;
        }
    }
    return star_core::load_dem_binary(mem_path, out_grid);
}

/// 直接從 JS Float32Array 建立 DemGrid（供瀏覽器解碼 Terrarium 圖磚後寫入）
bool load_dem_from_float32_array(
    int width,
    int height,
    double origin_lat_deg,
    double origin_lon_deg,
    double cell_size_lat_deg,
    double cell_size_lon_deg,
    const val& float32_array,
    star_core::DemGrid& out_grid) {
    if (width < 2 || height < 2) return false;
    out_grid.width = width;
    out_grid.height = height;
    out_grid.origin_lat_deg = origin_lat_deg;
    out_grid.origin_lon_deg = origin_lon_deg;
    out_grid.cell_size_lat_deg = cell_size_lat_deg;
    out_grid.cell_size_lon_deg = cell_size_lon_deg;
    out_grid.nodata_value = -9999.0f;
    out_grid.elevations_m = vecFromJSArray<float>(float32_array);
    return out_grid.elevations_m.size() == static_cast<std::size_t>(width) * height;
}

/// 建立模擬示意山脈 DEM（對齊 desktop/terrain_surface.cpp::create_demo_mountain_dem）
void create_demo_mountain_dem_js(double center_lat, double center_lon, double center_elev_m, star_core::DemGrid& grid) {
    grid.width = 201;
    grid.height = 201;
    grid.cell_size_lat_deg = 0.001;
    grid.cell_size_lon_deg = 0.001;
    grid.origin_lat_deg = center_lat - 100.0 * grid.cell_size_lat_deg;
    grid.origin_lon_deg = center_lon - 100.0 * grid.cell_size_lon_deg;
    grid.nodata_value = -9999.0f;
    grid.elevations_m.assign(static_cast<std::size_t>(grid.width) * grid.height, static_cast<float>(center_elev_m));
    for (int r = 0; r < grid.height; ++r) {
        for (int c = 0; c < grid.width; ++c) {
            const double dx = static_cast<double>(c - 100);
            const double dy = static_cast<double>(r - 100);
            const double dist = std::sqrt(dx * dx + dy * dy);
            const double angle = std::atan2(dx, dy);
            const double ridge =
                300.0 * std::sin(3.0 * angle + 0.5) +
                220.0 * std::cos(5.0 * angle - 0.3) +
                150.0 * std::sin(9.0 * angle);
            const double bell = std::exp(-std::pow((dist - 55.0) / 22.0, 2.0));
            grid.elevations_m[static_cast<std::size_t>(r) * grid.width + c] =
                static_cast<float>(center_elev_m + std::max(0.0, ridge + 450.0) * bell);
        }
    }
}

/// 查詢指定經緯度之 DEM 海拔（回傳物件：{ ok, elevation_m }）
val sample_dem_elevation_js(const star_core::DemGrid& grid, double lat_deg, double lon_deg) {
    double elev_m = 0.0;
    bool ok = star_core::sample_dem_elevation(grid, lat_deg, lon_deg, elev_m);
    val obj = val::object();
    obj.set("ok", ok);
    obj.set("elevation_m", elev_m);
    return obj;
}

/// 取得 HorizonProfile 的仰角陣列（JS Float64Array 複本）
val horizon_profile_altitudes_js(const star_core::HorizonProfile& profile) {
    val arr = val::global("Float64Array").new_(profile.max_altitude_deg.size());
    for (std::size_t i = 0; i < profile.max_altitude_deg.size(); ++i) {
        arr.set(i, profile.max_altitude_deg[i]);
    }
    return arr;
}

/// 由 JS Float64Array 填入 HorizonProfile（供 Web Worker 傳回主執行緒使用）
void set_horizon_profile_altitudes_js(star_core::HorizonProfile& profile, double step_deg, const val& float64_array) {
    profile.azimuth_step_deg = step_deg;
    profile.max_altitude_deg = vecFromJSArray<double>(float64_array);
}

/// 從 DEM 網格建置局部 3D 地形網格（完全對齊 desktop/terrain_surface.cpp::build_terrain_mesh）
val build_dem_mesh_js(
    const star_core::DemGrid& grid,
    const star_core::GeoLocation& obs,
    double eye_height_m,
    bool clamp_above_dem,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    val result = val::object();
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDegToRad = kPi / 180.0;
    constexpr double kRadToDeg = 180.0 / kPi;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * kDegToRad));
    const bool is_sea = sea_level_mode || grid.width < 2 || grid.height < 2 || grid.elevations_m.empty();

    double ground_elev = obs.elevation_m;
    if (!sea_level_mode && grid.width >= 2 && grid.height >= 2) {
        double dem_h = 0.0;
        if (star_core::sample_dem_elevation(grid, obs.latitude_deg, obs.longitude_deg, dem_h)) {
            ground_elev = clamp_above_dem ? std::max(ground_elev, dem_h) : dem_h;
        }
    }
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = (enable_curvature ? 1.0 : 0.0) - (enable_refraction ? kRefractionCoeff : 0.0);

    double extent_north_m = is_sea ? 30000.0 : 25000.0;
    double extent_south_m = extent_north_m;
    double extent_east_m = extent_north_m;
    double extent_west_m = extent_north_m;
    if (!is_sea) {
        const double dem_min_lat = grid.origin_lat_deg;
        const double dem_max_lat = grid.origin_lat_deg + (grid.height - 1) * grid.cell_size_lat_deg;
        const double dem_min_lon = grid.origin_lon_deg;
        const double dem_max_lon = grid.origin_lon_deg + (grid.width - 1) * grid.cell_size_lon_deg;
        extent_north_m = std::max(500.0, (dem_max_lat - obs.latitude_deg) * kDegToRad * kEarthRadiusM - 50.0);
        extent_south_m = std::max(500.0, (obs.latitude_deg - dem_min_lat) * kDegToRad * kEarthRadiusM - 50.0);
        extent_east_m = std::max(500.0, (dem_max_lon - obs.longitude_deg) * kDegToRad * kEarthRadiusM * cos_obs_lat - 50.0);
        extent_west_m = std::max(500.0, (obs.longitude_deg - dem_min_lon) * kDegToRad * kEarthRadiusM * cos_obs_lat - 50.0);
    }

    const int half_n = 120;
    const int n = half_n * 2 + 1;
    const double linear_span = is_sea ? 3000.0 : 600.0;
    auto map_axis = [linear_span](double u, double pos_ext, double neg_ext) -> double {
        const double ext = (u >= 0.0) ? pos_ext : neg_ext;
        const double lin = std::min(linear_span, ext * 0.25);
        const double cub = std::max(0.0, ext - lin);
        return lin * u + cub * (u * u * u);
    };

    std::vector<double> axis_x(static_cast<std::size_t>(n));
    std::vector<double> axis_north(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double u = static_cast<double>(i - half_n) / static_cast<double>(half_n);
        axis_x[static_cast<std::size_t>(i)] = map_axis(u, extent_east_m, extent_west_m);
        axis_north[static_cast<std::size_t>(i)] = map_axis(u, extent_north_m, extent_south_m);
    }

    std::vector<float> pos_elev(static_cast<std::size_t>(n) * n * 4, 0.0f);
    std::vector<float> normals(static_cast<std::size_t>(n) * n * 3, 0.0f);
    std::vector<std::uint8_t> valid_pt(static_cast<std::size_t>(n) * n, 1);
    double min_elev = 1e9;
    double max_elev = -1e9;

    for (int r = 0; r < n; ++r) {
        const double d_north = axis_north[static_cast<std::size_t>(r)];
        const double z = -d_north;
        const double lat = obs.latitude_deg + (d_north / kEarthRadiusM) * kRadToDeg;
        for (int c = 0; c < n; ++c) {
            const double x = axis_x[static_cast<std::size_t>(c)];
            const double lon = obs.longitude_deg + (x / (kEarthRadiusM * cos_obs_lat)) * kRadToDeg;
            const std::size_t idx = static_cast<std::size_t>(r) * n + c;

            double h_m = 0.0;
            if (!is_sea) {
                if (!star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                    valid_pt[idx] = 0;
                    h_m = ground_elev;
                } else {
                    min_elev = std::min(min_elev, h_m);
                    max_elev = std::max(max_elev, h_m);
                }
            }
            const double d2 = x * x + z * z;
            const double y = (h_m - obs_elev) - curv_factor * d2 / (2.0 * kEarthRadiusM);

            pos_elev[idx * 4 + 0] = static_cast<float>(x);
            pos_elev[idx * 4 + 1] = static_cast<float>(y);
            pos_elev[idx * 4 + 2] = static_cast<float>(z);
            pos_elev[idx * 4 + 3] = static_cast<float>(h_m);
        }
    }

    if (is_sea) {
        min_elev = 0.0;
        max_elev = 100.0;
    } else if (min_elev > max_elev) {
        min_elev = 0.0;
        max_elev = 1000.0;
    } else {
        max_elev = std::max(min_elev + 50.0, max_elev);
    }

    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            const std::size_t nidx = (static_cast<std::size_t>(r) * n + c) * 3;
            if (is_sea) {
                normals[nidx + 0] = 0.0f;
                normals[nidx + 1] = 1.0f;
                normals[nidx + 2] = 0.0f;
                continue;
            }
            const int c0 = std::max(0, c - 1);
            const int c1 = std::min(n - 1, c + 1);
            const int r0 = std::max(0, r - 1);
            const int r1 = std::min(n - 1, r + 1);

            const std::size_t iL = (static_cast<std::size_t>(r) * n + c0) * 4;
            const std::size_t iR = (static_cast<std::size_t>(r) * n + c1) * 4;
            const std::size_t iD = (static_cast<std::size_t>(r0) * n + c) * 4;
            const std::size_t iU = (static_cast<std::size_t>(r1) * n + c) * 4;

            const float tx_x = pos_elev[iR + 0] - pos_elev[iL + 0];
            const float tx_y = pos_elev[iR + 1] - pos_elev[iL + 1];
            const float tx_z = pos_elev[iR + 2] - pos_elev[iL + 2];

            const float tz_x = pos_elev[iU + 0] - pos_elev[iD + 0];
            const float tz_y = pos_elev[iU + 1] - pos_elev[iD + 1];
            const float tz_z = pos_elev[iU + 2] - pos_elev[iD + 2];

            float nx = tz_y * tx_z - tz_z * tx_y;
            float ny = tz_z * tx_x - tz_x * tx_z;
            float nz = tz_x * tx_y - tz_y * tx_x;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (len > 1e-6f) {
                nx /= len;
                ny /= len;
                nz /= len;
            } else {
                nx = 0.0f;
                ny = 1.0f;
                nz = 0.0f;
            }
            if (ny < 0.0f) {
                nx = -nx;
                ny = -ny;
                nz = -nz;
            }
            normals[nidx + 0] = nx;
            normals[nidx + 1] = ny;
            normals[nidx + 2] = nz;
        }
    }

    std::vector<std::uint32_t> indices;
    indices.reserve(static_cast<std::size_t>(n - 1) * (n - 1) * 6);
    for (int r = 0; r < n - 1; ++r) {
        for (int c = 0; c < n - 1; ++c) {
            const std::uint32_t i00 = static_cast<std::uint32_t>(r * n + c);
            const std::uint32_t i10 = i00 + 1;
            const std::uint32_t i01 = i00 + static_cast<std::uint32_t>(n);
            const std::uint32_t i11 = i01 + 1;
            if (!valid_pt[i00] || !valid_pt[i10] || !valid_pt[i01] || !valid_pt[i11]) {
                continue;
            }
            indices.push_back(i00);
            indices.push_back(i10);
            indices.push_back(i01);
            indices.push_back(i10);
            indices.push_back(i11);
            indices.push_back(i01);
        }
    }

    result.set("vertexCount", n * n);
    result.set("groundElevM", ground_elev);
    result.set("minElev", min_elev);
    result.set("maxElev", max_elev);
    result.set("posElev", val::global("Float32Array").new_(typed_memory_view(pos_elev.size(), pos_elev.data())));
    result.set("normals", val::global("Float32Array").new_(typed_memory_view(normals.size(), normals.data())));
    result.set("indices", val::global("Uint32Array").new_(typed_memory_view(indices.size(), indices.data())));
    return result;
}

/// 取得精簡亮星目錄（供前端驗證與基本繪製）
val get_bright_stars_js() {
    const auto& stars = star_core::get_bright_star_catalog();
    val arr = val::array();
    for (std::size_t i = 0; i < stars.size(); ++i) {
        val item = val::object();
        item.set("name", std::string(stars[i].name));
        item.set("ra_hours", stars[i].eq.ra_hours);
        item.set("dec_deg", stars[i].eq.dec_deg);
        item.set("mag", stars[i].mag);
        item.set("bv", stars[i].bv);
        arr.set(i, item);
    }
    return arr;
}

/// 取得星座連線之赤道單位向量端點陣列（每段 6 floats: ux0, uy0, uz0, ux1, uy1, uz1）
val get_constellation_segments_js() {
    const auto& stars = star_core::get_bright_star_catalog();
    const auto& consts = star_core::get_constellations();
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

    std::vector<float> buf;
    for (const auto& c : consts) {
        for (const auto& seg : c.segments) {
            if (seg.first < 0 || seg.second < 0 ||
                static_cast<std::size_t>(seg.first) >= stars.size() ||
                static_cast<std::size_t>(seg.second) >= stars.size()) {
                continue;
            }
            const auto& s0 = stars[static_cast<std::size_t>(seg.first)];
            const auto& s1 = stars[static_cast<std::size_t>(seg.second)];
            const double ra0 = s0.eq.ra_hours * 15.0 * kDegToRad;
            const double dec0 = s0.eq.dec_deg * kDegToRad;
            const double ra1 = s1.eq.ra_hours * 15.0 * kDegToRad;
            const double dec1 = s1.eq.dec_deg * kDegToRad;

            buf.push_back(static_cast<float>(std::cos(dec0) * std::cos(ra0)));
            buf.push_back(static_cast<float>(std::cos(dec0) * std::sin(ra0)));
            buf.push_back(static_cast<float>(std::sin(dec0)));
            buf.push_back(static_cast<float>(std::cos(dec1) * std::cos(ra1)));
            buf.push_back(static_cast<float>(std::cos(dec1) * std::sin(ra1)));
            buf.push_back(static_cast<float>(std::sin(dec1)));
        }
    }
    return val::global("Float32Array").new_(typed_memory_view(buf.size(), buf.data()));
}

/// 掃描指定夜間區間內，目標天體相對於地形遮蔽、暮光與月光的可拍攝窗口
val scan_nightly_window_js(
    const star_core::EquatorialCoord& target_eq,
    const star_core::GeoLocation& obs,
    const star_core::HorizonProfile& horizon,
    bool sea_level_mode,
    const star_core::UtcDateTime& start_utc,
    int duration_hours,
    double min_alt_deg) {
    const auto summary = star_core::scan_nightly_window(
        target_eq, obs, horizon, sea_level_mode, start_utc, duration_hours, min_alt_deg);

    val out = val::object();
    out.set("has_shootable_window", summary.has_shootable_window);
    out.set("best_alt_deg", summary.best_alt_deg);
    out.set("best_utc", summary.best_utc);
    out.set("window_start_utc", summary.window_start_utc);
    out.set("window_end_utc", summary.window_end_utc);
    out.set("total_shootable_minutes", summary.total_shootable_minutes);
    out.set("total_ideal_minutes", summary.total_ideal_minutes);

    val slots = val::array();
    for (std::size_t i = 0; i < summary.slots.size(); ++i) {
        const auto& sl = summary.slots[i];
        val item = val::object();
        item.set("target_alt_deg", sl.target_alt_deg);
        item.set("horizon_alt_deg", sl.horizon_alt_deg);
        item.set("shootable", sl.shootable);
        item.set("ideal_dark", sl.ideal_dark);
        slots.set(i, item);
    }
    out.set("slots", slots);
    return out;
}

/// 連續掃描多天（預設 30 天）目標天體之夜間可拍窗口與月相干擾
val scan_multi_night_windows_js(
    const star_core::EquatorialCoord& target_eq,
    const star_core::GeoLocation& obs,
    const star_core::HorizonProfile& horizon,
    bool sea_level_mode,
    const star_core::UtcDateTime& first_night_start_utc,
    int num_days,
    int night_duration_hours,
    double min_alt_deg) {
    const auto days = star_core::scan_multi_night_windows(
        target_eq, obs, horizon, sea_level_mode, first_night_start_utc, num_days, night_duration_hours, min_alt_deg);
    val arr = val::array();
    for (std::size_t i = 0; i < days.size(); ++i) {
        val d = val::object();
        d.set("night_start_utc", days[i].night_start_utc);
        d.set("best_utc", days[i].best_utc);
        d.set("best_alt_deg", days[i].best_alt_deg);
        d.set("moon_illum_pct", days[i].moon_illum_pct);
        d.set("shootable_minutes", days[i].shootable_minutes);
        d.set("ideal_dark_minutes", days[i].ideal_dark_minutes);
        d.set("score_100", days[i].score_100);
        arr.set(i, d);
    }
    return arr;
}

/// 計算太陽系行星與主要衛星位置（完全對齊 desktop/catalog_ephemeris.cpp）
val compute_solar_system_bodies_js(double jd, bool include_moons) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDegToRad = kPi / 180.0;
    constexpr double kTwoPi = 2.0 * kPi;
    struct PlanetElem {
        const char* id;
        const char* name;
        double a, da, e, de, I, dI, L, dL, wbar, dwbar, node, dnode;
        float H_mag, r, g, b;
        double radius_km;
        double pole_ra_deg;
        double pole_dec_deg;
        float oblateness;
        bool has_rings;
    };
    struct MoonElem {
        const char* id;
        const char* name;
        double a_km, period_d, ecc, inc_deg, node_deg, argp_deg, m0_deg;
        float mag, r, g, b;
    };
    static const PlanetElem kEarth = {
        "Earth", "Earth", 1.00000261, 0.00000562, 0.01671123, -0.00004392, -0.00001531, -0.01294668,
        100.46457166, 35999.37244981, 102.93768193, 0.32327364, 0.0, 0.0, 0.0f, 1, 1, 1, 6378.1, 0, 90, 0.00335f, false};
    static const PlanetElem kPlanets[] = {
        {"Mercury", "Mercury (水星)", 0.38709927, 0.00000037, 0.20563593, 0.00001906, 7.00497902, -0.00594749, 252.25032350, 149472.67411175, 77.45779628, 0.16047689, 48.33076593, -0.12534081, -0.42f, 0.78f, 0.75f, 0.72f, 2439.7, 281.01, 61.45, 0.0f, false},
        {"Venus",   "Venus (金星)",   0.72333566, 0.00000390, 0.00677672, -0.00004107, 3.39467605, -0.00078890, 181.97909950, 58517.81538729, 131.60246718, 0.00268329, 76.67984255, -0.27769418, -4.40f, 1.00f, 0.96f, 0.84f, 6051.8, 272.76, 67.16, 0.0f, false},
        {"Mars",    "Mars (火星)",    1.52371034, 0.00001847, 0.09339410, 0.00007882, 1.84969142, -0.00813131, -4.55343205, 19140.30268499, -23.94362959, 0.44441088, 49.55953891, -0.29257343, -1.52f, 1.00f, 0.56f, 0.36f, 3396.2, 317.681, 52.887, 0.0059f, false},
        {"Jupiter", "Jupiter (木星)", 5.20288700, -0.00011607, 0.04838624, -0.00013253, 1.30439695, -0.00183714, 34.39644051, 3034.74612775, 14.72847983, 0.21252668, 100.47390909, 0.20469106, -9.40f, 0.96f, 0.88f, 0.72f, 71492.0, 268.057, 64.495, 0.0649f, false},
        {"Saturn",  "Saturn (土星)",  9.53667594, -0.00125060, 0.05386179, -0.00050991, 2.48599187, 0.00193609, 49.95424423, 1222.49362201, 92.59887831, -0.41897216, 113.66242448, -0.28867794, -8.88f, 0.95f, 0.84f, 0.60f, 60268.0, 40.589, 83.537, 0.0980f, true},
        {"Uranus",  "Uranus (天王星)", 19.18916464, -0.00196176, 0.04725744, -0.00004397, 0.77263783, -0.00242939, 313.23810451, 428.48202785, 170.95427630, 0.40805281, 74.01692503, 0.04240589, -7.19f, 0.65f, 0.92f, 0.95f, 25559.0, 257.311, -15.175, 0.0229f, false},
        {"Neptune", "Neptune (海王星)", 30.06992276, 0.00026291, 0.00859048, 0.00005105, 1.77004347, 0.00035372, -55.12002969, 218.45945325, 44.96476227, -0.32241464, 131.78422574, -0.00508664, -6.87f, 0.42f, 0.64f, 1.00f, 24764.0, 299.360, 43.460, 0.0171f, false},
    };
    static const MoonElem kJupMoons[] = {
        {"Io",       "Io (木衛一)",        421700.0,  1.769138, 0.0041, 0.050,  43.9,  84.1, 106.1, 5.0f, 1.00f, 0.90f, 0.55f},
        {"Europa",   "Europa (木衛二)",    671034.0,  3.551181, 0.0094, 0.470, 219.1,  88.9, 171.0, 5.3f, 0.94f, 0.95f, 0.98f},
        {"Ganymede", "Ganymede (木衛三)", 1070412.0,  7.154553, 0.0013, 0.204,  63.6, 192.4, 317.5, 4.6f, 0.92f, 0.89f, 0.80f},
        {"Callisto", "Callisto (木衛四)", 1882709.0, 16.689018, 0.0074, 0.192, 298.8,  52.6, 181.4, 5.7f, 0.82f, 0.80f, 0.76f},
    };
    static const MoonElem kSatMoons[] = {
        {"Titan", "Titan (土衛六)", 1221870.0, 15.945421, 0.0288, 0.348, 28.1, 180.5, 163.3, 8.3f, 0.98f, 0.78f, 0.45f},
        {"Rhea",  "Rhea (土衛五)",   527108.0,  4.518212, 0.0013, 0.345, 351.0, 241.0, 235.0, 9.7f, 0.92f, 0.90f, 0.86f},
    };
    auto helio = [kPi, kDegToRad](const PlanetElem& el, double T, double& xe, double& ye, double& ze, double& r_au) {
        const double a = el.a + el.da * T;
        const double e = std::clamp(el.e + el.de * T, 0.0, 0.95);
        const double I = (el.I + el.dI * T) * kDegToRad;
        const double L = (el.L + el.dL * T) * kDegToRad;
        const double wbar = (el.wbar + el.dwbar * T) * kDegToRad;
        const double node = (el.node + el.dnode * T) * kDegToRad;
        const double w = wbar - node;
        double M = std::fmod(L - wbar, 2.0 * kPi);
        if (M > kPi) M -= 2.0 * kPi;
        if (M < -kPi) M += 2.0 * kPi;
        double E = M + e * std::sin(M);
        for (int it = 0; it < 5; ++it) E -= (E - e * std::sin(E) - M) / (1.0 - e * std::cos(E));
        const double xp = a * (std::cos(E) - e);
        const double yp = a * std::sqrt(std::max(0.0, 1.0 - e * e)) * std::sin(E);
        const double cw = std::cos(w), sw = std::sin(w);
        const double co = std::cos(node), so = std::sin(node);
        const double cI = std::cos(I), sI = std::sin(I);
        xe = (cw * co - sw * so * cI) * xp + (-sw * co - cw * so * cI) * yp;
        ye = (cw * so + sw * co * cI) * xp + (-sw * so + cw * co * cI) * yp;
        ze = (sw * sI) * xp + (cw * sI) * yp;
        r_au = std::sqrt(xe * xe + ye * ye + ze * ze);
    };
    const double T = (jd - 2451545.0) / 36525.0;
    double ex = 0, ey = 0, ez = 0, er = 1.0;
    helio(kEarth, T, ex, ey, ez, er);
    const double ce = std::cos(23.43928 * kDegToRad), se = std::sin(23.43928 * kDegToRad);
    val arr = val::array();
    int idx = 0;

    auto emit_moon_group = [&](double xeq, double yeq, double zeq, double dist_au, double pole_ra, double pole_dec, const MoonElem* ms, std::size_t cnt) {
        constexpr double kAuKm = 149597870.7;
        const double dt_days = (jd - 2451545.0) - (dist_au * 499.00478) / 86400.0;
        const double a0 = pole_ra * kDegToRad, d0 = pole_dec * kDegToRad;
        const double nx = std::cos(d0) * std::cos(a0), ny = std::cos(d0) * std::sin(a0), nz = std::sin(d0);
        const double ux = -std::sin(a0), uy = std::cos(a0);
        const double vx = -nz * uy, vy = nz * ux, vz = nx * uy - ny * ux;
        for (std::size_t i = 0; i < cnt; ++i) {
            const auto& m = ms[i];
            double M = std::fmod(m.m0_deg * kDegToRad + (kTwoPi / m.period_d) * dt_days, kTwoPi);
            if (M < 0.0) M += kTwoPi;
            double E = M + m.ecc * std::sin(M);
            for (int it = 0; it < 4; ++it) E -= (E - m.ecc * std::sin(E) - M) / (1.0 - m.ecc * std::cos(E));
            const double xp = m.a_km * (std::cos(E) - m.ecc);
            const double yp = m.a_km * std::sqrt(std::max(0.0, 1.0 - m.ecc * m.ecc)) * std::sin(E);
            const double cw = std::cos(m.argp_deg * kDegToRad), sw = std::sin(m.argp_deg * kDegToRad);
            const double co = std::cos(m.node_deg * kDegToRad), so = std::sin(m.node_deg * kDegToRad);
            const double ci = std::cos(m.inc_deg * kDegToRad), si = std::sin(m.inc_deg * kDegToRad);
            const double px_l = (cw * co - sw * so * ci) * xp + (-sw * co - cw * so * ci) * yp;
            const double py_l = (cw * so + sw * co * ci) * xp + (-sw * so + cw * co * ci) * yp;
            const double pz_l = (sw * si) * xp + (cw * si) * yp;
            const double mx = xeq + (px_l * ux + py_l * vx + pz_l * nx) / kAuKm;
            const double my = yeq + (px_l * uy + py_l * vy + pz_l * ny) / kAuKm;
            const double mz = zeq + (py_l * vz + pz_l * nz) / kAuKm;
            double m_ra = std::atan2(my, mx) * (12.0 / kPi);
            if (m_ra < 0.0) m_ra += 24.0;
            const double m_dec = std::clamp(std::atan2(mz, std::sqrt(mx * mx + my * my)) * (180.0 / kPi), -89.9, 89.9);
            val mi = val::object();
            mi.set("id", std::string(m.id));
            mi.set("name", std::string(m.name));
            mi.set("type", std::string("Moon"));
            mi.set("ra_hours", m_ra);
            mi.set("dec_deg", m_dec);
            mi.set("dist_au", std::sqrt(mx * mx + my * my + mz * mz));
            mi.set("mag", m.mag);
            mi.set("r", m.r);
            mi.set("g", m.g);
            mi.set("b", m.b);
            mi.set("radius_km", 1800.0);
            mi.set("has_rings", false);
            arr.set(idx++, mi);
        }
    };

    for (const auto& p : kPlanets) {
        double px = 0, py = 0, pz = 0, pr = 1.0;
        helio(p, T, px, py, pz, pr);
        const double dx = px - ex, dy = py - ey, dz = pz - ez;
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        const double xeq = dx, yeq = dy * ce - dz * se, zeq = dy * se + dz * ce;
        double ra_h = std::atan2(yeq, xeq) * (12.0 / kPi);
        if (ra_h < 0.0) ra_h += 24.0;
        const double dec_d = std::atan2(zeq, std::sqrt(xeq * xeq + yeq * yeq)) * (180.0 / kPi);
        const double cos_ph = std::clamp((pr * pr + dist * dist - er * er) / std::max(1e-6, 2.0 * pr * dist), -1.0, 1.0);
        const double ph_deg = std::acos(cos_ph) * (180.0 / kPi);
        const float vmag = p.H_mag + 5.0f * static_cast<float>(std::log10(std::max(0.05, pr * dist))) + 0.015f * static_cast<float>(ph_deg);

        val item = val::object();
        item.set("id", std::string(p.id));
        item.set("name", std::string(p.name));
        item.set("type", std::string("Planet"));
        item.set("ra_hours", ra_h);
        item.set("dec_deg", dec_d);
        item.set("dist_au", dist);
        item.set("mag", vmag);
        item.set("r", p.r);
        item.set("g", p.g);
        item.set("b", p.b);
        item.set("radius_km", p.radius_km);
        item.set("has_rings", p.has_rings);
        arr.set(idx++, item);

        if (include_moons) {
            if (std::strcmp(p.id, "Jupiter") == 0) {
                emit_moon_group(xeq, yeq, zeq, dist, p.pole_ra_deg, p.pole_dec_deg, kJupMoons, 4);
            } else if (std::strcmp(p.id, "Saturn") == 0) {
                emit_moon_group(xeq, yeq, zeq, dist, p.pole_ra_deg, p.pole_dec_deg, kSatMoons, 2);
            }
        }
    }
    return arr;
}

/// 推算人造衛星（SAT1 二進位格式）即時地平座標與日照狀態
val propagate_satellites_js(
    const val& uint8_array,
    double jd,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    const star_core::EquatorialCoord& sun_eq) {
    val arr = val::array();
    const auto bytes = vecFromJSArray<std::uint8_t>(uint8_array);
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "SAT1", 4) != 0) return arr;
    std::uint32_t ver = 0, cnt = 0;
    std::memcpy(&ver, bytes.data() + 4, 4);
    std::memcpy(&cnt, bytes.data() + 8, 4);
    if (ver != 1 || cnt == 0 || cnt > 50000) return arr;

#pragma pack(push, 1)
    struct Rec {
        char name[28];
        std::uint32_t norad_id;
        double epoch_jd;
        float inc_deg;
        float raan_deg;
        float ecc;
        float argp_deg;
        float ma_deg;
        float mean_motion;
        float bstar;
    };
#pragma pack(pop)
    if (bytes.size() < 12 + static_cast<std::size_t>(cnt) * sizeof(Rec)) return arr;

    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDegToRad = kPi / 180.0;
    constexpr double kTwoPi = 2.0 * kPi;
    constexpr double kMu = 398600.4418;
    constexpr double kRe = 6378.137;
    constexpr double kJ2 = 1.08263e-3;

    const double sun_ra = sun_eq.ra_hours * 15.0 * kDegToRad;
    const double sun_dec = sun_eq.dec_deg * kDegToRad;
    const double sun_ux = std::cos(sun_dec) * std::cos(sun_ra);
    const double sun_uy = std::cos(sun_dec) * std::sin(sun_ra);
    const double sun_uz = std::sin(sun_dec);
    const double gmst_rad = star_core::compute_gmst_deg(jd) * kDegToRad;
    const double lst = gmst_rad + obs.longitude_deg * kDegToRad;
    const double lat_r = obs.latitude_deg * kDegToRad;
    const double r_obs = kRe + obs.elevation_m * 0.001;
    const double ox = r_obs * std::cos(lat_r) * std::cos(lst);
    const double oy = r_obs * std::cos(lat_r) * std::sin(lst);
    const double oz = r_obs * std::sin(lat_r);

    int out_idx = 0;
    for (std::uint32_t i = 0; i < cnt; ++i) {
        Rec r{};
        std::memcpy(&r, bytes.data() + 12 + static_cast<std::size_t>(i) * sizeof(Rec), sizeof(Rec));
        const double n_rad_s = static_cast<double>(r.mean_motion) * kTwoPi / 86400.0;
        if (n_rad_s <= 1e-8) continue;
        const double a = std::cbrt(kMu / (n_rad_s * n_rad_s));
        const double e = std::clamp(static_cast<double>(r.ecc), 0.0, 0.90);
        const double inc = static_cast<double>(r.inc_deg) * kDegToRad;
        const double dt_s = (jd - r.epoch_jd) * 86400.0;
        const double p_l = a * (1.0 - e * e);
        const double j2_fac = -1.5 * kJ2 * (kRe / p_l) * (kRe / p_l) * n_rad_s;
        const double raan = static_cast<double>(r.raan_deg) * kDegToRad + j2_fac * std::cos(inc) * dt_s;
        const double argp = static_cast<double>(r.argp_deg) * kDegToRad + j2_fac * (2.5 * std::sin(inc) * std::sin(inc) - 2.0) * dt_s;
        double M = std::fmod(static_cast<double>(r.ma_deg) * kDegToRad + n_rad_s * dt_s, kTwoPi);
        if (M < 0.0) M += kTwoPi;
        double E = M + e * std::sin(M);
        for (int it = 0; it < 4; ++it) E -= (E - e * std::sin(E) - M) / (1.0 - e * std::cos(E));
        const double xo = a * (std::cos(E) - e);
        const double yo = a * std::sqrt(std::max(0.0, 1.0 - e * e)) * std::sin(E);
        const double cw = std::cos(argp), sw = std::sin(argp);
        const double co = std::cos(raan), so = std::sin(raan);
        const double ci = std::cos(inc), si = std::sin(inc);
        const double sx = (cw * co - sw * so * ci) * xo + (-sw * co - cw * so * ci) * yo;
        const double sy = (cw * so + sw * co * ci) * xo + (-sw * so + cw * co * ci) * yo;
        const double sz = (sw * si) * xo + (cw * si) * yo;
        const double r_sat = std::sqrt(sx * sx + sy * sy + sz * sz);

        const double rx = sx - ox, ry = sy - oy, rz = sz - oz;
        const double range_km = std::sqrt(rx * rx + ry * ry + rz * rz);
        double ra_h = std::atan2(ry, rx) * (12.0 / kPi);
        if (ra_h < 0.0) ra_h += 24.0;
        const double dec_d = std::atan2(rz, std::sqrt(rx * rx + ry * ry)) * (180.0 / kPi);
        const auto hz = star_core::equatorial_to_horizontal({ra_h, dec_d}, obs, utc);
        if (hz.altitude_deg < -2.0) continue;

        const double proj = sx * sun_ux + sy * sun_uy + sz * sun_uz;
        const bool sunlit = (proj >= 0.0) || (std::max(0.0, r_sat * r_sat - proj * proj) > (6371.0 * 6371.0));
        std::size_t nlen = 0;
        while (nlen < sizeof(r.name) && r.name[nlen] != '\0') ++nlen;

        val item = val::object();
        item.set("name", std::string(r.name, nlen));
        item.set("norad_id", r.norad_id);
        item.set("ra_hours", ra_h);
        item.set("dec_deg", dec_d);
        item.set("az_deg", hz.azimuth_deg);
        item.set("alt_deg", hz.altitude_deg);
        item.set("range_km", range_km);
        item.set("alt_km", r_sat - kRe);
        item.set("sunlit", sunlit);
        arr.set(out_idx++, item);
    }
    return arr;
}

}  // namespace

EMSCRIPTEN_BINDINGS(star_core_module) {
    // --- astro_math ---
    value_object<star_core::UtcDateTime>("UtcDateTime")
        .field("year", &star_core::UtcDateTime::year)
        .field("month", &star_core::UtcDateTime::month)
        .field("day", &star_core::UtcDateTime::day)
        .field("hour", &star_core::UtcDateTime::hour)
        .field("minute", &star_core::UtcDateTime::minute)
        .field("second", &star_core::UtcDateTime::second);

    value_object<star_core::GeoLocation>("GeoLocation")
        .field("latitude_deg", &star_core::GeoLocation::latitude_deg)
        .field("longitude_deg", &star_core::GeoLocation::longitude_deg)
        .field("elevation_m", &star_core::GeoLocation::elevation_m);

    value_object<star_core::EquatorialCoord>("EquatorialCoord")
        .field("ra_hours", &star_core::EquatorialCoord::ra_hours)
        .field("dec_deg", &star_core::EquatorialCoord::dec_deg);

    value_object<star_core::HorizontalCoord>("HorizontalCoord")
        .field("azimuth_deg", &star_core::HorizontalCoord::azimuth_deg)
        .field("altitude_deg", &star_core::HorizontalCoord::altitude_deg);

    value_object<star_core::MoonState>("MoonState")
        .field("eq", &star_core::MoonState::eq)
        .field("illumination", &star_core::MoonState::illumination)
        .field("phase_angle_deg", &star_core::MoonState::phase_angle_deg);

    enum_<star_core::TwilightPhase>("TwilightPhase")
        .value("Day", star_core::TwilightPhase::Day)
        .value("Civil", star_core::TwilightPhase::Civil)
        .value("Nautical", star_core::TwilightPhase::Nautical)
        .value("Astronomical", star_core::TwilightPhase::Astronomical)
        .value("Night", star_core::TwilightPhase::Night);

    function("compute_julian_date", &star_core::compute_julian_date);
    function("compute_gmst_deg", &star_core::compute_gmst_deg);
    function("compute_lst_deg", &star_core::compute_lst_deg);
    function("equatorial_to_horizontal", &star_core::equatorial_to_horizontal);
    function("horizontal_to_equatorial", &star_core::horizontal_to_equatorial);
    function("galactic_to_equatorial", &star_core::galactic_to_equatorial);
    function("compute_sun_equatorial", &star_core::compute_sun_equatorial);
    function("compute_moon_state", &star_core::compute_moon_state);
    function("classify_twilight", &star_core::classify_twilight);
    function("compute_hour_angle_hours", &star_core::compute_hour_angle_hours);
    function("compute_parallactic_angle_deg", &star_core::compute_parallactic_angle_deg);

    // --- dem_horizon ---
    class_<star_core::DemGrid>("DemGrid")
        .constructor<>()
        .property("width", &star_core::DemGrid::width)
        .property("height", &star_core::DemGrid::height)
        .property("origin_lat_deg", &star_core::DemGrid::origin_lat_deg)
        .property("origin_lon_deg", &star_core::DemGrid::origin_lon_deg)
        .property("cell_size_lat_deg", &star_core::DemGrid::cell_size_lat_deg)
        .property("cell_size_lon_deg", &star_core::DemGrid::cell_size_lon_deg)
        .property("nodata_value", &star_core::DemGrid::nodata_value);

    value_object<star_core::HorizonConfig>("HorizonConfig")
        .field("azimuth_step_deg", &star_core::HorizonConfig::azimuth_step_deg)
        .field("max_distance_m", &star_core::HorizonConfig::max_distance_m)
        .field("ray_step_m", &star_core::HorizonConfig::ray_step_m)
        .field("observer_height_m", &star_core::HorizonConfig::observer_height_m)
        .field("enable_earth_curvature", &star_core::HorizonConfig::enable_earth_curvature)
        .field("enable_refraction", &star_core::HorizonConfig::enable_refraction)
        .field("sea_level_mode", &star_core::HorizonConfig::sea_level_mode);

    class_<star_core::HorizonProfile>("HorizonProfile")
        .constructor<>()
        .property("azimuth_step_deg", &star_core::HorizonProfile::azimuth_step_deg);

    function("load_dem_from_uint8_array", &load_dem_from_uint8_array);
    function("load_dem_from_float32_array", &load_dem_from_float32_array);
    function("create_demo_mountain_dem", &create_demo_mountain_dem_js);
    function("sample_dem_elevation", &sample_dem_elevation_js);
    function("compute_horizon_profile", &star_core::compute_horizon_profile);
    function("query_horizon_altitude", &star_core::query_horizon_altitude);
    function("horizon_profile_altitudes", &horizon_profile_altitudes_js);
    function("set_horizon_profile_altitudes", &set_horizon_profile_altitudes_js);
    function("build_dem_mesh", &build_dem_mesh_js);

    // --- weather_types ---
    enum_<star_core::WeatherSourceMode>("WeatherSourceMode")
        .value("ManualOrDefault", star_core::WeatherSourceMode::ManualOrDefault)
        .value("ShortTermForecast", star_core::WeatherSourceMode::ShortTermForecast)
        .value("LongTermClimatology", star_core::WeatherSourceMode::LongTermClimatology);

    value_object<star_core::WeatherForecast>("WeatherForecast")
        .field("location_name", &star_core::WeatherForecast::location_name)
        .field("timestamp_iso8601", &star_core::WeatherForecast::timestamp_iso8601)
        .field("year", &star_core::WeatherForecast::year)
        .field("month", &star_core::WeatherForecast::month)
        .field("day", &star_core::WeatherForecast::day)
        .field("hour", &star_core::WeatherForecast::hour)
        .field("cloud_cover_pct", &star_core::WeatherForecast::cloud_cover_pct)
        .field("cloud_low_pct", &star_core::WeatherForecast::cloud_low_pct)
        .field("cloud_mid_pct", &star_core::WeatherForecast::cloud_mid_pct)
        .field("cloud_high_pct", &star_core::WeatherForecast::cloud_high_pct)
        .field("visibility_km", &star_core::WeatherForecast::visibility_km)
        .field("humidity_pct", &star_core::WeatherForecast::humidity_pct)
        .field("temperature_c", &star_core::WeatherForecast::temperature_c)
        .field("dew_point_c", &star_core::WeatherForecast::dew_point_c);

    value_object<star_core::StargazingEvaluation>("StargazingEvaluation")
        .field("overall_score_100", &star_core::StargazingEvaluation::overall_score_100)
        .field("weather_score_100", &star_core::StargazingEvaluation::weather_score_100)
        .field("dark_sky_score_100", &star_core::StargazingEvaluation::dark_sky_score_100)
        .field("fog_dew_risk", &star_core::StargazingEvaluation::fog_dew_risk)
        .field("mode", &star_core::StargazingEvaluation::mode);

    function("compute_stargazing_clarity", &star_core::compute_stargazing_clarity);
    function("evaluate_stargazing_condition", &star_core::evaluate_stargazing_condition);

    // --- photo_planner ---
    value_object<star_core::SensorSpec>("SensorSpec")
        .field("name", &star_core::SensorSpec::name)
        .field("width_mm", &star_core::SensorSpec::width_mm)
        .field("height_mm", &star_core::SensorSpec::height_mm)
        .field("pixel_pitch_um", &star_core::SensorSpec::pixel_pitch_um);

    value_object<star_core::CameraSetup>("CameraSetup")
        .field("sensor", &star_core::CameraSetup::sensor)
        .field("focal_length_mm", &star_core::CameraSetup::focal_length_mm)
        .field("aperture_f_stop", &star_core::CameraSetup::aperture_f_stop)
        .field("roll_deg", &star_core::CameraSetup::roll_deg)
        .field("portrait", &star_core::CameraSetup::portrait);

    value_object<star_core::CameraFovResult>("CameraFovResult")
        .field("hfov_deg", &star_core::CameraFovResult::hfov_deg)
        .field("vfov_deg", &star_core::CameraFovResult::vfov_deg)
        .field("dfov_deg", &star_core::CameraFovResult::dfov_deg)
        .field("pixel_scale_arcsec_px", &star_core::CameraFovResult::pixel_scale_arcsec_px)
        .field("crop_factor", &star_core::CameraFovResult::crop_factor);

    value_object<star_core::ExposureRecommendation>("ExposureRecommendation")
        .field("npf_pinpoint_sec", &star_core::ExposureRecommendation::npf_pinpoint_sec)
        .field("npf_relaxed_sec", &star_core::ExposureRecommendation::npf_relaxed_sec)
        .field("rule500_sec", &star_core::ExposureRecommendation::rule500_sec);

    function("compute_camera_fov", &star_core::compute_camera_fov);
    function("compute_exposure_recommendation", &star_core::compute_exposure_recommendation);
    function("scan_nightly_window", &scan_nightly_window_js);
    function("scan_multi_night_windows", &scan_multi_night_windows_js);

    // --- star_catalog & ephemeris ---
    function("get_bright_stars", &get_bright_stars_js);
    function("get_constellation_segments", &get_constellation_segments_js);
    function("compute_solar_system_bodies", &compute_solar_system_bodies_js);
    function("propagate_satellites", &propagate_satellites_js);
}
