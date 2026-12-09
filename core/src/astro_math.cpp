#include "star_core/astro_math.hpp"

#include <cmath>

namespace star_core {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

double normalize_deg(double deg) {
    double res = std::fmod(deg, 360.0);
    if (res < 0.0) {
        res += 360.0;
    }
    return res;
}

}  // namespace

double compute_julian_date(const UtcDateTime& utc) {
    int y = utc.year;
    int m = utc.month;
    if (m <= 2) {
        y -= 1;
        m += 12;
    }

    const int a = y / 100;
    const int b = 2 - a + (a / 4);

    const double day_fraction =
        (static_cast<double>(utc.hour) +
         static_cast<double>(utc.minute) / 60.0 +
         utc.second / 3600.0) /
        24.0;

    const double jd =
        std::floor(365.25 * static_cast<double>(y + 4716)) +
        std::floor(30.6001 * static_cast<double>(m + 1)) +
        static_cast<double>(utc.day) + day_fraction +
        static_cast<double>(b) - 1524.5;

    return jd;
}

double compute_gmst_deg(double jd) {
    // IAU 1982 / Meeus Ch. 12: T 為自 J2000.0 起的儒略世紀數
    const double t = (jd - 2451545.0) / 36525.0;
    const double gmst =
        280.46061837 +
        360.98564736629 * (jd - 2451545.0) +
        0.000387933 * t * t -
        (t * t * t) / 38710000.0;

    return normalize_deg(gmst);
}

double compute_lst_deg(double jd, double longitude_deg) {
    return normalize_deg(compute_gmst_deg(jd) + longitude_deg);
}

HorizontalCoord equatorial_to_horizontal(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc) {
    const double jd = compute_julian_date(utc);
    const double lst_deg = compute_lst_deg(jd, observer.longitude_deg);

    const double ra_deg = eq.ra_hours * 15.0;
    const double ha_rad = normalize_deg(lst_deg - ra_deg) * kDegToRad;
    const double dec_rad = eq.dec_deg * kDegToRad;
    const double lat_rad = observer.latitude_deg * kDegToRad;

    const double sin_alt =
        std::sin(lat_rad) * std::sin(dec_rad) +
        std::cos(lat_rad) * std::cos(dec_rad) * std::cos(ha_rad);

    // 防止浮點數誤差超出 [-1, 1]
    const double clamped_sin_alt = (sin_alt > 1.0) ? 1.0 : (sin_alt < -1.0 ? -1.0 : sin_alt);
    const double alt_rad = std::asin(clamped_sin_alt);

    // 北起順時針方位角 (N=0°, E=90°, S=180°, W=270°)
    const double east_comp = -std::cos(dec_rad) * std::sin(ha_rad);
    const double north_comp =
        std::sin(dec_rad) * std::cos(lat_rad) -
        std::cos(dec_rad) * std::sin(lat_rad) * std::cos(ha_rad);

    double az_deg = std::atan2(east_comp, north_comp) * kRadToDeg;
    az_deg = normalize_deg(az_deg);

    HorizontalCoord result;
    result.azimuth_deg = az_deg;
    result.altitude_deg = alt_rad * kRadToDeg;
    return result;
}

EquatorialCoord horizontal_to_equatorial(
    const HorizontalCoord& hz,
    const GeoLocation& observer,
    const UtcDateTime& utc) {
    const double jd = compute_julian_date(utc);
    const double lst_deg = compute_lst_deg(jd, observer.longitude_deg);

    const double az_rad = hz.azimuth_deg * kDegToRad;
    const double alt_rad = hz.altitude_deg * kDegToRad;
    const double lat_rad = observer.latitude_deg * kDegToRad;

    const double sin_dec =
        std::sin(lat_rad) * std::sin(alt_rad) +
        std::cos(lat_rad) * std::cos(alt_rad) * std::cos(az_rad);
    const double clamped_sin_dec = (sin_dec > 1.0) ? 1.0 : (sin_dec < -1.0 ? -1.0 : sin_dec);
    const double dec_rad = std::asin(clamped_sin_dec);

    const double y = -std::cos(alt_rad) * std::sin(az_rad);
    const double x =
        std::sin(alt_rad) * std::cos(lat_rad) -
        std::cos(alt_rad) * std::sin(lat_rad) * std::cos(az_rad);
    const double ha_deg = std::atan2(y, x) * kRadToDeg;

    const double ra_deg = normalize_deg(lst_deg - ha_deg);

    EquatorialCoord result;
    result.ra_hours = ra_deg / 15.0;
    result.dec_deg = dec_rad * kRadToDeg;
    return result;
}

