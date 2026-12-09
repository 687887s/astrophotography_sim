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

    // --- star_catalog ---
    function("get_bright_stars", &get_bright_stars_js);
}
