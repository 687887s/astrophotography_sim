#include "app_state.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>

#include <nlohmann/json.hpp>

#include "math_gl.hpp"
#include "native_sync.hpp"

namespace astro_ui {

bool load_weather_json(const std::string& path, WeatherDataset& out_data) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        return false;
    }
    try {
        nlohmann::json j;
        ifs >> j;
        WeatherDataset ds;
        ds.location_name = j.value("location_name", "");
        ds.lat_deg = j.value("latitude_deg", 0.0);
        ds.lon_deg = j.value("longitude_deg", 0.0);

        if (j.contains("hourly_forecast_utc") && j["hourly_forecast_utc"].is_array()) {
            for (const auto& item : j["hourly_forecast_utc"]) {
                star_core::WeatherForecast wf;
                wf.location_name = ds.location_name;
                wf.timestamp_iso8601 = item.value("timestamp_utc", "");
                wf.year = item.value("year", 2026);
                wf.month = item.value("month", 1);
                wf.day = item.value("day", 1);
                wf.hour = item.value("hour", 0);
                wf.cloud_cover_pct = item.value("cloud_cover_pct", 0.0);
                wf.cloud_low_pct = item.value("cloud_low_pct", 0.0);
                wf.cloud_mid_pct = item.value("cloud_mid_pct", 0.0);
                wf.cloud_high_pct = item.value("cloud_high_pct", 0.0);
                wf.visibility_km = item.value("visibility_km", 20.0);
                wf.humidity_pct = item.value("humidity_pct", 60.0);
                wf.temperature_c = item.value("temperature_c", 15.0);
                wf.dew_point_c = item.value("dew_point_c", 8.0);
                ds.hourly.push_back(std::move(wf));
            }
        }
        if (j.contains("monthly_climatology") && j["monthly_climatology"].is_array()) {
            for (const auto& item : j["monthly_climatology"]) {
                const int m = item.value("month", 0);
                if (m >= 1 && m <= 12) {
                    auto& mc = ds.monthly[static_cast<std::size_t>(m - 1)];
                    mc.month = m;
                    mc.avg_night_cloud_pct = item.value("avg_night_cloud_pct", 50.0);
                    mc.clear_night_prob_pct = item.value("clear_night_prob_pct", 50.0);
                    mc.avg_humidity_pct = item.value("avg_humidity_pct", 70.0);
                    mc.avg_temp_c = item.value("avg_temp_c", 12.0);
                }
            }
        }
        ds.az_dome_72.fill(1.0f);
        if (j.contains("light_pollution") && j["light_pollution"].is_object()) {
            const auto& lp = j["light_pollution"];
            ds.has_light_pollution = true;
            ds.viirs_bortle = std::clamp(lp.value("bortle_class", 3), 1, 9);
            ds.viirs_sqm = lp.value("estimated_sqm", 21.5);
            if (lp.contains("az_dome_72") && lp["az_dome_72"].is_array() && lp["az_dome_72"].size() == 72) {
                for (std::size_t idx = 0; idx < 72; ++idx) {
                    ds.az_dome_72[idx] = std::clamp(lp["az_dome_72"][idx].get<float>(), 0.0f, 1.0f);
                }
            }
        }
        ds.loaded = !ds.hourly.empty() || j.contains("monthly_climatology") || ds.has_light_pollution;
        if (ds.loaded) {
            out_data = std::move(ds);
            return true;
        }
    } catch (...) {
        return false;
    }
    return false;
}

void resolve_weather_at(
    const WeatherDataset& ds,
    const star_core::UtcDateTime& utc,
    int local_month,
    float manual_cloud_pct,
    star_core::WeatherForecast& out_wf,
    star_core::WeatherSourceMode& out_mode) {
    if (ds.loaded) {
        for (const auto& h : ds.hourly) {
            if (h.year == utc.year && h.month == utc.month && h.day == utc.day && h.hour == utc.hour) {
                out_wf = h;
                out_mode = star_core::WeatherSourceMode::ShortTermForecast;
                return;
            }
        }
        const int idx = std::clamp(local_month - 1, 0, 11);
        const auto& mc = ds.monthly[static_cast<std::size_t>(idx)];
        out_wf = star_core::WeatherForecast{};
        out_wf.location_name = ds.location_name;
        out_wf.month = local_month;
        out_wf.cloud_cover_pct = mc.avg_night_cloud_pct;
        out_wf.humidity_pct = mc.avg_humidity_pct;
        out_wf.temperature_c = mc.avg_temp_c;
        out_wf.dew_point_c = mc.avg_temp_c - 4.0;
        out_wf.visibility_km = 20.0;
        out_mode = star_core::WeatherSourceMode::LongTermClimatology;
        return;
    }
    out_wf = star_core::WeatherForecast{};
    out_wf.cloud_cover_pct = manual_cloud_pct;
    out_mode = star_core::WeatherSourceMode::ManualOrDefault;
}