EquatorialCoord galactic_to_equatorial(double l_deg, double b_deg) {
    // IAU 1958 / J2000 銀道北極: alpha_NGP = 192.85948°, delta_NGP = 27.12825°, l_NCP = 122.93192°
    constexpr double kAlphaNgpRad = 192.85948 * kDegToRad;
    constexpr double kDeltaNgpRad = 27.12825 * kDegToRad;
    constexpr double kLNcpRad = 122.93192 * kDegToRad;

    const double l_rad = l_deg * kDegToRad;
    const double b_rad = b_deg * kDegToRad;

    const double sin_dec =
        std::sin(b_rad) * std::sin(kDeltaNgpRad) +
        std::cos(b_rad) * std::cos(kDeltaNgpRad) * std::cos(kLNcpRad - l_rad);
    const double clamped_sin_dec = (sin_dec > 1.0) ? 1.0 : (sin_dec < -1.0 ? -1.0 : sin_dec);
    const double dec_rad = std::asin(clamped_sin_dec);

    const double y = std::cos(b_rad) * std::sin(kLNcpRad - l_rad);
    const double x =
        std::sin(b_rad) * std::cos(kDeltaNgpRad) -
        std::cos(b_rad) * std::sin(kDeltaNgpRad) * std::cos(kLNcpRad - l_rad);

    const double ra_deg = normalize_deg((std::atan2(y, x) + kAlphaNgpRad) * kRadToDeg);
    return {ra_deg / 15.0, dec_rad * kRadToDeg};
}

EquatorialCoord compute_sun_equatorial(double jd) {
    const double d = jd - 2451545.0;
    const double g = normalize_deg(357.529 + 0.98560028 * d) * kDegToRad;
    const double q = normalize_deg(280.459 + 0.98564736 * d);
    const double l_sun = normalize_deg(q + 1.915 * std::sin(g) + 0.020 * std::sin(2.0 * g)) * kDegToRad;
    const double eps = (23.439 - 0.00000036 * d) * kDegToRad;

    const double sin_dec = std::sin(eps) * std::sin(l_sun);
    const double dec_deg = std::asin((sin_dec > 1.0) ? 1.0 : (sin_dec < -1.0 ? -1.0 : sin_dec)) * kRadToDeg;
    const double ra_deg = normalize_deg(std::atan2(std::cos(eps) * std::sin(l_sun), std::cos(l_sun)) * kRadToDeg);
    return {ra_deg / 15.0, dec_deg};
}

