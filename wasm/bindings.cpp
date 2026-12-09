#include <algorithm>
#include <cmath>
#include <cstdint>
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

/// 從 DEM 網格建置局部 3D 地形網格（完全對齊 desktop/terrain_surface.cpp 非線性網格與法線邏輯，+ 120km 外圍裙邊）
val build_dem_mesh_js(
    const star_core::DemGrid& grid,
    const star_core::GeoLocation& obs,
    double eye_height_m,
    int /*stride*/) {
    val result = val::object();
    if (grid.width < 2 || grid.height < 2 || grid.elevations_m.empty()) {
        result.set("vertexCount", 0);
        return result;
    }

    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kDegToRad = kPi / 180.0;
    constexpr double kRadToDeg = 180.0 / kPi;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * kDegToRad));

    double ground_elev = obs.elevation_m;
    double dem_h = 0.0;
    if (star_core::sample_dem_elevation(grid, obs.latitude_deg, obs.longitude_deg, dem_h)) {
        ground_elev = std::max(ground_elev, dem_h);
    }
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = 1.0 - kRefractionCoeff;

    const double dem_min_lat = grid.origin_lat_deg;
    const double dem_max_lat = grid.origin_lat_deg + (grid.height - 1) * grid.cell_size_lat_deg;
    const double dem_min_lon = grid.origin_lon_deg;
    const double dem_max_lon = grid.origin_lon_deg + (grid.width - 1) * grid.cell_size_lon_deg;
    const double extent_north_m = std::max(500.0, (dem_max_lat - obs.latitude_deg) * kDegToRad * kEarthRadiusM - 50.0);
    const double extent_south_m = std::max(500.0, (obs.latitude_deg - dem_min_lat) * kDegToRad * kEarthRadiusM - 50.0);
    const double extent_east_m = std::max(500.0, (dem_max_lon - obs.longitude_deg) * kDegToRad * kEarthRadiusM * cos_obs_lat - 50.0);
    const double extent_west_m = std::max(500.0, (obs.longitude_deg - dem_min_lon) * kDegToRad * kEarthRadiusM * cos_obs_lat - 50.0);

    const int half_n = 120;
    const int n = half_n * 2 + 1;
    const double linear_span = 600.0;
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

    const int rows = n;
    const int cols = n;
    std::vector<float> pos_elev(static_cast<std::size_t>(rows) * cols * 4, 0.0f);
    std::vector<float> normals(static_cast<std::size_t>(rows) * cols * 3, 0.0f);
    double min_elev = 1e9;
    double max_elev = -1e9;

    for (int r = 0; r < rows; ++r) {
        const double d_north = axis_north[static_cast<std::size_t>(r)];
        const double z = -d_north;
        const double lat = obs.latitude_deg + (d_north / kEarthRadiusM) * kRadToDeg;
        for (int c = 0; c < cols; ++c) {
            const double x = axis_x[static_cast<std::size_t>(c)];
            const double lon = obs.longitude_deg + (x / (kEarthRadiusM * cos_obs_lat)) * kRadToDeg;

            double h_m = ground_elev;
            if (star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                min_elev = std::min(min_elev, h_m);
                max_elev = std::max(max_elev, h_m);
            } else {
                h_m = ground_elev;
            }
            const double d2 = x * x + z * z;
            const double y = (h_m - obs_elev) - curv_factor * d2 / (2.0 * kEarthRadiusM);

            const std::size_t idx = (static_cast<std::size_t>(r) * cols + c) * 4;
            pos_elev[idx + 0] = static_cast<float>(x);
            pos_elev[idx + 1] = static_cast<float>(y);
            pos_elev[idx + 2] = static_cast<float>(z);
            pos_elev[idx + 3] = static_cast<float>(h_m);
        }
    }

    if (min_elev > max_elev) {
        min_elev = 0.0;
        max_elev = 1000.0;
    } else {
        max_elev = std::max(min_elev + 50.0, max_elev);
    }

    // 計算頂點法線（對齊 desktop/terrain_surface.cpp: cross(tz, tx) 且保證 y >= 0）
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const int c0 = std::max(0, c - 1);
            const int c1 = std::min(cols - 1, c + 1);
            const int r0 = std::max(0, r - 1);
            const int r1 = std::min(rows - 1, r + 1);

            const std::size_t iL = (static_cast<std::size_t>(r) * cols + c0) * 4;
            const std::size_t iR = (static_cast<std::size_t>(r) * cols + c1) * 4;
            const std::size_t iD = (static_cast<std::size_t>(r0) * cols + c) * 4;
            const std::size_t iU = (static_cast<std::size_t>(r1) * cols + c) * 4;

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

            const std::size_t nidx = (static_cast<std::size_t>(r) * cols + c) * 3;
            normals[nidx + 0] = nx;
            normals[nidx + 1] = ny;
            normals[nidx + 2] = nz;
        }
    }

    std::vector<std::uint32_t> indices;
    indices.reserve(static_cast<std::size_t>(rows - 1) * (cols - 1) * 6 + static_cast<std::size_t>(rows + cols) * 12);
    for (int r = 0; r < rows - 1; ++r) {
        for (int c = 0; c < cols - 1; ++c) {
            const std::uint32_t i00 = static_cast<std::uint32_t>(r * cols + c);
            const std::uint32_t i10 = i00 + 1;
            const std::uint32_t i01 = static_cast<std::uint32_t>((r + 1) * cols + c);
            const std::uint32_t i11 = i01 + 1;
            indices.push_back(i00);
            indices.push_back(i10);
            indices.push_back(i01);
            indices.push_back(i10);
            indices.push_back(i11);
            indices.push_back(i01);
        }
    }

    // 延伸多段式外圍大地裙邊 (25km -> 45km -> 80km -> 120km)，消除 15km 圖磚邊界接縫
    std::vector<std::uint32_t> border_inner;
    border_inner.reserve(static_cast<std::size_t>(2 * (rows + cols) - 4));
    for (int c = 0; c < cols; ++c) border_inner.push_back(static_cast<std::uint32_t>(c));
    for (int r = 1; r < rows - 1; ++r) border_inner.push_back(static_cast<std::uint32_t>(r * cols + (cols - 1)));
    for (int c = cols - 1; c >= 0; --c) border_inner.push_back(static_cast<std::uint32_t>((rows - 1) * cols + c));
    for (int r = rows - 2; r >= 1; --r) border_inner.push_back(static_cast<std::uint32_t>(r * cols));

    const float skirt_radii[4] = {25000.0f, 45000.0f, 80000.0f, 120000.0f};
    const std::size_t b_cnt = border_inner.size();
    std::vector<std::uint32_t> prev_ring = border_inner;
    std::uint32_t total_verts = static_cast<std::uint32_t>(rows * cols);

    for (int ring = 0; ring < 4; ++ring) {
        const float target_r = skirt_radii[ring];
        const float t_drop = static_cast<float>(ring + 1) / 4.0f;
        const std::uint32_t ring_base = total_verts;
        std::vector<std::uint32_t> curr_ring(b_cnt);

        for (std::size_t i = 0; i < b_cnt; ++i) {
            const std::uint32_t bi = border_inner[i];
            const float bx = pos_elev[static_cast<std::size_t>(bi) * 4 + 0];
            const float bz = pos_elev[static_cast<std::size_t>(bi) * 4 + 2];
            const float be = pos_elev[static_cast<std::size_t>(bi) * 4 + 3];
            const float len = std::max(1.0f, std::sqrt(bx * bx + bz * bz));
            const float r_use = std::max(len + 1000.0f * static_cast<float>(ring + 1), target_r);
            const float sx = (bx / len) * r_use;
            const float sz = (bz / len) * r_use;
            const float se = be + (static_cast<float>(min_elev) - be) * t_drop;
            const double d2 = static_cast<double>(sx) * sx + static_cast<double>(sz) * sz;
            const float sy = static_cast<float>((static_cast<double>(se) - obs_elev) - curv_factor * d2 / (2.0 * kEarthRadiusM));

            pos_elev.push_back(sx);
            pos_elev.push_back(sy);
            pos_elev.push_back(sz);
            pos_elev.push_back(se);
            normals.push_back(0.0f);
            normals.push_back(1.0f);
            normals.push_back(0.0f);
            curr_ring[i] = ring_base + static_cast<std::uint32_t>(i);
        }

        for (std::size_t i = 0; i < b_cnt; ++i) {
            const std::size_t next = (i + 1) % b_cnt;
            indices.push_back(prev_ring[i]);
            indices.push_back(curr_ring[i]);
            indices.push_back(curr_ring[next]);
            indices.push_back(prev_ring[i]);
            indices.push_back(curr_ring[next]);
            indices.push_back(prev_ring[next]);
        }

        prev_ring = std::move(curr_ring);
        total_verts += static_cast<std::uint32_t>(b_cnt);
    }

    result.set("vertexCount", static_cast<int>(total_verts));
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

    // --- star_catalog ---
    function("get_bright_stars", &get_bright_stars_js);
    function("get_constellation_segments", &get_constellation_segments_js);
}