WeatherDownloader::~WeatherDownloader() {
    if (worker.joinable()) {
        worker.join();
    }
}

void WeatherDownloader::start(double lat, double lon, const std::string& name) {
    if (running.load()) {
        return;
    }
    if (worker.joinable()) {
        worker.join();
    }
    running = true;
    completed = false;
    succeeded = false;
    has_started = true;
    progress = 0.05f;
    if (project_root.empty()) {
        project_root = find_project_root();
    }
    const std::filesystem::path out_dir = project_root / "data";
    target_json_path = (out_dir / (name + ".json")).string();
    {
        std::lock_guard<std::mutex> lk(mtx);
        log_text = "Starting weather fetch (Short-term + 3-year ERA5 Climatology)...\n";
    }
    worker = std::thread([this, lat, lon, name, out_dir]() {
        std::string sync_log;
        const bool ok = sync_weather_native(
            lat, lon, name, out_dir,
            [this](float pct, const std::string& msg) {
                progress = std::max(progress.load(), pct / 100.0f);
                std::lock_guard<std::mutex> lk(mtx);
                log_text += msg + "\n";
                if (log_text.size() > 8192) {
                    log_text.erase(0, log_text.size() - 8192);
                }
            },
            sync_log);
        {
            std::lock_guard<std::mutex> lk(mtx);
            log_text += sync_log;
            if (log_text.size() > 8192) {
                log_text.erase(0, log_text.size() - 8192);
            }
        }
        if (ok) {
            progress = 1.0f;
        }
        succeeded = ok;
        completed = true;
        running = false;
    });
}

std::string json_escape_str(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char ch : s) {
        if (ch == '\\' || ch == '"') {
            out.push_back('\\');
        }
        out.push_back(ch);
    }
    return out;
}

