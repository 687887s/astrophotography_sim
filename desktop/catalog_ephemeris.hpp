#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "star_core/astro_math.hpp"

namespace astro_ui {

struct HygStar {
    std::string name;
    star_core::EquatorialCoord eq;
    float mag = 6.0f;
    float bv = 0.0f;
    uint32_t hip = 0;
    float ux = 0.0f;
    float uy = 0.0f;
    float uz = 0.0f;
};

struct OpenNgcDso {
    std::string id;
    std::string name;
    std::string type;
    star_core::EquatorialCoord eq;
    float mag = 10.0f;
    float size_arcmin = 5.0f;
    float min_ax_arcmin = 0.0f;
    float pos_ang_deg = -1.0f;
    float ux = 0.0f;
    float uy = 0.0f;
    float uz = 0.0f;
};

struct SolarSystemBody {
    std::string id;
    std::string name;
    std::string type;
    star_core::EquatorialCoord eq;
    double dist_au = 1.0;
    float mag = 0.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float pt_scale = 1.0f;
    double radius_km = 0.0;
    double pole_ra_deg = 0.0;
    double pole_dec_deg = 90.0;
    float oblateness = 0.0f;
    bool has_rings = false;
};

struct MoonOrbitLoop {
    std::string moon_id;
    std::string parent_id;
    std::vector<star_core::EquatorialCoord> eq_pts;
};

struct SatElement {
    std::string name;
    uint32_t norad_id = 0;
    double epoch_jd = 2451545.0;
    float inc_deg = 0.0f;
    float raan_deg = 0.0f;
    float ecc = 0.0f;
    float argp_deg = 0.0f;
    float ma_deg = 0.0f;
    float mean_motion = 15.0f;
    float bstar = 0.0f;
};

struct SkyCell {
    float cx = 0.0f;
    float cy = 0.0f;
    float cz = 1.0f;
    float cos_radius = 1.0f;
    float sin_radius = 0.0f;
    float min_mag = 99.0f;
    std::vector<uint32_t> indices;
};

struct SkySpatialIndex {
    static constexpr int kRaBins = 36;
    static constexpr int kDecBins = 18;
    static constexpr int kCellCount = kRaBins * kDecBins;
    std::vector<SkyCell> cells;

    bool empty() const { return cells.empty(); }
};

bool load_hyg_catalog(const std::filesystem::path& path, std::vector<HygStar>& out);
bool load_openngc_catalog(const std::filesystem::path& path, std::vector<OpenNgcDso>& out);
SkySpatialIndex build_hyg_spatial_index(const std::vector<HygStar>& stars);
SkySpatialIndex build_dso_spatial_index(const std::vector<OpenNgcDso>& dsos);
void query_visible_sky_cells(
    const SkySpatialIndex& index,
    float cam_ux,
    float cam_uy,
    float cam_uz,
    float cos_view_cone,
    float max_mag,
    std::vector<int>& out_cells);
std::vector<SolarSystemBody> compute_solar_system_bodies(double jd, bool include_moons);
std::vector<MoonOrbitLoop> compute_moon_orbit_loops(const std::string& parent_id, double jd, int segments = 72);
bool load_satellites_bin(const std::filesystem::path& path, std::vector<SatElement>& out);
bool propagate_satellite_topo(
    const SatElement& sat,
    double jd,
    const star_core::GeoLocation& obs,
    const star_core::EquatorialCoord& sun_eq,
    star_core::EquatorialCoord& out_eq,
    double& out_range_km,
    double& out_alt_km,
    bool& out_sunlit);

}  // namespace astro_ui