MoonState compute_moon_state(double jd) {
    // Meeus / Schlyter 低階太陽系解析式（精簡高精度版，誤差 < 0.5°）
    const double d = jd - 2451545.0;
    const double t = d / 36525.0;

    const double l_prime = normalize_deg(218.3164477 + 481267.88123421 * t);
    const double d_moon = normalize_deg(297.8501921 + 445267.1114034 * t) * kDegToRad;
    const double m_sun = normalize_deg(357.5291092 + 35999.0502909 * t) * kDegToRad;
    const double m_moon = normalize_deg(134.9633964 + 477198.8675055 * t) * kDegToRad;
    const double f_moon = normalize_deg(93.2720950 + 483202.0175233 * t) * kDegToRad;

    // 主要黃經週期攝動項（度）
    const double lon_deg = normalize_deg(
        l_prime +
        6.289 * std::sin(m_moon) +
        1.274 * std::sin(2.0 * d_moon - m_moon) +
        0.658 * std::sin(2.0 * d_moon) +
        0.214 * std::sin(2.0 * m_moon) -
        0.186 * std::sin(m_sun) -
        0.114 * std::sin(2.0 * f_moon));

    // 主要黃緯攝動項（度）
    const double lat_deg =
        5.128 * std::sin(f_moon) +
        0.280 * std::sin(m_moon + f_moon) +
        0.277 * std::sin(m_moon - f_moon) +
        0.173 * std::sin(2.0 * d_moon - f_moon);

    const double lon_rad = lon_deg * kDegToRad;
    const double lat_rad = lat_deg * kDegToRad;
    const double eps = (23.439 - 0.00000036 * d) * kDegToRad;

    const double sin_dec =
        std::sin(lat_rad) * std::cos(eps) +
        std::cos(lat_rad) * std::sin(eps) * std::sin(lon_rad);
    const double dec_rad = std::asin((sin_dec > 1.0) ? 1.0 : (sin_dec < -1.0 ? -1.0 : sin_dec));

    const double y = std::sin(lon_rad) * std::cos(eps) - std::tan(lat_rad) * std::sin(eps);
    const double x = std::cos(lon_rad);
    const double ra_deg = normalize_deg(std::atan2(y, x) * kRadToDeg);

    const EquatorialCoord sun_eq = compute_sun_equatorial(jd);
    const double sun_ra_rad = sun_eq.ra_hours * 15.0 * kDegToRad;
    const double sun_dec_rad = sun_eq.dec_deg * kDegToRad;
    const double moon_ra_rad = ra_deg * kDegToRad;

    const double cos_psi =
        std::sin(sun_dec_rad) * std::sin(dec_rad) +
        std::cos(sun_dec_rad) * std::cos(dec_rad) * std::cos(sun_ra_rad - moon_ra_rad);
    const double clamped_psi = (cos_psi > 1.0) ? 1.0 : (cos_psi < -1.0 ? -1.0 : cos_psi);
    const double psi_deg = std::acos(clamped_psi) * kRadToDeg;
    const double illum = 0.5 * (1.0 - clamped_psi);

    MoonState state;
    state.eq = {ra_deg / 15.0, dec_rad * kRadToDeg};
    state.phase_angle_deg = psi_deg;
    state.illumination = illum;
    return state;
}

TwilightPhase classify_twilight(double sun_alt_deg) {
    if (sun_alt_deg > 0.0) {
        return TwilightPhase::Day;
    }
    if (sun_alt_deg >= -6.0) {
        return TwilightPhase::Civil;
    }
    if (sun_alt_deg >= -12.0) {
        return TwilightPhase::Nautical;
    }
    if (sun_alt_deg >= -18.0) {
        return TwilightPhase::Astronomical;
    }
    return TwilightPhase::Night;
}

double compute_hour_angle_hours(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc) {
    const double jd = compute_julian_date(utc);
    const double lst_hours = compute_lst_deg(jd, observer.longitude_deg) / 15.0;
    double ha = std::fmod(lst_hours - eq.ra_hours, 24.0);
    if (ha > 12.0) {
        ha -= 24.0;
    } else if (ha < -12.0) {
        ha += 24.0;
    }
    return ha;
}

double compute_parallactic_angle_deg(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc) {
    const double ha_rad = compute_hour_angle_hours(eq, observer, utc) * 15.0 * kDegToRad;
    const double lat_rad = observer.latitude_deg * kDegToRad;
    const double dec_rad = eq.dec_deg * kDegToRad;
    const double y = std::sin(ha_rad);
    const double x = std::tan(lat_rad) * std::cos(dec_rad) - std::sin(dec_rad) * std::cos(ha_rad);
    return std::atan2(y, x) * kRadToDeg;
}

}  // namespace star_core
