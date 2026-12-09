#pragma once

#include <string>
#include <vector>

#include "star_core/astro_math.hpp"

namespace star_core {

/// 單一時段氣象觀測/預報資料（對應 Open-Meteo / CWA Open Data）
struct WeatherForecast {
    std::string location_name;
    std::string timestamp_iso8601;
    int year = 2026;
    int month = 1;
    int day = 1;
    int hour = 0;
    double cloud_cover_pct = 0.0;    // 總雲量 (0.0 ~ 100.0 %)
    double cloud_low_pct = 0.0;      // 低雲量 (%)
    double cloud_mid_pct = 0.0;      // 中雲量 (%)
    double cloud_high_pct = 0.0;     // 高雲量 (%)
    double visibility_km = 20.0;     // 能見度（公里）
    double humidity_pct = 60.0;      // 相對濕度 (%)
    double temperature_c = 15.0;     // 氣溫 (°C)
    double dew_point_c = 8.0;        // 露點溫度 (°C)
};

/// 單一月份長期歷史氣候統計（Climatology）
struct MonthlyClimateStats {
    int month = 1;                     // 1 ~ 12
    double avg_night_cloud_pct = 50.0; // 多年夜間平均雲量 (%)
    double clear_night_prob_pct = 50.0;// 晴夜機率 (雲量 < 30% 比例, %)
    double avg_humidity_pct = 70.0;    // 平均相對濕度 (%)
    double avg_temp_c = 12.0;          // 平均夜間氣溫 (°C)
};

enum class WeatherSourceMode {
    ManualOrDefault,
    ShortTermForecast,
    LongTermClimatology
};

/// 綜合觀星條件評估結果
struct StargazingEvaluation {
    double overall_score_100 = 0.0;  // 綜合評分 (0 ~ 100)
    double weather_score_100 = 0.0;  // 氣象清晰度分數 (0 ~ 100)
    double dark_sky_score_100 = 0.0; // 天文黑夜與無月光干擾分數 (0 ~ 100)
    bool fog_dew_risk = false;       // 氣溫-露點差 < 2°C（高山起霧／鏡頭結露風險）
    WeatherSourceMode mode = WeatherSourceMode::ManualOrDefault;
};

/// 計算簡易觀星適宜度指數 (0.0 ~ 1.0)，綜合分層雲量與能見度
double compute_stargazing_clarity(const WeatherForecast& forecast);

/// 綜合氣象（即時預報或長期氣候）、太陽暮光與月光干擾，評估觀星條件
StargazingEvaluation evaluate_stargazing_condition(
    const WeatherForecast& weather,
    WeatherSourceMode mode,
    double sun_alt_deg,
    double moon_alt_deg,
    double moon_illumination);

}  // namespace star_core
