#pragma once

#include <string>
#include <vector>

#include "star_core/astro_math.hpp"
#include "star_core/dem_horizon.hpp"

namespace star_core {

/// 相機感光元件規格
struct SensorSpec {
    std::string name;
    double width_mm = 36.0;
    double height_mm = 24.0;
    double pixel_pitch_um = 5.9;
};

/// 相機與鏡頭設定
struct CameraSetup {
    SensorSpec sensor;
    double focal_length_mm = 24.0;
    double aperture_f_stop = 2.8;
    double roll_deg = 0.0;
    bool portrait = false;
};

/// 視場角與解析尺度計算結果
struct CameraFovResult {
    double hfov_deg = 0.0;
    double vfov_deg = 0.0;
    double dfov_deg = 0.0;
    double pixel_scale_arcsec_px = 0.0;
    double crop_factor = 1.0;
};

/// NPF 法則與 500 法則安全快門建議
struct ExposureRecommendation {
    double npf_pinpoint_sec = 0.0;
    double npf_relaxed_sec = 0.0;
    double rule500_sec = 0.0;
};

/// 夜間單一時段（每 15 分鐘）目標可拍性評估
struct NightlyWindowSlot {
    UtcDateTime utc;
    double target_az_deg = 0.0;
    double target_alt_deg = 0.0;
    double horizon_alt_deg = 0.0;
    double sun_alt_deg = 0.0;
    double moon_alt_deg = 0.0;
    double moon_illum = 0.0;
    bool above_terrain = false;
    bool is_dark = false;        // 太陽仰角 <= -12°
    bool is_astro_dark = false;  // 太陽仰角 <= -18°
    bool moon_clear = false;     // 月亮在地平線下或月相 < 25%
    bool shootable = false;      // above_terrain && is_dark
    bool ideal_dark = false;     // above_terrain && is_astro_dark && moon_clear
};

/// 整夜目標可拍窗口掃描摘要
struct NightlyWindowSummary {
    std::vector<NightlyWindowSlot> slots;
    UtcDateTime best_utc;
    double best_alt_deg = -90.0;
    bool has_shootable_window = false;
    UtcDateTime window_start_utc;
    UtcDateTime window_end_utc;
    int total_shootable_minutes = 0;
    int total_ideal_minutes = 0;
};

/// 計算相機視場角 (HFOV / VFOV / DFOV) 與像元尺度
CameraFovResult compute_camera_fov(const CameraSetup& cam);

/// 依 NPF 法則與 500 法則計算不拖線安全快門時間（秒）
ExposureRecommendation compute_exposure_recommendation(
    const CameraSetup& cam,
    double target_dec_deg);

/// 掃描指定夜間區間內，目標天體相對於地形遮蔽、暮光與月光的可拍攝窗口（步進 15 分鐘）
NightlyWindowSummary scan_nightly_window(
    const EquatorialCoord& target_eq,
    const GeoLocation& obs,
    const HorizonProfile& horizon,
    bool sea_level_mode,
    const UtcDateTime& start_utc,
    int duration_hours = 12,
    double min_alt_deg = 5.0);

/// 單日（當夜）可拍條件彙整，供 30 天最佳拍攝日掃描使用
struct MultiNightDaySummary {
    UtcDateTime night_start_utc;
    UtcDateTime best_utc;
    double best_alt_deg = -90.0;
    double moon_illum_pct = 0.0;
    int shootable_minutes = 0;
    int ideal_dark_minutes = 0;
    double score_100 = 0.0;
};

/// 連續掃描多天（預設 30 天）目標天體之夜間可拍窗口與月相干擾
std::vector<MultiNightDaySummary> scan_multi_night_windows(
    const EquatorialCoord& target_eq,
    const GeoLocation& obs,
    const HorizonProfile& horizon,
    bool sea_level_mode,
    const UtcDateTime& first_night_start_utc,
    int num_days = 30,
    int night_duration_hours = 12,
    double min_alt_deg = 5.0);

}  // namespace star_core
