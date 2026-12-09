#include "star_core/dem_horizon.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace star_core {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kEarthRadiusM = 6371000.0;
constexpr double kRefractionCoeff = 0.13;

template <typename T>
bool read_pod(std::ifstream& ifs, T& out_val) {
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(&out_val), sizeof(T)));
}

bool is_valid_elev(float val, float nodata) {
    return !std::isnan(val) && std::abs(val - nodata) > 1e-3f;
}

double normalize_deg(double deg) {
    double res = std::fmod(deg, 360.0);
    if (res < 0.0) {
        res += 360.0;
    }
    return res;
}

}  // namespace

bool load_dem_binary(const std::string& bin_path, DemGrid& out_grid) {
    std::ifstream ifs(bin_path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    char magic[4] = {};
    if (!ifs.read(magic, 4) || std::memcmp(magic, "SDEM", 4) != 0) {
        return false;
    }

    std::uint32_t version = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    double origin_lat = 0.0;
    double origin_lon = 0.0;
    double cell_lat = 0.0;
    double cell_lon = 0.0;
    float nodata = -9999.0f;

    if (!read_pod(ifs, version) || version != 1 ||
        !read_pod(ifs, width) || width <= 0 ||
        !read_pod(ifs, height) || height <= 0 ||
        !read_pod(ifs, origin_lat) ||
        !read_pod(ifs, origin_lon) ||
        !read_pod(ifs, cell_lat) || cell_lat <= 0.0 ||
        !read_pod(ifs, cell_lon) || cell_lon <= 0.0 ||
        !read_pod(ifs, nodata)) {
        return false;
    }

    const std::size_t total = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<float> data(total);
    if (!ifs.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(total * sizeof(float)))) {
        return false;
    }

    out_grid.width = width;
    out_grid.height = height;
    out_grid.origin_lat_deg = origin_lat;
    out_grid.origin_lon_deg = origin_lon;
    out_grid.cell_size_lat_deg = cell_lat;
    out_grid.cell_size_lon_deg = cell_lon;
    out_grid.nodata_value = nodata;
    out_grid.elevations_m = std::move(data);
    return true;
}

bool sample_dem_elevation(const DemGrid& grid, double lat_deg, double lon_deg, double& out_elev_m) {
    if (grid.width <= 1 || grid.height <= 1 ||
        grid.cell_size_lat_deg <= 0.0 || grid.cell_size_lon_deg <= 0.0 ||
        grid.elevations_m.size() != static_cast<std::size_t>(grid.width) * static_cast<std::size_t>(grid.height)) {
        return false;
    }

    const double fx = (lon_deg - grid.origin_lon_deg) / grid.cell_size_lon_deg;
    const double fy = (lat_deg - grid.origin_lat_deg) / grid.cell_size_lat_deg;

    if (fx < 0.0 || fy < 0.0 ||
        fx > static_cast<double>(grid.width - 1) ||
        fy > static_cast<double>(grid.height - 1)) {
        return false;
    }

    const int x0 = std::min(static_cast<int>(std::floor(fx)), grid.width - 2);
    const int y0 = std::min(static_cast<int>(std::floor(fy)), grid.height - 2);
    const int x1 = x0 + 1;
    const int y1 = y0 + 1;

    const double tx = fx - static_cast<double>(x0);
    const double ty = fy - static_cast<double>(y0);

    const float v00 = grid.elevations_m[static_cast<std::size_t>(y0) * grid.width + x0];
    const float v10 = grid.elevations_m[static_cast<std::size_t>(y0) * grid.width + x1];
    const float v01 = grid.elevations_m[static_cast<std::size_t>(y1) * grid.width + x0];
    const float v11 = grid.elevations_m[static_cast<std::size_t>(y1) * grid.width + x1];

    if (!is_valid_elev(v00, grid.nodata_value) ||
        !is_valid_elev(v10, grid.nodata_value) ||
        !is_valid_elev(v01, grid.nodata_value) ||
        !is_valid_elev(v11, grid.nodata_value)) {
        return false;
    }

    const double bottom = static_cast<double>(v00) * (1.0 - tx) + static_cast<double>(v10) * tx;
    const double top = static_cast<double>(v01) * (1.0 - tx) + static_cast<double>(v11) * tx;
    out_elev_m = bottom * (1.0 - ty) + top * ty;
    return true;
}

