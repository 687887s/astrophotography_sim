#pragma once

namespace star_core {

/// UTC 日期時間結構
struct UtcDateTime {
    int year = 2026;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    double second = 0.0;
};

/// 地理座標（WGS84 經緯度與海拔）
struct GeoLocation {
    double latitude_deg = 0.0;   // 北緯為正 (-90 ~ +90)
    double longitude_deg = 0.0;  // 東經為正 (-180 ~ +180)
    double elevation_m = 0.0;    // 海拔高度（公尺）
};

/// 赤道座標 (J2000 / ICRS)
struct EquatorialCoord {
    double ra_hours = 0.0;  // 赤經 (0 ~ 24 小時)
    double dec_deg = 0.0;   // 赤緯 (-90 ~ +90 度)
};

/// 地平座標（北起順時針方位角 + 仰角）
struct HorizontalCoord {
    double azimuth_deg = 0.0;   // 方位角：北=0°, 東=90°, 南=180°, 西=270°
    double altitude_deg = 0.0;  // 仰角：地平線=0°, 天頂=+90°, 地平線下為負
};

/// 計算儒略日 (Julian Date)
double compute_julian_date(const UtcDateTime& utc);

/// 計算格林威治平恆星時 (GMST, 單位：度 [0, 360))
double compute_gmst_deg(double jd);

/// 計算地方恆星時 (LST, 單位：度 [0, 360))
double compute_lst_deg(double jd, double longitude_deg);

/// 赤道座標 (RA/Dec) 轉地平座標 (Azimuth/Altitude)
HorizontalCoord equatorial_to_horizontal(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc);

/// 地平座標 (Azimuth/Altitude) 反算赤道座標 (RA/Dec)
EquatorialCoord horizontal_to_equatorial(
    const HorizontalCoord& hz,
    const GeoLocation& observer,
    const UtcDateTime& utc);

/// 銀道座標 (Galactic l, b) 轉 J2000 赤道座標 (RA/Dec)
EquatorialCoord galactic_to_equatorial(double l_deg, double b_deg);

/// 計算太陽 J2000 赤道座標（精度約 0.01 度）
EquatorialCoord compute_sun_equatorial(double jd);

/// 月球位置與月相資訊
struct MoonState {
    EquatorialCoord eq;
    double illumination = 0.0;     // 照明比例 [0.0 = 朔/新月, 1.0 = 望/滿月]
    double phase_angle_deg = 0.0;  // 日月距角（度）
};

/// 計算月球 J2000 赤道座標與月相照明比例
MoonState compute_moon_state(double jd);

/// 暮光與觀星時段分類
enum class TwilightPhase {
    Day,           // Sun > 0°
    Civil,         // -6° <= Sun <= 0°
    Nautical,      // -12° <= Sun < -6°
    Astronomical,  // -18° <= Sun < -12°
    Night          // Sun < -18° (完全天文黑夜)
};

/// 依太陽仰角判斷暮光時段
TwilightPhase classify_twilight(double sun_alt_deg);

/// 計算天體之時角 Hour Angle（小時，範圍 [-12, +12]，負值表位於東方尚未中天，正值表已過中天向西）
double compute_hour_angle_hours(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc);

/// 計算視差角 Parallactic Angle（度，天球北極方向與天頂方向之間的夾角，供赤道儀場旋與拍攝角度評估）
double compute_parallactic_angle_deg(
    const EquatorialCoord& eq,
    const GeoLocation& observer,
    const UtcDateTime& utc);

}  // namespace star_core
