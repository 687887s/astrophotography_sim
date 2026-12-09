#include "terrain_surface.hpp"
#include "native_sync.hpp"
#include "native_surface_sync.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace astro_ui {

star_core::DemGrid create_demo_mountain_dem(const star_core::GeoLocation& center) {
    star_core::DemGrid grid;
    grid.width = 201;
    grid.height = 201;
    grid.cell_size_lat_deg = 0.001;
    grid.cell_size_lon_deg = 0.001;
    grid.origin_lat_deg = center.latitude_deg - 100.0 * grid.cell_size_lat_deg;
    grid.origin_lon_deg = center.longitude_deg - 100.0 * grid.cell_size_lon_deg;
    grid.elevations_m.resize(static_cast<std::size_t>(grid.width) * grid.height, 3000.0f);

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
            const float elev = static_cast<float>(center.elevation_m + std::max(0.0, ridge + 450.0) * bell);
            grid.elevations_m[static_cast<std::size_t>(r) * grid.width + c] = elev;
        }
    }
    return grid;
}

TerrainMesh build_terrain_mesh(
    const star_core::DemGrid& grid,
    const star_core::GeoLocation& obs,
    double eye_height_m,
    bool clamp_above_dem,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    TerrainMesh mesh;
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    const double rad_to_deg = 180.0 / 3.14159265358979323846;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * deg_to_rad));
    const bool is_sea = sea_level_mode || grid.width < 2 || grid.height < 2;

    double ground_elev = obs.elevation_m;
    if (!sea_level_mode) {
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
    if (!is_sea && grid.width >= 2 && grid.height >= 2) {
        const double dem_min_lat = grid.origin_lat_deg;
        const double dem_max_lat = grid.origin_lat_deg + (grid.height - 1) * grid.cell_size_lat_deg;
        const double dem_min_lon = grid.origin_lon_deg;
        const double dem_max_lon = grid.origin_lon_deg + (grid.width - 1) * grid.cell_size_lon_deg;
        extent_north_m = std::max(500.0, (dem_max_lat - obs.latitude_deg) * deg_to_rad * kEarthRadiusM - 50.0);
        extent_south_m = std::max(500.0, (obs.latitude_deg - dem_min_lat) * deg_to_rad * kEarthRadiusM - 50.0);
        extent_east_m = std::max(500.0, (dem_max_lon - obs.longitude_deg) * deg_to_rad * kEarthRadiusM * cos_obs_lat - 50.0);
        extent_west_m = std::max(500.0, (obs.longitude_deg - dem_min_lon) * deg_to_rad * kEarthRadiusM * cos_obs_lat - 50.0);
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

    std::vector<Vec3> pts(static_cast<std::size_t>(n) * n);
    std::vector<float> raw_elev(static_cast<std::size_t>(n) * n, 0.0f);
    std::vector<bool> valid_pt(static_cast<std::size_t>(n) * n, true);

    float min_h = 1e9f;
    float max_h = -1e9f;
    for (int r = 0; r < n; ++r) {
        const double d_north = axis_north[static_cast<std::size_t>(r)];
        const double z = -d_north;
        const double lat = obs.latitude_deg + (d_north / kEarthRadiusM) * rad_to_deg;

        for (int c = 0; c < n; ++c) {
            const double x = axis_x[static_cast<std::size_t>(c)];
            const double lon = obs.longitude_deg + (x / (kEarthRadiusM * cos_obs_lat)) * rad_to_deg;
            const std::size_t idx = static_cast<std::size_t>(r) * n + c;

            double h_m = 0.0;
            if (!is_sea) {
                if (!star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                    valid_pt[idx] = false;
                    h_m = ground_elev;
                } else {
                    min_h = std::min(min_h, static_cast<float>(h_m));
                    max_h = std::max(max_h, static_cast<float>(h_m));
                }
            }
            const double d2 = x * x + z * z;
            const double y = (h_m - obs_elev) - curv_factor * d2 / (2.0 * kEarthRadiusM);
            pts[idx] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
            raw_elev[idx] = static_cast<float>(h_m);
        }
    }

    if (is_sea) {
        mesh.min_elev_m = 0.0f;
        mesh.max_elev_m = 100.0f;
    } else {
        mesh.min_elev_m = (min_h <= max_h) ? min_h : 0.0f;
        mesh.max_elev_m = (min_h <= max_h) ? std::max(mesh.min_elev_m + 50.0f, max_h) : 1000.0f;
    }

    mesh.vertices.reserve(pts.size());
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            const std::size_t idx = static_cast<std::size_t>(r) * n + c;
            const Vec3& p = pts[idx];
            if (is_sea) {
                mesh.vertices.push_back({p.x, p.y, p.z, 0.0f, 1.0f, 0.0f, 0.0f});
                continue;
            }
            const int c_l = std::max(0, c - 1);
            const int c_r = std::min(n - 1, c + 1);
            const int r_d = std::max(0, r - 1);
            const int r_u = std::min(n - 1, r + 1);

            const Vec3& px0 = pts[static_cast<std::size_t>(r) * n + c_l];
            const Vec3& px1 = pts[static_cast<std::size_t>(r) * n + c_r];
            const Vec3& pz0 = pts[static_cast<std::size_t>(r_d) * n + c];
            const Vec3& pz1 = pts[static_cast<std::size_t>(r_u) * n + c];

            const Vec3 tx = {px1.x - px0.x, px1.y - px0.y, px1.z - px0.z};
            const Vec3 tz = {pz1.x - pz0.x, pz1.y - pz0.y, pz1.z - pz0.z};
            Vec3 n_vec = normalize_vec3(cross_vec3(tz, tx));
            if (n_vec.y < 0.0f) {
                n_vec = {-n_vec.x, -n_vec.y, -n_vec.z};
            }
            mesh.vertices.push_back({p.x, p.y, p.z, n_vec.x, n_vec.y, n_vec.z, raw_elev[idx]});
        }
    }

    mesh.indices.reserve(static_cast<std::size_t>(n - 1) * (n - 1) * 6);
    for (int r = 0; r < n - 1; ++r) {
        for (int c = 0; c < n - 1; ++c) {
            const unsigned int i00 = static_cast<unsigned int>(r * n + c);
            const unsigned int i10 = i00 + 1;
            const unsigned int i01 = i00 + static_cast<unsigned int>(n);
            const unsigned int i11 = i01 + 1;
            if (!valid_pt[i00] || !valid_pt[i10] || !valid_pt[i01] || !valid_pt[i11]) {
                continue;
            }
            mesh.indices.push_back(i00);
            mesh.indices.push_back(i10);
            mesh.indices.push_back(i01);
            mesh.indices.push_back(i10);
            mesh.indices.push_back(i11);
            mesh.indices.push_back(i01);
        }
    }
    return mesh;
}