bool save_user_config(const std::filesystem::path& cfg_path, const AppState& s) {
    std::error_code ec;
    std::filesystem::create_directories(cfg_path.parent_path(), ec);
    std::ofstream ofs(cfg_path, std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.precision(12);
    ofs << "{\n";
    ofs << "  \"lat_deg\": " << s.lat_deg << ",\n";
    ofs << "  \"lon_deg\": " << s.lon_deg << ",\n";
    ofs << "  \"elev_m\": " << s.elev_m << ",\n";
    ofs << "  \"eye_height_m\": " << s.eye_height_m << ",\n";
    ofs << "  \"clamp_above_dem\": " << (s.clamp_above_dem ? "true" : "false") << ",\n";
    ofs << "  \"tz_offset_hours\": " << s.tz_offset_hours << ",\n";
    ofs << "  \"auto_tz\": " << (s.auto_tz ? "true" : "false") << ",\n";
    ofs << "  \"dem_path\": \"" << json_escape_str(s.dem_path_buf) << "\",\n";
    ofs << "  \"using_real_dem\": " << (s.using_real_dem ? "true" : "false") << ",\n";
    ofs << "  \"proj_mode\": " << s.proj_mode << ",\n";
    ofs << "  \"fullscreen\": " << (s.fullscreen ? "true" : "false") << ",\n";
    ofs << "  \"fov_deg\": " << s.fov_deg << ",\n";
    ofs << "  \"show_star_labels\": " << (s.show_star_labels ? "true" : "false") << ",\n";
    ofs << "  \"show_dso_labels\": " << (s.show_dso_labels ? "true" : "false") << ",\n";
    ofs << "  \"show_dso_imagery\": " << (s.show_dso_imagery ? "true" : "false") << ",\n";
    ofs << "  \"show_milkyway_panorama\": " << (s.show_milkyway_panorama ? "true" : "false") << ",\n";
    ofs << "  \"milkyway_edge_feather\": " << (s.milkyway_edge_feather ? "true" : "false") << ",\n";
    ofs << "  \"show_dss_survey\": " << (s.show_dss_survey ? "true" : "false") << ",\n";
    ofs << "  \"dso_imagery_brightness\": " << s.dso_imagery_brightness << ",\n";
    ofs << "  \"show_star_coords\": " << (s.show_star_coords ? "true" : "false") << ",\n";
    ofs << "  \"show_azimuth_ticks\": " << (s.show_azimuth_ticks ? "true" : "false") << ",\n";
    ofs << "  \"show_altaz_grid\": " << (s.show_altaz_grid ? "true" : "false") << ",\n";
    ofs << "  \"show_eq_grid\": " << (s.show_eq_grid ? "true" : "false") << ",\n";
    ofs << "  \"show_background_stars\": " << (s.show_background_stars ? "true" : "false") << ",\n";
    ofs << "  \"show_dso\": " << (s.show_dso ? "true" : "false") << ",\n";
    ofs << "  \"show_planets\": " << (s.show_planets ? "true" : "false") << ",\n";
    ofs << "  \"show_satellites\": " << (s.show_satellites ? "true" : "false") << ",\n";
    ofs << "  \"show_constellations\": " << (s.show_constellations ? "true" : "false") << ",\n";
    ofs << "  \"show_milky_way\": " << (s.show_milky_way ? "true" : "false") << ",\n";
    ofs << "  \"auto_twilight_sky\": " << (s.auto_twilight_sky ? "true" : "false") << ",\n";
    ofs << "  \"show_3d_terrain\": " << (s.show_3d_terrain ? "true" : "false") << ",\n";
    ofs << "  \"show_horizon_outline\": " << (s.show_horizon_outline ? "true" : "false") << ",\n";
    ofs << "  \"pure_sky_mode\": " << (s.pure_sky_mode ? "true" : "false") << ",\n";
    ofs << "  \"terrain_wireframe\": " << (s.terrain_wireframe ? "true" : "false") << ",\n";
    ofs << "  \"terrain_fog\": " << (s.terrain_fog ? "true" : "false") << ",\n";
    ofs << "  \"building_lights\": " << (s.building_lights ? "true" : "false") << ",\n";
    ofs << "  \"street_lights\": " << (s.street_lights ? "true" : "false") << ",\n";
    ofs << "  \"layer_vegetation\": " << (s.layer_vegetation ? "true" : "false") << ",\n";
    ofs << "  \"layer_buildings\": " << (s.layer_buildings ? "true" : "false") << ",\n";
    ofs << "  \"layer_roads\": " << (s.layer_roads ? "true" : "false") << ",\n";
    ofs << "  \"layer_water\": " << (s.layer_water ? "true" : "false") << ",\n";
    ofs << "  \"terrain_contours\": " << (s.terrain_contours ? "true" : "false") << ",\n";
    ofs << "  \"terrain_shading_mode\": " << s.terrain_shading_mode << ",\n";
    ofs << "  \"sea_level_mode\": " << (s.sea_level_mode ? "true" : "false") << ",\n";
    ofs << "  \"enable_curvature\": " << (s.enable_curvature ? "true" : "false") << ",\n";
    ofs << "  \"enable_refraction\": " << (s.enable_refraction ? "true" : "false") << ",\n";
    ofs << "  \"hide_occluded_stars\": " << (s.hide_occluded_stars ? "true" : "false") << ",\n";
    ofs << "  \"enable_cloud_mask\": " << (s.enable_cloud_mask ? "true" : "false") << ",\n";
    ofs << "  \"auto_weather_clouds\": " << (s.auto_weather_clouds ? "true" : "false") << ",\n";
    ofs << "  \"cloud_cover_pct\": " << s.cloud_cover_pct << ",\n";
    ofs << "  \"bortle_class\": " << s.bortle_class << "\n";
    ofs << "}\n";
    return ofs.good();
}

bool load_user_config(const std::filesystem::path& cfg_path, AppState& s) {
    std::ifstream ifs(cfg_path);
    if (!ifs.is_open()) {
        return false;
    }
    std::string line;
    auto parse_bool = [](const std::string& val, bool fallback) -> bool {
        if (val.find("true") != std::string::npos) return true;
        if (val.find("false") != std::string::npos) return false;
        return fallback;
    };
    while (std::getline(ifs, line)) {
        const std::size_t q0 = line.find('"');
        if (q0 == std::string::npos) continue;
        const std::size_t q1 = line.find('"', q0 + 1);
        if (q1 == std::string::npos) continue;
        const std::size_t colon = line.find(':', q1 + 1);
        if (colon == std::string::npos) continue;
        const std::string key = line.substr(q0 + 1, q1 - q0 - 1);
        std::string val = line.substr(colon + 1);
        if (!val.empty() && val.back() == '\r') val.pop_back();
        try {
            if (key == "lat_deg") s.lat_deg = std::clamp(std::stod(val), -89.9, 89.9);
            else if (key == "lon_deg") s.lon_deg = std::clamp(std::stod(val), -180.0, 180.0);
            else if (key == "elev_m") s.elev_m = std::clamp(std::stod(val), -500.0, 9000.0);
            else if (key == "eye_height_m") s.eye_height_m = std::clamp(std::stof(val), 0.2f, 500.0f);
            else if (key == "clamp_above_dem") s.clamp_above_dem = parse_bool(val, s.clamp_above_dem);
            else if (key == "tz_offset_hours") s.tz_offset_hours = std::clamp(std::stof(val), -12.0f, 14.0f);
            else if (key == "auto_tz") s.auto_tz = parse_bool(val, s.auto_tz);
            else if (key == "dem_path") {
                const std::size_t vq0 = val.find('"');
                const std::size_t vq1 = (vq0 != std::string::npos) ? val.rfind('"') : std::string::npos;
                if (vq0 != std::string::npos && vq1 != std::string::npos && vq1 > vq0) {
                    std::string raw = val.substr(vq0 + 1, vq1 - vq0 - 1);
                    std::string unesc;
                    for (std::size_t i = 0; i < raw.size(); ++i) {
                        if (raw[i] == '\\' && i + 1 < raw.size()) {
                            unesc.push_back(raw[++i]);
                        } else {
                            unesc.push_back(raw[i]);
                        }
                    }
                    std::snprintf(s.dem_path_buf, sizeof(s.dem_path_buf), "%s", unesc.c_str());
                }
            }
            else if (key == "using_real_dem") s.using_real_dem = parse_bool(val, s.using_real_dem);
            else if (key == "proj_mode") s.proj_mode = std::clamp(std::stoi(val), 0, 2);
            else if (key == "fullscreen") s.fullscreen = parse_bool(val, s.fullscreen);
            else if (key == "fov_deg") s.fov_deg = std::clamp(std::stof(val), 0.02f, 220.0f);
            else if (key == "show_star_labels") s.show_star_labels = parse_bool(val, s.show_star_labels);
            else if (key == "show_dso_labels") s.show_dso_labels = parse_bool(val, s.show_dso_labels);
            else if (key == "show_dso_imagery") s.show_dso_imagery = parse_bool(val, s.show_dso_imagery);
            else if (key == "show_milkyway_panorama") s.show_milkyway_panorama = parse_bool(val, s.show_milkyway_panorama);
            else if (key == "milkyway_edge_feather") s.milkyway_edge_feather = parse_bool(val, s.milkyway_edge_feather);
            else if (key == "show_dss_survey") s.show_dss_survey = false;
            else if (key == "dso_imagery_brightness") s.dso_imagery_brightness = std::clamp(std::stof(val), 0.1f, 3.0f);
            else if (key == "show_star_coords") s.show_star_coords = parse_bool(val, s.show_star_coords);
            else if (key == "show_azimuth_ticks") s.show_azimuth_ticks = parse_bool(val, s.show_azimuth_ticks);
            else if (key == "show_altaz_grid") s.show_altaz_grid = parse_bool(val, s.show_altaz_grid);
            else if (key == "show_eq_grid") s.show_eq_grid = parse_bool(val, s.show_eq_grid);
            else if (key == "show_background_stars") s.show_background_stars = parse_bool(val, s.show_background_stars);
            else if (key == "show_dso") s.show_dso = parse_bool(val, s.show_dso);
            else if (key == "show_planets") s.show_planets = parse_bool(val, s.show_planets);
            else if (key == "show_satellites") s.show_satellites = parse_bool(val, s.show_satellites);
            else if (key == "show_constellations") s.show_constellations = parse_bool(val, s.show_constellations);
            else if (key == "show_milky_way") s.show_milky_way = parse_bool(val, s.show_milky_way);
            else if (key == "auto_twilight_sky") s.auto_twilight_sky = parse_bool(val, s.auto_twilight_sky);
            else if (key == "show_3d_terrain") s.show_3d_terrain = parse_bool(val, s.show_3d_terrain);
            else if (key == "show_horizon_outline") s.show_horizon_outline = parse_bool(val, s.show_horizon_outline);
            else if (key == "pure_sky_mode") s.pure_sky_mode = parse_bool(val, s.pure_sky_mode);
            else if (key == "terrain_wireframe") s.terrain_wireframe = parse_bool(val, s.terrain_wireframe);
            else if (key == "terrain_fog") s.terrain_fog = parse_bool(val, s.terrain_fog);
            else if (key == "building_lights") s.building_lights = parse_bool(val, s.building_lights);
            else if (key == "street_lights") s.street_lights = parse_bool(val, s.street_lights);
            else if (key == "layer_vegetation") s.layer_vegetation = parse_bool(val, s.layer_vegetation);
            else if (key == "layer_buildings") s.layer_buildings = parse_bool(val, s.layer_buildings);
            else if (key == "layer_roads") s.layer_roads = parse_bool(val, s.layer_roads);
            else if (key == "layer_water") s.layer_water = parse_bool(val, s.layer_water);
            else if (key == "terrain_contours") s.terrain_contours = parse_bool(val, s.terrain_contours);
            else if (key == "terrain_shading_mode") s.terrain_shading_mode = std::clamp(std::stoi(val), 0, 4);
            else if (key == "sea_level_mode") s.sea_level_mode = parse_bool(val, s.sea_level_mode);
            else if (key == "enable_curvature") s.enable_curvature = parse_bool(val, s.enable_curvature);
            else if (key == "enable_refraction") s.enable_refraction = parse_bool(val, s.enable_refraction);
            else if (key == "hide_occluded_stars") s.hide_occluded_stars = parse_bool(val, s.hide_occluded_stars);
            else if (key == "enable_cloud_mask") s.enable_cloud_mask = parse_bool(val, s.enable_cloud_mask);
            else if (key == "auto_weather_clouds") s.auto_weather_clouds = parse_bool(val, s.auto_weather_clouds);
            else if (key == "cloud_cover_pct") s.cloud_cover_pct = std::clamp(std::stof(val), 0.0f, 100.0f);
            else if (key == "bortle_class") s.bortle_class = std::clamp(std::stoi(val), 1, 9);
        } catch (...) {
        }
    }
    return true;
}

std::uintmax_t compute_dir_size_bytes(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return 0;
    std::uintmax_t total = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec)) {
            total += entry.file_size(ec);
        }
    }
    return total;
}

