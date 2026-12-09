#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "math_gl.hpp"
#include "star_core/dem_horizon.hpp"

namespace astro_ui {

struct TerrainMesh {
    std::vector<TerrainVertex> vertices;
    std::vector<unsigned int> indices;
    float min_elev_m = 0.0f;
    float max_elev_m = 1000.0f;
};

struct SurfaceBuilding {
    float lat;
    float lon;
    float half_w_m;
    float half_d_m;
    float yaw_rad;
    float height_m;
};

struct SurfaceLayer {
    bool loaded = false;
    std::uint64_t tex_generation = 0;
    int width = 0;
    int height = 0;
    double south = 0.0;
    double west = 0.0;
    double north = 0.0;
    double east = 0.0;
    std::string source_path;
    std::vector<unsigned char> cpu_rgba;
    std::vector<SurfaceBuilding> buildings;
};

struct DemDownloader {
    std::atomic<bool> running{false};
    std::atomic<bool> completed{false};
    std::atomic<bool> succeeded{false};
    std::atomic<bool> has_started{false};
    std::atomic<float> progress{0.0f};
    std::mutex mtx;
    std::string log_text;
    std::string target_bin_path;
    double target_lat = 0.0;
    double target_lon = 0.0;
    std::filesystem::path project_root;
    std::thread worker;

    ~DemDownloader();
    void start(double lat, double lon, double radius_km, int source_mode, const std::string& name);
};

struct SurfaceDownloader {
    std::atomic<bool> running{false};
    std::atomic<bool> completed{false};
    std::atomic<bool> succeeded{false};
    std::atomic<bool> has_started{false};
    std::atomic<float> progress{0.0f};
    std::mutex mtx;
    std::string log_text;
    std::string target_surf_path;
    std::filesystem::path project_root;
    std::thread worker;

    ~SurfaceDownloader();
    void start(const std::string& meta_json, double lat, double lon, const std::string& name);
};

star_core::DemGrid create_demo_mountain_dem(const star_core::GeoLocation& center);

TerrainMesh build_terrain_mesh(
    const star_core::DemGrid& grid,
    const star_core::GeoLocation& obs,
    double eye_height_m,
    bool clamp_above_dem,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction);

std::vector<std::string> scan_dem_files(const std::filesystem::path& data_dir);
bool is_inside_dem(const star_core::DemGrid& grid, double lat_deg, double lon_deg);
std::pair<double, double> get_dem_center(const star_core::DemGrid& grid);

bool load_surface_bin(const std::string& path, SurfaceLayer& out);

std::vector<TerrainVertex> build_tree_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction);

std::vector<TerrainVertex> build_building_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction);

std::vector<TerrainVertex> build_pole_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction);

std::vector<double> compute_building_horizon(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction);

double query_building_horizon(const std::vector<double>& bins, double az_deg);
double sample_building_roof_height(const SurfaceLayer& surf, double lat, double lon);

}  // namespace astro_ui