std::vector<std::string> scan_dem_files(const std::filesystem::path& data_dir) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    if (!fs::exists(data_dir) || !fs::is_directory(data_dir)) {
        return files;
    }
    for (const auto& entry : fs::directory_iterator(data_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".bin") {
            files.push_back(entry.path().filename().string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool is_inside_dem(const star_core::DemGrid& grid, double lat_deg, double lon_deg) {
    if (grid.width < 2 || grid.height < 2) {
        return false;
    }
    const double max_lat = grid.origin_lat_deg + (grid.height - 1) * grid.cell_size_lat_deg;
    const double max_lon = grid.origin_lon_deg + (grid.width - 1) * grid.cell_size_lon_deg;
    return lat_deg >= grid.origin_lat_deg && lat_deg <= max_lat &&
           lon_deg >= grid.origin_lon_deg && lon_deg <= max_lon;
}

std::pair<double, double> get_dem_center(const star_core::DemGrid& grid) {
    const double c_lat = grid.origin_lat_deg + 0.5 * (grid.height - 1) * grid.cell_size_lat_deg;
    const double c_lon = grid.origin_lon_deg + 0.5 * (grid.width - 1) * grid.cell_size_lon_deg;
    return {c_lat, c_lon};
}

DemDownloader::~DemDownloader() {
    if (worker.joinable()) {
        worker.join();
    }
}

void DemDownloader::start(double lat, double lon, double radius_km, int source_mode, const std::string& name) {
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
    target_lat = lat;
    target_lon = lon;
    if (project_root.empty()) {
        project_root = find_project_root();
    }
    const std::filesystem::path out_dir = project_root / "data";
    target_bin_path = (out_dir / (name + ".bin")).string();

    {
        std::lock_guard<std::mutex> lk(mtx);
        log_text = "Starting DEM download...\n";
    }

    worker = std::thread([this, lat, lon, radius_km, source_mode, name, out_dir]() {
        if (source_mode == 0) {
            std::string sync_log;
            const bool ok = sync_dem_terrarium_native(
                lat, lon, radius_km, 11, out_dir, name,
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
            if (ok) progress = 1.0f;
            succeeded = ok;
            completed = true;
            running = false;
            return;
        }
        std::string py_exe = "python";
        if (source_mode >= 3 && std::filesystem::exists("C:/Users/nianz/micromamba/envs/pygmt2025/python.exe")) {
            py_exe = "C:\\Users\\nianz\\micromamba\\envs\\pygmt2025\\python.exe";
        } else if (std::filesystem::exists("C:/Users/nianz/micromamba/python.exe")) {
            py_exe = "C:\\Users\\nianz\\micromamba\\python.exe";
        }

        const std::string script_path = (project_root / "scripts" / "dem_to_bin.py").string();
        const char* src_flag = (source_mode == 0) ? "--source terrarium" :
                               (source_mode == 1) ? "--source copernicus --res 90" :
                               (source_mode == 2) ? "--source copernicus --res 30" :
                               (source_mode == 3) ? "--source pygmt --res 90" :
                                                    "--source pygmt --res 30";

        char inner_cmd[1536];
        std::snprintf(
            inner_cmd, sizeof(inner_cmd),
            "\"%s\" -u \"%s\" --fetch-global %s --ascii --lat %.6f --lon %.6f --radius-km %.2f --out \"%s\" --name \"%s\"",
            py_exe.c_str(), script_path.c_str(), src_flag, lat, lon, radius_km, out_dir.string().c_str(), name.c_str());

        std::string full_cmd;
#ifdef _WIN32
        full_cmd = std::string("\"set PYTHONIOENCODING=utf-8 && ") + inner_cmd + " 2>&1\"";
        FILE* pipe = _popen(full_cmd.c_str(), "r");
#else
        full_cmd = std::string("PYTHONIOENCODING=utf-8 ") + inner_cmd + " 2>&1";
        FILE* pipe = popen(full_cmd.c_str(), "r");
#endif
        if (!pipe) {
            std::lock_guard<std::mutex> lk(mtx);
            log_text += "Failed to launch Python process.\n";
            succeeded = false;
            completed = true;
            running = false;
            return;
        }

        char line[512];
        while (std::fgets(line, sizeof(line), pipe) != nullptr) {
            const float parsed = parse_percent_from_line(line);
            if (parsed >= 0.0f) {
                progress = parsed;
            } else if (std::strstr(line, "Fetching") || std::strstr(line, "Tile")) {
                progress = std::max(progress.load(), 0.25f);
            } else if (std::strstr(line, "Resampl") || std::strstr(line, "Export") || std::strstr(line, "Saved")) {
                progress = std::max(progress.load(), 0.90f);
            }
            std::lock_guard<std::mutex> lk(mtx);
            log_text += line;
            if (log_text.size() > 8192) {
                log_text.erase(0, log_text.size() - 8192);
            }
        }

#ifdef _WIN32
        const int rc = _pclose(pipe);
#else
        const int rc = pclose(pipe);
#endif
        if (rc != 0) {
            std::lock_guard<std::mutex> lk(mtx);
            log_text += "\nProcess exited with code " + std::to_string(rc) + "\n";
        } else {
            progress = 1.0f;
        }
        succeeded = (rc == 0);
        completed = true;
        running = false;
    });
}

bool load_surface_bin(const std::string& path, SurfaceLayer& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    char magic[4]{};
    uint32_t ver = 0;
    int32_t w = 0, h = 0;
    double south = 0.0, west = 0.0, north = 0.0, east = 0.0;
    ifs.read(magic, 4);
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    ifs.read(reinterpret_cast<char*>(&w), sizeof(w));
    ifs.read(reinterpret_cast<char*>(&h), sizeof(h));
    ifs.read(reinterpret_cast<char*>(&south), sizeof(south));
    ifs.read(reinterpret_cast<char*>(&west), sizeof(west));
    ifs.read(reinterpret_cast<char*>(&north), sizeof(north));
    ifs.read(reinterpret_cast<char*>(&east), sizeof(east));
    if (!ifs.good() || std::memcmp(magic, "SURF", 4) != 0 || ver != 1 || w <= 0 || h <= 0) {
        return false;
    }
    std::vector<unsigned char> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    ifs.read(reinterpret_cast<char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
    if (!ifs.good()) {
        return false;
    }
    out.tex_generation += 1;
    out.width = w;
    out.height = h;
    out.south = south;
    out.west = west;
    out.north = north;
    out.east = east;
    out.source_path = path;
    out.cpu_rgba = std::move(rgba);
    out.buildings.clear();

    const std::filesystem::path sp(path);
    std::string stem = sp.stem().string();
    const std::string suffix = "_surface";
    if (stem.size() > suffix.size() && stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
        stem.erase(stem.size() - suffix.size());
    }
    const std::filesystem::path bp = sp.parent_path() / (stem + "_buildings.bin");
    std::ifstream bifs(bp, std::ios::binary);
    if (bifs.is_open()) {
        char bmagic[4]{};
        uint32_t bver = 0;
        uint32_t bcnt = 0;
        bifs.read(bmagic, 4);
        bifs.read(reinterpret_cast<char*>(&bver), sizeof(bver));
        bifs.read(reinterpret_cast<char*>(&bcnt), sizeof(bcnt));
        if (bifs.good() && std::memcmp(bmagic, "BLDG", 4) == 0 && bver == 1 && bcnt > 0 && bcnt < 200000) {
            out.buildings.resize(bcnt);
            bifs.read(reinterpret_cast<char*>(out.buildings.data()), static_cast<std::streamsize>(bcnt * sizeof(SurfaceBuilding)));
            if (!bifs.good()) {
                out.buildings.clear();
            }
        }
    }

    out.loaded = true;
    return true;
}

std::vector<TerrainVertex> build_tree_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    std::vector<TerrainVertex> verts;
    if (sea_level_mode || !surf.loaded || surf.width <= 0 || surf.height <= 0 || surf.cpu_rgba.empty()) {
        return verts;
    }
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    const double rad_to_deg = 180.0 / 3.14159265358979323846;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * deg_to_rad));
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = (enable_curvature ? 1.0 : 0.0) - (enable_refraction ? kRefractionCoeff : 0.0);

    const float step_m = 22.0f;
    const float max_r_m = 2200.0f;
    const int half_cells = static_cast<int>(max_r_m / step_m);
    verts.reserve(7500 * 36);

    auto hash_f = [](int ix, int iz, int salt) -> float {
        uint32_t h = static_cast<uint32_t>(ix * 374761393 + iz * 668265263 + salt * 1442695041);
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };

    for (int gz = -half_cells; gz <= half_cells; ++gz) {
        for (int gx = -half_cells; gx <= half_cells; ++gx) {
            const float x = (static_cast<float>(gx) + (hash_f(gx, gz, 1) - 0.5f) * 0.85f) * step_m;
            const float z = (static_cast<float>(gz) + (hash_f(gx, gz, 2) - 0.5f) * 0.85f) * step_m;
            const float d2 = x * x + z * z;
            if (d2 < 16.0f * 16.0f || d2 > max_r_m * max_r_m) {
                continue;
            }
            const double lat = obs.latitude_deg + (-static_cast<double>(z) / kEarthRadiusM) * rad_to_deg;
            const double lon = obs.longitude_deg + (static_cast<double>(x) / (kEarthRadiusM * cos_obs_lat)) * rad_to_deg;
            if (lat < surf.south || lat > surf.north || lon < surf.west || lon > surf.east) {
                continue;
            }
            const int px = std::clamp(static_cast<int>((lon - surf.west) / (surf.east - surf.west) * surf.width), 0, surf.width - 1);
            const int py = std::clamp(static_cast<int>((lat - surf.south) / (surf.north - surf.south) * surf.height), 0, surf.height - 1);
            const std::size_t pidx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(surf.width) + static_cast<std::size_t>(px)) * 4;
            const unsigned char cls = surf.cpu_rgba[pidx];
            const unsigned char road = surf.cpu_rgba[pidx + 1];
            const unsigned char water = surf.cpu_rgba[pidx + 2];
            const unsigned char bldg = surf.cpu_rgba[pidx + 3];

            if (road > 25 || water > 40 || bldg > 40) {
                continue;
            }
            const bool is_forest = (cls >= 5 && cls <= 15);
            const bool is_shrub = (cls >= 16 && cls <= 25);
            if (!is_forest && !is_shrub) {
                continue;
            }
            if (is_shrub && hash_f(gx, gz, 3) > 0.55f) {
                continue;
            }

            double h_m = ground_elev;
            if (!star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                continue;
            }
            const double curv_drop = (static_cast<double>(d2) / (2.0 * kEarthRadiusM)) * curv_factor;
            const float base_y = static_cast<float>(h_m - curv_drop - obs_elev);

            const float h_rand = hash_f(gx, gz, 4);
            const float h_tree = is_forest
                ? (6.0f + h_rand * 9.0f + (h_rand * h_rand) * 13.0f)
                : (1.8f + h_rand * 3.7f);
            const float crown_ratio = is_forest
                ? (0.24f + hash_f(gx, gz, 6) * 0.18f)
                : (0.38f + hash_f(gx, gz, 6) * 0.18f);
            const float r_tree = h_tree * crown_ratio;
            const float tint = hash_f(gx, gz, 5);
            const float trunk_h = h_tree * (is_forest ? (0.28f + 0.14f * hash_f(gx, gz, 7)) : 0.22f);
            const float r_trunk_bot = std::max(0.18f, h_tree * 0.055f);
            const float r_trunk_top = r_trunk_bot * 0.65f;
            const float trunk_bot_y = base_y - 0.8f;
            const float trunk_top_y = base_y + trunk_h;
            const float canopy_base_y = trunk_top_y - h_tree * 0.08f;
            const float bark_val = -1.0f - hash_f(gx, gz, 8) * 0.8f;

            const Vec3 tb[4] = {
                {x + r_trunk_bot, trunk_bot_y, z},
                {x, trunk_bot_y, z + r_trunk_bot},
                {x - r_trunk_bot, trunk_bot_y, z},
                {x, trunk_bot_y, z - r_trunk_bot},
            };
            const Vec3 tt[4] = {
                {x + r_trunk_top, trunk_top_y, z},
                {x, trunk_top_y, z + r_trunk_top},
                {x - r_trunk_top, trunk_top_y, z},
                {x, trunk_top_y, z - r_trunk_top},
            };
            const Vec3 tnorms[4] = {
                { 0.707f, 0.08f,  0.707f},
                {-0.707f, 0.08f,  0.707f},
                {-0.707f, 0.08f, -0.707f},
                { 0.707f, 0.08f, -0.707f},
            };
            for (int f = 0; f < 4; ++f) {
                const int nf = (f + 1) & 3;
                const Vec3& nv = tnorms[f];
                verts.push_back({tb[f].x, tb[f].y, tb[f].z, nv.x, nv.y, nv.z, bark_val});
                verts.push_back({tb[nf].x, tb[nf].y, tb[nf].z, nv.x, nv.y, nv.z, bark_val});
                verts.push_back({tt[nf].x, tt[nf].y, tt[nf].z, nv.x, nv.y, nv.z, bark_val});
                verts.push_back({tb[f].x, tb[f].y, tb[f].z, nv.x, nv.y, nv.z, bark_val});
                verts.push_back({tt[nf].x, tt[nf].y, tt[nf].z, nv.x, nv.y, nv.z, bark_val});
                verts.push_back({tt[f].x, tt[f].y, tt[f].z, nv.x, nv.y, nv.z, bark_val});
            }

            const Vec3 apex{x, base_y + h_tree, z};
            const Vec3 base_pts[4] = {
                {x + r_tree, canopy_base_y, z},
                {x, canopy_base_y, z + r_tree},
                {x - r_tree, canopy_base_y, z},
                {x, canopy_base_y, z - r_tree},
            };
            const Vec3 norms[4] = {
                { 0.65f, 0.45f,  0.65f},
                {-0.65f, 0.45f,  0.65f},
                {-0.65f, 0.45f, -0.65f},
                { 0.65f, 0.45f, -0.65f},
            };
            for (int f = 0; f < 4; ++f) {
                const int nf = (f + 1) & 3;
                const Vec3& p0 = base_pts[f];
                const Vec3& p1 = base_pts[nf];
                const Vec3& nv = norms[f];
                verts.push_back({p0.x, p0.y, p0.z, nv.x, nv.y, nv.z, tint});
                verts.push_back({p1.x, p1.y, p1.z, nv.x, nv.y, nv.z, tint});
                verts.push_back({apex.x, apex.y, apex.z, nv.x, nv.y, nv.z, tint});
            }
        }
    }
    return verts;
}

std::vector<TerrainVertex> build_building_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    std::vector<TerrainVertex> verts;
    if (sea_level_mode || !surf.loaded) {
        return verts;
    }
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    const double rad_to_deg = 180.0 / 3.14159265358979323846;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * deg_to_rad));
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = (enable_curvature ? 1.0 : 0.0) - (enable_refraction ? kRefractionCoeff : 0.0);

    auto append_box = [&](float cx, float cz, float base_y, float hw, float hd, float yaw, float height, float seed) {
        const float cy = std::cos(yaw);
        const float sy = std::sin(yaw);
        const float ux = cy;
        const float uz = -sy;
        const float vx = -sy;
        const float vz = -cy;

        const float bot_y = base_y - 1.5f;
        const float top_y = base_y + height;
        const float wall_v = std::clamp(seed, 0.0f, 1.0f);
        const float roof_v = -1.0f - std::clamp(seed, 0.0f, 1.0f);

        const Vec3 c_bot[4] = {
            {cx + ux * hw + vx * hd, bot_y, cz + uz * hw + vz * hd},
            {cx - ux * hw + vx * hd, bot_y, cz - uz * hw + vz * hd},
            {cx - ux * hw - vx * hd, bot_y, cz - uz * hw - vz * hd},
            {cx + ux * hw - vx * hd, bot_y, cz + uz * hw - vz * hd},
        };
        const Vec3 c_top[4] = {
            {c_bot[0].x, top_y, c_bot[0].z},
            {c_bot[1].x, top_y, c_bot[1].z},
            {c_bot[2].x, top_y, c_bot[2].z},
            {c_bot[3].x, top_y, c_bot[3].z},
        };
        const Vec3 wnorms[4] = {
            { vx, 0.0f,  vz},
            {-ux, 0.0f, -uz},
            {-vx, 0.0f, -vz},
            { ux, 0.0f,  uz},
        };
        for (int f = 0; f < 4; ++f) {
            const int nf = (f + 1) & 3;
            const Vec3& nv = wnorms[f];
            verts.push_back({c_bot[f].x, c_bot[f].y, c_bot[f].z, nv.x, nv.y, nv.z, wall_v});
            verts.push_back({c_bot[nf].x, c_bot[nf].y, c_bot[nf].z, nv.x, nv.y, nv.z, wall_v});
            verts.push_back({c_top[nf].x, c_top[nf].y, c_top[nf].z, nv.x, nv.y, nv.z, wall_v});
            verts.push_back({c_bot[f].x, c_bot[f].y, c_bot[f].z, nv.x, nv.y, nv.z, wall_v});
            verts.push_back({c_top[nf].x, c_top[nf].y, c_top[nf].z, nv.x, nv.y, nv.z, wall_v});
            verts.push_back({c_top[f].x, c_top[f].y, c_top[f].z, nv.x, nv.y, nv.z, wall_v});
        }
        verts.push_back({c_top[0].x, c_top[0].y, c_top[0].z, 0.0f, 1.0f, 0.0f, roof_v});
        verts.push_back({c_top[1].x, c_top[1].y, c_top[1].z, 0.0f, 1.0f, 0.0f, roof_v});
        verts.push_back({c_top[2].x, c_top[2].y, c_top[2].z, 0.0f, 1.0f, 0.0f, roof_v});
        verts.push_back({c_top[0].x, c_top[0].y, c_top[0].z, 0.0f, 1.0f, 0.0f, roof_v});
        verts.push_back({c_top[2].x, c_top[2].y, c_top[2].z, 0.0f, 1.0f, 0.0f, roof_v});
        verts.push_back({c_top[3].x, c_top[3].y, c_top[3].z, 0.0f, 1.0f, 0.0f, roof_v});
    };

    auto hash_f = [](int ix, int iz, int salt) -> float {
        uint32_t h = static_cast<uint32_t>(ix * 374761393 + iz * 668265263 + salt * 1442695041);
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };

    if (!surf.buildings.empty()) {
        const float max_r_m = 15000.0f;
        const std::size_t kMaxBuildings = 15000;
        struct BldgCand {
            std::size_t idx;
            float x;
            float z;
            float d2;
        };
        std::vector<BldgCand> cands;
        cands.reserve(std::min<std::size_t>(surf.buildings.size(), kMaxBuildings));
        for (std::size_t i = 0; i < surf.buildings.size(); ++i) {
            const SurfaceBuilding& b = surf.buildings[i];
            const float x = static_cast<float>((b.lon - obs.longitude_deg) * deg_to_rad * kEarthRadiusM * cos_obs_lat);
            const float z = static_cast<float>(-(b.lat - obs.latitude_deg) * deg_to_rad * kEarthRadiusM);
            const float d2 = x * x + z * z;
            if (d2 > max_r_m * max_r_m) {
                continue;
            }
            cands.push_back({i, x, z, d2});
        }
        if (cands.size() > kMaxBuildings) {
            std::nth_element(
                cands.begin(),
                cands.begin() + static_cast<std::ptrdiff_t>(kMaxBuildings),
                cands.end(),
                [](const BldgCand& a, const BldgCand& b) { return a.d2 < b.d2; });
            cands.resize(kMaxBuildings);
        }
        verts.reserve(cands.size() * 30);
        for (const BldgCand& c : cands) {
            const SurfaceBuilding& b = surf.buildings[c.idx];
            double h_m = ground_elev;
            if (!star_core::sample_dem_elevation(grid, b.lat, b.lon, h_m)) {
                continue;
            }
            const double curv_drop = (static_cast<double>(c.d2) / (2.0 * kEarthRadiusM)) * curv_factor;
            const float base_y = static_cast<float>(h_m - curv_drop - obs_elev);
            if (c.d2 < 10.0f * 10.0f && (base_y + b.height_m) >= -0.25f) {
                continue;
            }
            const float seed = hash_f(static_cast<int>(c.idx), static_cast<int>(b.half_w_m * 10.0f), 9);
            append_box(c.x, c.z, base_y, b.half_w_m, b.half_d_m, b.yaw_rad, b.height_m, seed);
        }
        return verts;
    }

    if (surf.width > 0 && surf.height > 0 && !surf.cpu_rgba.empty()) {
        const float step_m = 18.0f;
        const float max_r_m = 2500.0f;
        const int half_cells = static_cast<int>(max_r_m / step_m);
        for (int gz = -half_cells; gz <= half_cells; ++gz) {
            for (int gx = -half_cells; gx <= half_cells; ++gx) {
                const float x = static_cast<float>(gx) * step_m;
                const float z = static_cast<float>(gz) * step_m;
                const float d2 = x * x + z * z;
                if (d2 < 14.0f * 14.0f || d2 > max_r_m * max_r_m) {
                    continue;
                }
                const double lat = obs.latitude_deg + (-static_cast<double>(z) / kEarthRadiusM) * rad_to_deg;
                const double lon = obs.longitude_deg + (static_cast<double>(x) / (kEarthRadiusM * cos_obs_lat)) * rad_to_deg;
                if (lat < surf.south || lat > surf.north || lon < surf.west || lon > surf.east) {
                    continue;
                }
                const int px = std::clamp(static_cast<int>((lon - surf.west) / (surf.east - surf.west) * surf.width), 0, surf.width - 1);
                const int py = std::clamp(static_cast<int>((lat - surf.south) / (surf.north - surf.south) * surf.height), 0, surf.height - 1);
                const std::size_t pidx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(surf.width) + static_cast<std::size_t>(px)) * 4;
                if (surf.cpu_rgba[pidx + 3] < 80) {
                    continue;
                }
                double h_m = ground_elev;
                if (!star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                    continue;
                }
                const double curv_drop = (static_cast<double>(d2) / (2.0 * kEarthRadiusM)) * curv_factor;
                const float base_y = static_cast<float>(h_m - curv_drop - obs_elev);
                const float hw = 5.0f + hash_f(gx, gz, 10) * 4.5f;
                const float hd = 4.0f + hash_f(gx, gz, 11) * 4.0f;
                const float bh = 6.0f + hash_f(gx, gz, 12) * 9.0f;
                const float yaw = hash_f(gx, gz, 13) * 3.14159f;
                append_box(x, z, base_y, hw, hd, yaw, bh, hash_f(gx, gz, 14));
            }
        }
    }
    return verts;
}

