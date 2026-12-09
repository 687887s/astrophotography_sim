#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "star_core/astro_math.hpp"
#include "star_core/photo_planner.hpp"
#include "star_core/weather_types.hpp"

#include "terrain_surface.hpp"

namespace astro_ui {

struct WeatherDataset {
    bool loaded = false;
    std::string location_name;
    double lat_deg = 0.0;
    double lon_deg = 0.0;
    std::vector<star_core::WeatherForecast> hourly;
    std::array<star_core::MonthlyClimateStats, 12> monthly{};
    bool has_light_pollution = false;
    int viirs_bortle = 3;
    double viirs_sqm = 21.5;
    std::array<float, 72> az_dome_72{};
};

bool load_weather_json(const std::string& path, WeatherDataset& out_data);
void resolve_weather_at(
    const WeatherDataset& ds,
    const star_core::UtcDateTime& utc,
    int local_month,
    float manual_cloud_pct,
    star_core::WeatherForecast& out_wf,
    star_core::WeatherSourceMode& out_mode);

struct WeatherDownloader {
    std::atomic<bool> running{false};
    std::atomic<bool> completed{false};
    std::atomic<bool> succeeded{false};
    std::atomic<bool> has_started{false};
    std::atomic<float> progress{0.0f};
    std::mutex mtx;
    std::string log_text;
    std::string target_json_path;
    std::filesystem::path project_root;
    std::thread worker;

    ~WeatherDownloader();
    void start(double lat, double lon, const std::string& name);
};

struct SelectableTarget {
    std::string id;
    std::string name;
    std::string category;
    std::string details;
    star_core::EquatorialCoord eq;
    star_core::HorizontalCoord hz;
    double horizon_alt_deg = 0.0;
    bool occluded = false;
    float mag = 0.0f;
    ImVec2 screen_pos{};
    double terrain_alt_deg = 0.0;
    double bldg_alt_deg = -90.0;
};

struct AppState {
    float yaw_deg = 160.0f;
    float pitch_deg = 22.0f;
    float fov_deg = 70.0f;
    int proj_mode = 2;  // 0: Stereographic, 1: Perspective, 2: 自適應切換 (廣角魚眼 / 放大透視)
    bool fullscreen = true;
    bool hide_ui = false;
    bool dragging = false;
    double press_mouse_x = 0.0;
    double press_mouse_y = 0.0;
    double last_mouse_x = 0.0;
    double last_mouse_y = 0.0;

    // 觀測參數（預設合歡山暗空公園）
    double lat_deg = 24.1420;
    double lon_deg = 121.2750;
    double elev_m = 3275.0;
    double roof_offset_m = 0.0;
    float eye_height_m = 1.7f;
    bool clamp_above_dem = true;

    // 細緻與長期時間系統（預設當地時間，UTC+8，預設 7 月夏夜方便直接看到銀河）
    int local_year = 2026;
    int local_month = 7;
    int local_day = 15;
    int local_hour = 22;
    int local_minute = 30;
    double local_second = 0.0;
    float tz_offset_hours = 8.0f;
    bool auto_tz = true;
    float time_speed_mult = 0.0f;  // 時間流速倍率 (負數為倒轉, 0 為暫停)
    float last_nonzero_speed = 60.0f;

    // 選取天體資訊
    bool has_selected = false;
    bool lock_selected_target = false;
    SelectableTarget selected_target;

    // 演算法與視覺化開關
    bool sea_level_mode = false;
    bool using_real_dem = false;
    char dem_path_buf[260] = "data/hehuanshan.bin";
    std::string dem_status = "Demo Synthetic Terrain (Not Real DEM)";
    std::vector<std::string> available_dems;
    int selected_dem_idx = -1;
    bool show_star_labels = false;
    bool show_dso_labels = true;
    bool show_dso_imagery = true;
    bool show_milkyway_panorama = true;
    bool milkyway_edge_feather = true;
    bool show_dss_survey = false;
    float dso_imagery_brightness = 1.0f;
    bool show_custom_plate = false;
    char custom_plate_path[260] = "";
    double custom_plate_ra_h = 0.7123;
    double custom_plate_dec_deg = 41.2688;
    float custom_plate_w_arcmin = 178.0f;
    float custom_plate_h_arcmin = 120.0f;
    float custom_plate_pa_deg = 35.0f;
    float custom_plate_alpha = 0.85f;
    bool custom_plate_additive = true;
    bool custom_plate_load_req = false;
    std::string custom_plate_status;
    bool show_star_coords = false;
    bool show_azimuth_ticks = true;
    bool show_altaz_grid = true;
    bool show_eq_grid = true;
    bool show_background_stars = true;
    bool show_dso = true;
    bool show_planets = true;
    bool show_satellites = true;
    bool show_constellations = true;
    bool show_milky_way = true;
    bool auto_twilight_sky = true;
    bool show_3d_terrain = true;
    bool show_horizon_outline = true;
    bool pure_sky_mode = false;
    bool terrain_wireframe = false;
    bool terrain_fog = true;
    bool building_lights = true;
    bool street_lights = true;
    bool layer_vegetation = true;
    bool layer_buildings = true;
    bool layer_roads = true;
    bool layer_water = true;
    bool terrain_contours = true;
    int terrain_shading_mode = 0;  // 0: Lit+Height, 1: HeightOnly, 2: NormalDebug, 3: FlatSolid
    bool enable_curvature = true;
    bool enable_refraction = true;
    bool hide_occluded_stars = true;
    bool enable_cloud_mask = false;
    bool auto_weather_clouds = true;
    float cloud_cover_pct = 35.0f;
    bool show_weather_window = false;
    std::string weather_status = "尚未載入氣象資料（使用手動雲量）";
    int bortle_class = 3;  // 1=極佳暗空 ~ 9=市區光害
    bool evf_mode = false;
    float saved_fov_deg = 95.0f;
    char search_buf[64] = "";
    bool dem_dirty = true;