std::uintmax_t clear_dir_contents(const std::filesystem::path& dir) {
    std::error_code ec;
    const std::uintmax_t before = compute_dir_size_bytes(dir);
    if (std::filesystem::exists(dir, ec)) {
        std::filesystem::remove_all(dir, ec);
    }
    return before;
}

std::uintmax_t compute_surface_files_bytes(const std::filesystem::path& data_dir) {
    std::error_code ec;
    if (!std::filesystem::exists(data_dir, ec)) return 0;
    std::uintmax_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(data_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string fn = entry.path().filename().string();
        if ((fn.size() > 12 && fn.compare(fn.size() - 12, 12, "_surface.bin") == 0) ||
            (fn.size() > 14 && fn.compare(fn.size() - 14, 14, "_buildings.bin") == 0)) {
            total += entry.file_size(ec);
        }
    }
    return total;
}

std::uintmax_t clear_surface_files(const std::filesystem::path& data_dir) {
    std::error_code ec;
    if (!std::filesystem::exists(data_dir, ec)) return 0;
    std::uintmax_t freed = 0;
    for (const auto& entry : std::filesystem::directory_iterator(data_dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string fn = entry.path().filename().string();
        if ((fn.size() > 12 && fn.compare(fn.size() - 12, 12, "_surface.bin") == 0) ||
            (fn.size() > 14 && fn.compare(fn.size() - 14, 14, "_buildings.bin") == 0)) {
            const auto sz = entry.file_size(ec);
            if (std::filesystem::remove(entry.path(), ec)) {
                freed += sz;
            }
        }
    }
    return freed;
}

star_core::CameraSetup build_camera_setup(const AppState& s) {
    static const star_core::SensorSpec kSensors[] = {
        {"Full Frame (36x24mm)", 36.0, 24.0, 5.9},
        {"APS-C (23.5x15.6mm)", 23.5, 15.6, 3.9},
        {"Micro 4/3 (17.3x13mm)", 17.3, 13.0, 3.7},
        {"1-inch (13.2x8.8mm)", 13.2, 8.8, 2.4},
    };
    const int idx = std::clamp(s.sensor_preset_idx, 0, 3);
    star_core::CameraSetup cam;
    cam.sensor = kSensors[idx];
    cam.focal_length_mm = static_cast<double>(std::max(8.0f, s.focal_length_mm));
    cam.aperture_f_stop = static_cast<double>(std::max(1.0f, s.aperture_f_stop));
    cam.roll_deg = static_cast<double>(s.camera_roll_deg);
    cam.portrait = s.camera_portrait;
    return cam;
}

int days_in_month(int year, int month) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        const bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        return leap ? 29 : 28;
    }
    return kDays[std::clamp(month - 1, 0, 11)];
}