std::vector<TerrainVertex> build_pole_vertices(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    std::vector<TerrainVertex> verts;
    if (sea_level_mode || !surf.loaded || surf.width <= 0 || surf.height <= 0 || surf.cpu_rgba.empty()) {
        return verts;
    }
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    const double rad_to_deg = 180.0 / 3.14159265358979323846;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * deg_to_rad));
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = (enable_curvature ? 1.0 : 0.0) - (enable_refraction ? kRefractionCoeff : 0.0);

    auto hash_f = [](int ix, int iz, int salt) -> float {
        uint32_t h = static_cast<uint32_t>(ix * 374761393 + iz * 668265263 + salt * 1442695041);
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };

    auto push_aa_box = [&](float cx, float cy0, float cy1, float cz, float hw, float hd, float tag) {
        const Vec3 b[4] = {
            {cx + hw, cy0, cz + hd},
            {cx - hw, cy0, cz + hd},
            {cx - hw, cy0, cz - hd},
            {cx + hw, cy0, cz - hd},
        };
        const Vec3 t[4] = {
            {cx + hw, cy1, cz + hd},
            {cx - hw, cy1, cz + hd},
            {cx - hw, cy1, cz - hd},
            {cx + hw, cy1, cz - hd},
        };
        const Vec3 wn[4] = {{0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}};
        for (int f = 0; f < 4; ++f) {
            const int nf = (f + 1) & 3;
            const Vec3& nv = wn[f];
            verts.push_back({b[f].x, b[f].y, b[f].z, nv.x, nv.y, nv.z, tag});
            verts.push_back({b[nf].x, b[nf].y, b[nf].z, nv.x, nv.y, nv.z, tag});
            verts.push_back({t[nf].x, t[nf].y, t[nf].z, nv.x, nv.y, nv.z, tag});
            verts.push_back({b[f].x, b[f].y, b[f].z, nv.x, nv.y, nv.z, tag});
            verts.push_back({t[nf].x, t[nf].y, t[nf].z, nv.x, nv.y, nv.z, tag});
            verts.push_back({t[f].x, t[f].y, t[f].z, nv.x, nv.y, nv.z, tag});
        }
        verts.push_back({b[0].x, b[0].y, b[0].z, 0, -1, 0, tag});
        verts.push_back({b[2].x, b[2].y, b[2].z, 0, -1, 0, tag});
        verts.push_back({b[1].x, b[1].y, b[1].z, 0, -1, 0, tag});
        verts.push_back({b[0].x, b[0].y, b[0].z, 0, -1, 0, tag});
        verts.push_back({b[3].x, b[3].y, b[3].z, 0, -1, 0, tag});
        verts.push_back({b[2].x, b[2].y, b[2].z, 0, -1, 0, tag});
    };

    const float step_m = 42.0f;
    const float max_r_m = 1600.0f;
    const int half_cells = static_cast<int>(max_r_m / step_m);
    verts.reserve(1200 * 90);

    for (int gz = -half_cells; gz <= half_cells; ++gz) {
        for (int gx = -half_cells; gx <= half_cells; ++gx) {
            const float x = (static_cast<float>(gx) + (hash_f(gx, gz, 1) - 0.5f) * 0.24f) * step_m;
            const float z = (static_cast<float>(gz) + (hash_f(gx, gz, 2) - 0.5f) * 0.24f) * step_m;
            const float d2 = x * x + z * z;
            if (d2 < 12.0f * 12.0f || d2 > max_r_m * max_r_m) {
                continue;
            }
            const double lat = obs.latitude_deg + (-static_cast<double>(z) / kEarthRadiusM) * rad_to_deg;
            const double lon = obs.longitude_deg + (static_cast<double>(x) / (kEarthRadiusM * cos_obs_lat)) * rad_to_deg;
            if (lat < surf.south || lat > surf.north || lon < surf.west || lon > surf.east) {
                continue;
            }
            const int px = std::clamp(static_cast<int>((lon - surf.west) / (surf.east - surf.west) * surf.width), 0, surf.width - 1);
            const int py = std::clamp(static_cast<int>((lat - surf.south) / (surf.north - surf.south) * surf.height), 0, surf.height - 1);
            const std::size_t pidx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(surf.width) + static_cast<std::size_t>(px)) * 4;
            const unsigned char road = surf.cpu_rgba[pidx + 1];
            const unsigned char water = surf.cpu_rgba[pidx + 2];
            if (road < 155 || water > 60) {
                continue;
            }
            if (hash_f(gx, gz, 3) > 0.65f) {
                continue;
            }
            double h_m = ground_elev;
            if (!star_core::sample_dem_elevation(grid, lat, lon, h_m)) {
                continue;
            }
            const double curv_drop = (static_cast<double>(d2) / (2.0 * kEarthRadiusM)) * curv_factor;
            const float base_y = static_cast<float>(h_m - curv_drop - obs_elev);

            const float pole_h = 7.4f;
            const float arm_dir = (hash_f(gx, gz, 4) > 0.5f) ? 1.0f : -1.0f;
            push_aa_box(x, base_y - 0.8f, base_y + pole_h, z, 0.13f, 0.13f, -1.0f);
            push_aa_box(x + arm_dir * 0.65f, base_y + pole_h - 0.28f, base_y + pole_h - 0.10f, z, 0.72f, 0.09f, -1.0f);
            push_aa_box(x + arm_dir * 1.25f, base_y + pole_h - 0.48f, base_y + pole_h - 0.24f, z, 0.22f, 0.18f, 1.0f);
        }
    }
    return verts;
}