HorizonProfile compute_horizon_profile(
    const DemGrid& grid,
    const GeoLocation& observer,
    const HorizonConfig& config) {
    HorizonProfile profile;
    const double step_deg = (config.azimuth_step_deg > 0.0) ? config.azimuth_step_deg : 1.0;
    profile.azimuth_step_deg = step_deg;

    const int num_bins = static_cast<int>(std::round(360.0 / step_deg));
    profile.max_altitude_deg.assign(static_cast<std::size_t>(num_bins), 0.0);

    const double obs_elev_m = observer.elevation_m + config.observer_height_m;
    const double curvature_factor =
        (config.enable_earth_curvature ? 1.0 : 0.0) -
        (config.enable_refraction ? kRefractionCoeff : 0.0);

    // 海平面（無地形遮擋）模式：直接回傳 0° 或依觀測海拔計算海平面視俯角
    if (config.sea_level_mode) {
        double sea_alt_deg = 0.0;
        if (config.enable_earth_curvature && obs_elev_m > 0.0) {
            const double dip_rad = -std::sqrt(std::max(0.0, 2.0 * obs_elev_m * curvature_factor / kEarthRadiusM));
            sea_alt_deg = dip_rad * kRadToDeg;
        }
        std::fill(profile.max_altitude_deg.begin(), profile.max_altitude_deg.end(), sea_alt_deg);
        return profile;
    }

    const double cos_obs_lat = std::max(1e-6, std::cos(observer.latitude_deg * kDegToRad));

    const double ray_step = std::max(1.0, config.ray_step_m);

    for (int i = 0; i < num_bins; ++i) {
        const double az_deg = static_cast<double>(i) * step_deg;
        const double az_rad = az_deg * kDegToRad;
        const double dir_north = std::cos(az_rad);
        const double dir_east = std::sin(az_rad);

        double max_alt_deg = -90.0;
        bool has_sample = false;

        for (double dist_m = ray_step; dist_m <= config.max_distance_m; dist_m += ray_step) {
            const double d_lat_deg = (dist_m * dir_north / kEarthRadiusM) * kRadToDeg;
            const double d_lon_deg = (dist_m * dir_east / (kEarthRadiusM * cos_obs_lat)) * kRadToDeg;

            double target_elev_m = 0.0;
            if (!sample_dem_elevation(
                    grid,
                    observer.latitude_deg + d_lat_deg,
                    observer.longitude_deg + d_lon_deg,
                    target_elev_m)) {
                break;
            }

            has_sample = true;
            const double drop_m = curvature_factor * (dist_m * dist_m) / (2.0 * kEarthRadiusM);
            const double effective_dh = (target_elev_m - obs_elev_m) - drop_m;
            const double alt_deg = std::atan2(effective_dh, dist_m) * kRadToDeg;

            if (alt_deg > max_alt_deg) {
                max_alt_deg = alt_deg;
            }
        }

        profile.max_altitude_deg[static_cast<std::size_t>(i)] = has_sample ? max_alt_deg : 0.0;
    }

    return profile;
}

double query_horizon_altitude(const HorizonProfile& profile, double azimuth_deg) {
    if (profile.max_altitude_deg.empty() || profile.azimuth_step_deg <= 0.0) {
        return 0.0;
    }

    const double az = normalize_deg(azimuth_deg);
    const std::size_t n = profile.max_altitude_deg.size();
    const double f_idx = az / profile.azimuth_step_deg;
    const std::size_t i0 = static_cast<std::size_t>(std::floor(f_idx)) % n;
    const std::size_t i1 = (i0 + 1) % n;
    const double t = f_idx - std::floor(f_idx);

    return profile.max_altitude_deg[i0] * (1.0 - t) + profile.max_altitude_deg[i1] * t;
}

}  // namespace star_core
