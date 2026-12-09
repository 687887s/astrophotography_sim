#include "star_core/photo_planner.hpp"

#include <algorithm>
#include <cmath>

namespace star_core {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

bool is_leap_year(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int days_in_month_utc(int y, int m) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 30;
    }
    if (m == 2 && is_leap_year(y)) {
        return 29;
    }
    return kDays[m - 1];
}

UtcDateTime add_minutes_utc(UtcDateTime dt, int add_min) {
    dt.minute += add_min;
    while (dt.minute >= 60) {
        dt.minute -= 60;
        dt.hour += 1;
    }
    while (dt.minute < 0) {
        dt.minute += 60;
        dt.hour -= 1;
    }
    while (dt.hour >= 24) {
        dt.hour -= 24;
        dt.day += 1;
        const int dim = days_in_month_utc(dt.year, dt.month);
        if (dt.day > dim) {
            dt.day = 1;
            dt.month += 1;
            if (dt.month > 12) {
                dt.month = 1;
                dt.year += 1;
            }
        }
    }
    while (dt.hour < 0) {
        dt.hour += 24;
        dt.day -= 1;
        if (dt.day < 1) {
            dt.month -= 1;
            if (dt.month < 1) {
                dt.month = 12;
                dt.year -= 1;
            }
            dt.day = days_in_month_utc(dt.year, dt.month);
        }
    }
    return dt;
}

}  // namespace

CameraFovResult compute_camera_fov(const CameraSetup& cam) {
    CameraFovResult res;
    const double f = std::max(1.0, cam.focal_length_mm);
    const double w = std::max(1.0, cam.portrait ? cam.sensor.height_mm : cam.sensor.width_mm);
    const double h = std::max(1.0, cam.portrait ? cam.sensor.width_mm : cam.sensor.height_mm);
    const double diag = std::hypot(w, h);

    res.hfov_deg = 2.0 * std::atan(w / (2.0 * f)) * kRadToDeg;
    res.vfov_deg = 2.0 * std::atan(h / (2.0 * f)) * kRadToDeg;
    res.dfov_deg = 2.0 * std::atan(diag / (2.0 * f)) * kRadToDeg;
    res.pixel_scale_arcsec_px = 206.265 * std::max(0.1, cam.sensor.pixel_pitch_um) / f;
    res.crop_factor = 43.2666 / diag;  // 相對 36x24mm 全片幅對角線
    return res;
}

ExposureRecommendation compute_exposure_recommendation(
    const CameraSetup& cam,
    double target_dec_deg) {
    ExposureRecommendation rec;
    const CameraFovResult fov = compute_camera_fov(cam);
    const double f = std::max(1.0, cam.focal_length_mm);
    const double n = std::max(0.7, cam.aperture_f_stop);
    const double p = std::max(0.5, cam.sensor.pixel_pitch_um);
    const double cos_dec = std::max(0.15, std::cos(std::clamp(std::abs(target_dec_deg), 0.0, 89.0) * kDegToRad));

    // NPF 法則（Frédéric Michaud 完整公式）
    rec.npf_pinpoint_sec = (16.856 * n + 0.0997 * f + 13.713 * p) / (f * cos_dec);
    rec.npf_relaxed_sec = rec.npf_pinpoint_sec * 2.0;
    rec.rule500_sec = 500.0 / (f * fov.crop_factor);
    return rec;
}

