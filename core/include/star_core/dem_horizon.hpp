#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "star_core/astro_math.hpp"

namespace star_core {

/// 二進位高程網格（支援從 DEM .bin + .json 或 ASCII Grid 載入）
struct DemGrid {
    int width = 0;
    int height = 0;
    double origin_lat_deg = 0.0;     // 西南角或起始點緯度
    double origin_lon_deg = 0.0;     // 西南角或起始點經度
    double cell_size_lat_deg = 0.0;  // 緯度方向每格解析度（度）
    double cell_size_lon_deg = 0.0;  // 經度方向每格解析度（度）
    float nodata_value = -9999.0f;
    std::vector<float> elevations_m; // Row-major: [row * width + col]
};

/// 地形遮蔽計算參數
struct HorizonConfig {
    double azimuth_step_deg = 1.0;        // 方位角步進（建議 0.5° 或 1.0°）
    double max_distance_m = 50000.0;      // 最大光線步進距離（公尺）
    double ray_step_m = 50.0;             // 光線步進間距（公尺）
    double observer_height_m = 1.7;       // 觀測者眼睛離地高度（公尺）
    bool enable_earth_curvature = true;   // 是否啟用地球曲率修正
    bool enable_refraction = true;        // 是否啟用標準大氣折射修正 (k ≈ 0.13)
    bool sea_level_mode = false;          // 海平面模式：無任何地形遮擋（僅依海拔與曲率計算理論海平面）
};

/// 360 度地平線最大遮蔽仰角曲線
struct HorizonProfile {
    double azimuth_step_deg = 1.0;
    std::vector<double> max_altitude_deg;  // 每個方位角槽位對應的最大遮蔽仰角（度）
};

/// 從二進位檔案與基本參數讀取 DEM（純標準 C++17 I/O，不依賴 OS API）
bool load_dem_binary(const std::string& bin_path, DemGrid& out_grid);

/// 在 DEM 網格上雙線性內插指定經緯度的海拔高度
bool sample_dem_elevation(const DemGrid& grid, double lat_deg, double lon_deg, double& out_elev_m);

/// 沿 360 度方位角進行 Ray-marching，計算地平線最大遮蔽仰角曲線
HorizonProfile compute_horizon_profile(
    const DemGrid& grid,
    const GeoLocation& observer,
    const HorizonConfig& config = HorizonConfig{});

/// 根據給定方位角內插查詢該方向的地平線遮蔽仰角
double query_horizon_altitude(const HorizonProfile& profile, double azimuth_deg);

}  // namespace star_core