    // App 內建全球 DEM 下載視窗參數
    bool show_download_window = false;
    double dl_lat_deg = 24.1420;
    double dl_lon_deg = 121.2750;
    double dl_radius_km = 15.0;
    int dl_res_idx = 0;
    char dl_name_buf[128] = "custom_dem";

    // Stage C: 攝影構圖框、焦段、NPF 快門與夜間拍攝窗口規劃
    bool show_camera_frame = false;
    int sensor_preset_idx = 0;  // 0: Full Frame, 1: APS-C, 2: M4/3, 3: 1-inch
    float focal_length_mm = 24.0f;
    float aperture_f_stop = 2.8f;
    float camera_roll_deg = 0.0f;
    bool camera_portrait = false;
    bool show_thirds_grid = true;
    int mount_mode = 0;  // 0: 固定三腳架 (Alt/Az), 1: 經緯儀追蹤 (Alt-Az GoTo), 2: 赤道儀追蹤 (EQ Mount)
    float eq_pa_deg = 0.0f;
    bool frame_track_target = true;   // 相機框是否鎖定追蹤目標天體/方向
    bool camera_follow_frame = false; // 主畫面鏡頭是否同步跟隨相機框
    star_core::EquatorialCoord mount_target_eq{17.7611, -29.0078};
    float tripod_az_deg = 180.0f;
    float tripod_alt_deg = 25.0f;
    bool show_star_trail_preview = false;
    float trail_exposure_min = 30.0f;
    bool show_planner_window = false;
    int planner_target_idx = 0;  // 0: Galactic Center, 1: Selected Target, 2: Camera Center
    float planner_min_alt_deg = 5.0f;
    star_core::NightlyWindowSummary planner_summary;
    bool planner_dirty = true;
    std::vector<star_core::MultiNightDaySummary> multi_night_summary;
    bool multi_night_dirty = true;
    std::string config_status;
    std::string cache_clean_status;
    std::string plan_export_status;
};

struct StarLabel {
    ImVec2 pos;
    std::string text;
    ImU32 color;
};

struct DsoMarker {
    ImVec2 pos;
    float radius_px = 6.0f;
    float rot_rad = 0.0f;
    float aspect_ratio = 0.65f;
    std::string id;
    std::string type;
    std::string label;
    bool show_label = false;
    bool occluded = false;
    bool has_plate_tex = false;
    float alpha = 1.0f;
};

struct PlanetDiskOverlay {
    ImVec2 pos;
    float radius_px = 0.0f;
    float rot_rad = 0.0f;
    float ring_tilt_sin = 0.0f;
    float oblateness = 0.0f;
    float alpha = 1.0f;
    std::string id;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    bool has_rings = false;
};

struct MoonOrbitOverlay {
    std::vector<ImVec2> pts;
    ImU32 color = 0x55A0C8FF;
};

std::string json_escape_str(const std::string& s);
bool save_user_config(const std::filesystem::path& cfg_path, const AppState& s);
bool load_user_config(const std::filesystem::path& cfg_path, AppState& s);
std::uintmax_t compute_dir_size_bytes(const std::filesystem::path& dir);
std::uintmax_t clear_dir_contents(const std::filesystem::path& dir);
std::uintmax_t compute_surface_files_bytes(const std::filesystem::path& data_dir);
std::uintmax_t clear_surface_files(const std::filesystem::path& data_dir);
star_core::CameraSetup build_camera_setup(const AppState& s);
int days_in_month(int year, int month);
int get_day_of_year(int year, int month, int day);
void set_from_day_of_year(int year, int doy, int& out_month, int& out_day);
void normalize_local_datetime(AppState& st);
star_core::UtcDateTime local_to_utc(const AppState& st);
void set_to_system_now(AppState& st);

}  // namespace astro_ui
