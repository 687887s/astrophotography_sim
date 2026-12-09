#include <cmath>
#include <iostream>
#include <vector>

#ifdef STAR_USE_SIMPLE_TEST
#include <cassert>
#define TEST_CASE(name, tags) void test_##__LINE__()
#else
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#endif

#include "star_core/astro_math.hpp"
#include "star_core/dem_horizon.hpp"
#include "star_core/star_catalog.hpp"
#include "star_core/weather_types.hpp"
#include "star_core/photo_planner.hpp"

namespace {

bool approx_equal(double a, double b, double tol) {
    return std::abs(a - b) <= tol;
}

void run_all_checks() {
    using namespace star_core;

    // 1. 驗證 J2000.0 儒略日與 GMST
    {
        UtcDateTime j2000{2000, 1, 1, 12, 0, 0.0};
        const double jd = compute_julian_date(j2000);
        const double gmst = compute_gmst_deg(jd);
        if (!approx_equal(jd, 2451545.0, 1e-9) || !approx_equal(gmst, 280.46061837, 1e-5)) {
            std::cerr << "[FAIL] J2000 JD/GMST mismatch: jd=" << jd << ", gmst=" << gmst << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] J2000.0 JD = " << jd << ", GMST = " << gmst << " deg\n";
    }

    // 2. 驗證北極星 (Polaris) 於台北的仰角與方位角
    {
        GeoLocation taipei{25.0330, 121.5654, 10.0};
        EquatorialCoord polaris{2.5303, 89.2641};
        UtcDateTime utc{2026, 12, 7, 14, 0, 0.0};
        const HorizontalCoord hz = equatorial_to_horizontal(polaris, taipei, utc);
        const bool north_ok = (hz.azimuth_deg < 1.5 || hz.azimuth_deg > 358.5);
        const bool alt_ok = approx_equal(hz.altitude_deg, taipei.latitude_deg, 0.8);
        if (!north_ok || !alt_ok) {
            std::cerr << "[FAIL] Polaris at Taipei: az=" << hz.azimuth_deg << ", alt=" << hz.altitude_deg << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] Polaris (Taipei 2026-12-07 14:00 UTC): Az = "
                  << hz.azimuth_deg << " deg, Alt = " << hz.altitude_deg << " deg\n";
    }

    // 3. 驗證天狼星 (Sirius) 中天時刻於合歡山之正南方位角與最大仰角
    {
        GeoLocation hehuanshan{24.1420, 121.2750, 3275.0};
        EquatorialCoord sirius{6.7525, -16.7161};
        // 尋找 2026-12-07 18:00 UTC 附近或計算精確中天：
        // 2026-12-07 17:38:00 UTC 在東經 121.275° 的 LST 約為 6.75h
        UtcDateTime utc_transit{2026, 12, 7, 17, 38, 0.0};
        const HorizontalCoord hz = equatorial_to_horizontal(sirius, hehuanshan, utc_transit);
        const double expected_max_alt = 90.0 - (hehuanshan.latitude_deg - sirius.dec_deg);  // 49.1419°
        if (!approx_equal(hz.azimuth_deg, 180.0, 2.0) || !approx_equal(hz.altitude_deg, expected_max_alt, 0.2)) {
            std::cerr << "[FAIL] Sirius transit: az=" << hz.azimuth_deg
                      << ", alt=" << hz.altitude_deg << " (expected ~" << expected_max_alt << ")\n";
            std::exit(1);
        }
        std::cout << "[PASS] Sirius near transit (Hehuanshan): Az = "
                  << hz.azimuth_deg << " deg, Alt = " << hz.altitude_deg << " deg\n";
    }

    // 4. 驗證參宿四 (Betelgeuse) 於合歡山的夜間追蹤（隨時間往西移動且仰角變化）
    {
        GeoLocation hehuanshan{24.1420, 121.2750, 3275.0};
        EquatorialCoord betelgeuse{5.9195, 7.4071};
        UtcDateTime t1{2026, 12, 7, 15, 0, 0.0};  // 23:00 CST (東偏南上升中)
        UtcDateTime t2{2026, 12, 7, 19, 0, 0.0};  // 03:00 CST (已過中天往西)
        const HorizontalCoord hz1 = equatorial_to_horizontal(betelgeuse, hehuanshan, t1);
        const HorizontalCoord hz2 = equatorial_to_horizontal(betelgeuse, hehuanshan, t2);
        if (!(hz1.azimuth_deg > 90.0 && hz1.azimuth_deg < 180.0) ||
            !(hz2.azimuth_deg > 180.0 && hz2.azimuth_deg < 270.0) ||
            !(hz1.altitude_deg > 40.0 && hz2.altitude_deg > 40.0)) {
            std::cerr << "[FAIL] Betelgeuse track: t1=(" << hz1.azimuth_deg << "," << hz1.altitude_deg
                      << "), t2=(" << hz2.azimuth_deg << "," << hz2.altitude_deg << ")\n";
            std::exit(1);
        }
        std::cout << "[PASS] Betelgeuse track: 23:00 CST Az=" << hz1.azimuth_deg << " Alt=" << hz1.altitude_deg
                  << " -> 03:00 CST Az=" << hz2.azimuth_deg << " Alt=" << hz2.altitude_deg << "\n";

        // 4b. 驗證地平座標反算赤道座標之互逆精度
        const EquatorialCoord back = horizontal_to_equatorial(hz1, hehuanshan, t1);
        if (!approx_equal(back.ra_hours, betelgeuse.ra_hours, 1e-5) ||
            !approx_equal(back.dec_deg, betelgeuse.dec_deg, 1e-4)) {
            std::cerr << "[FAIL] Inverse horizontal_to_equatorial mismatch: ra=" << back.ra_hours
                      << ", dec=" << back.dec_deg << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] Inverse Az/Alt -> RA/Dec round-trip accuracy < 1e-4 deg\n";
    }

    // 5. 驗證模擬山脈高程網格的 360° 地形遮蔽角與地球曲率修正
    {
        DemGrid grid;
        grid.width = 401;
        grid.height = 401;
        grid.cell_size_lat_deg = 0.001;  // ~111.2 m
        grid.cell_size_lon_deg = 0.001;  // ~101.4 m at 24.14°N
        grid.origin_lat_deg = 24.14 - 200 * grid.cell_size_lat_deg;
        grid.origin_lon_deg = 121.27 - 200 * grid.cell_size_lon_deg;
        grid.elevations_m.assign(static_cast<std::size_t>(grid.width) * grid.height, 3000.0f);

        // 在正東方約 10 km 處放置一座高 4000m 的山峰（高度差 +1000m）
        const int obs_r = 200;
        const int obs_c = 200;
        const int peak_c = obs_c + 100;  // +0.1° lon ≈ 10140 m
        for (int dr = -2; dr <= 2; ++dr) {
            for (int dc = -2; dc <= 2; ++dc) {
                grid.elevations_m[static_cast<std::size_t>(obs_r + dr) * grid.width + (peak_c + dc)] = 4000.0f;
            }
        }

        GeoLocation observer{24.14, 121.27, 3000.0};
        HorizonConfig cfg_no_curv;
        cfg_no_curv.azimuth_step_deg = 1.0;
        cfg_no_curv.max_distance_m = 18000.0;
        cfg_no_curv.ray_step_m = 50.0;
        cfg_no_curv.enable_earth_curvature = false;
        cfg_no_curv.enable_refraction = false;

        HorizonConfig cfg_curv = cfg_no_curv;
        cfg_curv.enable_earth_curvature = true;
        cfg_curv.enable_refraction = false;

        const HorizonProfile prof_no_curv = compute_horizon_profile(grid, observer, cfg_no_curv);
        const HorizonProfile prof_curv = compute_horizon_profile(grid, observer, cfg_curv);

        const double east_no_curv = query_horizon_altitude(prof_no_curv, 90.0);
        const double east_curv = query_horizon_altitude(prof_curv, 90.0);
        const double north_alt = query_horizon_altitude(prof_curv, 0.0);

        // 約 10.14 km 處高 +998.3m -> atan2(998.3, 10140) ≈ 5.62°
        // 地球曲率在 10km 會讓目標下沉 ~7.8m，使仰角略降 ~0.044°
        if (!(east_no_curv > 5.0 && east_no_curv < 6.5) ||
            !(east_curv < east_no_curv) ||
            !(north_alt < 0.1)) {
            std::cerr << "[FAIL] DEM horizon: east_no_curv=" << east_no_curv
                      << ", east_curv=" << east_curv << ", north=" << north_alt << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] DEM Horizon East (no curv) = " << east_no_curv
                  << " deg, (with curv) = " << east_curv << " deg, North = " << north_alt << " deg\n";
    }

    // 6. 驗證海平面（無地形遮擋）模式
    {
        DemGrid empty_grid;
        GeoLocation ocean_0m{0.0, 150.0, 0.0};
        HorizonConfig cfg_flat;
        cfg_flat.sea_level_mode = true;
        cfg_flat.enable_earth_curvature = false;
        cfg_flat.observer_height_m = 0.0;
        const HorizonProfile prof_flat = compute_horizon_profile(empty_grid, ocean_0m, cfg_flat);
        if (!approx_equal(query_horizon_altitude(prof_flat, 45.0), 0.0, 1e-9)) {
            std::cerr << "[FAIL] Sea level flat horizon should be 0.0 deg\n";
            std::exit(1);
        }

        GeoLocation cliff_100m{25.0, 121.0, 100.0};
        HorizonConfig cfg_dip;
        cfg_dip.sea_level_mode = true;
        cfg_dip.enable_earth_curvature = true;
        cfg_dip.enable_refraction = false;
        cfg_dip.observer_height_m = 0.0;
        const HorizonProfile prof_dip = compute_horizon_profile(empty_grid, cliff_100m, cfg_dip);
        const double dip_deg = query_horizon_altitude(prof_dip, 180.0);
        // -sqrt(2 * 100 / 6371000) * 180/pi ≈ -0.321°
        if (!approx_equal(dip_deg, -0.321, 0.02)) {
            std::cerr << "[FAIL] Sea level dip at 100m: " << dip_deg << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] Sea level mode: 0m = 0.0 deg, 100m dip = " << dip_deg << " deg\n";
    }

    // 7. 驗證太陽、月球、月相與銀道座標轉換
    {
        // 夏至與冬至太陽赤緯驗證
        const double jd_summer = compute_julian_date({2026, 6, 21, 12, 0, 0.0});
        const double jd_winter = compute_julian_date({2026, 12, 21, 12, 0, 0.0});
        const EquatorialCoord sun_summer = compute_sun_equatorial(jd_summer);
        const EquatorialCoord sun_winter = compute_sun_equatorial(jd_winter);
        if (!approx_equal(sun_summer.dec_deg, 23.44, 0.2) ||
            !approx_equal(sun_winter.dec_deg, -23.44, 0.2)) {
            std::cerr << "[FAIL] Sun solstice Dec mismatch: summer=" << sun_summer.dec_deg
                      << ", winter=" << sun_winter.dec_deg << "\n";
            std::exit(1);
        }

        // 2026-12-07 接近農曆廿八殘月 (illumination 應 < 0.15)
        const double jd_now = compute_julian_date({2026, 12, 7, 16, 0, 0.0});
        const MoonState moon_now = compute_moon_state(jd_now);
        if (moon_now.illumination < 0.0 || moon_now.illumination > 0.15) {
            std::cerr << "[FAIL] Moon illumination unexpected for 2026-12-07: " << moon_now.illumination << "\n";
            std::exit(1);
        }

        // 銀心 (l=0, b=0) 應對應 RA ~ 17.76h, Dec ~ -29.0°
        const EquatorialCoord gc = galactic_to_equatorial(0.0, 0.0);
        if (!approx_equal(gc.ra_hours, 17.76, 0.05) || !approx_equal(gc.dec_deg, -29.0, 0.2)) {
            std::cerr << "[FAIL] Galactic Center conversion mismatch: ra=" << gc.ra_hours
                      << ", dec=" << gc.dec_deg << "\n";
            std::exit(1);
        }

        if (classify_twilight(-20.0) != TwilightPhase::Night ||
            classify_twilight(-15.0) != TwilightPhase::Astronomical ||
            classify_twilight(5.0) != TwilightPhase::Day) {
            std::cerr << "[FAIL] Twilight classification mismatch\n";
            std::exit(1);
        }

        if (get_bright_star_catalog().size() < 80 ||
            get_constellations().size() < 12 ||
            get_deep_sky_objects().size() < 15 ||
            get_background_stars().size() < 1000) {
            std::cerr << "[FAIL] Star catalog, DSO, or background stars incomplete\n";
            std::exit(1);
        }

        std::cout << "[PASS] Sun Solstice Dec = +" << sun_summer.dec_deg << " / " << sun_winter.dec_deg
                  << " deg, Moon illum = " << (moon_now.illumination * 100.0)
                  << "%, Galactic Center = (" << gc.ra_hours << "h, " << gc.dec_deg << " deg)\n";
    }

    // 8. 驗證天氣清晰度與綜合觀星評分計算
    {
        WeatherForecast clear_sky;
        clear_sky.cloud_cover_pct = 0.0;
        clear_sky.visibility_km = 20.0;
        clear_sky.temperature_c = 10.0;
        clear_sky.dew_point_c = 2.0;
        if (!approx_equal(compute_stargazing_clarity(clear_sky), 1.0, 1e-9)) {
            std::cerr << "[FAIL] Weather clarity mismatch\n";
            std::exit(1);
        }

        const StargazingEvaluation perfect = evaluate_stargazing_condition(
            clear_sky, WeatherSourceMode::ShortTermForecast, -25.0, -10.0, 0.1);
        const StargazingEvaluation daylight = evaluate_stargazing_condition(
            clear_sky, WeatherSourceMode::ShortTermForecast, 15.0, -10.0, 0.1);
        if (!approx_equal(perfect.overall_score_100, 100.0, 1e-6) ||
            !approx_equal(daylight.overall_score_100, 0.0, 1e-6)) {
            std::cerr << "[FAIL] Stargazing evaluation mismatch\n";
            std::exit(1);
        }
        std::cout << "[PASS] Weather clarity = 1.0, Stargazing eval (night=100, day=0)\n";
    }

    // 9. 驗證攝影視場角、NPF 法則與夜間可拍窗口掃描
    {
        CameraSetup cam;
        cam.sensor = {"Full Frame 36x24", 36.0, 24.0, 5.9};
        cam.focal_length_mm = 24.0;
        cam.aperture_f_stop = 2.8;
        const CameraFovResult fov = compute_camera_fov(cam);
        // 24mm on 36mm width -> ~73.74 deg HFOV, ~53.13 deg VFOV
        if (!approx_equal(fov.hfov_deg, 73.7398, 0.05) || !approx_equal(fov.vfov_deg, 53.1301, 0.05)) {
            std::cerr << "[FAIL] Camera FOV mismatch: hfov=" << fov.hfov_deg << ", vfov=" << fov.vfov_deg << "\n";
            std::exit(1);
        }
        const ExposureRecommendation exp = compute_exposure_recommendation(cam, 0.0);
        if (exp.npf_pinpoint_sec <= 3.0 || exp.npf_pinpoint_sec >= 12.0 || exp.rule500_sec <= 15.0) {
            std::cerr << "[FAIL] Exposure recommendation out of expected range\n";
            std::exit(1);
        }

        // 合歡山夏季銀河中心夜間可拍窗口掃描 (2026-07-15 10:00 UTC = 18:00 TST 開始 12 小時)
        const GeoLocation hehuan{24.142, 121.275, 3275.0};
        const EquatorialCoord gc{17.7611, -29.0078};
        const HorizonProfile flat_hor;
        const UtcDateTime start_utc{2026, 7, 15, 10, 0, 0.0};
        const NightlyWindowSummary win = scan_nightly_window(gc, hehuan, flat_hor, true, start_utc, 12, 5.0);
        if (!win.has_shootable_window || win.total_shootable_minutes < 180 || win.best_alt_deg < 30.0) {
            std::cerr << "[FAIL] Nightly window scan mismatch\n";
            std::exit(1);
        }
        std::cout << "[PASS] Camera 24mm HFOV=" << fov.hfov_deg << " deg, NPF=" << exp.npf_pinpoint_sec
                  << "s, Galactic Center shootable=" << win.total_shootable_minutes << " min\n";

        // 10. 驗證 30 天最佳拍攝日掃描
        const auto multi = scan_multi_night_windows(gc, hehuan, flat_hor, true, start_utc, 30, 12, 5.0);
        if (multi.size() != 30) {
            std::cerr << "[FAIL] Multi-night scan size mismatch\n";
            std::exit(1);
        }
        double max_score = 0.0;
        for (const auto& d : multi) {
            max_score = std::max(max_score, d.score_100);
        }
        if (max_score < 60.0) {
            std::cerr << "[FAIL] Multi-night scan expected at least one good night\n";
            std::exit(1);
        }
        std::cout << "[PASS] 30-day multi-night scan best score = " << max_score << "\n";
    }
}

}  // namespace

#ifdef STAR_USE_SIMPLE_TEST
int main() {
    run_all_checks();
    std::cout << "All star_core tests passed!\n";
    return 0;
}
#else
TEST_CASE("star_core astro math and DEM horizon verification", "[star_core]") {
    run_all_checks();
    SUCCEED();
}
#endif