int get_day_of_year(int year, int month, int day) {
    int doy = 0;
    for (int m = 1; m < month; ++m) {
        doy += days_in_month(year, m);
    }
    return doy + day;
}

void set_from_day_of_year(int year, int doy, int& out_month, int& out_day) {
    int rem = std::clamp(doy, 1, 366);
    for (int m = 1; m <= 12; ++m) {
        const int dim = days_in_month(year, m);
        if (rem <= dim || m == 12) {
            out_month = m;
            out_day = std::clamp(rem, 1, dim);
            return;
        }
        rem -= dim;
    }
}

void normalize_local_datetime(AppState& st) {
    while (st.local_second >= 60.0) {
        st.local_second -= 60.0;
        st.local_minute += 1;
    }
    while (st.local_second < 0.0) {
        st.local_second += 60.0;
        st.local_minute -= 1;
    }
    while (st.local_minute >= 60) {
        st.local_minute -= 60;
        st.local_hour += 1;
    }
    while (st.local_minute < 0) {
        st.local_minute += 60;
        st.local_hour -= 1;
    }
    while (st.local_hour >= 24) {
        st.local_hour -= 24;
        st.local_day += 1;
    }
    while (st.local_hour < 0) {
        st.local_hour += 24;
        st.local_day -= 1;
    }
    while (st.local_day > days_in_month(st.local_year, st.local_month)) {
        st.local_day -= days_in_month(st.local_year, st.local_month);
        st.local_month += 1;
        if (st.local_month > 12) {
            st.local_month = 1;
            st.local_year += 1;
        }
    }
    while (st.local_day < 1) {
        st.local_month -= 1;
        if (st.local_month < 1) {
            st.local_month = 12;
            st.local_year -= 1;
        }
        st.local_day += days_in_month(st.local_year, st.local_month);
    }
}