NightlyWindowSummary scan_nightly_window(
    const EquatorialCoord& target_eq,
    const GeoLocation& obs,
    const HorizonProfile& horizon,
    bool sea_level_mode,
    const UtcDateTime& start_utc,
    int duration_hours,
    double min_alt_deg) {
    NightlyWindowSummary sum;
    const int step_min = 15;
    const int steps = std::max(1, duration_hours * 4);
    sum.slots.reserve(static_cast<std::size_t>(steps + 1));

    double best_score_alt = -999.0;
    for (int i = 0; i <= steps; ++i) {
        const UtcDateTime u = add_minutes_utc(start_utc, i * step_min);
        const double jd = compute_julian_date(u);
        const HorizontalCoord thz = equatorial_to_horizontal(target_eq, obs, u);
        const double hor_alt = sea_level_mode ? 0.0 : query_horizon_altitude(horizon, thz.azimuth_deg);
        const HorizontalCoord sun_hz = equatorial_to_horizontal(compute_sun_equatorial(jd), obs, u);
        const MoonState moon = compute_moon_state(jd);
        const HorizontalCoord moon_hz = equatorial_to_horizontal(moon.eq, obs, u);

        NightlyWindowSlot slot;
        slot.utc = u;
        slot.target_az_deg = thz.azimuth_deg;
        slot.target_alt_deg = thz.altitude_deg;
        slot.horizon_alt_deg = hor_alt;
        slot.sun_alt_deg = sun_hz.altitude_deg;
        slot.moon_alt_deg = moon_hz.altitude_deg;
        slot.moon_illum = moon.illumination;
        slot.above_terrain = (thz.altitude_deg > hor_alt + 0.5) && (thz.altitude_deg >= min_alt_deg);
        slot.is_dark = (sun_hz.altitude_deg <= -12.0);
        slot.is_astro_dark = (sun_hz.altitude_deg <= -18.0);
        slot.moon_clear = (moon_hz.altitude_deg <= 0.0) || (moon.illumination < 0.25);
        slot.shootable = slot.above_terrain && slot.is_dark;
        slot.ideal_dark = slot.above_terrain && slot.is_astro_dark && slot.moon_clear;

        if (slot.shootable) {
            if (!sum.has_shootable_window) {
                sum.has_shootable_window = true;
                sum.window_start_utc = u;
            }
            sum.window_end_utc = u;
            sum.total_shootable_minutes += step_min;
            if (slot.ideal_dark) {
                sum.total_ideal_minutes += step_min;
            }
            const double rank = thz.altitude_deg + (slot.ideal_dark ? 25.0 : 0.0);
            if (rank > best_score_alt) {
                best_score_alt = rank;
                sum.best_utc = u;
                sum.best_alt_deg = thz.altitude_deg;
            }
        }
        sum.slots.push_back(slot);
    }
    return sum;
}

std::vector<MultiNightDaySummary> scan_multi_night_windows(
    const EquatorialCoord& target_eq,
    const GeoLocation& obs,
    const HorizonProfile& horizon,
    bool sea_level_mode,
    const UtcDateTime& first_night_start_utc,
    int num_days,
    int night_duration_hours,
    double min_alt_deg) {
    std::vector<MultiNightDaySummary> days;
    const int n = std::clamp(num_days, 1, 90);
    days.reserve(static_cast<std::size_t>(n));

    for (int d = 0; d < n; ++d) {
        const UtcDateTime start_u = add_minutes_utc(first_night_start_utc, d * 1440);
        const NightlyWindowSummary win = scan_nightly_window(
            target_eq, obs, horizon, sea_level_mode, start_u, night_duration_hours, min_alt_deg);

        const UtcDateTime mid_u = add_minutes_utc(start_u, (night_duration_hours * 60) / 2);
        const MoonState moon_mid = compute_moon_state(compute_julian_date(mid_u));

        MultiNightDaySummary item;
        item.night_start_utc = start_u;
        item.best_utc = win.has_shootable_window ? win.best_utc : mid_u;
        item.best_alt_deg = win.has_shootable_window ? win.best_alt_deg : -90.0;
        item.moon_illum_pct = moon_mid.illumination * 100.0;
        item.shootable_minutes = win.total_shootable_minutes;
        item.ideal_dark_minutes = win.total_ideal_minutes;
        if (win.has_shootable_window && win.total_shootable_minutes > 0) {
            const double dur_pts = std::min(1.0, static_cast<double>(win.total_ideal_minutes) / 300.0) * 55.0
                                 + std::min(1.0, static_cast<double>(win.total_shootable_minutes) / 360.0) * 10.0;
            const double alt_pts = std::clamp(win.best_alt_deg / 70.0, 0.0, 1.0) * 20.0;
            const double moon_pts = (1.0 - std::clamp(moon_mid.illumination, 0.0, 1.0)) * 15.0;
            item.score_100 = std::clamp(dur_pts + alt_pts + moon_pts, 0.0, 100.0);
        } else {
            item.score_100 = 0.0;
        }
        days.push_back(item);
    }
    return days;
}

}  // namespace star_core
