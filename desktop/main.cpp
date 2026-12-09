#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <nlohmann/json.hpp>

#include "star_core/astro_math.hpp"
#include "star_core/dem_horizon.hpp"
#include "star_core/star_catalog.hpp"
#include "star_core/weather_types.hpp"
#include "star_core/photo_planner.hpp"

#include "math_gl.hpp"
#include "app_state.hpp"
#include "ui_panels.hpp"
#include "vulkan_renderer.hpp"
#include "catalog_ephemeris.hpp"
#include "terrain_surface.hpp"
#include "native_sync.hpp"
#include "sky_imagery.hpp"

namespace {

using namespace astro_ui;
VulkanRenderer* g_vk_renderer = nullptr;

}  // namespace

int main() {
    if (!glfwInit()) {
        std::fprintf(stderr, "Failed to initialize GLFW\n");
        return 1;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);

    GLFWwindow* window = glfwCreateWindow(1280, 800, "Astrographer-sim | Vulkan + star_core", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    if (std::filesystem::exists("C:/Windows/Fonts/msjh.ttc")) {
        io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/msjh.ttc", 17.0f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
    }
    ImGui::StyleColorsDark();

    VulkanRenderer renderer;
    g_vk_renderer = &renderer;
    if (!renderer.init(window)) {
        std::fprintf(stderr, "Failed to initialize VulkanRenderer\n");
        ImGui::DestroyContext();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    AppState state;
    int windowed_x = 100;
    int windowed_y = 100;
    int windowed_w = 1280;
    int windowed_h = 800;
    bool currently_fullscreen = false;
    bool in_render_frame = false;
    bool has_pending_fullscreen = false;
    bool pending_fullscreen_val = false;
    auto apply_fullscreen_now = [&](bool enable) {
        state.fullscreen = enable;
        if (enable == currently_fullscreen) {
            return;
        }
        currently_fullscreen = enable;
        if (enable) {
            glfwGetWindowPos(window, &windowed_x, &windowed_y);
            glfwGetWindowSize(window, &windowed_w, &windowed_h);
            GLFWmonitor* mon = glfwGetPrimaryMonitor();
            const GLFWvidmode* mode = mon ? glfwGetVideoMode(mon) : nullptr;
            if (mon && mode) {
                glfwSetWindowMonitor(window, mon, 0, 0, mode->width, mode->height, mode->refreshRate);
            }
        } else {
            glfwSetWindowMonitor(
                window, nullptr,
                windowed_x, windowed_y,
                std::max(640, windowed_w), std::max(480, windowed_h),
                0);
        }
        renderer.notify_framebuffer_resized();
    };
    auto apply_fullscreen = [&](bool enable) {
        state.fullscreen = enable;
        if (in_render_frame) {
            has_pending_fullscreen = true;
            pending_fullscreen_val = enable;
            return;
        }
        apply_fullscreen_now(enable);
    };
    auto toggle_fullscreen = [&]() {
        apply_fullscreen(!state.fullscreen);
    };

    glfwSetWindowUserPointer(window, &state);
    glfwSetFramebufferSizeCallback(window, [](GLFWwindow* /*win*/, int /*w*/, int /*h*/) {
        if (g_vk_renderer) {
            g_vk_renderer->notify_framebuffer_resized();
        }
    });
    glfwSetScrollCallback(window, [](GLFWwindow* win, double /*xoffset*/, double yoffset) {
        if (ImGui::GetIO().WantCaptureMouse) {
            return;
        }
        auto* st = static_cast<AppState*>(glfwGetWindowUserPointer(win));
        const float factor = std::pow(0.84f, static_cast<float>(yoffset));
        st->fov_deg = std::clamp(st->fov_deg * factor, 0.02f, 220.0f);
        st->evf_mode = false;
    });
    bool f11_was_down = false;
    bool alt_enter_was_down = false;
    bool esc_was_down = false;
    bool h_was_down = false;

    // 預先建立明顯化天球座標網格頂點（半徑 90 km）
    constexpr float kSkyRadius = 90000.0f;
    std::vector<VertexPosColor> grid_verts;
    for (int alt = -15; alt <= 75; alt += 15) {
        const bool is_horizon = (alt == 0);
        const float r = is_horizon ? 0.35f : 0.25f;
        const float g = is_horizon ? 0.85f : 0.50f;
        const float b = is_horizon ? 1.00f : 0.85f;
        const float alpha = is_horizon ? 0.78f : (alt < 0 ? 0.10f : 0.26f);
        for (int az = 0; az < 360; az += 5) {
            const Vec3 p0 = horizontal_to_cartesian(az, alt, kSkyRadius);
            const Vec3 p1 = horizontal_to_cartesian(az + 5, alt, kSkyRadius);
            grid_verts.push_back({p0.x, p0.y, p0.z, r, g, b, alpha, 1.0f});
            grid_verts.push_back({p1.x, p1.y, p1.z, r, g, b, alpha, 1.0f});
        }
    }
    for (int az = 0; az < 360; az += 30) {
        float r = 0.25f, g = 0.50f, b = 0.85f, alpha = 0.24f;
        if (az == 0) {          // 正北主軸：醒目橘紅色
            r = 1.0f; g = 0.35f; b = 0.25f; alpha = 0.85f;
        } else if (az == 90) {  // 正東軸：亮綠色
            r = 0.30f; g = 0.90f; b = 0.45f; alpha = 0.75f;
        } else if (az == 180 || az == 270) {
            r = 0.45f; g = 0.75f; b = 1.00f; alpha = 0.60f;
        }
        for (int alt = 0; alt < 90; alt += 5) {
            const Vec3 p0 = horizontal_to_cartesian(az, alt, kSkyRadius);
            const Vec3 p1 = horizontal_to_cartesian(az, alt + 5, kSkyRadius);
            grid_verts.push_back({p0.x, p0.y, p0.z, r, g, b, alpha, 1.0f});
            grid_verts.push_back({p1.x, p1.y, p1.z, r, g, b, alpha, 1.0f});
        }
    }

    const std::filesystem::path proj_root = find_project_root();
    const std::filesystem::path data_dir = proj_root / "data";
    const std::filesystem::path user_cfg_path = data_dir / "user_config.json";
    const bool loaded_cfg = load_user_config(user_cfg_path, state);
    if (state.fullscreen) {
        apply_fullscreen(true);
    }
    state.available_dems = scan_dem_files(data_dir);

    std::vector<HygStar> hyg_stars;
    std::vector<OpenNgcDso> openngc_dsos;
    std::vector<SatElement> satellites;
    SkySpatialIndex hyg_index;
    SkySpatialIndex dso_index;
    std::vector<int> visible_hyg_cells;
    std::vector<int> visible_dso_cells;
    std::vector<std::size_t> cell_cursors;

    // 背景非同步載入大型星表與空間索引，避免阻塞啟動首幀
    std::vector<HygStar> staged_hyg;
    std::vector<OpenNgcDso> staged_dso;
    std::vector<SatElement> staged_sat;
    SkySpatialIndex staged_hyg_index;
    SkySpatialIndex staged_dso_index;
    std::atomic<bool> catalog_load_ready{false};
    bool catalog_merged = false;
    std::thread catalog_loader_thread([&]() {
        load_hyg_catalog(data_dir / "stars_hyg.bin", staged_hyg);
        const std::filesystem::path dso_bin_path = data_dir / "dso_openngc.bin";
        {
            char dso_magic[4]{};
            std::ifstream dfs(dso_bin_path, std::ios::binary);
            if (!dfs.is_open() || !dfs.read(dso_magic, 4) || std::memcmp(dso_magic, "DSO2", 4) != 0) {
                std::string dso_sync_log;
                sync_openngc_native(dso_bin_path, nullptr, dso_sync_log);
            }
        }
        load_openngc_catalog(dso_bin_path, staged_dso);
        load_satellites_bin(data_dir / "satellites_gp.bin", staged_sat);
        staged_hyg_index = build_hyg_spatial_index(staged_hyg);
        staged_dso_index = build_dso_spatial_index(staged_dso);
        catalog_load_ready.store(true, std::memory_order_release);
    });
    std::atomic<bool> sat_updating{false};
    std::atomic<bool> sat_updated{false};
    std::atomic<bool> sat_succeeded{false};
    std::atomic<bool> sat_has_started{false};
    std::atomic<float> sat_progress{0.0f};
    std::mutex sat_mtx;
    std::string sat_log_text;
    std::string sat_status_msg;

    DsoPlateManager dso_plates;
    dso_plates.init_catalog();
    HipsSurveyStreamer hips_streamer;
    MilkyWayPanorama milkyway_pano;
    uint64_t custom_plate_tex = 0;

    star_core::DemGrid dem_grid;
    SurfaceLayer surface_layer;
    SurfaceDownloader surface_dl;
    surface_dl.project_root = proj_root;
    auto sync_dem_selection = [&](const std::string& resolved_path) {
        const std::string fname = std::filesystem::path(resolved_path).filename().string();
        state.selected_dem_idx = -1;
        for (int i = 0; i < static_cast<int>(state.available_dems.size()); ++i) {
            if (state.available_dems[static_cast<std::size_t>(i)] == fname) {
                state.selected_dem_idx = i;
                break;
            }
        }
    };

    auto try_load_dem = [&](const std::string& path, bool recenter_if_outside = true) -> bool {
        star_core::DemGrid loaded;
        std::string resolved = path;
        if (!std::filesystem::exists(resolved)) {
            const std::filesystem::path alt = proj_root / path;
            if (std::filesystem::exists(alt)) {
                resolved = alt.string();
            }
        }
        if (star_core::load_dem_binary(resolved, loaded)) {
            dem_grid = std::move(loaded);
            state.using_real_dem = true;
            state.sea_level_mode = false;
            std::snprintf(state.dem_path_buf, sizeof(state.dem_path_buf), "%s", resolved.c_str());
            state.dem_status = "Real DEM: " + std::filesystem::path(resolved).filename().string();
            if (recenter_if_outside && !is_inside_dem(dem_grid, state.lat_deg, state.lon_deg)) {
                const auto [c_lat, c_lon] = get_dem_center(dem_grid);
                state.lat_deg = c_lat;
                state.lon_deg = c_lon;
            }
            if (state.auto_tz) {
                state.tz_offset_hours = std::clamp(static_cast<float>(std::round(state.lon_deg / 15.0)), -12.0f, 14.0f);
            }
            double sampled_elev = state.elev_m;
            if (star_core::sample_dem_elevation(dem_grid, state.lat_deg, state.lon_deg, sampled_elev)) {
                state.elev_m = sampled_elev;
            }
            sync_dem_selection(resolved);
            const std::filesystem::path surf_p = std::filesystem::path(resolved).parent_path() /
                (std::filesystem::path(resolved).stem().string() + "_surface.bin");
            if (std::filesystem::exists(surf_p) && load_surface_bin(surf_p.string(), surface_layer)) {
                if (state.terrain_shading_mode == 0) {
                    state.terrain_shading_mode = 4;
                }
            } else {
                surface_layer.loaded = false;
            }
            state.dem_dirty = true;
            return true;
        }
        return false;
    };

    bool dem_loaded = false;
    if (loaded_cfg && state.using_real_dem && state.dem_path_buf[0] != '\0') {
        dem_loaded = try_load_dem(state.dem_path_buf, false);
    }
    if (!dem_loaded && !try_load_dem("data/hehuanshan.bin") && !try_load_dem("data/real_dem.bin")) {
        dem_grid = create_demo_mountain_dem({state.lat_deg, state.lon_deg, state.elev_m});
        state.using_real_dem = false;
        state.dem_status = "Demo Synthetic Terrain (Not Real DEM)";
    }
    star_core::HorizonProfile horizon_profile;
    horizon_profile.azimuth_step_deg = 1.0;
    horizon_profile.max_altitude_deg.assign(360, -90.0);
    std::vector<double> bldg_horizon_bins;
    TerrainMesh terrain_mesh;

    struct DemBuildJob {
        std::atomic<bool> running{false};
        std::atomic<bool> ready{false};
        std::thread worker;
        double out_elev_m = 0.0;
        double out_roof_offset_m = 0.0;
        bool update_synthetic_grid = false;
        star_core::DemGrid out_synthetic_grid;
        star_core::HorizonProfile out_horizon;
        TerrainMesh out_mesh;
        std::vector<TerrainVertex> out_trees;
        std::vector<TerrainVertex> out_bldgs;
        std::vector<TerrainVertex> out_poles;
        std::vector<double> out_bldg_horizon;
        ~DemBuildJob() {
            if (worker.joinable()) worker.join();
        }
    } dem_job;
    DemDownloader downloader;
    downloader.project_root = proj_root;
    WeatherDataset weather_data;
    WeatherDownloader weather_dl;
    weather_dl.project_root = proj_root;
    {
        const std::filesystem::path default_weather = data_dir / "weather.json";
        if (std::filesystem::exists(default_weather) && load_weather_json(default_weather.string(), weather_data)) {
            state.weather_status = "已自動載入: " + weather_data.location_name;
            if (weather_data.has_light_pollution) {
                state.bortle_class = weather_data.viirs_bortle;
            }
        }
    }
    double prev_frame_t = glfwGetTime();
    std::vector<SelectableTarget> frame_targets;
    std::vector<VertexPosColor> star_verts;
    star_verts.reserve(14000);
    std::vector<SolarSystemBody> frame_sbodies;
    uint64_t dem_mesh_gen = 0;
    struct CubeCacheState {
        uint64_t dem_gen = 0;
        int shade_mode = -1;
        bool fog = false;
        bool bldg_lights = false;
        bool street_lights = false;
        bool l_veg = false, l_roads = false, l_water = false, l_bldg = false;
        bool sea = false, contours = false;
        float sun_alt = -999.0f, moon_alt = -999.0f, sky_r = -1.0f, sky_g = -1.0f, sky_b = -1.0f;
        bool valid = false;
    } cube_cache;
    bool pending_pick = false;
    double pick_x = 0.0;
    double pick_y = 0.0;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (!catalog_merged && catalog_load_ready.load(std::memory_order_acquire)) {
            if (catalog_loader_thread.joinable()) {
                catalog_loader_thread.join();
            }
            hyg_stars = std::move(staged_hyg);
            openngc_dsos = std::move(staged_dso);
            satellites = std::move(staged_sat);
            hyg_index = std::move(staged_hyg_index);
            dso_index = std::move(staged_dso_index);
            catalog_merged = true;
        }
        {
            const bool f11_down = (glfwGetKey(window, GLFW_KEY_F11) == GLFW_PRESS);
            const bool alt_down = (glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS);
            const bool enter_down = (glfwGetKey(window, GLFW_KEY_ENTER) == GLFW_PRESS);
            const bool alt_enter_down = alt_down && enter_down;
            const bool esc_down = (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS);
            const bool h_down = (glfwGetKey(window, GLFW_KEY_H) == GLFW_PRESS);
            if ((f11_down && !f11_was_down) || (alt_enter_down && !alt_enter_was_down)) {
                toggle_fullscreen();
            }
            if (h_down && !h_was_down && !ImGui::GetIO().WantTextInput) {
                state.hide_ui = !state.hide_ui;
            }
            if (esc_down && !esc_was_down && !ImGui::GetIO().WantTextInput) {
                glfwSetWindowShouldClose(window, GLFW_TRUE);
            }
            f11_was_down = f11_down;
            alt_enter_was_down = alt_enter_down;
            esc_was_down = esc_down;
            h_was_down = h_down;
        }
        const double now_t = glfwGetTime();
        const double dt_sec = std::clamp(now_t - prev_frame_t, 0.0, 0.1);
        prev_frame_t = now_t;

        // 時間倍速播放（支援正轉與倒轉；空白鍵快速暫停/恢復）
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space)) {
            if (std::abs(state.time_speed_mult) > 0.01f) {
                state.last_nonzero_speed = state.time_speed_mult;
                state.time_speed_mult = 0.0f;
            } else {
                state.time_speed_mult = (std::abs(state.last_nonzero_speed) > 0.01f) ? state.last_nonzero_speed : 60.0f;
            }
        }
        if (std::abs(state.time_speed_mult) > 0.01f) {
            state.local_second += dt_sec * static_cast<double>(state.time_speed_mult);
            normalize_local_datetime(state);
        }

        // 滑鼠拖曳相機與點擊選取（未點擊 ImGui 時生效）
        if (!ImGui::GetIO().WantCaptureMouse) {
            double mx = 0.0, my = 0.0;
            glfwGetCursorPos(window, &mx, &my);
            if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
                if (!state.dragging) {
                    state.press_mouse_x = mx;
                    state.press_mouse_y = my;
                } else {
                    const float dx = static_cast<float>(mx - state.last_mouse_x);
                    const float dy = static_cast<float>(my - state.last_mouse_y);
                    int cur_win_w = 0, cur_win_h = 0;
                    glfwGetWindowSize(window, &cur_win_w, &cur_win_h);
                    const float eff_h = static_cast<float>(std::max(240, cur_win_h));
                    const int active_proj_drag = (state.proj_mode == 2) ? ((state.fov_deg >= 95.0f) ? 0 : 1) : state.proj_mode;
                    const float rad_per_px = (active_proj_drag == 0)
                        ? (4.0f * std::tan(state.fov_deg * kDegToRad * 0.25f) / eff_h)
                        : (2.0f * std::tan(std::min(state.fov_deg, 115.0f) * kDegToRad * 0.5f) / eff_h);
                    const float deg_per_px = rad_per_px * (180.0f / 3.14159265f);
                    const float cos_pitch = std::max(0.15f, std::cos(state.pitch_deg * kDegToRad));
                    state.yaw_deg = std::fmod(state.yaw_deg - (dx * deg_per_px) / cos_pitch + 360.0f, 360.0f);
                    state.pitch_deg = std::clamp(state.pitch_deg + dy * deg_per_px, -89.5f, 89.5f);
                }
                state.dragging = true;
            } else {
                if (state.dragging) {
                    const double move_dist = std::hypot(mx - state.press_mouse_x, my - state.press_mouse_y);
                    if (move_dist < 5.0) {
                        pending_pick = true;
                        pick_x = mx;
                        pick_y = my;
                    }
                }
                state.dragging = false;
            }
            state.last_mouse_x = mx;
            state.last_mouse_y = my;
        } else {
            state.dragging = false;
        }

        // 檢查背景 DEM 下載是否完成，完成後自動更新清單並載入
        if (downloader.completed.exchange(false)) {
            state.available_dems = scan_dem_files(data_dir);
            if (downloader.succeeded.load()) {
                state.lat_deg = downloader.target_lat;
                state.lon_deg = downloader.target_lon;
                if (!try_load_dem(downloader.target_bin_path, false)) {
                    state.dem_status = "Downloaded but failed to read: " + downloader.target_bin_path;
                }
            } else {
                state.dem_status = "DEM download failed (see Downloader window)";
            }
        }

        // 檢查背景氣象抓取是否完成
        if (weather_dl.completed.exchange(false)) {
            if (weather_dl.succeeded.load() && load_weather_json(weather_dl.target_json_path, weather_data)) {
                state.weather_status = "已載入氣象: " + weather_data.location_name +
                    " (預報 " + std::to_string(weather_data.hourly.size()) + "h / 氣候 " +
                    std::to_string(weather_data.monthly.size()) + "月)";
                if (weather_data.has_light_pollution) {
                    state.bortle_class = weather_data.viirs_bortle;
                }
            } else {
                state.weather_status = "氣象下載或解析失敗 (請見氣象分析視窗)";
            }
        }

        if (sat_updated.exchange(false)) {
            load_satellites_bin(data_dir / "satellites_gp.bin", satellites);
            sat_status_msg = "已更新 " + std::to_string(satellites.size()) + " 顆人造衛星軌道";
        }
        if (state.custom_plate_load_req) {
            state.custom_plate_load_req = false;
            int pw = 0, ph = 0;
            std::vector<std::uint8_t> prgba;
            if (load_image_file_rgba(std::filesystem::path(state.custom_plate_path), pw, ph, prgba)) {
                if (custom_plate_tex != 0) {
                    renderer.destroy_sky_texture(custom_plate_tex);
                }
                custom_plate_tex = renderer.upload_sky_texture(pw, ph, prgba.data(), true);
                state.show_custom_plate = (custom_plate_tex != 0);
                state.custom_plate_status = "已載入影像 (" + std::to_string(pw) + "x" + std::to_string(ph) + ")";
            } else {
                state.custom_plate_status = "影像載入失敗（請確認 PNG/JPG 路徑）";
            }
        }

        // 檢查背景地表材質抓取是否完成
        if (surface_dl.completed.exchange(false)) {
            if (surface_dl.succeeded.load() && load_surface_bin(surface_dl.target_surf_path, surface_layer)) {
                state.terrain_shading_mode = 4;
                state.dem_dirty = true;
            }
        }

        if (dem_job.ready.exchange(false, std::memory_order_acquire)) {
            if (dem_job.worker.joinable()) {
                dem_job.worker.join();
            }
            if (dem_job.update_synthetic_grid) {
                dem_grid = std::move(dem_job.out_synthetic_grid);
            }
            state.elev_m = dem_job.out_elev_m;
            state.roof_offset_m = dem_job.out_roof_offset_m;
            horizon_profile = std::move(dem_job.out_horizon);
            terrain_mesh = std::move(dem_job.out_mesh);
            bldg_horizon_bins = std::move(dem_job.out_bldg_horizon);
            renderer.upload_terrain_mesh(terrain_mesh);
            renderer.upload_tree_vertices(dem_job.out_trees);
            renderer.upload_building_vertices(dem_job.out_bldgs);
            renderer.upload_pole_vertices(dem_job.out_poles);
            dem_job.out_trees.clear();
            dem_job.out_bldgs.clear();
            dem_job.out_poles.clear();
            ++dem_mesh_gen;
            state.planner_dirty = true;
            state.multi_night_dirty = true;
        }

        if (state.dem_dirty && !dem_job.running.load(std::memory_order_acquire)) {
            if (dem_job.worker.joinable()) {
                dem_job.worker.join();
            }
            state.dem_dirty = false;
            dem_job.running.store(true, std::memory_order_release);

            const double lat = state.lat_deg;
            const double lon = state.lon_deg;
            const double elev = state.elev_m;
            const float eye_h = state.eye_height_m;
            const bool clamp_dem = state.clamp_above_dem;
            const bool sea_mode = state.sea_level_mode;
            const bool real_dem = state.using_real_dem;
            const bool curv = state.enable_curvature;
            const bool refr = state.enable_refraction;
            const int shade_mode = state.terrain_shading_mode;
            const bool layer_bldg = state.layer_buildings;
            star_core::DemGrid grid_copy = dem_grid;
            SurfaceLayer surf_copy = surface_layer;

            dem_job.worker = std::thread([&dem_job, lat, lon, elev, eye_h, clamp_dem, sea_mode, real_dem, curv, refr, shade_mode, layer_bldg,
                                          grid_copy = std::move(grid_copy), surf_copy = std::move(surf_copy)]() mutable {
                double effective_ground_elev = elev;
                if (!sea_mode && real_dem) {
                    double dem_h = 0.0;
                    if (star_core::sample_dem_elevation(grid_copy, lat, lon, dem_h)) {
                        effective_ground_elev = clamp_dem ? std::max(elev, dem_h) : dem_h;
                    }
                }
                const double base_elev = effective_ground_elev;
                const double roof_off = (!sea_mode && shade_mode == 4 && layer_bldg)
                    ? sample_building_roof_height(surf_copy, lat, lon)
                    : 0.0;
                effective_ground_elev += roof_off;
                const star_core::GeoLocation job_obs{lat, lon, effective_ground_elev};
                const bool syn = (!sea_mode && !real_dem);
                if (syn) {
                    grid_copy = create_demo_mountain_dem(job_obs);
                }
                star_core::HorizonConfig cfg;
                cfg.azimuth_step_deg = 1.0;
                cfg.max_distance_m = 25000.0;
                cfg.ray_step_m = 50.0;
                cfg.observer_height_m = static_cast<double>(eye_h);
                cfg.enable_earth_curvature = curv;
                cfg.enable_refraction = refr;
                cfg.sea_level_mode = sea_mode;

                dem_job.out_elev_m = base_elev;
                dem_job.out_roof_offset_m = roof_off;
                dem_job.update_synthetic_grid = syn;
                if (syn) {
                    dem_job.out_synthetic_grid = grid_copy;
                }
                dem_job.out_horizon = star_core::compute_horizon_profile(grid_copy, job_obs, cfg);
                dem_job.out_mesh = build_terrain_mesh(
                    grid_copy, job_obs, static_cast<double>(eye_h), clamp_dem, sea_mode, curv, refr);
                dem_job.out_trees = build_tree_vertices(
                    grid_copy, surf_copy, job_obs, effective_ground_elev, static_cast<double>(eye_h), sea_mode, curv, refr);
                dem_job.out_bldgs = build_building_vertices(
                    grid_copy, surf_copy, job_obs, effective_ground_elev, static_cast<double>(eye_h), sea_mode, curv, refr);
                dem_job.out_poles = build_pole_vertices(
                    grid_copy, surf_copy, job_obs, effective_ground_elev, static_cast<double>(eye_h), sea_mode, curv, refr);
                dem_job.out_bldg_horizon = compute_building_horizon(
                    grid_copy, surf_copy, job_obs, effective_ground_elev, static_cast<double>(eye_h), sea_mode, curv, refr);

                dem_job.ready.store(true, std::memory_order_release);
                dem_job.running.store(false, std::memory_order_release);
            });
        }

        if (surface_layer.loaded && !surface_layer.cpu_rgba.empty()) {
            renderer.upload_surface_texture(surface_layer);
        }

        const star_core::GeoLocation obs{state.lat_deg, state.lon_deg, state.elev_m + state.roof_offset_m};
        const star_core::UtcDateTime utc = local_to_utc(state);

        // 雲台追蹤模式：經緯儀 (1) 與 赤道儀 (2) 在開啟鏡頭跟隨時自動跟隨 mount_target_eq
        if (state.mount_mode != 0 && state.frame_track_target && state.camera_follow_frame) {
            if (state.dragging) {
                state.mount_target_eq = star_core::horizontal_to_equatorial(
                    {static_cast<double>(state.yaw_deg), static_cast<double>(state.pitch_deg)}, obs, utc);
            } else {
                const star_core::HorizontalCoord eq_hz = star_core::equatorial_to_horizontal(state.mount_target_eq, obs, utc);
                state.yaw_deg = static_cast<float>(eq_hz.azimuth_deg);
                state.pitch_deg = std::clamp(static_cast<float>(eq_hz.altitude_deg), -85.0f, 85.0f);
            }
        }
        const double jd = star_core::compute_julian_date(utc);
        const double lst_rad = (star_core::compute_gmst_deg(jd) + obs.longitude_deg) * kDegToRad;
        const double cos_lst = std::cos(lst_rad);
        const double sin_lst = std::sin(lst_rad);
        const double lat_rad = obs.latitude_deg * kDegToRad;
        const double sin_lat = std::sin(lat_rad);
        const double cos_lat = std::cos(lat_rad);
        auto fast_unit_to_hz_pos = [&](float ux, float uy, float uz, star_core::HorizontalCoord& out_hz, Vec3& out_pos) {
            const double dx = static_cast<double>(ux);
            const double dy = static_cast<double>(uy);
            const double dz = static_cast<double>(uz);
            const double cos_d_cos_ha = dx * cos_lst + dy * sin_lst;
            const double cos_d_sin_ha = dx * sin_lst - dy * cos_lst;
            const double east = -cos_d_sin_ha;
            const double north = dz * cos_lat - cos_d_cos_ha * sin_lat;
            const double up = std::clamp(dz * sin_lat + cos_d_cos_ha * cos_lat, -1.0, 1.0);
            double az_deg = std::atan2(east, north) * (180.0 / 3.14159265358979323846);
            if (az_deg < 0.0) az_deg += 360.0;
            out_hz.azimuth_deg = az_deg;
            out_hz.altitude_deg = std::asin(up) * (180.0 / 3.14159265358979323846);
            out_pos.x = static_cast<float>(east) * kSkyRadius;
            out_pos.y = static_cast<float>(up) * kSkyRadius;
            out_pos.z = static_cast<float>(-north) * kSkyRadius;
        };

        const star_core::EquatorialCoord sun_eq = star_core::compute_sun_equatorial(jd);
        const star_core::HorizontalCoord sun_hz = star_core::equatorial_to_horizontal(sun_eq, obs, utc);
        const star_core::TwilightPhase twilight = star_core::classify_twilight(sun_hz.altitude_deg);
        const star_core::MoonState moon = star_core::compute_moon_state(jd);
        const star_core::HorizontalCoord moon_hz = star_core::equatorial_to_horizontal(moon.eq, obs, utc);
        const bool need_moons = (state.fov_deg <= 25.0f) || (state.has_selected && (state.selected_target.category == "Planetary Moon" || state.selected_target.category == "Planet"));
        frame_sbodies = (state.show_planets || (state.has_selected && (state.selected_target.category == "Planet" || state.selected_target.category == "Planetary Moon")))
            ? compute_solar_system_bodies(jd, need_moons)
            : std::vector<SolarSystemBody>{};

        // 若開啟鎖定跟隨已選天體，每幀即時計算最新位置並持續跟隨（即使落入地平面下也不會斷開）
        if (state.has_selected) {
            auto query_eff_hor = [&](double az_deg, double& t_hor, double& b_hor) {
                t_hor = state.pure_sky_mode ? -90.0 : star_core::query_horizon_altitude(horizon_profile, az_deg);
                b_hor = (!state.pure_sky_mode && state.terrain_shading_mode == 4 && state.layer_buildings)
                    ? query_building_horizon(bldg_horizon_bins, az_deg)
                    : -90.0;
                return std::max(t_hor, b_hor);
            };
            SelectableTarget& st = state.selected_target;
            if (st.id == "Sun") {
                st.eq = sun_eq;
                st.details = twilight_label(twilight);
            } else if (st.id == "Moon") {
                st.eq = moon.eq;
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Illumination: %.1f%% | Phase angle: %.1f deg", moon.illumination * 100.0, moon.phase_angle_deg);
                st.details = buf;
            } else if (st.category == "Planet" || st.category == "Planetary Moon") {
                for (const auto& b : frame_sbodies) {
                    if (b.id == st.id) {
                        st.eq = b.eq;
                        st.mag = b.mag;
                        char buf[96];
                        std::snprintf(buf, sizeof(buf), "Distance: %.3f AU | Mag %.1f", b.dist_au, b.mag);
                        st.details = buf;
                        break;
                    }
                }
            } else if (st.category == "Satellite" && st.id.rfind("SAT_", 0) == 0) {
                const uint32_t nid = static_cast<uint32_t>(std::strtoul(st.id.c_str() + 4, nullptr, 10));
                for (const SatElement& sat : satellites) {
                    if (sat.norad_id == nid) {
                        double rk = 0.0, ak = 0.0;
                        bool sunlit = false;
                        if (propagate_satellite_topo(sat, jd, obs, sun_eq, st.eq, rk, ak, sunlit)) {
                            char buf[128];
                            std::snprintf(buf, sizeof(buf), "NORAD %u | Alt %.0f km | Range %.0f km | %s",
                                sat.norad_id, ak, rk, sunlit ? "Sunlit" : "Eclipsed");
                            st.details = buf;
                            st.mag = sunlit ? 1.8f : 7.5f;
                        }
                        break;
                    }
                }
            }
            st.hz = star_core::equatorial_to_horizontal(st.eq, obs, utc);
            st.horizon_alt_deg = query_eff_hor(st.hz.azimuth_deg, st.terrain_alt_deg, st.bldg_alt_deg);
            st.occluded = st.hz.altitude_deg < st.horizon_alt_deg;

            if (state.lock_selected_target) {
                if (state.dragging) {
                    state.lock_selected_target = false;
                } else {
                    state.yaw_deg = static_cast<float>(st.hz.azimuth_deg);
                    state.pitch_deg = std::clamp(static_cast<float>(st.hz.altitude_deg), -85.0f, 85.0f);
                }
            }
        } else {
            state.lock_selected_target = false;
        }

        star_core::WeatherForecast active_wf;
        star_core::WeatherSourceMode active_wmode = star_core::WeatherSourceMode::ManualOrDefault;
        resolve_weather_at(weather_data, utc, state.local_month, state.cloud_cover_pct, active_wf, active_wmode);
        if (state.auto_weather_clouds && weather_data.loaded) {
            state.cloud_cover_pct = static_cast<float>(active_wf.cloud_cover_pct);
        }
        const double active_clarity = star_core::compute_stargazing_clarity(active_wf);
        const star_core::StargazingEvaluation sg_eval = star_core::evaluate_stargazing_condition(
            active_wf, active_wmode, sun_hz.altitude_deg, moon_hz.altitude_deg, moon.illumination);

        // 依太陽仰角調整夜空背景色
        float sky_r = 0.015f, sky_g = 0.022f, sky_b = 0.058f;
        if (state.auto_twilight_sky) {
            if (sun_hz.altitude_deg > 0.0) {
                const float k = static_cast<float>(std::clamp(sun_hz.altitude_deg / 20.0, 0.0, 1.0));
                sky_r = 0.14f + 0.16f * k;
                sky_g = 0.28f + 0.22f * k;
                sky_b = 0.52f + 0.28f * k;
            } else if (sun_hz.altitude_deg > -18.0) {
                const float k = static_cast<float>(std::clamp((sun_hz.altitude_deg + 18.0) / 18.0, 0.0, 1.0));
                sky_r = 0.015f + 0.125f * k * k;
                sky_g = 0.022f + 0.180f * k;
                sky_b = 0.058f + 0.360f * k;
            }
        }

        int fb_w = 1280, fb_h = 800;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        if (!renderer.begin_frame(fb_w, fb_h)) {
            continue;
        }

        const float aspect = (fb_h > 0) ? (static_cast<float>(fb_w) / static_cast<float>(fb_h)) : 1.6f;
        const int active_proj_mode = (state.proj_mode == 2) ? ((state.fov_deg >= 95.0f) ? 0 : 1) : state.proj_mode;
        auto query_eff_horizon_alt = [&](double az_deg) -> double {
            if (state.pure_sky_mode) return -90.0;
            const double t_hor = star_core::query_horizon_altitude(horizon_profile, az_deg);
            const double b_hor = (state.terrain_shading_mode == 4 && state.layer_buildings)
                ? query_building_horizon(bldg_horizon_bins, az_deg)
                : -90.0;
            return std::max(t_hor, b_hor);
        };
        const float stereo_scale = 1.0f / std::max(0.00005f, std::tan(state.fov_deg * kDegToRad * 0.25f));
        const Mat4 proj_sky = make_perspective(std::min(state.fov_deg, 115.0f), aspect, 2.0f, 120000.0f);
        const Mat4 proj_terrain = make_perspective(std::min(state.fov_deg, 115.0f), aspect, 0.2f, 32000.0f);
        const Vec3 look_dir = horizontal_to_cartesian(state.yaw_deg, state.pitch_deg, 1.0f);
        const Mat4 view = make_look_at({0.0f, 0.0f, 0.0f}, look_dir, {0.0f, 1.0f, 0.0f});

        auto proj_screen = [&](const Vec3& world, ImVec2& out_sp) -> bool {
            return project_to_screen(world, view, proj_sky, active_proj_mode, stereo_scale, aspect, fb_w, fb_h, out_sp);
        };

        const Vec3 sun_dir_vec = horizontal_to_cartesian(sun_hz.azimuth_deg, sun_hz.altitude_deg, 1.0f);
        const Vec3 moon_dir_vec = horizontal_to_cartesian(moon_hz.azimuth_deg, moon_hz.altitude_deg, 1.0f);
        const float tan_half_fov_sky = std::tan(std::min(state.fov_deg, 115.0f) * kDegToRad * 0.5f);

        auto fill_terrain_ubo = [&](const Mat4& proj_mat, int p_mode, float s_scale, float asp) -> TerrainUbo {
            TerrainUbo tubo{};
            std::memcpy(tubo.proj, proj_mat.m.data(), sizeof(tubo.proj));
            tubo.sky_color[0] = sky_r;
            tubo.sky_color[1] = sky_g;
            tubo.sky_color[2] = sky_b;
            tubo.sky_color[3] = terrain_mesh.min_elev_m;
            tubo.sun_dir[0] = sun_dir_vec.x;
            tubo.sun_dir[1] = sun_dir_vec.y;
            tubo.sun_dir[2] = sun_dir_vec.z;
            tubo.sun_dir[3] = static_cast<float>(sun_hz.altitude_deg);
            tubo.moon_dir[0] = moon_dir_vec.x;
            tubo.moon_dir[1] = moon_dir_vec.y;
            tubo.moon_dir[2] = moon_dir_vec.z;
            tubo.moon_dir[3] = static_cast<float>(moon_hz.altitude_deg);
            if (surface_layer.loaded && !surface_layer.cpu_rgba.empty()) {
                const double m_per_lat = 111320.0;
                const double m_per_lon = 111320.0 * std::cos(obs.latitude_deg * kDegToRad);
                tubo.surf_bounds_xz[0] = static_cast<float>((surface_layer.west - obs.longitude_deg) * m_per_lon);
                tubo.surf_bounds_xz[1] = static_cast<float>((surface_layer.east - obs.longitude_deg) * m_per_lon);
                tubo.surf_bounds_xz[2] = static_cast<float>(-(surface_layer.north - obs.latitude_deg) * m_per_lat);
                tubo.surf_bounds_xz[3] = static_cast<float>(-(surface_layer.south - obs.latitude_deg) * m_per_lat);
                tubo.flags2[2] = 1;
            } else {
                tubo.flags2[2] = 0;
            }
            tubo.scalars[0] = terrain_mesh.max_elev_m;
            tubo.scalars[1] = s_scale;
            tubo.scalars[2] = asp;
            tubo.scalars[3] = static_cast<float>(moon.illumination);
            tubo.flags0[0] = p_mode;
            tubo.flags0[1] = state.terrain_fog ? 1 : 0;
            tubo.flags0[2] = state.building_lights ? 1 : 0;
            tubo.flags0[3] = state.street_lights ? 1 : 0;
            tubo.flags1[0] = state.layer_vegetation ? 1 : 0;
            tubo.flags1[1] = state.layer_roads ? 1 : 0;
            tubo.flags1[2] = state.layer_water ? 1 : 0;
            tubo.flags1[3] = state.layer_buildings ? 1 : 0;
            tubo.flags2[0] = state.sea_level_mode ? 1 : 0;
            tubo.flags2[1] = state.terrain_contours ? 1 : 0;
            return tubo;
        };

        // Stereographic 模式下先於主 RenderPass 之前錄製 6 面 Terrain CubeMap（使用快取避免每幀重繪）
        const bool use_terrain_cubemap = (active_proj_mode == 0 && !state.terrain_wireframe);
        if (!state.pure_sky_mode && state.show_3d_terrain && !terrain_mesh.indices.empty() && use_terrain_cubemap) {
            const bool need_cube_redraw = !cube_cache.valid
                || cube_cache.dem_gen != dem_mesh_gen
                || cube_cache.shade_mode != state.terrain_shading_mode
                || cube_cache.fog != state.terrain_fog
                || cube_cache.bldg_lights != state.building_lights
                || cube_cache.street_lights != state.street_lights
                || cube_cache.l_veg != state.layer_vegetation
                || cube_cache.l_roads != state.layer_roads
                || cube_cache.l_water != state.layer_water
                || cube_cache.l_bldg != state.layer_buildings
                || cube_cache.sea != state.sea_level_mode
                || cube_cache.contours != state.terrain_contours
                || std::abs(cube_cache.sun_alt - static_cast<float>(sun_hz.altitude_deg)) > 0.15f
                || std::abs(cube_cache.moon_alt - static_cast<float>(moon_hz.altitude_deg)) > 0.25f
                || std::abs(cube_cache.sky_r - sky_r) > 0.01f
                || std::abs(cube_cache.sky_g - sky_g) > 0.01f
                || std::abs(cube_cache.sky_b - sky_b) > 0.01f;

            if (need_cube_redraw) {
                const Mat4 cube_proj = make_perspective(90.0f, 1.0f, 0.2f, 32000.0f);
                const Mat4 cube_views[6] = {
                    make_look_at({0, 0, 0}, { 1,  0,  0}, {0, -1,  0}),  // +X
                    make_look_at({0, 0, 0}, {-1,  0,  0}, {0, -1,  0}),  // -X
                    make_look_at({0, 0, 0}, { 0,  1,  0}, {0,  0,  1}),  // +Y
                    make_look_at({0, 0, 0}, { 0, -1,  0}, {0,  0, -1}),  // -Y
                    make_look_at({0, 0, 0}, { 0,  0,  1}, {0, -1,  0}),  // +Z
                    make_look_at({0, 0, 0}, { 0,  0, -1}, {0, -1,  0}),  // -Z
                };
                const TerrainUbo cube_ubo = fill_terrain_ubo(cube_proj, 1, 1.0f, 1.0f);
                renderer.render_terrain_cubemap_passes(
                    cube_ubo,
                    state.terrain_shading_mode,
                    cube_views,
                    state.terrain_wireframe,
                    state.terrain_shading_mode == 4 && state.layer_vegetation,
                    state.terrain_shading_mode == 4 && state.layer_buildings,
                    state.terrain_shading_mode == 4 && state.layer_roads);

                cube_cache = {
                    dem_mesh_gen, state.terrain_shading_mode, state.terrain_fog,
                    state.building_lights, state.street_lights,
                    state.layer_vegetation, state.layer_roads, state.layer_water, state.layer_buildings,
                    state.sea_level_mode, state.terrain_contours,
                    static_cast<float>(sun_hz.altitude_deg), static_cast<float>(moon_hz.altitude_deg),
                    sky_r, sky_g, sky_b, true};
            }
        }

        // 在開啟主 RenderPass 之前上傳天球實景貼圖至 GPU，避免於 RenderPass 中途等待佇列
        milkyway_pano.tick_upload(renderer, data_dir, state.show_milkyway_panorama);
        dso_plates.tick_upload(renderer, data_dir, state.show_dso_imagery);
        if (state.show_dss_survey) {
            hips_streamer.tick_upload(renderer, data_dir);
        }

        renderer.begin_main_render_pass(sky_r, sky_g, sky_b);

        // 0. 繪製真實方向性大氣散射天空穹頂（天頂漸層 + 晨昏散射 + 月暈）
        if (state.auto_twilight_sky) {
            SkyScatterUbo sky_ubo{};
            sky_ubo.inv_rot_c0[0] = view.m[0]; sky_ubo.inv_rot_c0[1] = view.m[4]; sky_ubo.inv_rot_c0[2] = view.m[8];
            sky_ubo.inv_rot_c1[0] = view.m[1]; sky_ubo.inv_rot_c1[1] = view.m[5]; sky_ubo.inv_rot_c1[2] = view.m[9];
            sky_ubo.inv_rot_c2[0] = view.m[2]; sky_ubo.inv_rot_c2[1] = view.m[6]; sky_ubo.inv_rot_c2[2] = view.m[10];
            sky_ubo.sun_dir[0] = sun_dir_vec.x; sky_ubo.sun_dir[1] = sun_dir_vec.y; sky_ubo.sun_dir[2] = sun_dir_vec.z;
            sky_ubo.sun_dir[3] = static_cast<float>(sun_hz.altitude_deg);
            sky_ubo.moon_dir[0] = moon_dir_vec.x; sky_ubo.moon_dir[1] = moon_dir_vec.y; sky_ubo.moon_dir[2] = moon_dir_vec.z;
            sky_ubo.moon_dir[3] = static_cast<float>(moon_hz.altitude_deg);
            sky_ubo.base_sky[0] = sky_r; sky_ubo.base_sky[1] = sky_g; sky_ubo.base_sky[2] = sky_b;
            sky_ubo.base_sky[3] = static_cast<float>(moon.illumination);
            sky_ubo.proj_mode = active_proj_mode;
            sky_ubo.stereo_scale = stereo_scale;
            sky_ubo.tan_half_fov = tan_half_fov_sky;
            sky_ubo.aspect = aspect;
            renderer.draw_sky_scatter(sky_ubo);
        }

        BasicUbo basic_ubo{};
        std::memcpy(basic_ubo.view, view.m.data(), sizeof(basic_ubo.view));
        std::memcpy(basic_ubo.proj, proj_sky.m.data(), sizeof(basic_ubo.proj));
        basic_ubo.proj_mode = active_proj_mode;
        basic_ubo.stereo_scale = stereo_scale;
        basic_ubo.aspect = aspect;

        // 1. 先繪製天球網格（地平 Alt/Az 與 赤道 RA/Dec）、柔和銀河光帶、背景繁星、星座連線與亮星
        if (state.show_altaz_grid) {
            renderer.draw_basic_lines(basic_ubo, grid_verts.data(), grid_verts.size());
        }
        if (state.show_eq_grid) {
            std::vector<VertexPosColor> eq_grid_verts;
            eq_grid_verts.reserve(2400);
            for (int dec = -75; dec <= 75; dec += 15) {
                const bool is_eq = (dec == 0);
                const float r = is_eq ? 0.95f : 0.72f;
                const float g = is_eq ? 0.56f : 0.36f;
                const float b = is_eq ? 0.32f : 0.78f;
                const float alpha = is_eq ? 0.62f : 0.22f;
                for (int ra_deg = 0; ra_deg < 360; ra_deg += 5) {
                    const star_core::HorizontalCoord h0 = star_core::equatorial_to_horizontal({ra_deg / 15.0, static_cast<double>(dec)}, obs, utc);
                    const star_core::HorizontalCoord h1 = star_core::equatorial_to_horizontal({(ra_deg + 5) / 15.0, static_cast<double>(dec)}, obs, utc);
                    const Vec3 p0 = horizontal_to_cartesian(h0.azimuth_deg, h0.altitude_deg, kSkyRadius);
                    const Vec3 p1 = horizontal_to_cartesian(h1.azimuth_deg, h1.altitude_deg, kSkyRadius);
                    eq_grid_verts.push_back({p0.x, p0.y, p0.z, r, g, b, alpha, 1.0f});
                    eq_grid_verts.push_back({p1.x, p1.y, p1.z, r, g, b, alpha, 1.0f});
                }
            }
            for (int ra_h = 0; ra_h < 24; ra_h += 2) {
                const bool is_0h = (ra_h == 0);
                const float r = is_0h ? 1.00f : 0.72f;
                const float g = is_0h ? 0.65f : 0.36f;
                const float b = is_0h ? 0.35f : 0.78f;
                const float alpha = is_0h ? 0.55f : 0.20f;
                for (int dec = -80; dec < 80; dec += 5) {
                    const star_core::HorizontalCoord h0 = star_core::equatorial_to_horizontal({static_cast<double>(ra_h), static_cast<double>(dec)}, obs, utc);
                    const star_core::HorizontalCoord h1 = star_core::equatorial_to_horizontal({static_cast<double>(ra_h), static_cast<double>(dec + 5)}, obs, utc);
                    const Vec3 p0 = horizontal_to_cartesian(h0.azimuth_deg, h0.altitude_deg, kSkyRadius);
                    const Vec3 p1 = horizontal_to_cartesian(h1.azimuth_deg, h1.altitude_deg, kSkyRadius);
                    eq_grid_verts.push_back({p0.x, p0.y, p0.z, r, g, b, alpha, 1.0f});
                    eq_grid_verts.push_back({p1.x, p1.y, p1.z, r, g, b, alpha, 1.0f});
                }
            }
            renderer.draw_basic_lines(basic_ubo, eq_grid_verts.data(), eq_grid_verts.size());
        }

        std::vector<StarLabel> star_labels;
        std::vector<DsoMarker> dso_markers;
        std::vector<PlanetDiskOverlay> planet_disks;
        std::vector<MoonOrbitOverlay> moon_orbits;
        frame_targets.clear();

        // 1a. Bortle 光害等級地平線城市輝光帶 (Skyglow Dome) 與晝夜 / FOV 自適應可見度
        const int eff_bortle = state.pure_sky_mode ? 1 : state.bortle_class;
        const float moon_dim = (moon_hz.altitude_deg > 0.0) ? static_cast<float>(moon.illumination) * 0.38f : 0.0f;
        const float bortle_darkness = std::clamp(1.12f - static_cast<float>(eff_bortle - 1) * 0.11f - moon_dim, 0.12f, 1.0f);
        const float nelm_limit = std::clamp(6.8f - static_cast<float>(eff_bortle - 1) * 0.45f - moon_dim * 2.2f, 2.2f, 6.8f);
        const float sky_night_vis = static_cast<float>(std::clamp((-sun_hz.altitude_deg - 1.0) / 11.0, 0.0, 1.0));
        const float mw_night_vis = static_cast<float>(std::clamp((-sun_hz.altitude_deg - 5.0) / 10.0, 0.0, 1.0));
        const float effective_nelm = -1.5f + (nelm_limit + 1.5f) * sky_night_vis;
        const float fov_boost = 3.2f * std::log2(70.0f / std::clamp(state.fov_deg, 0.02f, 220.0f));
        const float adaptive_nelm = std::clamp(effective_nelm + fov_boost * sky_night_vis, -1.5f, 12.8f);
        const float adaptive_dso_mag = std::clamp(8.5f + fov_boost * 1.4f - static_cast<float>(eff_bortle - 1) * 0.25f, 5.5f, 14.5f);
        const float fov_pt_scale = std::clamp(std::sqrt(70.0f / std::clamp(state.fov_deg, 0.05f, 220.0f)), 0.75f, 2.20f);
        const star_core::EquatorialCoord cam_center_eq = star_core::horizontal_to_equatorial({state.yaw_deg, state.pitch_deg}, obs, utc);
        float cam_ux = 0.0f, cam_uy = 0.0f, cam_uz = 0.0f;
        eq_to_unit_vec(cam_center_eq.ra_hours, cam_center_eq.dec_deg, cam_ux, cam_uy, cam_uz);
        const float cone_deg = (active_proj_mode == 1)
            ? std::min(179.0f, std::min(state.fov_deg, 115.0f) * std::max(1.0f, aspect) * 0.78f)
            : std::min(179.0f, state.fov_deg * std::max(1.0f, aspect) * 0.65f);
        const float cos_view_cone = (cone_deg < 140.0f) ? std::cos(cone_deg * kDegToRad) : -1.1f;
        if (!state.pure_sky_mode && (state.bortle_class >= 3 || weather_data.has_light_pollution) && sun_hz.altitude_deg < -4.0) {
            const float lp_strength = static_cast<float>(std::max(1, state.bortle_class - 1)) / 8.0f;
            const float night_k = static_cast<float>(std::clamp((-sun_hz.altitude_deg - 4.0) / 10.0, 0.0, 1.0));
            const float lp_alpha = 0.28f * lp_strength * night_k;
            // 兩段連續光害輝光帶：-20° ~ 0°（涵蓋高山低於地平線 0° 的山谷盆地）接續 0° ~ +24° 漸淡，並依 NASA VIIRS 360° 方位權重調變
            auto draw_glow_band = [&](double alt0, double alt1, float r0, float g0, float b0, float a0,
                                      float r1, float g1, float b1, float a1) {
                std::vector<VertexPosColor> glow_strip;
                glow_strip.reserve(146);
                for (int az = 0; az <= 360; az += 5) {
                    const float az_w = weather_data.has_light_pollution
                        ? (0.30f + 1.15f * weather_data.az_dome_72[static_cast<std::size_t>((az % 360) / 5)])
                        : 1.0f;
                    const Vec3 p0 = horizontal_to_cartesian(az, alt0, kSkyRadius);
                    const Vec3 p1 = horizontal_to_cartesian(az, alt1, kSkyRadius);
                    glow_strip.push_back({p0.x, p0.y, p0.z, r0, g0, b0, std::min(0.65f, a0 * az_w), 1.0f});
                    glow_strip.push_back({p1.x, p1.y, p1.z, r1, g1, b1, std::min(0.65f, a1 * az_w), 1.0f});
                }
                renderer.draw_basic_triangle_strip(basic_ubo, glow_strip.data(), glow_strip.size());
            };
            draw_glow_band(-20.0, 0.0, 0.98f, 0.50f, 0.16f, std::min(0.45f, lp_alpha * 1.25f),
                           0.95f, 0.52f, 0.18f, lp_alpha);
            draw_glow_band(0.0, 24.0, 0.95f, 0.52f, 0.18f, lp_alpha,
                           0.35f, 0.24f, 0.28f, 0.0f);
        }

        // 1a-2. Mellinger 全天銀河實景全景、DSS2 HiPS 選配串流、代表性深空實景貼圖、使用者自訂影像
        const float imagery_vis = std::clamp(sky_night_vis * bortle_darkness * state.dso_imagery_brightness, 0.0f, 1.8f);
        const float mw_zoom_fade = std::clamp((state.fov_deg - 5.0f) / 10.0f, 0.0f, 1.0f);
        if (state.show_milkyway_panorama && state.show_milky_way && imagery_vis > 0.01f && mw_zoom_fade > 0.01f) {
            milkyway_pano.draw(renderer, basic_ubo, 0.78f * imagery_vis * mw_zoom_fade, obs, utc, kSkyRadius, state.milkyway_edge_feather);
        }
        if (state.show_dss_survey && imagery_vis > 0.01f) {
            hips_streamer.update_and_draw(
                renderer, basic_ubo, data_dir,
                cam_center_eq.ra_hours, cam_center_eq.dec_deg,
                state.fov_deg, aspect, 0.72f * imagery_vis,
                obs, utc, kSkyRadius);
        }
        if (state.show_dso_imagery && imagery_vis > 0.01f) {
            BasicUbo plate_ubo = basic_ubo;
            plate_ubo.pad0 = 1.0f;  // 啟用深空實景黑階扣除與邊緣羽化
            for (const auto& pe : dso_plates.entries()) {
                if (pe.tex_id == 0) continue;
                const auto& d = pe.def;
                if (cos_view_cone > -0.95f) {
                    const double ra_r = d.ra_hours * 15.0 * kDegToRad;
                    const double dec_r = d.dec_deg * kDegToRad;
                    const float ux = static_cast<float>(std::cos(dec_r) * std::cos(ra_r));
                    const float uy = static_cast<float>(std::cos(dec_r) * std::sin(ra_r));
                    const float uz = static_cast<float>(std::sin(dec_r));
                    const float dotp = ux * cam_ux + uy * cam_uy + uz * cam_uz;
                    const float rad_margin = static_cast<float>(std::max(d.w_arcmin, d.h_arcmin) / 60.0 * kDegToRad);
                    if (dotp < std::cos(std::min(3.12f, std::acos(std::clamp(cos_view_cone, -1.0f, 1.0f)) + rad_margin))) {
                        continue;
                    }
                }
                const float side_arcmin = std::max(d.w_arcmin, d.h_arcmin) * 1.15f;
                const auto mesh = build_sky_plate_mesh(
                    d.ra_hours, d.dec_deg, side_arcmin, side_arcmin, 0.0f,
                    1.0f, 1.0f, 1.0f, imagery_vis * 0.95f, 6, obs, utc, kSkyRadius);
                renderer.draw_sky_plate_mesh(plate_ubo, pe.tex_id, mesh.data(), mesh.size(), true);
            }
        }
        if (state.show_custom_plate && custom_plate_tex != 0) {
            const auto mesh = build_sky_plate_mesh(
                state.custom_plate_ra_h, state.custom_plate_dec_deg,
                state.custom_plate_w_arcmin, state.custom_plate_h_arcmin, state.custom_plate_pa_deg,
                1.0f, 1.0f, 1.0f, state.custom_plate_alpha, 6, obs, utc, kSkyRadius);
            renderer.draw_sky_plate_mesh(basic_ubo, custom_plate_tex, mesh.data(), mesh.size(), state.custom_plate_additive);
        }

        // 1b. 繪製柔和寬帶狀銀河 (b = -12°..+12° 雙層 Triangle Strip，白天與強暮光自動隱藏)
        if (state.show_milky_way && !(state.show_milkyway_panorama && milkyway_pano.is_ready()) && mw_night_vis > 0.005f) {
            auto push_mw_strip = [&](double b_low, double b_high, float a_low, float a_high) {
                std::vector<VertexPosColor> strip;
                strip.reserve(146);
                for (int l = 0; l <= 360; l += 5) {
                    const double ld = static_cast<double>(l % 360);
                    const auto eq0 = star_core::galactic_to_equatorial(ld, b_low);
                    const auto eq1 = star_core::galactic_to_equatorial(ld, b_high);
                    const auto hz0 = star_core::equatorial_to_horizontal(eq0, obs, utc);
                    const auto hz1 = star_core::equatorial_to_horizontal(eq1, obs, utc);
                    const Vec3 p0 = horizontal_to_cartesian(hz0.azimuth_deg, hz0.altitude_deg, kSkyRadius);
                    const Vec3 p1 = horizontal_to_cartesian(hz1.azimuth_deg, hz1.altitude_deg, kSkyRadius);
                    const float dist_gc = static_cast<float>(std::min(l % 360, 360 - (l % 360))) / 180.0f;
                    const float warmth = 1.0f - 0.55f * dist_gc;
                    const float r_c = 0.55f + 0.35f * warmth;
                    const float g_c = 0.62f + 0.18f * warmth;
                    const float b_c = 0.95f - 0.15f * warmth;
                    strip.push_back({p0.x, p0.y, p0.z, r_c, g_c, b_c, a_low * (0.45f + 0.55f * warmth), 1.0f});
                    strip.push_back({p1.x, p1.y, p1.z, r_c, g_c, b_c, a_high * (0.45f + 0.55f * warmth), 1.0f});
                }
                renderer.draw_basic_triangle_strip(basic_ubo, strip.data(), strip.size());
            };
            push_mw_strip(-12.0, 0.0, 0.0f, 0.24f * bortle_darkness * mw_night_vis);
            push_mw_strip(0.0, 12.0, 0.24f * bortle_darkness * mw_night_vis, 0.0f);
        }

        // 2. 計算全天星表 + HYG 11.9萬星 / 背景繁星座標（依 FOV 自適應極限星等與點徑）
        star_verts.clear();
        if (state.show_background_stars && sky_night_vis > 0.005f) {
            if (!hyg_stars.empty() && !hyg_index.empty()) {
                query_visible_sky_cells(hyg_index, cam_ux, cam_uy, cam_uz, cos_view_cone, adaptive_nelm, visible_hyg_cells);
                cell_cursors.assign(visible_hyg_cells.size(), 0);
                std::size_t drawn_hyg = 0;
                constexpr std::size_t kMaxHygDrawn = 12000;
                const float tiers[3] = {6.5f, 9.5f, adaptive_nelm};
                for (int t = 0; t < 3 && drawn_hyg < kMaxHygDrawn; ++t) {
                    const float tier_max = std::min(tiers[t], adaptive_nelm);
                    for (std::size_t ci = 0; ci < visible_hyg_cells.size() && drawn_hyg < kMaxHygDrawn; ++ci) {
                        const auto& cell_indices = hyg_index.cells[static_cast<std::size_t>(visible_hyg_cells[ci])].indices;
                        std::size_t& cur = cell_cursors[ci];
                        while (cur < cell_indices.size() && drawn_hyg < kMaxHygDrawn) {
                            const uint32_t hi = cell_indices[cur];
                            const HygStar& s = hyg_stars[hi];
                            if (s.mag > tier_max) {
                                break;
                            }
                            ++cur;
                            if (s.mag <= 1.85f) {
                                continue;  // 最亮星由亮星骨幹表負責繪製與連線，避免重疊
                            }
                            if (cos_view_cone > -0.95f) {
                                const float dotp = s.ux * cam_ux + s.uy * cam_uy + s.uz * cam_uz;
                                if (dotp < cos_view_cone) {
                                    continue;
                                }
                            }
                            star_core::HorizontalCoord hz{};
                            Vec3 p{};
                            fast_unit_to_hz_pos(s.ux, s.uy, s.uz, hz, p);
                            const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                            const bool occluded = hz.altitude_deg < hor_alt;
                            if (occluded && state.hide_occluded_stars) {
                                continue;
                            }
                            float sr = 1.0f, sg = 1.0f, sb = 1.0f;
                            bv_to_rgb(s.bv, sr, sg, sb);
                            const float mag_fade = std::clamp((adaptive_nelm - s.mag + 1.2f) * 0.35f, 0.14f, 0.96f);
                            const float bright = mag_fade * bortle_darkness * sky_night_vis;
                            const float alpha = occluded ? (0.10f * sky_night_vis) : bright;
                            const float pt_size = std::clamp((6.2f - s.mag * 0.48f) * fov_pt_scale, 1.3f, 7.0f);
                            star_verts.push_back({p.x, p.y, p.z, sr, sg, sb, alpha, pt_size});

                            ImVec2 screen_pt;
                            if (proj_screen(p, screen_pt)) {
                                char sid[32];
                                if (s.hip > 0) {
                                    std::snprintf(sid, sizeof(sid), "HIP_%u", s.hip);
                                } else {
                                    std::snprintf(sid, sizeof(sid), "HYG_%u", hi);
                                }
                                char det[96];
                                std::snprintf(det, sizeof(det), "HYG/Hipparcos | B-V: %+.2f", s.bv);
                                frame_targets.push_back({sid, s.name, "Star", det, s.eq, hz, hor_alt, occluded, s.mag, screen_pt});
                            }
                            ++drawn_hyg;
                        }
                    }
                    if (tier_max >= adaptive_nelm) {
                        break;
                    }
                }
            } else {
                const auto& bg_stars = star_core::get_background_stars();
                star_verts.reserve(bg_stars.size() + 128);
                for (std::size_t bi = 0; bi < bg_stars.size(); ++bi) {
                    const auto& s = bg_stars[bi];
                    if (s.mag > adaptive_nelm) {
                        continue;
                    }
                    const auto hz = star_core::equatorial_to_horizontal(s.eq, obs, utc);
                    const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                    const bool occluded = hz.altitude_deg < hor_alt;
                    if (occluded && state.hide_occluded_stars) {
                        continue;
                    }
                    const Vec3 p = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
                    float sr = 1.0f, sg = 1.0f, sb = 1.0f;
                    bv_to_rgb(s.bv, sr, sg, sb);
                    const float bright = std::clamp((1.25f - (s.mag - 3.0f) * 0.25f) * bortle_darkness, 0.20f, 0.85f) * sky_night_vis;
                    const float alpha = occluded ? (0.10f * sky_night_vis) : bright;
                    const float pt_size = std::clamp((3.6f - (s.mag - 3.4f) * 0.6f) * fov_pt_scale, 1.5f, 4.5f);
                    star_verts.push_back({p.x, p.y, p.z, sr, sg, sb, alpha, pt_size});

                    ImVec2 screen_pt;
                    if (proj_screen(p, screen_pt)) {
                        char sid[32];
                        std::snprintf(sid, sizeof(sid), "BG_%zu", bi);
                        const char* sname = (s.name && s.name[0] != '\0') ? s.name : sid;
                        char det[96];
                        std::snprintf(det, sizeof(det), "Field Star | B-V: %+.2f", s.bv);
                        frame_targets.push_back({sid, sname, "Star", det, s.eq, hz, hor_alt, occluded, s.mag, screen_pt});
                    }
                }
            }
        }

        const auto& catalog = star_core::get_bright_star_catalog();
        std::vector<star_core::HorizontalCoord> cat_hz(catalog.size());
        std::vector<Vec3> cat_pos(catalog.size());
        std::vector<bool> cat_occluded(catalog.size(), false);

        for (std::size_t i = 0; i < catalog.size(); ++i) {
            const auto& s = catalog[i];
            const auto hz = star_core::equatorial_to_horizontal(s.eq, obs, utc);
            const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
            const bool occluded = hz.altitude_deg < hor_alt;
            const Vec3 p = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
            cat_hz[i] = hz;
            cat_pos[i] = p;
            cat_occluded[i] = occluded;

            if (sky_night_vis <= 0.005f || (occluded && state.hide_occluded_stars)) {
                continue;
            }

            float sr = 1.0f, sg = 1.0f, sb = 1.0f;
            bv_to_rgb(s.bv, sr, sg, sb);
            const float alpha = (occluded ? 0.22f : 1.0f) * sky_night_vis;
            const float pt_size = std::clamp(8.5f - s.mag * 1.45f, 3.2f, 11.5f);
            if (occluded) {
                star_verts.push_back({p.x, p.y, p.z, 0.85f, 0.25f, 0.25f, alpha, pt_size});
            } else {
                star_verts.push_back({p.x, p.y, p.z, sr, sg, sb, alpha, pt_size});
            }

            ImVec2 screen_pt;
            if (proj_screen(p, screen_pt)) {
                char det[96];
                std::snprintf(det, sizeof(det), "B-V color index: %+.2f", s.bv);
                frame_targets.push_back({s.name, s.name, "Star", det, s.eq, hz, hor_alt, occluded, s.mag, screen_pt});

                const float d_az = std::abs(static_cast<float>(hz.azimuth_deg) - state.yaw_deg);
                const bool near_center = (d_az < 16.0f || d_az > 344.0f) && std::abs(hz.altitude_deg - state.pitch_deg) < 14.0;
                if (state.show_star_labels && (s.mag <= 1.5f || near_center)) {
                    char label_buf[160];
                    if (state.show_star_coords && (s.mag <= 1.0f || near_center)) {
                        std::snprintf(
                            label_buf, sizeof(label_buf),
                            "%s\nAz %.1f° Alt %+.1f°\nRA %s Dec %s",
                            s.name, hz.azimuth_deg, hz.altitude_deg,
                            format_ra_hms(s.eq.ra_hours).c_str(),
                            format_dec_dms(s.eq.dec_deg).c_str());
                    } else {
                        std::snprintf(label_buf, sizeof(label_buf), "%s", s.name);
                    }
                    const int la = static_cast<int>((occluded ? 105.0f : 215.0f) * sky_night_vis);
                    const ImU32 col = occluded ? IM_COL32(210, 90, 90, la) : IM_COL32(225, 235, 255, la);
                    star_labels.push_back({ImVec2(screen_pt.x + 7.0f, screen_pt.y - 6.0f), label_buf, col});
                }
            }
        }

        // 2b. 繪製星座連線
        if (state.show_constellations && sky_night_vis > 0.005f) {
            std::vector<VertexPosColor> const_verts;
            for (const auto& cdef : star_core::get_constellations()) {
                for (const auto& seg : cdef.segments) {
                    const std::size_t a = static_cast<std::size_t>(seg.first);
                    const std::size_t b = static_cast<std::size_t>(seg.second);
                    if (a >= catalog.size() || b >= catalog.size()) {
                        continue;
                    }
                    const bool both_occ = cat_occluded[a] && cat_occluded[b];
                    if (both_occ && state.hide_occluded_stars) {
                        continue;
                    }
                    const float alpha = (both_occ ? 0.10f : 0.38f) * sky_night_vis;
                    const Vec3& pa = cat_pos[a];
                    const Vec3& pb = cat_pos[b];
                    const_verts.push_back({pa.x, pa.y, pa.z, 0.35f, 0.65f, 0.95f, alpha, 1.0f});
                    const_verts.push_back({pb.x, pb.y, pb.z, 0.35f, 0.65f, 0.95f, alpha, 1.0f});
                }
            }
            if (!const_verts.empty()) {
                renderer.draw_basic_lines(basic_ubo, const_verts.data(), const_verts.size());
            }
        }

        // 2c. 繪製深空天體 (DSO: 優先使用 OpenNGC 1.25萬筆目錄並隨 FOV 自適應顯示)
        if (state.show_dso && sky_night_vis > 0.005f) {
            const float rad_per_px_fb = (active_proj_mode == 0)
                ? (4.0f * std::tan(state.fov_deg * kDegToRad * 0.25f) / static_cast<float>(std::max(1, fb_h)))
                : (2.0f * std::tan(std::min(state.fov_deg, 115.0f) * kDegToRad * 0.5f) / static_cast<float>(std::max(1, fb_h)));
            const float deg_per_px_fb = std::max(1e-6f, rad_per_px_fb * (180.0f / 3.14159265f));
            if (!openngc_dsos.empty() && !dso_index.empty()) {
                query_visible_sky_cells(dso_index, cam_ux, cam_uy, cam_uz, cos_view_cone, adaptive_dso_mag, visible_dso_cells);
                cell_cursors.assign(visible_dso_cells.size(), 0);
                std::size_t drawn_dso = 0;
                constexpr std::size_t kMaxDsoDrawn = 180;
                const float dso_tiers[3] = {9.5f, 12.0f, adaptive_dso_mag};
                for (int t = 0; t < 3 && drawn_dso < kMaxDsoDrawn; ++t) {
                    const float tier_max = std::min(dso_tiers[t], adaptive_dso_mag);
                    for (std::size_t ci = 0; ci < visible_dso_cells.size() && drawn_dso < kMaxDsoDrawn; ++ci) {
                        const auto& cell_indices = dso_index.cells[static_cast<std::size_t>(visible_dso_cells[ci])].indices;
                        std::size_t& cur = cell_cursors[ci];
                        while (cur < cell_indices.size() && drawn_dso < kMaxDsoDrawn) {
                            const OpenNgcDso& dso = openngc_dsos[cell_indices[cur]];
                            if (dso.mag > tier_max) {
                                break;
                            }
                            ++cur;
                            if (cos_view_cone > -0.95f) {
                                const float dotp = dso.ux * cam_ux + dso.uy * cam_uy + dso.uz * cam_uz;
                                if (dotp < cos_view_cone) {
                                    continue;
                                }
                            }
                            star_core::HorizontalCoord hz{};
                            Vec3 p{};
                            fast_unit_to_hz_pos(dso.ux, dso.uy, dso.uz, hz, p);
                            const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                            const bool occluded = hz.altitude_deg < hor_alt;
                            if (occluded && state.hide_occluded_stars) {
                                continue;
                            }
                            const float pt_sz = std::clamp((4.5f + std::log2(1.0f + dso.size_arcmin) * 0.45f) * fov_pt_scale * 0.75f, 3.2f, 6.5f);
                            star_verts.push_back({p.x, p.y, p.z, 0.25f, 0.75f, 0.65f, (occluded ? 0.14f : 0.42f) * sky_night_vis, pt_sz});

                            ImVec2 sp;
                            if (proj_screen(p, sp)) {
                                char det[160];
                                std::snprintf(det, sizeof(det), "OpenNGC | Size: %.1f arcmin", dso.size_arcmin);
                                const std::string disp = (dso.name != dso.id) ? (dso.id + " " + dso.name) : dso.id;
                                frame_targets.push_back({dso.id, disp, dso.type, det, dso.eq, hz, hor_alt, occluded, dso.mag, sp});
                                const float max_dso_r = static_cast<float>(std::max(fb_w, fb_h)) * 4.0f;
                                const float r_px = std::clamp((dso.size_arcmin / 60.0f) * 0.5f / deg_per_px_fb, 5.5f, max_dso_r);
                                float rot_rad = 0.0f;
                                if (dso.pos_ang_deg >= 0.0f) {
                                    const double pa_r = static_cast<double>(dso.pos_ang_deg) * kDegToRad;
                                    const double step_deg = 0.02;
                                    const double cos_d = std::max(0.1, std::cos(dso.eq.dec_deg * kDegToRad));
                                    const star_core::EquatorialCoord tip_eq{
                                        std::fmod(dso.eq.ra_hours + (step_deg * std::sin(pa_r) / cos_d) / 15.0 + 24.0, 24.0),
                                        std::clamp(dso.eq.dec_deg + step_deg * std::cos(pa_r), -89.9, 89.9)};
                                    const auto tip_hz = star_core::equatorial_to_horizontal(tip_eq, obs, utc);
                                    const Vec3 dir_t = horizontal_to_cartesian(tip_hz.azimuth_deg, tip_hz.altitude_deg, 1.0f);
                                    const float inv_r = 1.0f / kSkyRadius;
                                    const float tx = dir_t.x - p.x * inv_r;
                                    const float ty = dir_t.y - p.y * inv_r;
                                    const float tz = dir_t.z - p.z * inv_r;
                                    const float sx_d = view.m[0] * tx + view.m[4] * ty + view.m[8] * tz;
                                    const float sy_d = -(view.m[1] * tx + view.m[5] * ty + view.m[9] * tz);
                                    if (sx_d * sx_d + sy_d * sy_d > 1e-12f) {
                                        rot_rad = std::atan2(sy_d, sx_d);
                                    }
                                }
                                const float aspect_ratio = std::clamp(
                                    ((dso.min_ax_arcmin > 0.0f) ? dso.min_ax_arcmin : (dso.size_arcmin * 0.72f)) / std::max(0.1f, dso.size_arcmin),
                                    0.15f, 1.0f);
                                const bool has_tex = [&]() {
                                    for (const auto& pe : dso_plates.entries()) {
                                        if (pe.tex_id != 0 && dso.id == pe.def.id) return true;
                                    }
                                    return false;
                                }();
                                const bool is_messier = (dso.id.size() >= 2 && dso.id[0] == 'M' && std::isdigit(static_cast<unsigned char>(dso.id[1])));
                                const bool is_major_dso = is_messier || has_tex || (dso.mag <= 5.8f && r_px >= 12.0f);
                                const bool show_lbl = (state.show_dso_labels || state.show_star_labels)
                                    && (state.fov_deg <= 6.0f
                                        ? (dso.mag <= adaptive_dso_mag - 0.8f || r_px >= 9.0f)
                                        : is_major_dso);
                                dso_markers.push_back({sp, r_px, rot_rad, aspect_ratio, dso.id, dso.type, disp, show_lbl, occluded, has_tex, (occluded ? 0.35f : 0.88f) * sky_night_vis});
                            }
                            if (!occluded) {
                                ++drawn_dso;
                            }
                        }
                    }
                    if (tier_max >= adaptive_dso_mag) {
                        break;
                    }
                }
            } else {
                for (const auto& dso : star_core::get_deep_sky_objects()) {
                    const auto hz = star_core::equatorial_to_horizontal(dso.eq, obs, utc);
                    const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                    const bool occluded = hz.altitude_deg < hor_alt;
                    if (occluded && state.hide_occluded_stars) {
                        continue;
                    }
                    const Vec3 p = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
                    star_verts.push_back({p.x, p.y, p.z, 0.30f, 0.95f, 0.78f, (occluded ? 0.22f : 0.90f) * sky_night_vis, 8.5f});

                    ImVec2 sp;
                    if (proj_screen(p, sp)) {
                        char det[160];
                        std::snprintf(det, sizeof(det), "Size: %.1f arcmin\n%s", dso.size_arcmin, dso.description);
                        frame_targets.push_back({dso.id, std::string(dso.id) + " " + dso.name, dso.type, det, dso.eq, hz, hor_alt, occluded, dso.mag, sp});
                        const float max_dso_r = static_cast<float>(std::max(fb_w, fb_h)) * 4.0f;
                        const float r_px = std::clamp((dso.size_arcmin / 60.0f) * 0.5f / deg_per_px_fb, 6.0f, max_dso_r);
                        const bool show_lbl = (state.show_dso_labels || state.show_star_labels);
                        dso_markers.push_back({sp, r_px, 0.0f, 0.65f, dso.id, dso.type, std::string(dso.id) + " " + dso.name, show_lbl, occluded, false, (occluded ? 0.35f : 0.90f) * sky_night_vis});
                    }
                }
            }

            // 以 Vulkan 3D 線段於地形/建物之前繪製未遮蔽 DSO 符號，確保 100% 像素級深度遮擋
            if (state.hide_occluded_stars && !dso_markers.empty()) {
                std::vector<VertexPosColor> dso_line_verts;
                dso_line_verts.reserve(dso_markers.size() * 48);
                auto add_eq_dso_shape = [&](const star_core::EquatorialCoord& eq, float size_arcmin, float min_ax_arcmin, float pos_ang_deg,
                                            const std::string& type, float alpha) {
                    const auto hz = star_core::equatorial_to_horizontal(eq, obs, utc);
                    const Vec3 c = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
                    const double dec_r = eq.dec_deg * kDegToRad;
                    const double pa_r = (pos_ang_deg >= 0.0f) ? (static_cast<double>(pos_ang_deg) * kDegToRad) : 0.0;
                    const double cos_d = std::max(0.1, std::cos(dec_r));
                    const double step = 0.02;
                    const star_core::EquatorialCoord n_eq{
                        std::fmod(eq.ra_hours + (step * std::sin(pa_r) / cos_d) / 15.0 + 24.0, 24.0),
                        std::clamp(eq.dec_deg + step * std::cos(pa_r), -89.9, 89.9)};
                    const star_core::EquatorialCoord e_eq{
                        std::fmod(eq.ra_hours + (step * std::cos(pa_r) / cos_d) / 15.0 + 24.0, 24.0),
                        std::clamp(eq.dec_deg - step * std::sin(pa_r), -89.9, 89.9)};
                    const auto n_hz = star_core::equatorial_to_horizontal(n_eq, obs, utc);
                    const auto e_hz = star_core::equatorial_to_horizontal(e_eq, obs, utc);
                    const Vec3 pn = horizontal_to_cartesian(n_hz.azimuth_deg, n_hz.altitude_deg, kSkyRadius);
                    const Vec3 pe = horizontal_to_cartesian(e_hz.azimuth_deg, e_hz.altitude_deg, kSkyRadius);
                    Vec3 vn{pn.x - c.x, pn.y - c.y, pn.z - c.z};
                    Vec3 ve{pe.x - c.x, pe.y - c.y, pe.z - c.z};
                    const float ln = std::sqrt(vn.x * vn.x + vn.y * vn.y + vn.z * vn.z);
                    const float le = std::sqrt(ve.x * ve.x + ve.y * ve.y + ve.z * ve.z);
                    if (ln < 1e-6f || le < 1e-6f) return;
                    vn.x /= ln; vn.y /= ln; vn.z /= ln;
                    ve.x /= le; ve.y /= le; ve.z /= le;

                    const float ang_r = std::max(5.5f * rad_per_px_fb, (size_arcmin / 60.0f) * 0.5f * kDegToRad) * kSkyRadius;
                    const bool is_gcl = (type.find("GCl") != std::string::npos || type.find("Globular") != std::string::npos);
                    const bool is_ocl = (type.find("OCl") != std::string::npos || type.find("Cl+N") != std::string::npos ||
                                         type.find("Cluster") != std::string::npos || type == "*" || type == "Ass");
                    const bool is_gal = (type == "G" || type == "Gx" || type == "GPair" || type == "GGroup" ||
                                         type.find("Galaxy") != std::string::npos);

                    if (is_gcl) {
                        const float cr = 1.0f, cg = 0.84f, cb = 0.37f, ca = alpha * 0.65f;
                        constexpr int kSeg = 20;
                        for (int k = 0; k < kSeg; ++k) {
                            const float a0 = (static_cast<float>(k) / kSeg) * 6.2831853f;
                            const float a1 = (static_cast<float>(k + 1) / kSeg) * 6.2831853f;
                            const Vec3 p0{c.x + ang_r * (std::cos(a0) * ve.x + std::sin(a0) * vn.x), c.y + ang_r * (std::cos(a0) * ve.y + std::sin(a0) * vn.y), c.z + ang_r * (std::cos(a0) * ve.z + std::sin(a0) * vn.z)};
                            const Vec3 p1{c.x + ang_r * (std::cos(a1) * ve.x + std::sin(a1) * vn.x), c.y + ang_r * (std::cos(a1) * ve.y + std::sin(a1) * vn.y), c.z + ang_r * (std::cos(a1) * ve.z + std::sin(a1) * vn.z)};
                            dso_line_verts.push_back({p0.x, p0.y, p0.z, cr, cg, cb, ca, 1.0f});
                            dso_line_verts.push_back({p1.x, p1.y, p1.z, cr, cg, cb, ca, 1.0f});
                        }
                        dso_line_verts.push_back({c.x - ang_r * ve.x, c.y - ang_r * ve.y, c.z - ang_r * ve.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c.x + ang_r * ve.x, c.y + ang_r * ve.y, c.z + ang_r * ve.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c.x - ang_r * vn.x, c.y - ang_r * vn.y, c.z - ang_r * vn.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c.x + ang_r * vn.x, c.y + ang_r * vn.y, c.z + ang_r * vn.z, cr, cg, cb, ca, 1.0f});
                    } else if (is_ocl) {
                        const float cr = 1.0f, cg = 0.92f, cb = 0.43f, ca = alpha * 0.65f;
                        constexpr int kDash = 12;
                        for (int k = 0; k < kDash; ++k) {
                            const float a0 = (static_cast<float>(k) / kDash) * 6.2831853f;
                            const float a1 = ((static_cast<float>(k) + 0.55f) / kDash) * 6.2831853f;
                            const Vec3 p0{c.x + ang_r * (std::cos(a0) * ve.x + std::sin(a0) * vn.x), c.y + ang_r * (std::cos(a0) * ve.y + std::sin(a0) * vn.y), c.z + ang_r * (std::cos(a0) * ve.z + std::sin(a0) * vn.z)};
                            const Vec3 p1{c.x + ang_r * (std::cos(a1) * ve.x + std::sin(a1) * vn.x), c.y + ang_r * (std::cos(a1) * ve.y + std::sin(a1) * vn.y), c.z + ang_r * (std::cos(a1) * ve.z + std::sin(a1) * vn.z)};
                            dso_line_verts.push_back({p0.x, p0.y, p0.z, cr, cg, cb, ca, 1.0f});
                            dso_line_verts.push_back({p1.x, p1.y, p1.z, cr, cg, cb, ca, 1.0f});
                        }
                    } else if (is_gal) {
                        const float cr = 1.0f, cg = 0.51f, cb = 0.45f, ca = alpha * 0.65f;
                        const float ar = std::clamp(((min_ax_arcmin > 0.0f) ? min_ax_arcmin : (size_arcmin * 0.72f)) / std::max(0.1f, size_arcmin), 0.15f, 1.0f);
                        const float ry = std::max(3.5f * rad_per_px_fb * kSkyRadius, ang_r * ar);
                        constexpr int kSeg = 20;
                        for (int k = 0; k < kSeg; ++k) {
                            const float a0 = (static_cast<float>(k) / kSeg) * 6.2831853f;
                            const float a1 = (static_cast<float>(k + 1) / kSeg) * 6.2831853f;
                            const Vec3 p0{c.x + ang_r * std::cos(a0) * vn.x + ry * std::sin(a0) * ve.x, c.y + ang_r * std::cos(a0) * vn.y + ry * std::sin(a0) * ve.y, c.z + ang_r * std::cos(a0) * vn.z + ry * std::sin(a0) * ve.z};
                            const Vec3 p1{c.x + ang_r * std::cos(a1) * vn.x + ry * std::sin(a1) * ve.x, c.y + ang_r * std::cos(a1) * vn.y + ry * std::sin(a1) * ve.y, c.z + ang_r * std::cos(a1) * vn.z + ry * std::sin(a1) * ve.z};
                            dso_line_verts.push_back({p0.x, p0.y, p0.z, cr, cg, cb, ca, 1.0f});
                            dso_line_verts.push_back({p1.x, p1.y, p1.z, cr, cg, cb, ca, 1.0f});
                        }
                    } else {
                        const float cr = 0.37f, cg = 0.94f, cb = 0.78f, ca = alpha * 0.65f;
                        const Vec3 c0{c.x - ang_r * ve.x - ang_r * vn.x, c.y - ang_r * ve.y - ang_r * vn.y, c.z - ang_r * ve.z - ang_r * vn.z};
                        const Vec3 c1{c.x + ang_r * ve.x - ang_r * vn.x, c.y + ang_r * ve.y - ang_r * vn.y, c.z + ang_r * ve.z - ang_r * vn.z};
                        const Vec3 c2{c.x + ang_r * ve.x + ang_r * vn.x, c.y + ang_r * ve.y + ang_r * vn.y, c.z + ang_r * ve.z + ang_r * vn.z};
                        const Vec3 c3{c.x - ang_r * ve.x + ang_r * vn.x, c.y - ang_r * ve.y + ang_r * vn.y, c.z - ang_r * ve.z + ang_r * vn.z};
                        dso_line_verts.push_back({c0.x, c0.y, c0.z, cr, cg, cb, ca, 1.0f}); dso_line_verts.push_back({c1.x, c1.y, c1.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c1.x, c1.y, c1.z, cr, cg, cb, ca, 1.0f}); dso_line_verts.push_back({c2.x, c2.y, c2.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c2.x, c2.y, c2.z, cr, cg, cb, ca, 1.0f}); dso_line_verts.push_back({c3.x, c3.y, c3.z, cr, cg, cb, ca, 1.0f});
                        dso_line_verts.push_back({c3.x, c3.y, c3.z, cr, cg, cb, ca, 1.0f}); dso_line_verts.push_back({c0.x, c0.y, c0.z, cr, cg, cb, ca, 1.0f});
                    }
                };
                for (const auto& t : frame_targets) {
                    if (t.category == "Solar System" || t.category == "Satellite" || t.category == "Galactic Core" || t.id == "GC") continue;
                    bool matched = false;
                    for (const auto& m : dso_markers) {
                        if (m.id == t.id) {
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) continue;
                    float sz_am = 10.0f, min_ax = 0.0f, pa = -1.0f;
                    if (!openngc_dsos.empty()) {
                        for (const auto& d : openngc_dsos) {
                            if (d.id == t.id) { sz_am = d.size_arcmin; min_ax = d.min_ax_arcmin; pa = d.pos_ang_deg; break; }
                        }
                    }
                    add_eq_dso_shape(t.eq, sz_am, min_ax, pa, t.category, 0.88f * sky_night_vis);
                }
                if (!dso_line_verts.empty()) {
                    renderer.draw_basic_lines(basic_ubo, dso_line_verts.data(), dso_line_verts.size());
                }
            }
        }

        {
            const auto gc_eq = star_core::galactic_to_equatorial(0.0, 0.0);
            const auto gc_hz = star_core::equatorial_to_horizontal(gc_eq, obs, utc);
            const double gc_hor = query_eff_horizon_alt(gc_hz.azimuth_deg);
            const bool gc_occ = gc_hz.altitude_deg < gc_hor;
            if (mw_night_vis > 0.005f && !(gc_occ && state.hide_occluded_stars)) {
                const Vec3 p_gc = horizontal_to_cartesian(gc_hz.azimuth_deg, gc_hz.altitude_deg, kSkyRadius);
                ImVec2 sp;
                if (proj_screen(p_gc, sp)) {
                    frame_targets.push_back({"GC", "Galactic Center", "Galactic Core", "Core of the Milky Way (Sagittarius A*).", gc_eq, gc_hz, gc_hor, gc_occ, 0.0f, sp});
                }
            }

            // 2d. 太陽系七大行星與主要行星衛星 (火衛、木衛一~四、土衛一~八、天衛一~五、海衛一)
            if (state.show_planets) {
                const float rad_per_px_planet = (active_proj_mode == 0)
                    ? (4.0f * std::tan(state.fov_deg * kDegToRad * 0.25f) / static_cast<float>(std::max(1, fb_h)))
                    : (2.0f * std::tan(std::min(state.fov_deg, 115.0f) * kDegToRad * 0.5f) / static_cast<float>(std::max(1, fb_h)));
                for (const SolarSystemBody& b : frame_sbodies) {
                    const bool is_moon = (b.type == "Planetary Moon");
                    const float vis_k = is_moon ? sky_night_vis : std::max(sky_night_vis, (b.mag < -2.0f ? 0.35f : 0.0f));
                    if (vis_k <= 0.005f) {
                        continue;
                    }
                    const auto hz = star_core::equatorial_to_horizontal(b.eq, obs, utc);
                    const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                    const bool occ = hz.altitude_deg < hor_alt;
                    if (occ && state.hide_occluded_stars) {
                        continue;
                    }
                    const Vec3 p = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
                    float radius_px = 0.0f;
                    float rot_rad = 0.0f;
                    float ring_tilt_sin = 0.0f;
                    if (!is_moon && b.radius_km > 0.0 && b.dist_au > 0.0) {
                        const double ang_rad = b.radius_km / (b.dist_au * 149597870.7);
                        radius_px = static_cast<float>(ang_rad / std::max(1e-7f, rad_per_px_planet));
                    }
                    if (radius_px < 3.5f) {
                        const float pt_sz = is_moon
                            ? std::clamp(4.0f * fov_pt_scale, 2.5f, 5.5f)
                            : std::clamp((10.5f - b.mag * 0.55f) * fov_pt_scale, 6.0f, 13.0f);
                        star_verts.push_back({p.x, p.y, p.z, b.r, b.g, b.b, (occ ? 0.25f : 1.0f) * vis_k, pt_sz});
                    }
                    ImVec2 sp;
                    const bool on_screen = proj_screen(p, sp);
                    if (!is_moon && radius_px >= 2.0f && on_screen) {
                        const double ra_r = b.eq.ra_hours * 15.0 * kDegToRad;
                        const double dec_r = b.eq.dec_deg * kDegToRad;
                        const double vx = std::cos(dec_r) * std::cos(ra_r);
                        const double vy = std::cos(dec_r) * std::sin(ra_r);
                        const double vz = std::sin(dec_r);
                        const double a0 = b.pole_ra_deg * kDegToRad;
                        const double d0 = b.pole_dec_deg * kDegToRad;
                        const double nx = std::cos(d0) * std::cos(a0);
                        const double ny = std::cos(d0) * std::sin(a0);
                        const double nz = std::sin(d0);
                        ring_tilt_sin = static_cast<float>(std::clamp(-(vx * nx + vy * ny + vz * nz), -1.0, 1.0));
                        double ex = ny * vz - nz * vy;
                        double ey = nz * vx - nx * vz;
                        double ez = nx * vy - ny * vx;
                        const double elen = std::sqrt(ex * ex + ey * ey + ez * ez);
                        if (elen > 1e-9) {
                            ex /= elen; ey /= elen; ez /= elen;
                            constexpr double kStep = 0.0004;
                            const double tx_e = vx + kStep * ex;
                            const double ty_e = vy + kStep * ey;
                            const double tz_e = vz + kStep * ez;
                            double tip_ra = std::atan2(ty_e, tx_e) * (12.0 / 3.14159265358979323846);
                            if (tip_ra < 0.0) tip_ra += 24.0;
                            const double tip_dec = std::clamp(
                                std::atan2(tz_e, std::sqrt(tx_e * tx_e + ty_e * ty_e)) * (180.0 / 3.14159265358979323846),
                                -89.9, 89.9);
                            const auto tip_hz = star_core::equatorial_to_horizontal({tip_ra, tip_dec}, obs, utc);
                            const Vec3 dir_t = horizontal_to_cartesian(tip_hz.azimuth_deg, tip_hz.altitude_deg, 1.0f);
                            const float inv_r = 1.0f / kSkyRadius;
                            const float tx = dir_t.x - p.x * inv_r;
                            const float ty = dir_t.y - p.y * inv_r;
                            const float tz = dir_t.z - p.z * inv_r;
                            const float sx_d = view.m[0] * tx + view.m[4] * ty + view.m[8] * tz;
                            const float sy_d = -(view.m[1] * tx + view.m[5] * ty + view.m[9] * tz);
                            if (sx_d * sx_d + sy_d * sy_d > 1e-14f) {
                                rot_rad = std::atan2(sy_d, sx_d);
                            }
                        }
                        planet_disks.push_back({
                            sp, radius_px, rot_rad, ring_tilt_sin, b.oblateness,
                            (occ ? 0.30f : 1.0f) * vis_k, b.id, b.r, b.g, b.b, b.has_rings});

                        if (state.fov_deg <= 8.0f && (b.id == "Saturn" || b.id == "Jupiter" || b.id == "Mars" || b.id == "Uranus" || b.id == "Neptune")) {
                            const auto loops = compute_moon_orbit_loops(b.id, jd, 72);
                            const ImU32 orb_col = (b.id == "Saturn") ? IM_COL32(235, 200, 145, static_cast<int>(75.0f * vis_k))
                                : (b.id == "Jupiter") ? IM_COL32(215, 225, 255, static_cast<int>(75.0f * vis_k))
                                : IM_COL32(165, 210, 240, static_cast<int>(65.0f * vis_k));
                            for (const auto& lp : loops) {
                                MoonOrbitOverlay ov;
                                ov.color = orb_col;
                                ov.pts.reserve(lp.eq_pts.size());
                                for (const auto& eqp : lp.eq_pts) {
                                    const auto lhz = star_core::equatorial_to_horizontal(eqp, obs, utc);
                                    const Vec3 lp3 = horizontal_to_cartesian(lhz.azimuth_deg, lhz.altitude_deg, kSkyRadius);
                                    ImVec2 lsp;
                                    if (proj_screen(lp3, lsp)) {
                                        ov.pts.push_back(lsp);
                                    } else {
                                        if (ov.pts.size() >= 2) {
                                            moon_orbits.push_back(std::move(ov));
                                        }
                                        ov = MoonOrbitOverlay{};
                                        ov.color = orb_col;
                                    }
                                }
                                if (ov.pts.size() >= 2) {
                                    moon_orbits.push_back(std::move(ov));
                                }
                            }
                        }
                    }
                    if (on_screen) {
                        char det[128];
                        std::snprintf(det, sizeof(det), "Distance: %.3f AU | Mag %.1f", b.dist_au, b.mag);
                        frame_targets.push_back({b.id, b.name, b.type, det, b.eq, hz, hor_alt, occ, b.mag, sp});
                        if (state.show_star_labels) {
                            const int pa = static_cast<int>((occ ? 100.0f : 235.0f) * vis_k);
                            star_labels.push_back({ImVec2(sp.x + 8.0f, sp.y - 6.0f), b.name, IM_COL32(255, 225, 140, pa)});
                        }
                    }
                }
            }

            // 2e. 人造衛星 (CelesTrak GP 軌道即時推算，夜間受陽光照射者高亮顯示)
            if (state.show_satellites && !satellites.empty() && sky_night_vis > 0.005f) {
                for (const SatElement& sat : satellites) {
                    star_core::EquatorialCoord sat_eq{};
                    double range_km = 0.0, alt_km = 0.0;
                    bool sunlit = false;
                    if (!propagate_satellite_topo(sat, jd, obs, sun_eq, sat_eq, range_km, alt_km, sunlit)) {
                        continue;
                    }
                    const auto hz = star_core::equatorial_to_horizontal(sat_eq, obs, utc);
                    if (hz.altitude_deg < -3.0) {
                        continue;
                    }
                    const double hor_alt = query_eff_horizon_alt(hz.azimuth_deg);
                    const bool occ = hz.altitude_deg < hor_alt;
                    if (occ && state.hide_occluded_stars) {
                        continue;
                    }
                    if (!sunlit && state.fov_deg > 45.0f) {
                        continue;
                    }
                    const Vec3 p = horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius);
                    const float alpha = (sunlit ? 0.95f : 0.25f) * (occ ? 0.22f : 1.0f) * sky_night_vis;
                    const float pt_sz = sunlit ? std::clamp(6.2f * fov_pt_scale, 4.5f, 8.5f) : 3.2f;
                    star_verts.push_back({p.x, p.y, p.z, 0.35f, 0.95f, 1.00f, alpha, pt_sz});
                    ImVec2 sp;
                    if (proj_screen(p, sp)) {
                        char sid[32];
                        std::snprintf(sid, sizeof(sid), "SAT_%u", sat.norad_id);
                        char det[128];
                        std::snprintf(det, sizeof(det), "NORAD %u | Alt %.0f km | Range %.0f km | %s",
                            sat.norad_id, alt_km, range_km, sunlit ? "Sunlit" : "Eclipsed");
                        const float est_mag = sunlit ? 1.8f : 7.5f;
                        frame_targets.push_back({sid, sat.name, "Satellite", det, sat_eq, hz, hor_alt, occ, est_mag, sp});
                        if (state.show_star_labels && sunlit) {
                            const int sa = static_cast<int>((occ ? 90.0f : 225.0f) * sky_night_vis);
                            star_labels.push_back({ImVec2(sp.x + 7.0f, sp.y - 6.0f), sat.name, IM_COL32(110, 245, 255, sa)});
                        }
                    }
                }
            }

            // 太陽
            const double sun_hor = query_eff_horizon_alt(sun_hz.azimuth_deg);
            const bool sun_occ = sun_hz.altitude_deg < sun_hor;
            if (!(sun_occ && state.hide_occluded_stars)) {
                const Vec3 p_sun = horizontal_to_cartesian(sun_hz.azimuth_deg, sun_hz.altitude_deg, kSkyRadius);
                star_verts.push_back({p_sun.x, p_sun.y, p_sun.z, 1.0f, 0.92f, 0.30f, sun_occ ? 0.25f : 1.0f, 16.0f});
                ImVec2 sp;
                if (proj_screen(p_sun, sp)) {
                    frame_targets.push_back({"Sun", "Sun", "Solar System", twilight_label(twilight), sun_eq, sun_hz, sun_hor, sun_occ, -26.7f, sp});
                    if (state.show_star_labels) {
                        char buf[64];
                        std::snprintf(buf, sizeof(buf), "Sun (Alt %+.1f°)", sun_hz.altitude_deg);
                        star_labels.push_back({ImVec2(sp.x + 10.0f, sp.y - 6.0f), buf, IM_COL32(255, 235, 100, sun_occ ? 100 : 245)});
                    }
                }
            }

            // 月球 (由獨立 MoonDisc Vulkan Shader 渲染真實圓盤、月相陰影與地球照)
            const double moon_hor = query_eff_horizon_alt(moon_hz.azimuth_deg);
            const bool moon_occ = moon_hz.altitude_deg < moon_hor;
            if (!(moon_occ && state.hide_occluded_stars)) {
                const Vec3 p_moon = horizontal_to_cartesian(moon_hz.azimuth_deg, moon_hz.altitude_deg, kSkyRadius);
                ImVec2 sp;
                if (proj_screen(p_moon, sp)) {
                    char det[96];
                    std::snprintf(det, sizeof(det), "Illumination: %.1f%% (Phase angle %.1f deg)", moon.illumination * 100.0, moon.phase_angle_deg);
                    frame_targets.push_back({"Moon", "Moon", "Solar System", det, moon.eq, moon_hz, moon_hor, moon_occ, -12.7f, sp});
                    if (state.show_star_labels) {
                        char buf[80];
                        std::snprintf(buf, sizeof(buf), "Moon (%.0f%% | Alt %+.1f°)", moon.illumination * 100.0, moon_hz.altitude_deg);
                        star_labels.push_back({ImVec2(sp.x + 10.0f, sp.y - 6.0f), buf, IM_COL32(225, 235, 255, moon_occ ? 100 : 245)});
                    }
                }
            }
        }

        // 若有待處理滑鼠點擊，尋找最近的天體
        if (pending_pick) {
            pending_pick = false;
            float best_d2 = 26.0f * 26.0f;
            int best_idx = -1;
            for (int i = 0; i < static_cast<int>(frame_targets.size()); ++i) {
                const float dx = frame_targets[static_cast<std::size_t>(i)].screen_pos.x - static_cast<float>(pick_x);
                const float dy = frame_targets[static_cast<std::size_t>(i)].screen_pos.y - static_cast<float>(pick_y);
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_idx = i;
                }
            }
            if (best_idx >= 0) {
                state.has_selected = true;
                state.lock_selected_target = false;
                state.selected_target = frame_targets[static_cast<std::size_t>(best_idx)];
            } else {
                state.has_selected = false;
                state.lock_selected_target = false;
            }
        }

        // 同步更新已選天體的即時螢幕投影座標（即使落入地平面下也保持選取狀態與準星位置）
        if (state.has_selected) {
            const Vec3 sel_p = horizontal_to_cartesian(state.selected_target.hz.azimuth_deg, state.selected_target.hz.altitude_deg, kSkyRadius);
            ImVec2 sel_sp(-10000.0f, -10000.0f);
            if (proj_screen(sel_p, sel_sp)) {
                state.selected_target.screen_pos = sel_sp;
            } else {
                state.selected_target.screen_pos = ImVec2(-10000.0f, -10000.0f);
            }
        }

        if (!star_verts.empty()) {
            renderer.draw_basic_points(basic_ubo, star_verts.data(), star_verts.size());
        }

        // 2.3 繪製擬真月相圓盤（真實明暗交界線 + 地球照）
        {
            const double moon_hor_draw = query_eff_horizon_alt(moon_hz.azimuth_deg);
            const bool moon_occ_draw = moon_hz.altitude_deg < moon_hor_draw;
            if (!(moon_occ_draw && state.hide_occluded_stars)) {
                const float moon_ang_rad = std::max(0.0045f, std::min(0.022f, 0.011f * tan_half_fov_sky));
                MoonDiscUbo m_ubo{};
                m_ubo.inv_rot_c0[0] = view.m[0]; m_ubo.inv_rot_c0[1] = view.m[4]; m_ubo.inv_rot_c0[2] = view.m[8];
                m_ubo.inv_rot_c1[0] = view.m[1]; m_ubo.inv_rot_c1[1] = view.m[5]; m_ubo.inv_rot_c1[2] = view.m[9];
                m_ubo.inv_rot_c2[0] = view.m[2]; m_ubo.inv_rot_c2[1] = view.m[6]; m_ubo.inv_rot_c2[2] = view.m[10];
                m_ubo.moon_dir[0] = moon_dir_vec.x;
                m_ubo.moon_dir[1] = moon_dir_vec.y;
                m_ubo.moon_dir[2] = moon_dir_vec.z;
                m_ubo.moon_dir[3] = moon_ang_rad;
                m_ubo.sun_dir[0] = sun_dir_vec.x;
                m_ubo.sun_dir[1] = sun_dir_vec.y;
                m_ubo.sun_dir[2] = sun_dir_vec.z;
                m_ubo.sun_dir[3] = static_cast<float>(moon.illumination);
                m_ubo.proj_mode = active_proj_mode;
                m_ubo.stereo_scale = stereo_scale;
                m_ubo.tan_half_fov = tan_half_fov_sky;
                m_ubo.aspect = aspect;
                m_ubo.alpha_scale = moon_occ_draw ? 0.25f : 1.0f;
                renderer.draw_moon_disc(m_ubo);
            }
        }

        // 2.5 繪製 3D 天球分層雲層（於星星之後、地形之前，確保雲只遮天球不被地上誤蓋）
        if (state.enable_cloud_mask && state.cloud_cover_pct > 0.5f) {
            const float tot = std::clamp(state.cloud_cover_pct / 100.0f, 0.0f, 1.0f);
            float c_low = static_cast<float>(active_wf.cloud_low_pct) / 100.0f;
            float c_mid = static_cast<float>(active_wf.cloud_mid_pct) / 100.0f;
            float c_high = static_cast<float>(active_wf.cloud_high_pct) / 100.0f;
            if (c_low + c_mid + c_high <= 0.01f) {
                c_low = std::clamp(tot * 0.85f, 0.0f, 1.0f);
                c_mid = std::clamp(tot * 0.65f, 0.0f, 1.0f);
                c_high = std::clamp(tot * 0.65f, 0.0f, 1.0f);
            } else if (std::max({c_low, c_mid, c_high}) < tot * 0.75f) {
                c_low = std::max(c_low, tot * 0.75f);
            }
            const float tan_half_fov = std::tan(std::min(state.fov_deg, 115.0f) * kDegToRad * 0.5f);
            const Vec3 light_dir = (sun_hz.altitude_deg > -12.0)
                ? horizontal_to_cartesian(sun_hz.azimuth_deg, std::max(sun_hz.altitude_deg, 2.0), 1.0f)
                : horizontal_to_cartesian(moon_hz.azimuth_deg, std::max(moon_hz.altitude_deg, 5.0), 1.0f);
            const float cloud_anim_t = static_cast<float>(now_t * 1.15 + std::fmod(jd - 2460000.0, 100.0) * 180.0);

            CloudUbo cloud_ubo{};
            cloud_ubo.inv_rot_c0[0] = view.m[0]; cloud_ubo.inv_rot_c0[1] = view.m[4]; cloud_ubo.inv_rot_c0[2] = view.m[8];
            cloud_ubo.inv_rot_c1[0] = view.m[1]; cloud_ubo.inv_rot_c1[1] = view.m[5]; cloud_ubo.inv_rot_c1[2] = view.m[9];
            cloud_ubo.inv_rot_c2[0] = view.m[2]; cloud_ubo.inv_rot_c2[1] = view.m[6]; cloud_ubo.inv_rot_c2[2] = view.m[10];
            cloud_ubo.light_dir[0] = light_dir.x; cloud_ubo.light_dir[1] = light_dir.y; cloud_ubo.light_dir[2] = light_dir.z;
            cloud_ubo.light_dir[3] = cloud_anim_t;
            cloud_ubo.cloud_params[0] = c_low;
            cloud_ubo.cloud_params[1] = c_mid;
            cloud_ubo.cloud_params[2] = c_high;
            cloud_ubo.cloud_params[3] = static_cast<float>(sun_hz.altitude_deg);
            cloud_ubo.moon_params[0] = static_cast<float>(moon_hz.altitude_deg);
            cloud_ubo.moon_params[1] = static_cast<float>(moon.illumination);
            cloud_ubo.moon_params[2] = stereo_scale;
            cloud_ubo.moon_params[3] = tan_half_fov;
            cloud_ubo.proj_mode = active_proj_mode;
            cloud_ubo.aspect = aspect;
            renderer.draw_cloud_mask(cloud_ubo);
        }

        // 3. 繪製真實 3D DEM 地形網格
        if (!state.pure_sky_mode && state.show_3d_terrain && !terrain_mesh.indices.empty()) {
            if (use_terrain_cubemap) {
                CubemapBlitUbo blit_ubo{};
                blit_ubo.inv_rot_c0[0] = view.m[0]; blit_ubo.inv_rot_c0[1] = view.m[4]; blit_ubo.inv_rot_c0[2] = view.m[8];
                blit_ubo.inv_rot_c1[0] = view.m[1]; blit_ubo.inv_rot_c1[1] = view.m[5]; blit_ubo.inv_rot_c1[2] = view.m[9];
                blit_ubo.inv_rot_c2[0] = view.m[2]; blit_ubo.inv_rot_c2[1] = view.m[6]; blit_ubo.inv_rot_c2[2] = view.m[10];
                blit_ubo.stereo_scale = stereo_scale;
                blit_ubo.aspect = aspect;
                renderer.draw_cubemap_blit(blit_ubo);
            } else {
                const TerrainUbo main_terrain_ubo = fill_terrain_ubo(proj_terrain, active_proj_mode, stereo_scale, aspect);
                renderer.draw_terrain_main(
                    main_terrain_ubo,
                    view,
                    state.terrain_shading_mode,
                    state.terrain_wireframe,
                    state.terrain_shading_mode == 4 && state.layer_vegetation,
                    state.terrain_shading_mode == 4 && state.layer_buildings,
                    state.terrain_shading_mode == 4 && state.layer_roads);
            }
        }

        // 4. 繪製 360° 最高天際線輪廓外框（可選）
        if (!state.pure_sky_mode && state.show_horizon_outline) {
            std::vector<VertexPosColor> horizon_line;
            for (std::size_t i = 0; i <= horizon_profile.max_altitude_deg.size(); ++i) {
                const double az = static_cast<double>(i % horizon_profile.max_altitude_deg.size()) * horizon_profile.azimuth_step_deg;
                const double alt = star_core::query_horizon_altitude(horizon_profile, az);
                const Vec3 p_top = horizontal_to_cartesian(az, alt, kSkyRadius * 0.98f);
                horizon_line.push_back({p_top.x, p_top.y, p_top.z,
                    state.sea_level_mode ? 0.25f : 0.25f,
                    state.sea_level_mode ? 0.70f : 0.90f,
                    state.sea_level_mode ? 1.00f : 0.72f,
                    0.85f, 1.0f});
            }
            renderer.draw_basic_line_strip(basic_ubo, horizon_line.data(), horizon_line.size());
        }

        // 4. Dear ImGui 控制面板與疊加測試視圖
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        auto join_catalog_loader = [&]() {
            if (catalog_loader_thread.joinable()) {
                catalog_loader_thread.join();
            }
        };
        auto clear_sky_imagery_cache = [&]() {
            dso_plates.clear_cache(renderer, data_dir);
            hips_streamer.clear_cache(renderer, data_dir);
            milkyway_pano.clear_cache(renderer, data_dir);
        };
        UiRenderContext ui_ctx{
            window, state, fb_w, fb_h, view, proj_sky, stereo_scale, aspect, active_proj_mode, kSkyRadius, look_dir,
            obs, utc, jd, sun_eq, sun_hz, moon, moon_hz, twilight,
            nelm_limit, adaptive_nelm, bortle_darkness, star_labels, dso_markers, planet_disks, moon_orbits, dso_plates, hips_streamer, milkyway_pano,
            hyg_stars, openngc_dsos, satellites,
            dem_grid, surface_layer, surface_dl, downloader, horizon_profile, bldg_horizon_bins,
            weather_data, weather_dl, active_wf, active_wmode, active_clarity, sg_eval,
            data_dir, user_cfg_path,
            sat_updating, sat_updated, sat_succeeded, sat_has_started, sat_progress,
            sat_mtx, sat_log_text, sat_status_msg,
            toggle_fullscreen, apply_fullscreen, try_load_dem, join_catalog_loader, clear_sky_imagery_cache};
        in_render_frame = true;
        render_ui_panels(ui_ctx);
        in_render_frame = false;

        ImGui::Render();
        renderer.draw_imgui(ImGui::GetDrawData());
        renderer.end_frame_and_present();

        if (has_pending_fullscreen) {
            has_pending_fullscreen = false;
            apply_fullscreen_now(pending_fullscreen_val);
        }
    }

    if (catalog_loader_thread.joinable()) {
        catalog_loader_thread.join();
    }
    if (dem_job.worker.joinable()) {
        dem_job.worker.join();
    }
    save_user_config(user_cfg_path, state);

    if (custom_plate_tex != 0) {
        renderer.destroy_sky_texture(custom_plate_tex);
        custom_plate_tex = 0;
    }
    dso_plates.shutdown(renderer);
    hips_streamer.shutdown(renderer);
    milkyway_pano.shutdown(renderer);
    renderer.shutdown();
    g_vk_renderer = nullptr;
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