star_core::UtcDateTime local_to_utc(const AppState& st) {
    AppState tmp;
    tmp.local_year = st.local_year;
    tmp.local_month = st.local_month;
    tmp.local_day = st.local_day;
    tmp.local_hour = st.local_hour;
    tmp.local_minute = st.local_minute;
    tmp.local_second = st.local_second - static_cast<double>(st.tz_offset_hours) * 3600.0;
    normalize_local_datetime(tmp);
    return star_core::UtcDateTime{
        tmp.local_year, tmp.local_month, tmp.local_day,
        tmp.local_hour, tmp.local_minute, tmp.local_second};
}

void set_to_system_now(AppState& st) {
    const std::time_t now_t = std::time(nullptr);
    std::tm utc_tm{};
#ifdef _WIN32
    gmtime_s(&utc_tm, &now_t);
#else
    gmtime_r(&now_t, &utc_tm);
#endif
    st.local_year = utc_tm.tm_year + 1900;
    st.local_month = utc_tm.tm_mon + 1;
    st.local_day = utc_tm.tm_mday;
    st.local_hour = utc_tm.tm_hour;
    st.local_minute = utc_tm.tm_min;
    st.local_second = static_cast<double>(utc_tm.tm_sec) + static_cast<double>(st.tz_offset_hours) * 3600.0;
    normalize_local_datetime(st);
}

}  // namespace astro_ui
