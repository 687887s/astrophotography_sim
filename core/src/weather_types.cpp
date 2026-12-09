#include "star_core/weather_types.hpp"

#include <algorithm>

namespace star_core {

double compute_stargazing_clarity(const WeatherForecast& forecast) {
    // 若有分層雲量資訊，對遮蔽影響最大的低/中雲賦予較高權重，高雲薄捲雲影響較輕
    const bool has_layers =
        (forecast.cloud_low_pct > 0.0 || forecast.cloud_mid_pct > 0.0 || forecast.cloud_high_pct > 0.0);

    double effective_cloud = forecast.cloud_cover_pct;
    if (has_layers) {
        const double weighted =
            0.55 * forecast.cloud_low_pct +
            0.35 * forecast.cloud_mid_pct +
            0.20 * forecast.cloud_high_pct;
        effective_cloud = std::max(forecast.cloud_cover_pct * 0.6, std::min(100.0, weighted));
    }

    const double cloud_factor = std::clamp(1.0 - (effective_cloud / 100.0), 0.0, 1.0);
    const double vis_factor = std::clamp(forecast.visibility_km / 20.0, 0.0, 1.0);
    return cloud_factor * (0.7 + 0.3 * vis_factor);
}

StargazingEvaluation evaluate_stargazing_condition(
    const WeatherForecast& weather,
    WeatherSourceMode mode,
    double sun_alt_deg,
    double moon_alt_deg,
    double moon_illumination) {
    StargazingEvaluation eval;
    eval.mode = mode;

    const double clarity = compute_stargazing_clarity(weather);
    const double dew_margin = weather.temperature_c - weather.dew_point_c;
    eval.fog_dew_risk = (mode != WeatherSourceMode::LongTermClimatology) &&
                        (dew_margin < 2.0 || weather.humidity_pct >= 92.0);

    double weather_score = clarity * 100.0;
    if (eval.fog_dew_risk) {
        weather_score *= 0.75;
    }
    eval.weather_score_100 = std::clamp(weather_score, 0.0, 100.0);

    // 太陽暮光評分
    double sun_factor = 1.0;
    if (sun_alt_deg > 0.0) {
        sun_factor = 0.0;
    } else if (sun_alt_deg > -6.0) {
        sun_factor = 0.08;
    } else if (sun_alt_deg > -12.0) {
        sun_factor = 0.35;
    } else if (sun_alt_deg > -18.0) {
        sun_factor = 0.75;
    }

    // 月光干擾（僅在月球位於地平線以上時扣分）
    double moon_factor = 1.0;
    if (moon_alt_deg > 0.0) {
        const double alt_weight = std::clamp(moon_alt_deg / 30.0, 0.25, 1.0);
        moon_factor = std::clamp(1.0 - 0.55 * moon_illumination * alt_weight, 0.35, 1.0);
    }

    eval.dark_sky_score_100 = std::clamp(sun_factor * moon_factor * 100.0, 0.0, 100.0);
    eval.overall_score_100 = std::clamp(
        (eval.weather_score_100 * 0.01) * (eval.dark_sky_score_100 * 0.01) * 100.0,
        0.0, 100.0);
    return eval;
}

}  // namespace star_core
