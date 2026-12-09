#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <stb_image.h>

#include "app_state.hpp"
#include "catalog_ephemeris.hpp"
#include "math_gl.hpp"
#include "terrain_surface.hpp"

using namespace astro_ui;

TEST_CASE("SkySpatialIndex view-cone culling and magnitude filtering", "[spatial_index]") {
    std::vector<HygStar> stars;
    auto add_star = [&](const char* name, double ra_h, double dec_deg, float mag) {
        HygStar s;
        s.name = name;
        s.eq = {ra_h, dec_deg};
        s.mag = mag;
        eq_to_unit_vec(ra_h, dec_deg, s.ux, s.uy, s.uz);
        stars.push_back(std::move(s));
    };

    add_star("TargetStar", 6.0, 20.0, 4.5f);
    add_star("FaintStar", 6.1, 20.5, 11.2f);
    add_star("OppositeStar", 18.0, -20.0, 2.0f);

    const SkySpatialIndex idx = build_hyg_spatial_index(stars);
    REQUIRE_FALSE(idx.empty());

    float cam_x = 0.0f, cam_y = 0.0f, cam_z = 0.0f;
    eq_to_unit_vec(6.0, 20.0, cam_x, cam_y, cam_z);
    const float cos_30 = std::cos(30.0f * kDegToRad);

    std::vector<int> vis;
    query_visible_sky_cells(idx, cam_x, cam_y, cam_z, cos_30, 8.0f, vis);

    bool found_target = false;
    bool found_opposite = false;
    for (int cid : vis) {
        for (uint32_t si : idx.cells[static_cast<std::size_t>(cid)].indices) {
            if (si == 0) found_target = true;
            if (si == 2) found_opposite = true;
        }
    }
    REQUIRE(found_target);
    REQUIRE_FALSE(found_opposite);

    // Tighter magnitude limit should cull TargetStar (mag 4.5 > 3.0)
    query_visible_sky_cells(idx, cam_x, cam_y, cam_z, cos_30, 3.0f, vis);
    bool found_target_dim = false;
    for (int cid : vis) {
        for (uint32_t si : idx.cells[static_cast<std::size_t>(cid)].indices) {
            if (si == 0) found_target_dim = true;
        }
    }
    REQUIRE_FALSE(found_target_dim);
}

TEST_CASE("User config preserves high-precision coordinates and fullscreen flag", "[config]") {
    const std::filesystem::path tmp_cfg =
        std::filesystem::temp_directory_path() / "astro_sim_test_user_config.json";
    std::error_code ec;
    std::filesystem::remove(tmp_cfg, ec);

    AppState saved;
    saved.lat_deg = 24.1420123456;
    saved.lon_deg = 121.2750987654;
    saved.elev_m = 3275.5;
    saved.fullscreen = false;
    saved.bortle_class = 4;

    REQUIRE(save_user_config(tmp_cfg, saved));

    AppState loaded;
    REQUIRE(load_user_config(tmp_cfg, loaded));
    REQUIRE_THAT(loaded.lat_deg, Catch::Matchers::WithinAbs(saved.lat_deg, 1e-9));
    REQUIRE_THAT(loaded.lon_deg, Catch::Matchers::WithinAbs(saved.lon_deg, 1e-9));
    REQUIRE_THAT(loaded.elev_m, Catch::Matchers::WithinAbs(saved.elev_m, 1e-4));
    REQUIRE(loaded.fullscreen == false);
    REQUIRE(loaded.bortle_class == 4);

    std::filesystem::remove(tmp_cfg, ec);
}

TEST_CASE("Building roof height and horizon occlusion calculation", "[building_horizon]") {
    star_core::GeoLocation obs{25.0330, 121.5654, 10.0};
    star_core::DemGrid grid = create_demo_mountain_dem(obs);
    // Flatten DEM to 10 m so only buildings contribute to occlusion
    std::fill(grid.elevations_m.begin(), grid.elevations_m.end(), 10.0f);

    SurfaceLayer surf;
    surf.loaded = true;
    // Standing right on building 0 (height 25m)
    surf.buildings.push_back({25.0330f, 121.5654f, 12.0f, 12.0f, 0.0f, 25.0f});
    // Tall tower ~100m due North (lat + ~0.0009 deg), height 80m
    surf.buildings.push_back({25.0339f, 121.5654f, 15.0f, 15.0f, 0.0f, 80.0f});

    REQUIRE_THAT(sample_building_roof_height(surf, 25.0330, 121.5654), Catch::Matchers::WithinAbs(25.0, 0.1));
    REQUIRE_THAT(sample_building_roof_height(surf, 25.0400, 121.5654), Catch::Matchers::WithinAbs(0.0, 1e-6));

    const std::vector<double> bins = compute_building_horizon(
        grid, surf, obs, 35.0, 1.7, false, false, false);
    REQUIRE(bins.size() == 720);
    // Looking North (Az ~ 0 deg) from 36.7m toward 90m top at ~100m away -> positive elevation angle (> 15 deg)
    const double north_alt = query_building_horizon(bins, 0.0);
    REQUIRE(north_alt > 15.0);
}

TEST_CASE("Planetary moons cover Mars, Jupiter, Saturn, Uranus, and Neptune", "[catalog_ephemeris]") {
    const double jd = 2461000.5;
    const auto bodies_no_moons = compute_solar_system_bodies(jd, false);
    REQUIRE(bodies_no_moons.size() == 7);

    const auto bodies = compute_solar_system_bodies(jd, true);
    REQUIRE(bodies.size() == 27);  // 7 planets + 20 moons

    const SolarSystemBody* saturn = nullptr;
    const SolarSystemBody* titan = nullptr;
    const SolarSystemBody* enceladus = nullptr;
    const SolarSystemBody* phobos = nullptr;
    const SolarSystemBody* triton = nullptr;
    for (const auto& b : bodies) {
        if (b.id == "Saturn") saturn = &b;
        else if (b.id == "Titan") titan = &b;
        else if (b.id == "Enceladus") enceladus = &b;
        else if (b.id == "Phobos") phobos = &b;
        else if (b.id == "Triton") triton = &b;
    }
    REQUIRE(saturn != nullptr);
    REQUIRE(titan != nullptr);
    REQUIRE(enceladus != nullptr);
    REQUIRE(phobos != nullptr);
    REQUIRE(triton != nullptr);

    // Titan's orbital radius (~1.22M km at ~9-10 AU) should keep it within ~0.15 deg of Saturn
    const double d_dec = titan->eq.dec_deg - saturn->eq.dec_deg;
    const double d_ra_deg = (titan->eq.ra_hours - saturn->eq.ra_hours) * 15.0 * std::cos(saturn->eq.dec_deg * 3.14159265358979323846 / 180.0);
    const double sep_deg = std::hypot(d_ra_deg, d_dec);
    REQUIRE(sep_deg > 0.001);
    REQUIRE(sep_deg < 0.15);
}

TEST_CASE("stb_image decodes cached DSO JPEG if present", "[sky_imagery]") {
    const std::filesystem::path m31 = "C:/Users/nianz/Desktop/Astrographer-sim/data/cache_dso_tex/M31.jpg";
    if (std::filesystem::exists(m31)) {
        int w = 0, h = 0, ch = 0;
        stbi_uc* px = stbi_load(m31.string().c_str(), &w, &h, &ch, 4);
        INFO("stbi_failure_reason: " << (stbi_failure_reason() ? stbi_failure_reason() : "none"));
        REQUIRE(px != nullptr);
        REQUIRE(w == 512);
        REQUIRE(h == 512);
        stbi_image_free(px);
    }
}
