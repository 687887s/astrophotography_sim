#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>
#include <imgui.h>

#include "star_core/astro_math.hpp"
#include "star_core/dem_horizon.hpp"
#include "star_core/weather_types.hpp"

#include "app_state.hpp"
#include "catalog_ephemeris.hpp"
#include "math_gl.hpp"
#include "terrain_surface.hpp"

namespace astro_ui {

class DsoPlateManager;
class HipsSurveyStreamer;
class MilkyWayPanorama;

struct UiRenderContext {
    GLFWwindow* window = nullptr;
    AppState& state;
    int fb_w = 1280;
    int fb_h = 800;
    const Mat4& view;
    const Mat4& proj_sky;
    float stereo_scale = 1.0f;
    float aspect = 1.6f;
    int active_proj_mode = 1;
    float sky_radius = 90000.0f;
    const Vec3& look_dir;

    const star_core::GeoLocation& obs;
    const star_core::UtcDateTime& utc;
    double jd = 2451545.0;
    const star_core::EquatorialCoord& sun_eq;
    const star_core::HorizontalCoord& sun_hz;
    const star_core::MoonState& moon;
    const star_core::HorizontalCoord& moon_hz;
    star_core::TwilightPhase twilight = star_core::TwilightPhase::Night;

    float nelm_limit = 6.0f;
    float adaptive_nelm = 6.0f;
    float bortle_darkness = 1.0f;
    const std::vector<StarLabel>& star_labels;
    const std::vector<DsoMarker>& dso_markers;
    const std::vector<PlanetDiskOverlay>& planet_disks;
    const std::vector<MoonOrbitOverlay>& moon_orbits;
    DsoPlateManager& dso_plates;
    HipsSurveyStreamer& hips_streamer;
    MilkyWayPanorama& milkyway_pano;

    const std::vector<HygStar>& hyg_stars;
    const std::vector<OpenNgcDso>& openngc_dsos;
    const std::vector<SatElement>& satellites;

    const star_core::DemGrid& dem_grid;
    SurfaceLayer& surface_layer;
    SurfaceDownloader& surface_dl;
    DemDownloader& downloader;
    const star_core::HorizonProfile& horizon_profile;
    const std::vector<double>& bldg_horizon_bins;

    const WeatherDataset& weather_data;
    WeatherDownloader& weather_dl;
    const star_core::WeatherForecast& active_wf;
    star_core::WeatherSourceMode active_wmode = star_core::WeatherSourceMode::ManualOrDefault;
    double active_clarity = 1.0;
    const star_core::StargazingEvaluation& sg_eval;

    const std::filesystem::path& data_dir;
    const std::filesystem::path& user_cfg_path;

    std::atomic<bool>& sat_updating;
    std::atomic<bool>& sat_updated;
    std::atomic<bool>& sat_succeeded;
    std::atomic<bool>& sat_has_started;
    std::atomic<float>& sat_progress;
    std::mutex& sat_mtx;
    std::string& sat_log_text;
    std::string& sat_status_msg;

    std::function<void()> toggle_fullscreen;
    std::function<void(bool)> apply_fullscreen;
    std::function<bool(const std::string&, bool)> try_load_dem;
    std::function<void()> join_catalog_loader;
    std::function<void()> clear_sky_imagery_cache;
};

void render_ui_panels(UiRenderContext& ctx);

}  // namespace astro_ui