std::vector<double> compute_building_horizon(
    const star_core::DemGrid& grid,
    const SurfaceLayer& surf,
    const star_core::GeoLocation& obs,
    double ground_elev,
    double eye_height_m,
    bool sea_level_mode,
    bool enable_curvature,
    bool enable_refraction) {
    constexpr int kBins = 720;
    std::vector<double> bins(kBins, -90.0);
    if (sea_level_mode || !surf.loaded || surf.buildings.empty()) {
        return bins;
    }
    constexpr double kEarthRadiusM = 6371000.0;
    constexpr double kRefractionCoeff = 0.13;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    const double rad_to_deg = 180.0 / 3.14159265358979323846;
    const double cos_obs_lat = std::max(0.05, std::cos(obs.latitude_deg * deg_to_rad));
    const double obs_elev = ground_elev + eye_height_m;
    const double curv_factor = (enable_curvature ? 1.0 : 0.0) - (enable_refraction ? kRefractionCoeff : 0.0);

    for (const SurfaceBuilding& b : surf.buildings) {
        const double x = (b.lon - obs.longitude_deg) * deg_to_rad * kEarthRadiusM * cos_obs_lat;
        const double z = -(b.lat - obs.latitude_deg) * deg_to_rad * kEarthRadiusM;
        const double d2 = x * x + z * z;
        if (d2 < 1.0 || d2 > 4500.0 * 4500.0) {
            continue;
        }
        double h_m = ground_elev;
        if (!star_core::sample_dem_elevation(grid, b.lat, b.lon, h_m)) {
            continue;
        }
        const double dist = std::sqrt(d2);
        const double cy = std::cos(static_cast<double>(b.yaw_rad));
        const double sy = std::sin(static_cast<double>(b.yaw_rad));
        const double hw = static_cast<double>(b.half_w_m);
        const double hd = static_cast<double>(b.half_d_m);
        const double curv_drop = (d2 / (2.0 * kEarthRadiusM)) * curv_factor;
        const double top_y = (h_m + static_cast<double>(b.height_m)) - curv_drop - obs_elev;

        // 計算旋轉後四角點之真實方位角與最近距，避免寬長建物邊緣遮蔽低估
        const double center_az = std::atan2(x, -z) * rad_to_deg;
        double min_daz = 0.0, max_daz = 0.0;
        double min_corner_dist = dist;
        for (int ci = 0; ci < 4; ++ci) {
            const double lx = (ci & 1) ? hw : -hw;
            const double lz = (ci & 2) ? hd : -hd;
            const double cx = x + lx * cy - lz * sy;
            const double cz = z + lx * sy + lz * cy;
            const double cd = std::max(1.2, std::sqrt(cx * cx + cz * cz));
            min_corner_dist = std::min(min_corner_dist, cd);
            const double caz = std::atan2(cx, -cz) * rad_to_deg;
            double daz = caz - center_az;
            while (daz > 180.0) daz -= 360.0;
            while (daz < -180.0) daz += 360.0;
            if (ci == 0) {
                min_daz = max_daz = daz;
            } else {
                min_daz = std::min(min_daz, daz);
                max_daz = std::max(max_daz, daz);
            }
        }
        const double eff_dist = std::max(1.2, min_corner_dist);
        const double top_alt = std::atan2(top_y, eff_dist) * rad_to_deg;

        const int bin0 = static_cast<int>(std::floor((center_az + min_daz) * 2.0));
        const int bin1 = static_cast<int>(std::ceil((center_az + max_daz) * 2.0));
        const int span_bins = std::min(kBins / 2, std::max(1, bin1 - bin0));
        for (int b_i = 0; b_i <= span_bins; ++b_i) {
            const int idx = ((bin0 + b_i) % kBins + kBins) % kBins;
            bins[static_cast<std::size_t>(idx)] = std::max(bins[static_cast<std::size_t>(idx)], top_alt);
        }
    }
    return bins;
}

double query_building_horizon(const std::vector<double>& bins, double az_deg) {
    if (bins.size() != 720) return -90.0;
    double az = std::fmod(az_deg, 360.0);
    if (az < 0.0) az += 360.0;
    const int idx = static_cast<int>(std::round(az * 2.0)) % 720;
    return bins[static_cast<std::size_t>(idx)];
}

double sample_building_roof_height(const SurfaceLayer& surf, double lat, double lon) {
    if (!surf.loaded) return 0.0;
    constexpr double kEarthRadiusM = 6371000.0;
    const double deg_to_rad = static_cast<double>(kDegToRad);
    double max_h = 0.0;
    if (!surf.buildings.empty()) {
        for (const SurfaceBuilding& b : surf.buildings) {
            const double cos_lat = std::max(0.05, std::cos(static_cast<double>(b.lat) * deg_to_rad));
            const double dx_e = (lon - static_cast<double>(b.lon)) * deg_to_rad * kEarthRadiusM * cos_lat;
            const double dn_m = (lat - static_cast<double>(b.lat)) * deg_to_rad * kEarthRadiusM;
            if (dx_e * dx_e + dn_m * dn_m > 160.0 * 160.0) {
                continue;
            }
            const double cy = std::cos(static_cast<double>(b.yaw_rad));
            const double sy = std::sin(static_cast<double>(b.yaw_rad));
            const double u = dx_e * cy + dn_m * sy;
            const double v = -dx_e * sy + dn_m * cy;
            if (std::abs(u) <= static_cast<double>(b.half_w_m) + 1.0 &&
                std::abs(v) <= static_cast<double>(b.half_d_m) + 1.0) {
                max_h = std::max(max_h, static_cast<double>(b.height_m));
            }
        }
        return max_h;
    }
    if (surf.width > 0 && surf.height > 0 && !surf.cpu_rgba.empty() &&
        lat >= surf.south && lat <= surf.north && lon >= surf.west && lon <= surf.east) {
        const int px = std::clamp(static_cast<int>((lon - surf.west) / (surf.east - surf.west) * surf.width), 0, surf.width - 1);
        const int py = std::clamp(static_cast<int>((lat - surf.south) / (surf.north - surf.south) * surf.height), 0, surf.height - 1);
        const std::size_t pidx = (static_cast<std::size_t>(py) * static_cast<std::size_t>(surf.width) + static_cast<std::size_t>(px)) * 4;
        if (surf.cpu_rgba[pidx + 3] >= 80) {
            return 8.5;
        }
    }
    return 0.0;
}

SurfaceDownloader::~SurfaceDownloader() {
    if (worker.joinable()) {
        worker.join();
    }
}

void SurfaceDownloader::start(const std::string& meta_json, double lat, double lon, const std::string& name) {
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
    target_surf_path = (out_dir / (name + "_surface.bin")).string();
    {
        std::lock_guard<std::mutex> lk(mtx);
        log_text = "Starting ESA WorldCover + OSM surface fetch...\n";
    }
    worker = std::thread([this, meta_json, lat, lon, name, out_dir]() {
        if (!meta_json.empty() && std::filesystem::exists(meta_json)) {
            std::string sync_log;
            const bool ok = sync_surface_mvt_native(
                meta_json, lat, lon, 4096,
                [this](float pct, const std::string& msg) {
                    progress = std::max(progress.load(), pct / 100.0f);
                    std::lock_guard<std::mutex> lk(mtx);
                    log_text += msg + "\n";
                },
                sync_log);
            {
                std::lock_guard<std::mutex> lk(mtx);
                log_text += sync_log;
            }
            if (ok) progress = 1.0f;
            succeeded = ok;
            completed = true;
            running = false;
            return;
        }
        std::string py_exe = "python";
        if (std::filesystem::exists("C:/Users/nianz/micromamba/python.exe")) {
            py_exe = "C:\\Users\\nianz\\micromamba\\python.exe";
        }
        const std::string script_path = (project_root / "scripts" / "fetch_surface.py").string();
        char inner_cmd[1536];
        if (!meta_json.empty() && std::filesystem::exists(meta_json)) {
            std::snprintf(inner_cmd, sizeof(inner_cmd),
                "\"%s\" -u \"%s\" --ascii --meta \"%s\" --obs-lat %.6f --obs-lon %.6f",
                py_exe.c_str(), script_path.c_str(), meta_json.c_str(), lat, lon);
        } else {
            std::snprintf(inner_cmd, sizeof(inner_cmd),
                "\"%s\" -u \"%s\" --ascii --lat %.6f --lon %.6f --out \"%s\" --name \"%s\"",
                py_exe.c_str(), script_path.c_str(), lat, lon, out_dir.string().c_str(), name.c_str());
        }
        std::string full_cmd;
#ifdef _WIN32
        full_cmd = std::string("\"set PYTHONIOENCODING=utf-8 && ") + inner_cmd + " 2>&1\"";
        FILE* pipe = _popen(full_cmd.c_str(), "r");
#else
        full_cmd = std::string("PYTHONIOENCODING=utf-8 ") + inner_cmd + " 2>&1";
        FILE* pipe = popen(full_cmd.c_str(), "r");
#endif
        if (!pipe) {
            std::lock_guard<std::mutex> lk(mtx);
            log_text += "Failed to launch Python process.\n";
            succeeded = false;
            completed = true;
            running = false;
            return;
        }
        char line[512];
        while (fgets(line, sizeof(line), pipe) != nullptr) {
            if (std::strstr(line, "WorldCover")) {
                progress = std::max(progress.load(), 0.35f);
            } else if (std::strstr(line, "OpenFreeMap") || std::strstr(line, "OpenStreetMap")) {
                progress = std::max(progress.load(), 0.65f);
            } else if (std::strstr(line, "MVT parsed") || std::strstr(line, "OSM parsed")) {
                progress = std::max(progress.load(), 0.88f);
            } else if (std::strstr(line, "Saved")) {
                progress = 1.0f;
            }
            std::lock_guard<std::mutex> lk(mtx);
            log_text += line;
        }
#ifdef _WIN32
        const int rc = _pclose(pipe);
#else
        const int rc = pclose(pipe);
#endif
        if (rc != 0) {
            std::lock_guard<std::mutex> lk(mtx);
            log_text += "\nProcess exited with code " + std::to_string(rc) + "\n";
        } else {
            progress = 1.0f;
        }
        succeeded = (rc == 0);
        completed = true;
        running = false;
    });
}

}  // namespace astro_ui
