#include "ui_panels.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>

#include "star_core/photo_planner.hpp"
#include "star_core/star_catalog.hpp"
#include "native_sync.hpp"
#include "sky_imagery.hpp"

namespace astro_ui {

void render_ui_panels(UiRenderContext& ctx) {
    AppState& state = ctx.state;
    const int fb_w = ctx.fb_w;
    const int fb_h = ctx.fb_h;
    const Mat4& view = ctx.view;
    const float kSkyRadius = ctx.sky_radius;
    const star_core::GeoLocation& obs = ctx.obs;
    const star_core::UtcDateTime& utc = ctx.utc;
    const double jd = ctx.jd;
    const star_core::EquatorialCoord& sun_eq = ctx.sun_eq;
    const star_core::HorizontalCoord& sun_hz = ctx.sun_hz;
    const star_core::MoonState& moon = ctx.moon;
    const star_core::HorizontalCoord& moon_hz = ctx.moon_hz;
    const star_core::TwilightPhase twilight = ctx.twilight;

    auto proj_screen = [&](const Vec3& world, ImVec2& out_sp) -> bool {
        return project_to_screen(world, view, ctx.proj_sky, ctx.active_proj_mode, ctx.stereo_scale, ctx.aspect, fb_w, fb_h, out_sp);
    };

    ImDrawList* bg_draw = ImGui::GetBackgroundDrawList();

    // 繪製地平線方位角刻度 (每 30°) —— 獨立於天球網格開關
    if (state.show_azimuth_ticks) {
        for (int az = 0; az < 360; az += 30) {
            ImVec2 cp;
            if (proj_screen(horizontal_to_cartesian(az, 0.0, kSkyRadius), cp)) {
                char az_lbl[24];
                ImU32 col = IM_COL32(130, 210, 255, 220);
                if (az == 0) {
                    std::snprintf(az_lbl, sizeof(az_lbl), "N (0°)");
                    col = IM_COL32(255, 110, 90, 255);
                } else if (az == 90) {
                    std::snprintf(az_lbl, sizeof(az_lbl), "E (90°)");
                    col = IM_COL32(100, 240, 130, 255);
                } else if (az == 180) {
                    std::snprintf(az_lbl, sizeof(az_lbl), "S (180°)");
                    col = IM_COL32(140, 200, 255, 245);
                } else if (az == 270) {
                    std::snprintf(az_lbl, sizeof(az_lbl), "W (270°)");
                    col = IM_COL32(140, 200, 255, 245);
                } else {
                    std::snprintf(az_lbl, sizeof(az_lbl), "%d°", az);
                }
                bg_draw->AddText(cp, col, az_lbl);
            }
        }
    }
    // 繪製正北仰角刻度（隨地平網格切換）
    if (state.show_altaz_grid) {
        for (int alt = 15; alt <= 90; alt += 15) {
            ImVec2 ap;
            if (proj_screen(horizontal_to_cartesian(0.0, alt, kSkyRadius), ap)) {
                char alt_lbl[24];
                if (alt == 90) {
                    std::snprintf(alt_lbl, sizeof(alt_lbl), "Zenith (+90°)");
                } else {
                    std::snprintf(alt_lbl, sizeof(alt_lbl), "+%d°", alt);
                }
                bg_draw->AddText(ap, IM_COL32(255, 160, 130, 210), alt_lbl);
            }
        }
    }

    // 繪製赤道座標系 (RA/Dec) 標籤與南北天極
    if (state.show_eq_grid) {
        for (int ra_h = 0; ra_h < 24; ra_h += 2) {
            const star_core::HorizontalCoord hz = star_core::equatorial_to_horizontal({static_cast<double>(ra_h), 0.0}, obs, utc);
            if (hz.altitude_deg > -5.0) {
                ImVec2 ep;
                if (proj_screen(horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius), ep)) {
                    char rlbl[16];
                    std::snprintf(rlbl, sizeof(rlbl), "%dh", ra_h);
                    bg_draw->AddText(ImVec2(ep.x + 3.0f, ep.y - 14.0f), IM_COL32(255, 175, 115, 225), rlbl);
                }
            }
        }
        for (int dec = -60; dec <= 60; dec += 30) {
            const star_core::HorizontalCoord hz = star_core::equatorial_to_horizontal({0.0, static_cast<double>(dec)}, obs, utc);
            if (hz.altitude_deg > -5.0) {
                ImVec2 dp;
                if (proj_screen(horizontal_to_cartesian(hz.azimuth_deg, hz.altitude_deg, kSkyRadius), dp)) {
                    char dlbl[24];
                    if (dec == 0) {
                        std::snprintf(dlbl, sizeof(dlbl), "天赤道 0°");
                    } else {
                        std::snprintf(dlbl, sizeof(dlbl), "%+d°", dec);
                    }
                    bg_draw->AddText(ImVec2(dp.x + 4.0f, dp.y + 2.0f), IM_COL32(225, 155, 245, 220), dlbl);
                }
            }
        }
        const star_core::HorizontalCoord ncp_hz = star_core::equatorial_to_horizontal({0.0, 90.0}, obs, utc);
        if (ncp_hz.altitude_deg > -10.0) {
            ImVec2 np;
            if (proj_screen(horizontal_to_cartesian(ncp_hz.azimuth_deg, ncp_hz.altitude_deg, kSkyRadius), np)) {
                bg_draw->AddCircle(np, 5.0f, IM_COL32(255, 185, 110, 230), 16, 1.5f);
                bg_draw->AddText(ImVec2(np.x + 8.0f, np.y - 8.0f), IM_COL32(255, 195, 120, 240), "天球北極 NCP");
            }
        }
        const star_core::HorizontalCoord scp_hz = star_core::equatorial_to_horizontal({0.0, -90.0}, obs, utc);
        if (scp_hz.altitude_deg > -10.0) {
            ImVec2 sp;
            if (proj_screen(horizontal_to_cartesian(scp_hz.azimuth_deg, scp_hz.altitude_deg, kSkyRadius), sp)) {
                bg_draw->AddCircle(sp, 5.0f, IM_COL32(225, 155, 245, 230), 16, 1.5f);
                bg_draw->AddText(ImVec2(sp.x + 8.0f, sp.y - 8.0f), IM_COL32(225, 155, 245, 240), "天球南極 SCP");
            }
        }
    }

    // 繪製選中天體的高亮瞄準框與名稱標籤（位於視錐內時顯示）
    if (state.has_selected && state.selected_target.screen_pos.x > -5000.0f) {
        const ImVec2 sp = state.selected_target.screen_pos;
        bg_draw->AddCircle(sp, 14.0f, IM_COL32(255, 220, 60, 240), 24, 2.0f);
        bg_draw->AddLine(ImVec2(sp.x - 19.0f, sp.y), ImVec2(sp.x - 11.0f, sp.y), IM_COL32(255, 220, 60, 240), 2.0f);
        bg_draw->AddLine(ImVec2(sp.x + 11.0f, sp.y), ImVec2(sp.x + 19.0f, sp.y), IM_COL32(255, 220, 60, 240), 2.0f);
        bg_draw->AddLine(ImVec2(sp.x, sp.y - 19.0f), ImVec2(sp.x, sp.y - 11.0f), IM_COL32(255, 220, 60, 240), 2.0f);
        bg_draw->AddLine(ImVec2(sp.x, sp.y + 11.0f), ImVec2(sp.x, sp.y + 19.0f), IM_COL32(255, 220, 60, 240), 2.0f);
        char sel_lbl[128];
        std::snprintf(sel_lbl, sizeof(sel_lbl), "%s (Mag %.1f)", state.selected_target.name.c_str(), state.selected_target.mag);
        bg_draw->AddText(ImVec2(sp.x + 18.0f, sp.y - 8.0f), IM_COL32(255, 230, 90, 250), sel_lbl);
    }

    // 左下角 3D 方向羅盤軸 (Axis Triad: +X East, +Y Up, -Z North)
    {
        const ImVec2 origin(72.0f, static_cast<float>(fb_h) - 72.0f);
        bg_draw->AddCircleFilled(origin, 48.0f, IM_COL32(10, 16, 28, 170), 32);
        bg_draw->AddCircle(origin, 48.0f, IM_COL32(80, 120, 170, 180), 32, 1.5f);
        auto draw_axis = [&](const Vec3& dir_world, ImU32 col, const char* name) {
            const float vx = view.m[0] * dir_world.x + view.m[4] * dir_world.y + view.m[8] * dir_world.z;
            const float vy = view.m[1] * dir_world.x + view.m[5] * dir_world.y + view.m[9] * dir_world.z;
            const ImVec2 end_pt(origin.x + vx * 36.0f, origin.y - vy * 36.0f);
            bg_draw->AddLine(origin, end_pt, col, 2.2f);
            bg_draw->AddText(ImVec2(end_pt.x + 3.0f, end_pt.y - 6.0f), col, name);
        };
        draw_axis({1.0f, 0.0f, 0.0f}, IM_COL32(100, 240, 130, 255), "東(+X)");
        draw_axis({0.0f, 1.0f, 0.0f}, IM_COL32(110, 190, 255, 255), "天頂(+Y)");
        draw_axis({0.0f, 0.0f, -1.0f}, IM_COL32(255, 110, 90, 255), "北(-Z)");
    }

    // 繪製行星衛星 3D 軌道輔助線
    for (const auto& ov : ctx.moon_orbits) {
        if (ov.pts.size() >= 2) {
            bg_draw->AddPolyline(ov.pts.data(), static_cast<int>(ov.pts.size()), ov.color, ImDrawFlags_None, 1.0f);
        }
    }

    // 繪製高倍率行星圓盤與實時傾角土星環
    for (const auto& pd : ctx.planet_disks) {
        const float R = pd.radius_px;
        const float a_k = std::clamp(pd.alpha, 0.0f, 1.0f);
        const int a255 = static_cast<int>(a_k * 255.0f);
        const ImU32 base_col = IM_COL32(
            static_cast<int>(pd.r * 255.0f),
            static_cast<int>(pd.g * 255.0f),
            static_cast<int>(pd.b * 255.0f),
            a255);
        const int segs = std::clamp(static_cast<int>(R * 1.4f), 24, 96);
        const float cos_b2 = std::max(0.0f, 1.0f - pd.ring_tilt_sin * pd.ring_tilt_sin);
        const float globe_ry = std::max(1.5f, R * (1.0f - pd.oblateness * cos_b2));

        if (pd.has_rings) {
            const float c_rot = std::cos(pd.rot_rad);
            const float s_rot = std::sin(pd.rot_rad);
            const float ring_aspect = std::max(0.02f, std::abs(pd.ring_tilt_sin));
            auto draw_ring_arc = [&](float r_in, float r_out, float th0, float th1, ImU32 col) {
                constexpr int kArcSteps = 32;
                ImVec2 prev_out{}, prev_in{};
                for (int i = 0; i <= kArcSteps; ++i) {
                    const float t = th0 + (th1 - th0) * (static_cast<float>(i) / kArcSteps);
                    const float ct = std::cos(t), st = std::sin(t);
                    const float xo = r_out * ct, yo = r_out * ring_aspect * st;
                    const float xi = r_in * ct, yi = r_in * ring_aspect * st;
                    const ImVec2 cur_out(pd.pos.x + xo * c_rot - yo * s_rot, pd.pos.y + xo * s_rot + yo * c_rot);
                    const ImVec2 cur_in(pd.pos.x + xi * c_rot - yi * s_rot, pd.pos.y + xi * s_rot + yi * c_rot);
                    if (i > 0) {
                        bg_draw->AddQuadFilled(prev_out, cur_out, cur_in, prev_in, col);
                    }
                    prev_out = cur_out;
                    prev_in = cur_in;
                }
            };
            const float back_th0 = (pd.ring_tilt_sin >= 0.0f) ? 3.14159265f : 0.0f;
            const float back_th1 = (pd.ring_tilt_sin >= 0.0f) ? 6.28318530f : 3.14159265f;
            const float front_th0 = (pd.ring_tilt_sin >= 0.0f) ? 0.0f : 3.14159265f;
            const float front_th1 = (pd.ring_tilt_sin >= 0.0f) ? 3.14159265f : 6.28318530f;

            const ImU32 col_c = IM_COL32(165, 148, 120, static_cast<int>(a_k * 85.0f));
            const ImU32 col_b = IM_COL32(236, 214, 172, static_cast<int>(a_k * 225.0f));
            const ImU32 col_a = IM_COL32(210, 190, 152, static_cast<int>(a_k * 175.0f));

            // 1. 先繪製被土星本體遮擋的後半環 (C環、B環、卡西尼環縫、A環)
            draw_ring_arc(R * 1.24f, R * 1.50f, back_th0, back_th1, col_c);
            draw_ring_arc(R * 1.52f, R * 1.95f, back_th0, back_th1, col_b);
            draw_ring_arc(R * 2.03f, R * 2.27f, back_th0, back_th1, col_a);

            // 2. 繪製土星扁球本體與淡雲帶
            bg_draw->AddEllipseFilled(pd.pos, ImVec2(R, globe_ry), base_col, pd.rot_rad, segs);
            if (R >= 8.0f) {
                bg_draw->AddEllipseFilled(pd.pos, ImVec2(R * 0.96f, globe_ry * 0.35f),
                    IM_COL32(222, 195, 145, static_cast<int>(a_k * 120.0f)), pd.rot_rad, segs);
            }

            // 3. 繪製在土星本體前方的前半環
            draw_ring_arc(R * 1.24f, R * 1.50f, front_th0, front_th1, col_c);
            draw_ring_arc(R * 1.52f, R * 1.95f, front_th0, front_th1, col_b);
            draw_ring_arc(R * 2.03f, R * 2.27f, front_th0, front_th1, col_a);
        } else {
            bg_draw->AddEllipseFilled(pd.pos, ImVec2(R, globe_ry), base_col, pd.rot_rad, segs);
            if (pd.id == "Jupiter" && R >= 8.0f) {
                const float c_rot = std::cos(pd.rot_rad);
                const float s_rot = std::sin(pd.rot_rad);
                auto draw_band = [&](float y_frac, float half_w_frac, ImU32 bcol) {
                    const float dy = globe_ry * y_frac;
                    const float dx = R * half_w_frac * std::sqrt(std::max(0.05f, 1.0f - y_frac * y_frac));
                    const ImVec2 p0(pd.pos.x - dx * c_rot - dy * s_rot, pd.pos.y - dx * s_rot + dy * c_rot);
                    const ImVec2 p1(pd.pos.x + dx * c_rot - dy * s_rot, pd.pos.y + dx * s_rot + dy * c_rot);
                    bg_draw->AddLine(p0, p1, bcol, std::max(1.5f, globe_ry * 0.14f));
                };
                draw_band(-0.26f, 0.92f, IM_COL32(198, 142, 95, static_cast<int>(a_k * 165.0f)));
                draw_band( 0.24f, 0.92f, IM_COL32(190, 134, 88, static_cast<int>(a_k * 165.0f)));
                draw_band(-0.55f, 0.85f, IM_COL32(175, 148, 118, static_cast<int>(a_k * 115.0f)));
            }
        }
    }

    // 繪製亮星與座標標籤
    for (const auto& lbl : ctx.star_labels) {
        bg_draw->AddText(lbl.pos, lbl.color, lbl.text.c_str());
    }

    // 繪製深空天體（星團 / 星雲 / 星系）標準符號與標註（含螢幕空間碰撞避讓）
    std::vector<ImVec4> placed_lbls;
    placed_lbls.reserve(ctx.star_labels.size() + ctx.dso_markers.size());
    for (const auto& lbl : ctx.star_labels) {
        const ImVec2 sz = ImGui::CalcTextSize(lbl.text.c_str());
        placed_lbls.emplace_back(lbl.pos.x - 4.0f, lbl.pos.y - 2.0f, lbl.pos.x + sz.x + 4.0f, lbl.pos.y + sz.y + 2.0f);
    }
    auto try_draw_dso_label = [&](const ImVec2& pos, ImU32 col, const std::string& text) {
        const ImVec2 sz = ImGui::CalcTextSize(text.c_str());
        const float x0 = pos.x - 4.0f, y0 = pos.y - 2.0f;
        const float x1 = pos.x + sz.x + 4.0f, y1 = pos.y + sz.y + 2.0f;
        for (const auto& r : placed_lbls) {
            if (x0 < r.z && x1 > r.x && y0 < r.w && y1 > r.y) {
                return;
            }
        }
        placed_lbls.emplace_back(x0, y0, x1, y1);
        bg_draw->AddText(pos, col, text.c_str());
    };

    for (const auto& m : ctx.dso_markers) {
        const bool draw_sym_2d = !state.hide_occluded_stars;
        const int a_sym = static_cast<int>(std::clamp(m.alpha, 0.0f, 1.0f) * 165.0f);
        const int a_txt = static_cast<int>(std::clamp(m.alpha, 0.0f, 1.0f) * 230.0f);
        const float r = m.radius_px;
        const int segs = std::clamp(static_cast<int>(r * 0.45f), 14, 48);
        const bool suppress_lbl = (state.has_selected && !m.id.empty() && m.id == state.selected_target.id);
        const bool draw_lbl = m.show_label && !suppress_lbl;
        const bool is_gcl = (m.type.find("GCl") != std::string::npos || m.type.find("Globular") != std::string::npos);
        const bool is_ocl = (m.type.find("OCl") != std::string::npos || m.type.find("Cl+N") != std::string::npos ||
                             m.type.find("Cluster") != std::string::npos || m.type == "*" || m.type == "Ass");
        const bool is_gal = (m.type == "G" || m.type == "Gx" || m.type == "GPair" || m.type == "GGroup" ||
                             m.type.find("Galaxy") != std::string::npos);
        const bool draw_fill = draw_sym_2d && !(m.has_plate_tex && state.show_dso_imagery);
        if (is_gcl) {
            const ImU32 col = IM_COL32(255, 215, 95, a_sym);
            if (draw_fill) {
                bg_draw->AddCircleFilled(m.pos, r * 0.85f, IM_COL32(255, 220, 130, static_cast<int>(m.alpha * 18.0f)), segs);
            }
            if (draw_sym_2d) {
                bg_draw->AddCircle(m.pos, r, col, segs, 1.1f);
                bg_draw->AddLine(ImVec2(m.pos.x - r, m.pos.y), ImVec2(m.pos.x + r, m.pos.y), col, 1.0f);
                bg_draw->AddLine(ImVec2(m.pos.x, m.pos.y - r), ImVec2(m.pos.x, m.pos.y + r), col, 1.0f);
            }
            if (draw_lbl) {
                try_draw_dso_label(ImVec2(m.pos.x + r + 6.0f, m.pos.y - 6.0f), IM_COL32(255, 225, 130, a_txt), m.label);
            }
        } else if (is_ocl) {
            const ImU32 col = IM_COL32(255, 235, 110, a_sym);
            if (draw_sym_2d) {
                const int dash_segs = std::clamp(static_cast<int>(r * 0.25f), 10, 16);
                for (int k = 0; k < dash_segs; ++k) {
                    const float t0 = (static_cast<float>(k) / dash_segs) * 6.2831853f;
                    const float t1 = ((static_cast<float>(k) + 0.55f) / dash_segs) * 6.2831853f;
                    bg_draw->AddLine(
                        ImVec2(m.pos.x + r * std::cos(t0), m.pos.y + r * std::sin(t0)),
                        ImVec2(m.pos.x + r * std::cos(t1), m.pos.y + r * std::sin(t1)),
                        col, 1.1f);
                }
            }
            if (draw_lbl) {
                try_draw_dso_label(ImVec2(m.pos.x + r + 6.0f, m.pos.y - 6.0f), IM_COL32(255, 240, 145, a_txt), m.label);
            }
        } else if (is_gal) {
            const ImU32 col = IM_COL32(255, 130, 115, a_sym);
            const float rx = r;
            const float ry = std::max(3.5f, r * m.aspect_ratio);
            if (draw_fill) {
                bg_draw->AddEllipseFilled(m.pos, ImVec2(rx * 0.85f, ry * 0.85f), IM_COL32(215, 210, 235, static_cast<int>(m.alpha * 16.0f)), m.rot_rad, segs);
                bg_draw->AddEllipseFilled(m.pos, ImVec2(rx * 0.38f, ry * 0.38f), IM_COL32(255, 242, 220, static_cast<int>(m.alpha * 26.0f)), m.rot_rad, segs);
            }
            if (draw_sym_2d) {
                bg_draw->AddEllipse(m.pos, ImVec2(rx, ry), col, m.rot_rad, segs, 1.0f);
            }
            if (draw_lbl) {
                try_draw_dso_label(ImVec2(m.pos.x + rx * 0.65f + 6.0f, m.pos.y - ry * 0.65f - 6.0f), IM_COL32(255, 165, 150, a_txt), m.label);
            }
        } else {
            const ImU32 col = IM_COL32(95, 240, 200, a_sym);
            if (draw_fill) {
                bg_draw->AddCircleFilled(m.pos, r * 0.75f, IM_COL32(110, 225, 205, static_cast<int>(m.alpha * 16.0f)), segs);
            }
            if (draw_sym_2d) {
                bg_draw->AddRect(ImVec2(m.pos.x - r, m.pos.y - r), ImVec2(m.pos.x + r, m.pos.y + r), col, 0.0f, 0, 1.0f);
            }
            if (draw_lbl) {
                try_draw_dso_label(ImVec2(m.pos.x + r + 6.0f, m.pos.y - 6.0f), IM_COL32(120, 245, 210, a_txt), m.label);
            }
        }
    }

    // 繪製畫面中央準星與視線中心座標 HUD (Az/Alt & RA/Dec)
    const star_core::HorizontalCoord center_hz{state.yaw_deg, state.pitch_deg};
    const star_core::EquatorialCoord center_eq = star_core::horizontal_to_equatorial(center_hz, obs, utc);
    const float cx = static_cast<float>(fb_w) * 0.5f;
    const float cy = static_cast<float>(fb_h) * 0.5f;
    bg_draw->AddLine(ImVec2(cx - 10.0f, cy), ImVec2(cx + 10.0f, cy), IM_COL32(80, 255, 180, 180), 1.5f);
    bg_draw->AddLine(ImVec2(cx, cy - 10.0f), ImVec2(cx, cy + 10.0f), IM_COL32(80, 255, 180, 180), 1.5f);

    char hud_buf[192];
    std::snprintf(
        hud_buf, sizeof(hud_buf),
        "視線中心 | 方位角 Az: %.2f°  仰角 Alt: %+.2f°\n           赤經 RA: %s  赤緯 Dec: %s",
        center_hz.azimuth_deg, center_hz.altitude_deg,
        format_ra_hms(center_eq.ra_hours).c_str(),
        format_dec_dms(center_eq.dec_deg).c_str());
    const ImVec2 hud_sz = ImGui::CalcTextSize(hud_buf);
    const float margin_r = 16.0f;
    const float margin_b = 16.0f;
    const float box_w = hud_sz.x + 16.0f;
    const float box_h = hud_sz.y + 12.0f;
    const float box_x = std::max(12.0f, static_cast<float>(fb_w) - box_w - margin_r);
    const float box_y = std::max(12.0f, static_cast<float>(fb_h) - box_h - margin_b);
    bg_draw->AddRectFilled(ImVec2(box_x, box_y), ImVec2(box_x + box_w, box_y + box_h), IM_COL32(10, 16, 28, 175), 4.0f);
    bg_draw->AddText(ImVec2(box_x + 8.0f, box_y + 6.0f), IM_COL32(140, 255, 200, 240), hud_buf);

    // Stage C: 3D 攝影構圖框疊加
    const star_core::CameraSetup active_cam = build_camera_setup(state);
    const star_core::CameraFovResult active_cam_fov = star_core::compute_camera_fov(active_cam);
    const star_core::EquatorialCoord eval_eq = (state.mount_mode != 0 && state.frame_track_target) ? state.mount_target_eq : center_eq;
    const star_core::ExposureRecommendation active_cam_exp = star_core::compute_exposure_recommendation(active_cam, eval_eq.dec_deg);
    const star_core::HorizontalCoord eval_hz = (state.mount_mode != 0 && state.frame_track_target)
        ? star_core::equatorial_to_horizontal(state.mount_target_eq, obs, utc)
        : center_hz;
    const double center_ha_hours = star_core::compute_hour_angle_hours(eval_eq, obs, utc);
    const double center_pa_q_deg = star_core::compute_parallactic_angle_deg(eval_eq, obs, utc);
    const double field_rot_deg_per_min = 0.250684 *
        std::cos(obs.latitude_deg * static_cast<double>(kDegToRad)) *
        std::cos(eval_hz.azimuth_deg * static_cast<double>(kDegToRad)) /
        std::max(0.05, std::cos(eval_hz.altitude_deg * static_cast<double>(kDegToRad)));

    if (state.show_camera_frame) {
        auto norm3 = [](const Vec3& v) -> Vec3 {
            const float len = std::max(1e-6f, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
            return {v.x / len, v.y / len, v.z / len};
        };
        auto cross3 = [](const Vec3& a, const Vec3& b) -> Vec3 {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        };

        Vec3 frame_look = ctx.look_dir;
        if (state.mount_mode != 0 && state.frame_track_target) {
            frame_look = horizontal_to_cartesian(eval_hz.azimuth_deg, eval_hz.altitude_deg, 1.0f);
        } else if (state.mount_mode == 0 && !state.frame_track_target) {
            frame_look = horizontal_to_cartesian(state.tripod_az_deg, state.tripod_alt_deg, 1.0f);
        }
        const Vec3 f_dir = norm3(frame_look);

        Vec3 r_base, u_base;
        if (state.mount_mode == 2) {
            const star_core::HorizontalCoord ncp_hz = star_core::equatorial_to_horizontal({0.0, 90.0}, obs, utc);
            const Vec3 ncp_dir = horizontal_to_cartesian(ncp_hz.azimuth_deg, ncp_hz.altitude_deg, 1.0f);
            const float d_dot = f_dir.x * ncp_dir.x + f_dir.y * ncp_dir.y + f_dir.z * ncp_dir.z;
            Vec3 u_proj{ncp_dir.x - f_dir.x * d_dot, ncp_dir.y - f_dir.y * d_dot, ncp_dir.z - f_dir.z * d_dot};
            if (u_proj.x * u_proj.x + u_proj.y * u_proj.y + u_proj.z * u_proj.z < 1e-6f) {
                u_proj = {0.0f, 1.0f, 0.0f};
            }
            u_base = norm3(u_proj);
            r_base = norm3(cross3(f_dir, u_base));
        } else {
            const Vec3 up_ref = (std::abs(f_dir.y) < 0.995f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
            r_base = norm3(cross3(f_dir, up_ref));
            u_base = norm3(cross3(r_base, f_dir));
        }
        const float roll_rad = (state.mount_mode == 2 ? state.eq_pa_deg : state.camera_roll_deg) * kDegToRad;
        const float cr = std::cos(roll_rad);
        const float sr = std::sin(roll_rad);
        const Vec3 r_cam{r_base.x * cr + u_base.x * sr, r_base.y * cr + u_base.y * sr, r_base.z * cr + u_base.z * sr};
        const Vec3 u_cam{-r_base.x * sr + u_base.x * cr, -r_base.y * sr + u_base.y * cr, -r_base.z * sr + u_base.z * cr};
        const float hx = static_cast<float>(std::tan(active_cam_fov.hfov_deg * 0.5 * kDegToRad));
        const float hy = static_cast<float>(std::tan(active_cam_fov.vfov_deg * 0.5 * kDegToRad));

        auto draw_sensor_seg = [&](float nx0, float ny0, float nx1, float ny1, int segs, ImU32 col, float thick) {
            for (int s = 0; s < segs; ++s) {
                const float t0 = static_cast<float>(s) / static_cast<float>(segs);
                const float t1 = static_cast<float>(s + 1) / static_cast<float>(segs);
                const float x0 = nx0 + (nx1 - nx0) * t0;
                const float y0 = ny0 + (ny1 - ny0) * t0;
                const float x1 = nx0 + (nx1 - nx0) * t1;
                const float y1 = ny0 + (ny1 - ny0) * t1;
                const Vec3 d0 = norm3({
                    f_dir.x + r_cam.x * (x0 * hx) + u_cam.x * (y0 * hy),
                    f_dir.y + r_cam.y * (x0 * hx) + u_cam.y * (y0 * hy),
                    f_dir.z + r_cam.z * (x0 * hx) + u_cam.z * (y0 * hy)});
                const Vec3 d1 = norm3({
                    f_dir.x + r_cam.x * (x1 * hx) + u_cam.x * (y1 * hy),
                    f_dir.y + r_cam.y * (x1 * hx) + u_cam.y * (y1 * hy),
                    f_dir.z + r_cam.z * (x1 * hx) + u_cam.z * (y1 * hy)});
                ImVec2 p0, p1;
                if (proj_screen({d0.x * kSkyRadius, d0.y * kSkyRadius, d0.z * kSkyRadius}, p0) &&
                    proj_screen({d1.x * kSkyRadius, d1.y * kSkyRadius, d1.z * kSkyRadius}, p1)) {
                    bg_draw->AddLine(p0, p1, col, thick);
                }
            }
        };

        const ImU32 frame_col = (state.mount_mode == 2)
            ? IM_COL32(100, 235, 255, 235)
            : ((state.mount_mode == 1) ? IM_COL32(140, 255, 145, 235) : IM_COL32(255, 195, 65, 225));
        draw_sensor_seg(-1.0f, -1.0f,  1.0f, -1.0f, 16, frame_col, 2.0f);
        draw_sensor_seg( 1.0f, -1.0f,  1.0f,  1.0f, 16, frame_col, 2.0f);
        draw_sensor_seg( 1.0f,  1.0f, -1.0f,  1.0f, 16, frame_col, 2.0f);
        draw_sensor_seg(-1.0f,  1.0f, -1.0f, -1.0f, 16, frame_col, 2.0f);

        if (state.show_thirds_grid) {
            const ImU32 grid_col = (state.mount_mode == 2)
                ? IM_COL32(100, 235, 255, 95)
                : ((state.mount_mode == 1) ? IM_COL32(140, 255, 145, 95) : IM_COL32(255, 195, 65, 95));
            draw_sensor_seg(-0.3333f, -1.0f, -0.3333f, 1.0f, 12, grid_col, 1.0f);
            draw_sensor_seg( 0.3333f, -1.0f,  0.3333f, 1.0f, 12, grid_col, 1.0f);
            draw_sensor_seg(-1.0f, -0.3333f, 1.0f, -0.3333f, 12, grid_col, 1.0f);
            draw_sensor_seg(-1.0f,  0.3333f, 1.0f,  0.3333f, 12, grid_col, 1.0f);
        }

        if (state.mount_mode == 2) {
            const Vec3 d_top = norm3({f_dir.x + u_cam.x * hy, f_dir.y + u_cam.y * hy, f_dir.z + u_cam.z * hy});
            const Vec3 d_tip = norm3({f_dir.x + u_cam.x * (hy * 1.15f), f_dir.y + u_cam.y * (hy * 1.15f), f_dir.z + u_cam.z * (hy * 1.15f)});
            ImVec2 pt0, pt1;
            if (proj_screen({d_top.x * kSkyRadius, d_top.y * kSkyRadius, d_top.z * kSkyRadius}, pt0) &&
                proj_screen({d_tip.x * kSkyRadius, d_tip.y * kSkyRadius, d_tip.z * kSkyRadius}, pt1)) {
                bg_draw->AddLine(pt0, pt1, IM_COL32(110, 255, 160, 240), 2.0f);
                bg_draw->AddText(ImVec2(pt1.x + 4.0f, pt1.y - 8.0f), IM_COL32(110, 255, 160, 240), "PA上緣 (NCP)");
            }
        } else if (state.mount_mode == 1) {
            const Vec3 d_top = norm3({f_dir.x + u_cam.x * hy, f_dir.y + u_cam.y * hy, f_dir.z + u_cam.z * hy});
            const Vec3 d_tip = norm3({f_dir.x + u_cam.x * (hy * 1.15f), f_dir.y + u_cam.y * (hy * 1.15f), f_dir.z + u_cam.z * (hy * 1.15f)});
            ImVec2 pt0, pt1;
            if (proj_screen({d_top.x * kSkyRadius, d_top.y * kSkyRadius, d_top.z * kSkyRadius}, pt0) &&
                proj_screen({d_tip.x * kSkyRadius, d_tip.y * kSkyRadius, d_tip.z * kSkyRadius}, pt1)) {
                bg_draw->AddLine(pt0, pt1, IM_COL32(140, 255, 145, 240), 2.0f);
                bg_draw->AddText(ImVec2(pt1.x + 4.0f, pt1.y - 8.0f), IM_COL32(140, 255, 145, 240), "地平上緣 (Zenith)");
            }
        }

        const Vec3 d_tl = norm3({
            f_dir.x - r_cam.x * hx + u_cam.x * hy,
            f_dir.y - r_cam.y * hx + u_cam.y * hy,
            f_dir.z - r_cam.z * hx + u_cam.z * hy});
        ImVec2 tl_sp;
        if (proj_screen({d_tl.x * kSkyRadius, d_tl.y * kSkyRadius, d_tl.z * kSkyRadius}, tl_sp)) {
            char cam_lbl[192];
            if (state.mount_mode == 2) {
                std::snprintf(cam_lbl, sizeof(cam_lbl), "[赤道儀] %.0fmm f/%.1f | %.1f°x%.1f° | HA %+.2fh | 場旋 %+.1f° | PA %.1f°",
                    active_cam.focal_length_mm, active_cam.aperture_f_stop,
                    active_cam_fov.hfov_deg, active_cam_fov.vfov_deg,
                    center_ha_hours, center_pa_q_deg, state.eq_pa_deg);
            } else if (state.mount_mode == 1) {
                std::snprintf(cam_lbl, sizeof(cam_lbl), "[經緯儀] %.0fmm f/%.1f | %.1f°x%.1f° | 場旋 %+.1f° (%+.2f°/分)",
                    active_cam.focal_length_mm, active_cam.aperture_f_stop,
                    active_cam_fov.hfov_deg, active_cam_fov.vfov_deg,
                    center_pa_q_deg, field_rot_deg_per_min);
            } else {
                std::snprintf(cam_lbl, sizeof(cam_lbl), "[三腳架] %.0fmm f/%.1f | %.1f°x%.1f° | NPF %.1fs",
                    active_cam.focal_length_mm, active_cam.aperture_f_stop,
                    active_cam_fov.hfov_deg, active_cam_fov.vfov_deg, active_cam_exp.npf_pinpoint_sec);
            }
            bg_draw->AddText(ImVec2(tl_sp.x + 4.0f, tl_sp.y - 18.0f), frame_col, cam_lbl);
        }
    }

    // 固定腳架星軌弧線預覽
    if (state.show_star_trail_preview) {
        const auto& bright_stars = star_core::get_bright_star_catalog();
        const std::size_t max_trails = std::min<std::size_t>(45, bright_stars.size());
        const int trail_segs = 8;
        for (std::size_t si = 0; si < max_trails; ++si) {
            const auto& st = bright_stars[si];
            ImVec2 prev_p;
            bool has_prev = false;
            for (int k = 0; k <= trail_segs; ++k) {
                AppState ts = state;
                ts.local_second += (static_cast<double>(k) / static_cast<double>(trail_segs)) * static_cast<double>(state.trail_exposure_min) * 60.0;
                normalize_local_datetime(ts);
                const star_core::UtcDateTime u_t = local_to_utc(ts);
                const star_core::HorizontalCoord hz_t = star_core::equatorial_to_horizontal(st.eq, obs, u_t);
                if (hz_t.altitude_deg > 0.0) {
                    ImVec2 sp_t;
                    if (proj_screen(horizontal_to_cartesian(hz_t.azimuth_deg, hz_t.altitude_deg, kSkyRadius), sp_t)) {
                        if (has_prev) {
                            bg_draw->AddLine(prev_p, sp_t, IM_COL32(120, 210, 255, 130), 1.3f);
                        }
                        prev_p = sp_t;
                        has_prev = true;
                    } else {
                        has_prev = false;
                    }
                } else {
                    has_prev = false;
                }
            }
        }
    }

    if (state.hide_ui) {
        const char* zen_hint = "純淨觀星模式 (按 H 顯示介面 | F11 全螢幕 | Esc 退出)";
        const ImVec2 hsz = ImGui::CalcTextSize(zen_hint);
        const float hx = (static_cast<float>(fb_w) - hsz.x) * 0.5f;
        bg_draw->AddRectFilled(ImVec2(hx - 10.0f, 10.0f), ImVec2(hx + hsz.x + 10.0f, 16.0f + hsz.y), IM_COL32(10, 16, 28, 145), 6.0f);
        bg_draw->AddText(ImVec2(hx, 13.0f), IM_COL32(190, 225, 255, 210), zen_hint);
        return;
    }

    // 頂部中央半透明浮動快捷工具列
    {
        ImGui::SetNextWindowPos(ImVec2(static_cast<float>(fb_w) * 0.5f, 10.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.76f);
        const ImGuiWindowFlags bar_flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove;
        if (ImGui::Begin("##FloatingQuickBar", nullptr, bar_flags)) {
            auto speed_btn = [&](const char* lbl, float mult) {
                const bool active = (std::abs(state.time_speed_mult - mult) < 0.1f);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.55f, 0.85f, 1.0f));
                if (ImGui::SmallButton(lbl)) {
                    if (std::abs(mult) > 0.01f) state.last_nonzero_speed = mult;
                    state.time_speed_mult = mult;
                }
                if (active) ImGui::PopStyleColor();
                ImGui::SameLine();
            };
            speed_btn("-600x", -600.0f);
            speed_btn("-60x", -60.0f);
            speed_btn("暫停", 0.0f);
            speed_btn("1x", 1.0f);
            speed_btn("60x", 60.0f);
            speed_btn("600x", 600.0f);
            speed_btn("3600x", 3600.0f);
            if (ImGui::SmallButton("-1h")) { state.local_hour -= 1; normalize_local_datetime(state); }
            ImGui::SameLine();
            if (ImGui::SmallButton("+1h")) { state.local_hour += 1; normalize_local_datetime(state); }
            ImGui::SameLine();
            if (ImGui::SmallButton("現在")) { set_to_system_now(state); }
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();

            auto mount_btn = [&](const char* lbl, int m) {
                const bool active = (state.mount_mode == m);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.65f, 0.45f, 1.0f));
                if (ImGui::SmallButton(lbl)) {
                    state.mount_mode = m;
                    if (m != 0) {
                        state.mount_target_eq = state.has_selected ? state.selected_target.eq : center_eq;
                        state.frame_track_target = true;
                        state.show_camera_frame = true;
                    }
                }
                if (active) ImGui::PopStyleColor();
                ImGui::SameLine();
            };
            mount_btn("三腳架", 0);
            mount_btn("經緯儀", 1);
            mount_btn("赤道儀", 2);

            auto toggle_btn = [](const char* lbl, bool& flag) {
                const bool was_on = flag;
                if (was_on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.45f, 0.65f, 1.0f));
                if (ImGui::SmallButton(lbl)) { flag = !flag; }
                if (was_on) ImGui::PopStyleColor();
            };

            toggle_btn("構圖框", state.show_camera_frame);
            if (!state.show_camera_frame && state.evf_mode) {
                state.evf_mode = false;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("顯示或隱藏畫面上的 3D 相機取景構圖框");
            }
            ImGui::SameLine();

            const bool was_evf = state.evf_mode;
            if (was_evf) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.18f, 1.0f));
            if (ImGui::SmallButton("相機視角")) {
                state.evf_mode = !state.evf_mode;
                if (state.evf_mode) {
                    state.saved_fov_deg = state.fov_deg;
                    state.show_camera_frame = true;
                    state.fov_deg = std::clamp(static_cast<float>(active_cam_fov.dfov_deg * 1.18), 0.02f, 180.0f);
                    if (state.mount_mode != 0 && state.frame_track_target) {
                        state.camera_follow_frame = true;
                    }
                } else {
                    state.fov_deg = state.saved_fov_deg;
                    state.camera_follow_frame = false;
                }
            }
            if (was_evf) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("將主畫面縮放並對準目前相機焦段視野（再點一次恢復原本廣角）");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();

            toggle_btn("地平", state.show_altaz_grid);
            ImGui::SameLine();
            toggle_btn("赤道", state.show_eq_grid);
            ImGui::SameLine();
            toggle_btn("方位", state.show_azimuth_ticks);
            ImGui::SameLine();
            toggle_btn("雲層", state.enable_cloud_mask);
            ImGui::SameLine();
            toggle_btn("純天球", state.pure_sky_mode);
            ImGui::SameLine();
            toggle_btn("深空標註", state.show_dso_labels);
            ImGui::SameLine();
            toggle_btn("銀河實景", state.show_milkyway_panorama);
            ImGui::SameLine();
            toggle_btn("深空實景", state.show_dso_imagery);
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            const bool was_fs = state.fullscreen;
            if (was_fs) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.55f, 0.78f, 1.0f));
            if (ImGui::SmallButton(was_fs ? "視窗" : "全螢幕")) {
                ctx.toggle_fullscreen();
            }
            if (was_fs) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("切換全螢幕 / 視窗模式 (F11 或 Alt+Enter)");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("純淨")) {
                state.hide_ui = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("隱藏所有介面進入純淨觀星模式 (按 H 鍵切換)");
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.22f, 0.22f, 0.90f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.28f, 0.28f, 1.0f));
            if (ImGui::SmallButton("退出")) {
                glfwSetWindowShouldClose(ctx.window, GLFW_TRUE);
            }
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("結束程式 (Esc)");
            }
        }
        ImGui::End();
    }

    ImGui::SetNextWindowSize(ImVec2(430.0f, 480.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("觀星模擬控制面板 (Astrographer-sim)");
    ImGui::Text("當地 %04d-%02d-%02d %02d:%02d | %s | 太陽 %+.1f° | 月相 %.0f%%",
        state.local_year, state.local_month, state.local_day, state.local_hour, state.local_minute,
        twilight_label(twilight), sun_hz.altitude_deg, moon.illumination * 100.0);
    ImGui::Text("視線 Az %.1f° Alt %+.1f° | RA %s Dec %s",
        center_hz.azimuth_deg, center_hz.altitude_deg,
        format_ra_hms(center_eq.ra_hours).c_str(), format_dec_dms(center_eq.dec_deg).c_str());

    bool loc_changed = false;
    if (ImGui::BeginTabBar("MainControlTabs")) {
        if (ImGui::BeginTabItem("時間與地點")) {
            ImGui::Text("UTC: %04d-%02d-%02d %02d:%02d (時區 UTC%+.1f)",
                utc.year, utc.month, utc.day, utc.hour, utc.minute, state.tz_offset_hours);
            if (ImGui::Button("現在時間")) { set_to_system_now(state); }
            ImGui::SameLine();
            if (ImGui::Button("-1月")) {
                state.local_month -= 1;
                if (state.local_month < 1) { state.local_month = 12; state.local_year -= 1; }
                state.local_day = std::min(state.local_day, days_in_month(state.local_year, state.local_month));
            }
            ImGui::SameLine();
            if (ImGui::Button("+1月")) {
                state.local_month += 1;
                if (state.local_month > 12) { state.local_month = 1; state.local_year += 1; }
                state.local_day = std::min(state.local_day, days_in_month(state.local_year, state.local_month));
            }
            ImGui::SameLine();
            if (ImGui::Button("-1時")) { state.local_hour -= 1; normalize_local_datetime(state); }
            ImGui::SameLine();
            if (ImGui::Button("+1時")) { state.local_hour += 1; normalize_local_datetime(state); }

            int doy = get_day_of_year(state.local_year, state.local_month, state.local_day);
            if (ImGui::SliderInt("季節 (年中日)", &doy, 1, 365, "第 %d 天")) {
                set_from_day_of_year(state.local_year, doy, state.local_month, state.local_day);
            }
            float rel_mid_h = (state.local_hour >= 12)
                ? (static_cast<float>(state.local_hour - 24) + static_cast<float>(state.local_minute) / 60.0f)
                : (static_cast<float>(state.local_hour) + static_cast<float>(state.local_minute) / 60.0f);
            char mid_lbl[48];
            std::snprintf(mid_lbl, sizeof(mid_lbl), "%02d:%02d (%+.1fh 相對12AM)", state.local_hour, state.local_minute, rel_mid_h);
            const float prev_rel_h = rel_mid_h;
            if (ImGui::SliderFloat("夜間時刻 (12AM置中)", &rel_mid_h, -12.0f, 12.0f, mid_lbl)) {
                const int d_min = static_cast<int>(std::round((rel_mid_h - prev_rel_h) * 60.0f));
                state.local_minute += d_min;
                state.local_second = 0.0;
                normalize_local_datetime(state);
            }
            static float time_scrub_min = 0.0f;
            ImGui::DragFloat("撥動時間 (拉多少換多少)", &time_scrub_min, 2.0f, -10000.0f, 10000.0f, "左右拖曳調整分鐘");
            if (std::abs(time_scrub_min) >= 0.5f) {
                state.local_second += static_cast<double>(time_scrub_min) * 60.0;
                normalize_local_datetime(state);
                time_scrub_min = 0.0f;
            }
            if (ImGui::IsItemHovered() && std::abs(ImGui::GetIO().MouseWheel) > 0.0f) {
                state.local_minute += static_cast<int>(std::round(ImGui::GetIO().MouseWheel * 10.0f));
                normalize_local_datetime(state);
            }
            ImGui::PushItemWidth(54.0f);
            if (ImGui::InputInt("年", &state.local_year, 0, 0)) { state.local_year = std::clamp(state.local_year, 1900, 2100); }
            ImGui::PopItemWidth();
            ImGui::SameLine();
            ImGui::PushItemWidth(36.0f);
            if (ImGui::InputInt("月", &state.local_month, 0, 0)) { state.local_month = std::clamp(state.local_month, 1, 12); }
            ImGui::SameLine();
            if (ImGui::InputInt("日", &state.local_day, 0, 0)) { state.local_day = std::clamp(state.local_day, 1, days_in_month(state.local_year, state.local_month)); }
            ImGui::PopItemWidth();
            auto panel_speed_btn = [&](const char* lbl, float mult) {
                const bool active = (std::abs(state.time_speed_mult - mult) < 0.1f);
                if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.55f, 0.85f, 1.0f));
                if (ImGui::SmallButton(lbl)) {
                    if (std::abs(mult) > 0.01f) state.last_nonzero_speed = mult;
                    state.time_speed_mult = mult;
                }
                if (active) ImGui::PopStyleColor();
            };
            ImGui::TextDisabled("時間流速 (空白鍵暫停/恢復):");
            panel_speed_btn("-600x", -600.0f); ImGui::SameLine();
            panel_speed_btn("-60x", -60.0f); ImGui::SameLine();
            panel_speed_btn("暫停", 0.0f); ImGui::SameLine();
            panel_speed_btn("1x", 1.0f); ImGui::SameLine();
            panel_speed_btn("60x", 60.0f); ImGui::SameLine();
            panel_speed_btn("600x", 600.0f); ImGui::SameLine();
            panel_speed_btn("3600x", 3600.0f);
            if (ImGui::DragFloat("自訂倍速", &state.time_speed_mult, 10.0f, -86400.0f, 86400.0f, "%.0fx")) {
                if (std::abs(state.time_speed_mult) > 0.01f) {
                    state.last_nonzero_speed = state.time_speed_mult;
                }
            }
            if (ImGui::SliderFloat("時區 (UTC+)", &state.tz_offset_hours, -12.0f, 14.0f, "%.1f 時")) {
                state.auto_tz = false;
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("自動對齊", &state.auto_tz) && state.auto_tz) {
                state.tz_offset_hours = std::clamp(static_cast<float>(std::round(state.lon_deg / 15.0)), -12.0f, 14.0f);
            }

            ImGui::Separator();
            auto select_preset = [&](const char* preset_name, double p_lat, double p_lon, double p_elev) {
                state.lat_deg = p_lat;
                state.lon_deg = p_lon;
                state.elev_m = p_elev;
                state.sea_level_mode = false;
                const std::string bin_path = std::string("data/") + preset_name + ".bin";
                if (!ctx.try_load_dem(bin_path, true)) {
                    state.using_real_dem = false;
                    state.dem_status = "找不到 " + bin_path + "（暫用模擬地形，可點下載全球 DEM）";
                    state.dl_lat_deg = p_lat;
                    state.dl_lon_deg = p_lon;
                    std::snprintf(state.dl_name_buf, sizeof(state.dl_name_buf), "%s", preset_name);
                    loc_changed = true;
                }
            };
            if (ImGui::Button("合歡山")) { select_preset("hehuanshan", 24.1420, 121.2750, 3275.0); if (state.auto_tz) state.tz_offset_hours = 8.0f; }
            ImGui::SameLine();
            if (ImGui::Button("阿塔卡馬")) { select_preset("atacama", -23.0234, -67.7538, 5058.0); if (state.auto_tz) state.tz_offset_hours = -4.0f; }
            ImGui::SameLine();
            if (ImGui::Button("蒂卡波")) { select_preset("tekapo", -43.9850, 170.4647, 1029.0); if (state.auto_tz) state.tz_offset_hours = 12.0f; }
            ImGui::SameLine();
            if (ImGui::Button("太平洋 (海平面)")) {
                state.lat_deg = 20.0; state.lon_deg = 135.0; state.elev_m = 0.0;
                if (state.auto_tz) state.tz_offset_hours = 9.0f;
                state.sea_level_mode = true; loc_changed = true;
            }
            loc_changed |= ImGui::InputDouble("緯度 (度)", &state.lat_deg, 0.001, 0.05, "%.7f");
            if (ImGui::InputDouble("經度 (度)", &state.lon_deg, 0.001, 0.05, "%.7f")) {
                loc_changed = true;
                if (state.auto_tz) {
                    state.tz_offset_hours = std::clamp(static_cast<float>(std::round(state.lon_deg / 15.0)), -12.0f, 14.0f);
                }
            }
            loc_changed |= ImGui::InputDouble("地表海拔 (m)", &state.elev_m, 10.0, 100.0, "%.1f");
            if (state.roof_offset_m > 0.1) {
                ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f),
                    "目前位於建築物頂樓 (+%.1f m -> 實效海拔 %.1f m)",
                    state.roof_offset_m, state.elev_m + state.roof_offset_m);
            }
            loc_changed |= ImGui::SliderFloat("離地高度 (m)", &state.eye_height_m, 1.7f, 300.0f, "%.1f m");
            loc_changed |= ImGui::Checkbox("貼齊內插地表防穿模", &state.clamp_above_dem);
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("地形與投影")) {
            const char* proj_items[] = {
                "球極平面投影 (Stellarium 魚眼)",
                "針孔透視投影 (Perspective)",
                "自適應投影 (廣角魚眼 / 放大透視)"};
            ImGui::Combo("投影模式", &state.proj_mode, proj_items, 3);
            if (state.proj_mode == 2) {
                ImGui::TextDisabled("目前自動切換為: %s",
                    (ctx.active_proj_mode == 0) ? "球極平面魚眼 (FOV >= 95°)" : "針孔透視 (FOV < 95°)");
            }
            ImGui::SliderFloat("視場角 FOV", &state.fov_deg, 0.02f, 220.0f, "%.3f°", ImGuiSliderFlags_Logarithmic);
            ImGui::Separator();

            ImGui::Checkbox("無地景模式（純天球，隱藏地面並解除遮蔽）", &state.pure_sky_mode);
            ImGui::Checkbox("顯示 3D 地形網格", &state.show_3d_terrain);
            const char* shade_items[] = {"光照 + 海拔分層", "純海拔漸層", "法向量除錯 (RGB)", "純單色", "真實地表材質 (植被/沙漠/道路/水體)"};
            ImGui::Combo("著色模式", &state.terrain_shading_mode, shade_items, 5);
            if (ctx.surface_dl.running.load()) {
                const float p = ctx.surface_dl.progress.load();
                char pbuf[32];
                std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
                ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            } else {
                if (ImGui::Button("抓取地表材質與 3D 建物")) {
                    const std::filesystem::path dem_p(state.dem_path_buf);
                    const std::string meta_json = (dem_p.parent_path() / (dem_p.stem().string() + ".json")).string();
                    const std::string sname = dem_p.stem().empty() ? "custom_dem" : dem_p.stem().string();
                    ctx.surface_dl.start(meta_json, state.lat_deg, state.lon_deg, sname);
                }
                if (ctx.surface_layer.loaded) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "已載入 (%dx%d)", ctx.surface_layer.width, ctx.surface_layer.height);
                }
            }
            if (ctx.surface_dl.has_started.load() && !ctx.surface_dl.running.load() && !ctx.surface_dl.succeeded.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "材質抓取發生錯誤，請展開下載細項查看");
            }
            if (ctx.surface_dl.has_started.load() && ImGui::CollapsingHeader("材質下載細項")) {
                std::lock_guard<std::mutex> lk(ctx.surface_dl.mtx);
                ImGui::TextWrapped("%s", ctx.surface_dl.log_text.c_str());
            }

            ImGui::Separator();
            ImGui::TextColored(
                state.sea_level_mode ? ImVec4(0.4f, 0.8f, 1.0f, 1.0f)
                                     : (state.using_real_dem ? ImVec4(0.3f, 0.95f, 0.5f, 1.0f) : ImVec4(1.0f, 0.75f, 0.3f, 1.0f)),
                "DEM 狀態: %s", state.sea_level_mode ? "海平面（無地形遮擋）" : state.dem_status.c_str());
            if (state.using_real_dem && !state.sea_level_mode && !is_inside_dem(ctx.dem_grid, state.lat_deg, state.lon_deg)) {
                ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.20f, 1.0f), "警告：觀測點超出已載入 DEM 範圍！");
                if (ImGui::Button("移回 DEM 中心")) {
                    const auto [c_lat, c_lon] = get_dem_center(ctx.dem_grid);
                    state.lat_deg = c_lat; state.lon_deg = c_lon;
                    double sampled_elev = state.elev_m;
                    if (star_core::sample_dem_elevation(ctx.dem_grid, state.lat_deg, state.lon_deg, sampled_elev)) {
                        state.elev_m = sampled_elev;
                    }
                    loc_changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("下載此處 DEM")) {
                    state.dl_lat_deg = state.lat_deg; state.dl_lon_deg = state.lon_deg;
                    std::snprintf(state.dl_name_buf, sizeof(state.dl_name_buf), "dem_%.2f_%.2f", state.lat_deg, state.lon_deg);
                    state.show_download_window = true;
                }
            }
            const char* preview_name = (state.selected_dem_idx >= 0 && state.selected_dem_idx < static_cast<int>(state.available_dems.size()))
                ? state.available_dems[static_cast<std::size_t>(state.selected_dem_idx)].c_str()
                : "(選擇 data/ 內的 DEM)";
            if (ImGui::BeginCombo("DEM 清單", preview_name)) {
                for (int i = 0; i < static_cast<int>(state.available_dems.size()); ++i) {
                    const bool is_sel = (state.selected_dem_idx == i);
                    if (ImGui::Selectable(state.available_dems[static_cast<std::size_t>(i)].c_str(), is_sel)) {
                        ctx.try_load_dem((ctx.data_dir / state.available_dems[static_cast<std::size_t>(i)]).string(), true);
                    }
                    if (is_sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("重新整理")) { state.available_dems = scan_dem_files(ctx.data_dir); }
            ImGui::InputText("DEM 路徑", state.dem_path_buf, sizeof(state.dem_path_buf));
            if (ImGui::Button("載入 .bin")) {
                if (!ctx.try_load_dem(state.dem_path_buf, true)) {
                    state.dem_status = std::string("載入失敗: ") + state.dem_path_buf;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("模擬地形")) {
                state.using_real_dem = false; state.sea_level_mode = false; state.selected_dem_idx = -1;
                state.dem_status = "模擬示意山脈（非真實 DEM）"; loc_changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("下載全球 DEM...")) {
                state.dl_lat_deg = state.lat_deg; state.dl_lon_deg = state.lon_deg;
                std::snprintf(state.dl_name_buf, sizeof(state.dl_name_buf), "dem_%.2f_%.2f", state.lat_deg, state.lon_deg);
                state.show_download_window = true;
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("星空與座標")) {
            ImGui::SliderFloat("方位角 Az (°)", &state.yaw_deg, 0.0f, 360.0f, "%.1f°");
            ImGui::SliderFloat("仰角 Alt (°)", &state.pitch_deg, -85.0f, 85.0f, "%+.1f°");
            if (ImGui::Button("北 N")) { state.yaw_deg = 0.0f; }
            ImGui::SameLine();
            if (ImGui::Button("東 E")) { state.yaw_deg = 90.0f; }
            ImGui::SameLine();
            if (ImGui::Button("南 S")) { state.yaw_deg = 180.0f; }
            ImGui::SameLine();
            if (ImGui::Button("西 W")) { state.yaw_deg = 270.0f; }

            ImGui::Separator();
            ImGui::SliderInt("Bortle 等級", &state.bortle_class, 1, 9, "Class %d");
            ImGui::TextDisabled("NELM %.1f mag | FOV自適應 %.1f mag | 暗空 %.0f%%",
                ctx.nelm_limit, ctx.adaptive_nelm, ctx.bortle_darkness * 100.0f);
            if (ctx.weather_dl.running.load()) {
                const float p = ctx.weather_dl.progress.load();
                char pbuf[32];
                std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
                ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            } else {
                if (ImGui::Button("抓取 NASA VIIRS 暗空")) {
                    ctx.weather_dl.start(state.lat_deg, state.lon_deg, "weather");
                }
                if (ctx.weather_data.has_light_pollution) {
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f), "VIIRS Class %d (SQM ~%.1f)",
                        ctx.weather_data.viirs_bortle, ctx.weather_data.viirs_sqm);
                }
            }
            if (ctx.weather_dl.has_started.load() && !ctx.weather_dl.running.load() && !ctx.weather_dl.succeeded.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "光害/氣象同步失敗，請展開下載細項查看");
            }
            if (ctx.weather_dl.has_started.load() && ImGui::CollapsingHeader("光害/氣象下載細項")) {
                std::lock_guard<std::mutex> lk(ctx.weather_dl.mtx);
                ImGui::TextWrapped("%s", ctx.weather_dl.log_text.c_str());
            }

            if (ctx.sat_updating.load()) {
                const float p = ctx.sat_progress.load();
                char pbuf[32];
                std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
                ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            } else if (ImGui::Button("更新人造衛星軌道 (CelesTrak)")) {
                ctx.sat_updating = true;
                ctx.sat_has_started = true;
                ctx.sat_succeeded = false;
                ctx.sat_progress = 0.10f;
                ctx.sat_status_msg.clear();
                {
                    std::lock_guard<std::mutex> lk(ctx.sat_mtx);
                    ctx.sat_log_text = "Starting CelesTrak GP download...\n";
                }
                const std::filesystem::path sat_bin = ctx.data_dir / "satellites_gp.bin";
                auto* p_updating = &ctx.sat_updating;
                auto* p_updated = &ctx.sat_updated;
                auto* p_succeeded = &ctx.sat_succeeded;
                auto* p_progress = &ctx.sat_progress;
                auto* p_mtx = &ctx.sat_mtx;
                auto* p_log = &ctx.sat_log_text;
                std::thread([sat_bin, p_updating, p_updated, p_succeeded, p_progress, p_mtx, p_log]() {
                    std::string sync_log;
                    const int cnt = sync_satellites_native(
                        sat_bin,
                        [p_progress, p_mtx, p_log](float pct, const std::string& msg) {
                            *p_progress = std::max(p_progress->load(), pct / 100.0f);
                            std::lock_guard<std::mutex> lk(*p_mtx);
                            *p_log += msg + "\n";
                        },
                        sync_log);
                    {
                        std::lock_guard<std::mutex> lk(*p_mtx);
                        *p_log += sync_log;
                    }
                    if (cnt > 0) {
                        *p_progress = 1.0f;
                        *p_succeeded = true;
                        *p_updated = true;
                    } else {
                        *p_succeeded = false;
                    }
                    *p_updating = false;
                }).detach();
            }
            if (ctx.sat_has_started.load() && !ctx.sat_updating.load() && !ctx.sat_succeeded.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "人造衛星軌道更新失敗，請展開細項查看");
            }
            if (ctx.sat_has_started.load() && ImGui::CollapsingHeader("衛星軌道更新細項")) {
                std::lock_guard<std::mutex> lk(ctx.sat_mtx);
                ImGui::TextWrapped("%s", ctx.sat_log_text.c_str());
            }
            if (!ctx.sat_status_msg.empty()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.65f, 1.0f), "%s", ctx.sat_status_msg.c_str());
            }

            ImGui::Separator();
            ImGui::SetNextItemWidth(-46.0f);
            ImGui::InputText("快速搜尋天體", state.search_buf, sizeof(state.search_buf));
            ImGui::SameLine();
            if (ImGui::Button("清除##Search")) {
                state.search_buf[0] = '\0';
            }

            struct CachedSearchHit {
                std::string id;
                std::string name;
                std::string cat;
                std::string details;
                float mag = 0.0f;
                star_core::EquatorialCoord eq{};
            };
            static std::string s_last_query;
            static std::size_t s_last_dso_cnt = 0;
            static std::size_t s_last_hyg_cnt = 0;
            static std::size_t s_last_sat_cnt = 0;
            static std::vector<CachedSearchHit> s_cached_hits;

            if (state.search_buf[0] != '\0') {
                std::string q = state.search_buf;
                for (char& ch : q) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

                const bool need_refresh = (q != s_last_query)
                    || (ctx.openngc_dsos.size() != s_last_dso_cnt)
                    || (ctx.hyg_stars.size() != s_last_hyg_cnt)
                    || (ctx.satellites.size() != s_last_sat_cnt);

                if (need_refresh) {
                    s_last_query = q;
                    s_last_dso_cnt = ctx.openngc_dsos.size();
                    s_last_hyg_cnt = ctx.hyg_stars.size();
                    s_last_sat_cnt = ctx.satellites.size();
                    s_cached_hits.clear();

                    auto match_ci = [&](const std::string& hay) -> bool {
                        if (hay.size() < q.size() || q.empty()) return false;
                        const std::size_t limit = hay.size() - q.size();
                        for (std::size_t i = 0; i <= limit; ++i) {
                            std::size_t j = 0;
                            while (j < q.size() &&
                                   static_cast<char>(std::tolower(static_cast<unsigned char>(hay[i + j]))) == q[j]) {
                                ++j;
                            }
                            if (j == q.size()) return true;
                        }
                        return false;
                    };

                    constexpr std::size_t kMaxSearchResults = 14;
                    auto push_hit = [&](const std::string& id, const std::string& name, const std::string& cat, float mag,
                                        const star_core::EquatorialCoord& eq, const std::string& details) {
                        if (s_cached_hits.size() < kMaxSearchResults) {
                            s_cached_hits.push_back({id, name, cat, details, mag, eq});
                        }
                    };

                    if (match_ci("sun 太陽")) {
                        push_hit("Sun", "Sun (太陽)", "Solar System", -26.7f, sun_eq, twilight_label(twilight));
                    }
                    if (match_ci("moon 月亮 月球")) {
                        push_hit("Moon", "Moon (月球)", "Solar System", -12.7f, moon.eq, "");
                    }
                    if (match_ci("galactic center 銀河中心 銀心")) {
                        push_hit("GC", "Galactic Center", "銀河核心", 0.0f, star_core::galactic_to_equatorial(0.0, 0.0), "Sgr A* / 銀河核心");
                    }
                    for (const auto& b : compute_solar_system_bodies(jd, true)) {
                        if (s_cached_hits.size() >= kMaxSearchResults) break;
                        if (match_ci(b.id) || match_ci(b.name)) {
                            push_hit(b.id, b.name, b.type, b.mag, b.eq, "");
                        }
                    }
                    for (const auto& sat : ctx.satellites) {
                        if (s_cached_hits.size() >= kMaxSearchResults) break;
                        if (match_ci(sat.name) || match_ci(std::to_string(sat.norad_id))) {
                            star_core::EquatorialCoord seq{};
                            double rk = 0.0, ak = 0.0;
                            bool sl = false;
                            if (propagate_satellite_topo(sat, jd, obs, sun_eq, seq, rk, ak, sl)) {
                                char sid[32];
                                std::snprintf(sid, sizeof(sid), "SAT_%u", sat.norad_id);
                                push_hit(sid, sat.name, "Satellite", sl ? 1.8f : 7.5f, seq, "");
                            }
                        }
                    }
                    if (!ctx.openngc_dsos.empty()) {
                        for (const auto& dso : ctx.openngc_dsos) {
                            if (s_cached_hits.size() >= kMaxSearchResults) break;
                            if (match_ci(dso.id) || match_ci(dso.name)) {
                                const std::string disp = (dso.name != dso.id) ? (dso.id + " " + dso.name) : dso.id;
                                push_hit(dso.id, disp, dso.type, dso.mag, dso.eq, "");
                            }
                        }
                    } else {
                        for (const auto& dso : star_core::get_deep_sky_objects()) {
                            if (s_cached_hits.size() >= kMaxSearchResults) break;
                            if (match_ci(dso.id) || match_ci(dso.name)) {
                                push_hit(dso.id, dso.name, dso.type, dso.mag, dso.eq, dso.description);
                            }
                        }
                    }
                    for (const auto& st : star_core::get_bright_star_catalog()) {
                        if (s_cached_hits.size() >= kMaxSearchResults) break;
                        if (match_ci(st.name)) {
                            push_hit(st.name, st.name, "恆星", st.mag, st.eq, "");
                        }
                    }
                    for (std::size_t hi = 0; hi < ctx.hyg_stars.size() && s_cached_hits.size() < kMaxSearchResults; ++hi) {
                        const auto& hs = ctx.hyg_stars[hi];
                        if (match_ci(hs.name)) {
                            char sid[32];
                            if (hs.hip > 0) std::snprintf(sid, sizeof(sid), "HIP_%u", hs.hip);
                            else std::snprintf(sid, sizeof(sid), "HYG_%zu", hi);
                            push_hit(sid, hs.name, "Star", hs.mag, hs.eq, "");
                        }
                    }
                }

                ImGui::BeginChild("SearchResults", ImVec2(0.0f, 150.0f), true);
                if (s_cached_hits.empty()) {
                    ImGui::TextDisabled("找不到符合的天體");
                } else {
                    for (int idx = 0; idx < static_cast<int>(s_cached_hits.size()); ++idx) {
                        const auto& hit = s_cached_hits[static_cast<std::size_t>(idx)];
                        const star_core::EquatorialCoord eq =
                            (hit.id == "Sun") ? sun_eq : ((hit.id == "Moon") ? moon.eq : hit.eq);
                        const star_core::HorizontalCoord hz = star_core::equatorial_to_horizontal(eq, obs, utc);
                        const double t_hor = state.pure_sky_mode ? -90.0 : star_core::query_horizon_altitude(ctx.horizon_profile, hz.azimuth_deg);
                        const double b_hor = (!state.pure_sky_mode && state.terrain_shading_mode == 4 && state.layer_buildings)
                            ? query_building_horizon(ctx.bldg_horizon_bins, hz.azimuth_deg)
                            : -90.0;
                        const double eff_hor = std::max(t_hor, b_hor);
                        char lbl[160];
                        std::snprintf(lbl, sizeof(lbl), "%s [%s] (Alt %+.1f°)##sr%d", hit.name.c_str(), hit.cat.c_str(), hz.altitude_deg, idx);
                        if (ImGui::Selectable(lbl)) {
                            state.yaw_deg = static_cast<float>(hz.azimuth_deg);
                            state.pitch_deg = std::clamp(static_cast<float>(hz.altitude_deg), -85.0f, 85.0f);
                            state.mount_target_eq = eq;
                            state.has_selected = true;
                            state.lock_selected_target = true;
                            state.selected_target = {hit.id, hit.name, hit.cat, hit.details, eq, hz, eff_hor, hz.altitude_deg < eff_hor, hit.mag, ImVec2(0, 0), t_hor, b_hor};
                            state.search_buf[0] = '\0';
                            s_last_query.clear();
                            s_cached_hits.clear();
                            break;
                        }
                    }
                }
                ImGui::EndChild();
            } else {
                s_last_query.clear();
                s_cached_hits.clear();
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("攝影與雲台")) {
            if (ImGui::RadioButton("固定三腳架", state.mount_mode == 0)) {
                state.mount_mode = 0;
                state.tripod_az_deg = state.yaw_deg;
                state.tripod_alt_deg = state.pitch_deg;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("經緯儀 (Alt-Az)", state.mount_mode == 1)) {
                state.mount_mode = 1;
                state.mount_target_eq = state.has_selected ? state.selected_target.eq : center_eq;
                state.frame_track_target = true;
                state.show_camera_frame = true;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("赤道儀 (EQ)", state.mount_mode == 2)) {
                state.mount_mode = 2;
                state.mount_target_eq = state.has_selected ? state.selected_target.eq : center_eq;
                state.frame_track_target = true;
                state.show_camera_frame = true;
            }

            if (state.mount_mode != 0) {
                ImGui::Checkbox("相機框跟隨目標天體運行", &state.frame_track_target);
                ImGui::SameLine();
                ImGui::Checkbox("主鏡頭同步跟隨", &state.camera_follow_frame);
                if (ImGui::Button("對準目前視線中心")) {
                    state.mount_target_eq = center_eq;
                    state.frame_track_target = true;
                }
                if (state.has_selected) {
                    ImGui::SameLine();
                    if (ImGui::Button("對準選取天體")) {
                        state.mount_target_eq = state.selected_target.eq;
                        state.frame_track_target = true;
                    }
                }
                if (state.mount_mode == 2) {
                    ImGui::SliderFloat("赤道儀位置角 PA (°)", &state.eq_pa_deg, -180.0f, 180.0f, "%.1f°");
                    ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f),
                        "赤道儀角度: 時角 HA %+.2fh | 視差傾角 q %+.1f° (無場旋)",
                        center_ha_hours, center_pa_q_deg);
                } else {
                    ImGui::SliderFloat("相機滾轉角 Roll (°)", &state.camera_roll_deg, -180.0f, 180.0f, "%.1f°");
                    ImGui::TextColored(ImVec4(0.55f, 1.0f, 0.58f, 1.0f),
                        "經緯儀角度: 場旋角 %+.1f° | 場旋速率 %+.2f °/分",
                        center_pa_q_deg, field_rot_deg_per_min);
                }
                ImGui::Text("追蹤目標: RA %s | Dec %s (Az %.1f° Alt %+.1f°)",
                    format_ra_hms(eval_eq.ra_hours).c_str(),
                    format_dec_dms(eval_eq.dec_deg).c_str(),
                    eval_hz.azimuth_deg, eval_hz.altitude_deg);
            } else {
                ImGui::Checkbox("框線固定於目前畫面中心", &state.frame_track_target);
                if (!state.frame_track_target) {
                    ImGui::SameLine();
                    if (ImGui::Button("鎖定此方位/仰角")) {
                        state.tripod_az_deg = state.yaw_deg;
                        state.tripod_alt_deg = state.pitch_deg;
                    }
                }
                ImGui::SliderFloat("腳架滾轉角 Roll (°)", &state.camera_roll_deg, -180.0f, 180.0f, "%.1f°");
            }

            ImGui::Separator();
            ImGui::Checkbox("顯示 3D 攝影構圖框", &state.show_camera_frame);
            ImGui::SameLine();
            ImGui::Checkbox("三分線", &state.show_thirds_grid);
            ImGui::SameLine();
            ImGui::Checkbox("直拍", &state.camera_portrait);

            const char* sensor_names[] = {
                "Full Frame (36x24mm, 5.9um)",
                "APS-C (23.5x15.6mm, 3.9um)",
                "Micro 4/3 (17.3x13mm, 3.7um)",
                "1-inch (13.2x8.8mm, 2.4um)"};
            ImGui::Combo("片幅", &state.sensor_preset_idx, sensor_names, 4);
            ImGui::SliderFloat("焦距 (mm)", &state.focal_length_mm, 10.0f, 400.0f, "%.0f mm");
            ImGui::SliderFloat("光圈 f/", &state.aperture_f_stop, 1.2f, 11.0f, "f/%.1f");
            {
                struct LensPreset { const char* lbl; float fl; float fstop; };
                static constexpr LensPreset kLensPresets[] = {
                    {"14mm f/1.8", 14.0f, 1.8f},
                    {"24mm f/1.4", 24.0f, 1.4f},
                    {"50mm f/1.8", 50.0f, 1.8f},
                    {"135mm f/2.0", 135.0f, 2.0f},
                    {"200mm f/2.8", 200.0f, 2.8f},
                };
                for (int li = 0; li < 5; ++li) {
                    if (li > 0) ImGui::SameLine();
                    if (ImGui::SmallButton(kLensPresets[li].lbl)) {
                        state.focal_length_mm = kLensPresets[li].fl;
                        state.aperture_f_stop = kLensPresets[li].fstop;
                    }
                }
            }
            ImGui::Text("視場 %.1f° x %.1f° | NPF 安全快門: %.1f 秒 (500法則 %.1fs)",
                active_cam_fov.hfov_deg, active_cam_fov.vfov_deg,
                active_cam_exp.npf_pinpoint_sec, active_cam_exp.rule500_sec);

            ImGui::Checkbox("固定腳架星軌弧線預覽", &state.show_star_trail_preview);
            if (state.show_star_trail_preview) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(130.0f);
                ImGui::SliderFloat("分鐘", &state.trail_exposure_min, 5.0f, 120.0f, "%.0f分");
            }
            if (ImGui::Button("開啟：攝影構圖與夜間拍攝窗口規劃...")) {
                state.show_planner_window = true;
                state.planner_dirty = true;
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("氣象與雲層")) {
            ImGui::Checkbox("模擬 3D 天空雲層", &state.enable_cloud_mask);
            if (ctx.weather_data.loaded) {
                ImGui::SameLine();
                ImGui::Checkbox("自動同步氣象雲量", &state.auto_weather_clouds);
            }
            if (ImGui::SliderFloat("雲量覆蓋 (%)", &state.cloud_cover_pct, 0.0f, 100.0f, "%.0f%%")) {
                state.auto_weather_clouds = false;
            }
            const ImVec4 score_col = (ctx.sg_eval.overall_score_100 >= 70.0)
                ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f)
                : ((ctx.sg_eval.overall_score_100 >= 40.0) ? ImVec4(1.0f, 0.82f, 0.28f, 1.0f) : ImVec4(1.0f, 0.40f, 0.40f, 1.0f));
            const char* mode_str = (ctx.active_wmode == star_core::WeatherSourceMode::ShortTermForecast)
                ? "7日小時預報"
                : ((ctx.active_wmode == star_core::WeatherSourceMode::LongTermClimatology) ? "歷年月氣候統計" : "手動雲量");
            ImGui::TextColored(score_col, "綜合觀星指數: %.0f / 100 (%s)", ctx.sg_eval.overall_score_100, mode_str);
            ImGui::Text("清晰度: %.2f | 氣象分: %.0f | 暗空分: %.0f",
                ctx.active_clarity, ctx.sg_eval.weather_score_100, ctx.sg_eval.dark_sky_score_100);
            if (ctx.sg_eval.fog_dew_risk) {
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.25f, 1.0f), "注意: 露點接近氣溫，可能有起霧/結露風險");
            }
            if (ctx.weather_dl.running.load()) {
                const float p = ctx.weather_dl.progress.load();
                char pbuf[32];
                std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
                ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            } else {
                if (ImGui::Button("取得此地氣象 (即時+長期)")) {
                    ctx.weather_dl.start(state.lat_deg, state.lon_deg, "weather");
                    state.show_weather_window = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("氣象與觀星指數分析...")) {
                    state.show_weather_window = true;
                }
            }
            ImGui::TextWrapped("氣象狀態: %s", state.weather_status.c_str());
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("設定")) {
            if (ImGui::CollapsingHeader("星空顯示開關", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox(ctx.hyg_stars.empty() ? "背景繁星" : "HYG 恆星 (11.9萬)", &state.show_background_stars);
                ImGui::SameLine();
                ImGui::Checkbox("DSO 深空標記", &state.show_dso);
                ImGui::Checkbox("太陽系行星/衛星", &state.show_planets);
                ImGui::SameLine();
                ImGui::Checkbox("人造衛星", &state.show_satellites);
                ImGui::Checkbox("星座連線", &state.show_constellations);
                ImGui::SameLine();
                ImGui::Checkbox("銀河光帶", &state.show_milky_way);
                ImGui::Checkbox("天體名稱標籤", &state.show_star_labels);
                ImGui::SameLine();
                ImGui::Checkbox("星團/深空標註", &state.show_dso_labels);
                ImGui::SameLine();
                ImGui::Checkbox("詳細座標標籤", &state.show_star_coords);
                ImGui::Checkbox("方位刻度", &state.show_azimuth_ticks);
                ImGui::SameLine();
                ImGui::Checkbox("地平網格", &state.show_altaz_grid);
                ImGui::SameLine();
                ImGui::Checkbox("赤道網格", &state.show_eq_grid);
                ImGui::Checkbox("隱藏山脈遮蔽星點", &state.hide_occluded_stars);
                ImGui::SameLine();
                ImGui::Checkbox("自動暮光變化", &state.auto_twilight_sky);
                bool fs_val = state.fullscreen;
                if (ImGui::Checkbox("全螢幕模式 (F11 / Alt+Enter)", &fs_val)) {
                    ctx.apply_fullscreen(fs_val);
                }
            }

            if (ImGui::CollapsingHeader("深空實景與天文參考影像匯入", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("顯示全天銀河實景盤面 (4K 氣體與塵埃)", &state.show_milkyway_panorama);
                ImGui::SameLine();
                ImGui::Checkbox("銀河盤面羽化", &state.milkyway_edge_feather);
                ImGui::Checkbox("顯示代表性深空實景貼圖 (星雲／星系)", &state.show_dso_imagery);
                ImGui::SliderFloat("實景影像亮度", &state.dso_imagery_brightness, 0.2f, 2.0f, "%.2fx");
                const std::string mw_stat = ctx.milkyway_pano.status_text();
                if (!mw_stat.empty()) {
                    ImGui::TextDisabled("銀河全景：%s", mw_stat.c_str());
                }
                if (state.show_dss_survey) {
                    ImGui::TextDisabled("HiPS 層級: Order %d | GPU 圖磚快取: %zu | 待下載: %zu",
                        ctx.hips_streamer.active_order(),
                        ctx.hips_streamer.gpu_tile_count(),
                        ctx.hips_streamer.pending_count());
                }
                if (sun_hz.altitude_deg > -1.0 && state.auto_twilight_sky) {
                    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.30f, 1.0f),
                        "目前為白天時段 (太陽仰角 %+.1f°)，實景貼圖已依大氣散射隱藏；請切換至夜間或關閉「自動暮光變化」。",
                        sun_hz.altitude_deg);
                }
                ImGui::TextDisabled("精選深空實景 GPU 已載入: %zu / %zu 張",
                    ctx.dso_plates.loaded_gpu_count(), ctx.dso_plates.entries().size());
                if (ctx.dso_plates.is_downloading()) {
                    const float p = ctx.dso_plates.progress();
                    char pbuf[32];
                    std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
                    ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
                } else {
                    char dl_btn_lbl[96];
                    std::snprintf(dl_btn_lbl, sizeof(dl_btn_lbl), "下載精選 %zu 顆代表性深空實景包 (CDS DSS2)", ctx.dso_plates.entries().size());
                    if (ImGui::Button(dl_btn_lbl)) {
                        ctx.dso_plates.start_download_all(ctx.data_dir);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("清除實景快取")) {
                        ctx.clear_sky_imagery_cache();
                    }
                }
                const std::string pstat = ctx.dso_plates.status_text();
                if (!pstat.empty()) {
                    ImGui::TextWrapped("%s", pstat.c_str());
                }
                ImGui::Separator();
                ImGui::TextDisabled("匯入本地天文參考影像 (PNG / JPG)");
                ImGui::InputText("影像路徑##CustomPlate", state.custom_plate_path, sizeof(state.custom_plate_path));
                if (ImGui::Button("載入並對齊##CustomPlate")) {
                    state.custom_plate_load_req = true;
                }
                ImGui::SameLine();
                ImGui::Checkbox("顯示自訂疊圖", &state.show_custom_plate);
                ImGui::SameLine();
                ImGui::Checkbox("疊亮模式 (Additive)", &state.custom_plate_additive);
                if (ImGui::Button("套用目前畫面中心座標")) {
                    const auto cur_eq = star_core::horizontal_to_equatorial({state.yaw_deg, state.pitch_deg}, obs, utc);
                    state.custom_plate_ra_h = cur_eq.ra_hours;
                    state.custom_plate_dec_deg = cur_eq.dec_deg;
                }
                ImGui::InputDouble("中心赤經 RA (h)##CP", &state.custom_plate_ra_h, 0.01, 0.25, "%.4f");
                ImGui::InputDouble("中心赤緯 Dec (°)##CP", &state.custom_plate_dec_deg, 0.1, 1.0, "%.4f");
                ImGui::SliderFloat("角寬度 (角分)##CP", &state.custom_plate_w_arcmin, 1.0f, 1200.0f, "%.1f'");
                ImGui::SliderFloat("角高度 (角分)##CP", &state.custom_plate_h_arcmin, 1.0f, 1200.0f, "%.1f'");
                ImGui::SliderFloat("旋轉角 PA (°)##CP", &state.custom_plate_pa_deg, -180.0f, 180.0f, "%.1f°");
                ImGui::SliderFloat("疊圖透明度##CP", &state.custom_plate_alpha, 0.05f, 1.5f, "%.2f");
                if (!state.custom_plate_status.empty()) {
                    ImGui::TextDisabled("%s", state.custom_plate_status.c_str());
                }
            }

            if (ImGui::CollapsingHeader("地表圖層、燈光與物理修正", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::Checkbox("植被與樹木", &state.layer_vegetation);
                ImGui::SameLine();
                loc_changed |= ImGui::Checkbox("3D 建築物", &state.layer_buildings);
                ImGui::Checkbox("道路與電線桿", &state.layer_roads);
                ImGui::SameLine();
                ImGui::Checkbox("河湖水體", &state.layer_water);
                ImGui::Checkbox("建築物燈光", &state.building_lights);
                ImGui::SameLine();
                ImGui::Checkbox("路燈燈光", &state.street_lights);
                ImGui::Separator();
                ImGui::Checkbox("線框模式", &state.terrain_wireframe);
                ImGui::SameLine();
                ImGui::Checkbox("距離霧化", &state.terrain_fog);
                ImGui::SameLine();
                ImGui::Checkbox("200m 等高線", &state.terrain_contours);
                ImGui::Checkbox("360° 天際線輪廓", &state.show_horizon_outline);
                ImGui::SameLine();
                loc_changed |= ImGui::Checkbox("海平面模式", &state.sea_level_mode);
                loc_changed |= ImGui::Checkbox("地球曲率修正", &state.enable_curvature);
                ImGui::SameLine();
                loc_changed |= ImGui::Checkbox("大氣折射修正", &state.enable_refraction);
            }

            if (ImGui::CollapsingHeader("設定檔與圖資快取清理")) {
                ImGui::TextDisabled("設定檔: %s", ctx.user_cfg_path.string().c_str());
                if (ImGui::Button("立即儲存設定")) {
                    if (save_user_config(ctx.user_cfg_path, state)) {
                        state.config_status = "已儲存設定至 data/user_config.json（關閉程式亦自動儲存）";
                    } else {
                        state.config_status = "儲存設定失敗";
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("重設為預設值")) {
                    AppState def;
                    state.lat_deg = def.lat_deg;
                    state.lon_deg = def.lon_deg;
                    state.elev_m = def.elev_m;
                    state.eye_height_m = def.eye_height_m;
                    state.clamp_above_dem = def.clamp_above_dem;
                    state.tz_offset_hours = def.tz_offset_hours;
                    state.auto_tz = def.auto_tz;
                    state.proj_mode = def.proj_mode;
                    state.fov_deg = def.fov_deg;
                    state.show_star_labels = def.show_star_labels;
                    state.show_dso_labels = def.show_dso_labels;
                    state.show_star_coords = def.show_star_coords;
                    state.show_azimuth_ticks = def.show_azimuth_ticks;
                    state.show_altaz_grid = def.show_altaz_grid;
                    state.show_eq_grid = def.show_eq_grid;
                    state.show_background_stars = def.show_background_stars;
                    state.show_dso = def.show_dso;
                    state.show_planets = def.show_planets;
                    state.show_satellites = def.show_satellites;
                    state.show_constellations = def.show_constellations;
                    state.show_milky_way = def.show_milky_way;
                    state.auto_twilight_sky = def.auto_twilight_sky;
                    state.show_3d_terrain = def.show_3d_terrain;
                    state.show_horizon_outline = def.show_horizon_outline;
                    state.pure_sky_mode = def.pure_sky_mode;
                    state.terrain_wireframe = def.terrain_wireframe;
                    state.terrain_fog = def.terrain_fog;
                    state.building_lights = def.building_lights;
                    state.street_lights = def.street_lights;
                    state.layer_vegetation = def.layer_vegetation;
                    state.layer_buildings = def.layer_buildings;
                    state.layer_roads = def.layer_roads;
                    state.layer_water = def.layer_water;
                    state.terrain_contours = def.terrain_contours;
                    state.sea_level_mode = def.sea_level_mode;
                    state.enable_curvature = def.enable_curvature;
                    state.enable_refraction = def.enable_refraction;
                    state.hide_occluded_stars = def.hide_occluded_stars;
                    state.bortle_class = def.bortle_class;
                    ctx.join_catalog_loader();
                    save_user_config(ctx.user_cfg_path, state);
                    state.config_status = "已重設為預設參數並更新設定檔";
                    loc_changed = true;
                }
                if (!state.config_status.empty()) {
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", state.config_status.c_str());
                }

                const double mb = 1024.0 * 1024.0;
                const double mvt_mb = static_cast<double>(compute_dir_size_bytes(ctx.data_dir / "cache_mvt")) / mb;
                const double dem_tile_mb = static_cast<double>(
                    compute_dir_size_bytes(ctx.data_dir / "tiles") + compute_dir_size_bytes(ctx.data_dir / "tiles_terrarium")) / mb;
                const double viirs_mb = static_cast<double>(compute_dir_size_bytes(ctx.data_dir / "cache_viirs")) / mb;
                const double surf_mb = static_cast<double>(compute_surface_files_bytes(ctx.data_dir)) / mb;
                const double sky_tex_mb = static_cast<double>(
                    compute_dir_size_bytes(ctx.data_dir / "cache_dso_tex") + compute_dir_size_bytes(ctx.data_dir / "cache_hips")) / mb;
                ImGui::Text("快取 | MVT: %.1fMB | DEM: %.1fMB | 光害: %.1fMB | 材質: %.1fMB | 深空影像: %.1fMB",
                    mvt_mb, dem_tile_mb, viirs_mb, surf_mb, sky_tex_mb);

                if (ImGui::Button("清理 MVT 快取")) {
                    const double freed = static_cast<double>(clear_dir_contents(ctx.data_dir / "cache_mvt")) / mb;
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已清理 MVT 圖磚快取 (釋放 %.1f MB)", freed);
                    state.cache_clean_status = msg;
                }
                ImGui::SameLine();
                if (ImGui::Button("清理 DEM 快取")) {
                    const double freed = static_cast<double>(
                        clear_dir_contents(ctx.data_dir / "tiles") + clear_dir_contents(ctx.data_dir / "tiles_terrarium")) / mb;
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已清理 DEM 圖磚快取 (釋放 %.1f MB)", freed);
                    state.cache_clean_status = msg;
                }
                if (ImGui::Button("清理氣象/光害")) {
                    std::error_code ec;
                    std::uintmax_t w_sz = 0;
                    const auto wp = ctx.data_dir / "weather.json";
                    if (std::filesystem::exists(wp, ec)) {
                        w_sz = std::filesystem::file_size(wp, ec);
                        std::filesystem::remove(wp, ec);
                    }
                    const double freed = static_cast<double>(clear_dir_contents(ctx.data_dir / "cache_viirs") + w_sz) / mb;
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已清理氣象/光害快取 (釋放 %.1f MB)", freed);
                    state.cache_clean_status = msg;
                }
                ImGui::SameLine();
                if (ImGui::Button("清理材質/建物")) {
                    const double freed = static_cast<double>(clear_surface_files(ctx.data_dir)) / mb;
                    ctx.surface_layer.loaded = false;
                    ctx.surface_layer.cpu_rgba.clear();
                    ctx.surface_layer.buildings.clear();
                    state.dem_dirty = true;
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已清理地表材質與建物檔 (釋放 %.1f MB)", freed);
                    state.cache_clean_status = msg;
                }
                ImGui::SameLine();
                if (ImGui::Button("清理深空/DSS快取")) {
                    const double freed = static_cast<double>(
                        compute_dir_size_bytes(ctx.data_dir / "cache_dso_tex") +
                        compute_dir_size_bytes(ctx.data_dir / "cache_hips")) / mb;
                    ctx.clear_sky_imagery_cache();
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已清理深空實景與 DSS2 圖磚快取 (釋放 %.1f MB)", freed);
                    state.cache_clean_status = msg;
                }
                if (ImGui::Button("一鍵全部清理圖資快取")) {
                    std::error_code ec;
                    std::uintmax_t w_sz = 0;
                    const auto wp = ctx.data_dir / "weather.json";
                    if (std::filesystem::exists(wp, ec)) {
                        w_sz = std::filesystem::file_size(wp, ec);
                        std::filesystem::remove(wp, ec);
                    }
                    const std::uintmax_t sky_sz =
                        compute_dir_size_bytes(ctx.data_dir / "cache_dso_tex") +
                        compute_dir_size_bytes(ctx.data_dir / "cache_hips");
                    ctx.clear_sky_imagery_cache();
                    const std::uintmax_t tot =
                        clear_dir_contents(ctx.data_dir / "cache_mvt") +
                        clear_dir_contents(ctx.data_dir / "tiles") +
                        clear_dir_contents(ctx.data_dir / "tiles_terrarium") +
                        clear_dir_contents(ctx.data_dir / "cache_viirs") +
                        clear_surface_files(ctx.data_dir) + sky_sz + w_sz;
                    ctx.surface_layer.loaded = false;
                    ctx.surface_layer.cpu_rgba.clear();
                    ctx.surface_layer.buildings.clear();
                    state.dem_dirty = true;
                    char msg[96];
                    std::snprintf(msg, sizeof(msg), "已全部清理圖資快取 (共釋放 %.1f MB)", static_cast<double>(tot) / mb);
                    state.cache_clean_status = msg;
                }
                if (!state.cache_clean_status.empty()) {
                    ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.35f, 1.0f), "%s", state.cache_clean_status.c_str());
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    if (loc_changed) {
        state.dem_dirty = true;
    }
    ImGui::End();

    // 點擊選取天體資訊視窗
    if (state.has_selected) {
        ImGui::Begin("選取天體資訊", &state.has_selected);
        const auto& t = state.selected_target;
        ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.30f, 1.0f), "%s", t.name.c_str());
        ImGui::Text("類型: %s | 視星等: %.2f", t.category.c_str(), t.mag);
        ImGui::Separator();
        ImGui::Text("方位角 (Az):  %.2f°", t.hz.azimuth_deg);
        ImGui::Text("仰角   (Alt): %+.2f°", t.hz.altitude_deg);
        ImGui::Text("地形遮蔽仰角: %+.2f°", t.terrain_alt_deg);
        if (t.bldg_alt_deg > -89.0) {
            ImGui::Text("建築遮蔽仰角: %+.2f°", t.bldg_alt_deg);
        } else {
            ImGui::TextDisabled("建築遮蔽仰角: 無建築遮擋");
        }
        const bool occ_by_bldg = t.occluded && (t.bldg_alt_deg > t.terrain_alt_deg) && (t.hz.altitude_deg >= t.terrain_alt_deg);
        ImGui::TextColored(
            t.occluded ? ImVec4(1.0f, 0.40f, 0.40f, 1.0f) : ImVec4(0.35f, 0.95f, 0.55f, 1.0f),
            "可見狀態: %s",
            occ_by_bldg ? "被建築物遮蔽" : (t.occluded ? "被地形遮蔽" : "位於地平線上方可見"));
        ImGui::Separator();
        ImGui::Text("赤經 RA (J2000):  %s", format_ra_hms(t.eq.ra_hours).c_str());
        ImGui::Text("赤緯 Dec (J2000): %s", format_dec_dms(t.eq.dec_deg).c_str());
        if (!t.details.empty()) {
            ImGui::Separator();
            ImGui::TextWrapped("%s", t.details.c_str());
        }
        if (ImGui::Button("將鏡頭置中並鎖定跟隨")) {
            state.yaw_deg = static_cast<float>(t.hz.azimuth_deg);
            state.pitch_deg = std::clamp(static_cast<float>(t.hz.altitude_deg), -85.0f, 85.0f);
            state.mount_target_eq = t.eq;
            state.lock_selected_target = true;
        }
        ImGui::SameLine();
        ImGui::Checkbox("鎖定跟隨", &state.lock_selected_target);
        ImGui::SameLine();
        if (ImGui::Button("設為雲台追蹤目標")) {
            state.mount_target_eq = t.eq;
            if (state.mount_mode == 0) {
                state.mount_mode = 2;
            }
            state.frame_track_target = true;
            state.show_camera_frame = true;
            state.yaw_deg = static_cast<float>(t.hz.azimuth_deg);
            state.pitch_deg = std::clamp(static_cast<float>(t.hz.altitude_deg), -85.0f, 85.0f);
        }
        if (ImGui::Button("掃描今晚可拍窗口")) {
            state.planner_target_idx = 1;
            state.show_planner_window = true;
            state.planner_dirty = true;
        }
        ImGui::End();
    }

    // 全球 DEM 自動下載視窗
    if (state.show_download_window) {
        ImGui::Begin("下載全球真實 DEM", &state.show_download_window);
        ImGui::InputDouble("中心緯度", &state.dl_lat_deg, 0.01, 0.1, "%.4f");
        ImGui::InputDouble("中心經度", &state.dl_lon_deg, 0.01, 0.1, "%.4f");
        ImGui::InputDouble("裁切半徑 (km)", &state.dl_radius_km, 1.0, 5.0, "%.1f");
        state.dl_radius_km = std::clamp(state.dl_radius_km, 2.0, 100.0);
        const char* res_items[] = {
            "Terrarium ~75m (極速 ~200KB)",
            "Copernicus 90m (~3MB)",
            "Copernicus 30m (~30MB)",
            "PyGMT Earth Relief 90m + 水文遮罩 (pygmt2025)",
            "PyGMT Earth Relief 30m + 水文遮罩 (pygmt2025)"};
        ImGui::Combo("資料源 / 解析度", &state.dl_res_idx, res_items, 5);
        ImGui::InputText("輸出檔名", state.dl_name_buf, sizeof(state.dl_name_buf));

        const bool is_running = ctx.downloader.running.load();
        if (is_running) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("開始下載並載入 DEM")) {
            ctx.downloader.start(state.dl_lat_deg, state.dl_lon_deg, state.dl_radius_km, state.dl_res_idx, state.dl_name_buf);
        }
        if (is_running) {
            ImGui::EndDisabled();
        }
        if (ctx.downloader.has_started.load()) {
            const float p = ctx.downloader.progress.load();
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
            ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            if (!is_running && !ctx.downloader.succeeded.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "DEM 下載失敗，請展開下載細項查看錯誤");
            }
            if (ImGui::CollapsingHeader("下載細項")) {
                std::string log_copy;
                {
                    std::lock_guard<std::mutex> lk(ctx.downloader.mtx);
                    log_copy = ctx.downloader.log_text;
                }
                ImGui::BeginChild("DownloadLog", ImVec2(480, 140), true);
                ImGui::TextUnformatted(log_copy.c_str());
                if (is_running) {
                    ImGui::SetScrollHereY(1.0f);
                }
                ImGui::EndChild();
            }
        }
        ImGui::End();
    }

    // 氣象與觀星指數分析視窗
    if (state.show_weather_window) {
        ImGui::SetNextWindowSize(ImVec2(560.0f, 620.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("氣象與觀星指數分析", &state.show_weather_window);
        ImGui::Text("觀測座標: 緯度 %.4f°, 經度 %.4f° | 狀態: %s",
            state.lat_deg, state.lon_deg, state.weather_status.c_str());

        const bool w_running = ctx.weather_dl.running.load();
        if (w_running) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("從 Open-Meteo 更新此地氣象 (7日預報 + 3年ERA5氣候)")) {
            ctx.weather_dl.start(state.lat_deg, state.lon_deg, "weather");
        }
        if (w_running) {
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "背景抓取中...");
        }

        if (ctx.weather_data.loaded) {
            ImGui::Separator();
            ImGui::Text("當前時刻評估 (%04d-%02d-%02d %02d:%02d 本地時間)",
                state.local_year, state.local_month, state.local_day, state.local_hour, state.local_minute);
            ImGui::Text("總雲量: %.0f%% (低 %.0f%% / 中 %.0f%% / 高 %.0f%%) | 氣溫: %.1f°C | 露點: %.1f°C | 濕度: %.0f%%",
                ctx.active_wf.cloud_cover_pct, ctx.active_wf.cloud_low_pct, ctx.active_wf.cloud_mid_pct, ctx.active_wf.cloud_high_pct,
                ctx.active_wf.temperature_c, ctx.active_wf.dew_point_c, ctx.active_wf.humidity_pct);
            ImGui::Text("綜合觀星指數: %.1f / 100 | 清晰度: %.2f | 太陽仰角: %+.1f° | 月亮仰角: %+.1f° (月相 %.0f%%)",
                ctx.sg_eval.overall_score_100, ctx.active_clarity, sun_hz.altitude_deg, moon_hz.altitude_deg, moon.illumination * 100.0);

            ImGui::Separator();
            ImGui::Text("長期氣候評估: 12個月夜間晴夜率 (點擊月份可快速跳轉時間預覽)");
            for (const auto& mc : ctx.weather_data.monthly) {
                char mlabel[32];
                std::snprintf(mlabel, sizeof(mlabel), "%2d月", mc.month);
                const bool is_cur_m = (mc.month == state.local_month);
                if (is_cur_m) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.52f, 0.82f, 1.0f));
                }
                if (ImGui::Button(mlabel, ImVec2(48.0f, 0.0f))) {
                    state.local_month = mc.month;
                    state.local_day = 15;
                    state.local_hour = 22;
                    state.local_minute = 0;
                    state.local_second = 0.0;
                    normalize_local_datetime(state);
                }
                if (is_cur_m) {
                    ImGui::PopStyleColor();
                }
                ImGui::SameLine();
                char bar_txt[96];
                std::snprintf(bar_txt, sizeof(bar_txt), "晴夜 %.0f%% | 夜均雲 %.0f%% | 均溫 %.1f°C",
                    mc.clear_night_prob_pct, mc.avg_night_cloud_pct, mc.avg_temp_c);
                ImGui::ProgressBar(static_cast<float>(mc.clear_night_prob_pct / 100.0), ImVec2(-1.0f, 0.0f), bar_txt);
            }

            ImGui::Separator();
            ImGui::Text("短期 7 日逐時預報 (點擊列可跳轉至該時刻模擬):");
            ImGui::BeginChild("HourlyForecastList", ImVec2(0.0f, 180.0f), true);
            for (int idx = 0; idx < static_cast<int>(ctx.weather_data.hourly.size()); ++idx) {
                const auto& h = ctx.weather_data.hourly[static_cast<std::size_t>(idx)];
                const int tz_h = static_cast<int>(std::round(state.tz_offset_hours));
                int disp_h = h.hour + tz_h;
                if (disp_h >= 24) disp_h -= 24;
                else if (disp_h < 0) disp_h += 24;
                const double clarity = star_core::compute_stargazing_clarity(h);
                char row_buf[160];
                std::snprintf(row_buf, sizeof(row_buf),
                    "%04d-%02d-%02d %02d:00 UTC (本地~%02d:00) | 雲 %.0f%% (低%.0f/中%.0f/高%.0f) | %.1f°C | 清晰 %.2f##h%d",
                    h.year, h.month, h.day, h.hour, disp_h,
                    h.cloud_cover_pct, h.cloud_low_pct, h.cloud_mid_pct, h.cloud_high_pct,
                    h.temperature_c, clarity, idx);
                if (ImGui::Selectable(row_buf)) {
                    state.local_year = h.year;
                    state.local_month = h.month;
                    state.local_day = h.day;
                    state.local_hour = h.hour + tz_h;
                    state.local_minute = 0;
                    state.local_second = 0.0;
                    normalize_local_datetime(state);
                }
            }
            ImGui::EndChild();
        }

        if (ctx.weather_dl.has_started.load()) {
            const float p = ctx.weather_dl.progress.load();
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "%.0f%%", p * 100.0f);
            ImGui::ProgressBar(p, ImVec2(-1.0f, 0.0f), pbuf);
            if (!w_running && !ctx.weather_dl.succeeded.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "氣象抓取失敗，請展開下載細項查看錯誤");
            }
            if (ImGui::CollapsingHeader("下載細項")) {
                std::string wlog_copy;
                {
                    std::lock_guard<std::mutex> lk(ctx.weather_dl.mtx);
                    wlog_copy = ctx.weather_dl.log_text;
                }
                ImGui::BeginChild("WeatherDownloadLog", ImVec2(0.0f, 100.0f), true);
                ImGui::TextUnformatted(wlog_copy.c_str());
                if (w_running) {
                    ImGui::SetScrollHereY(1.0f);
                }
                ImGui::EndChild();
            }
        }
        ImGui::End();
    }

    // Stage C: 攝影構圖、焦段、NPF 快門與夜間拍攝窗口規劃視窗
    if (state.show_planner_window) {
        ImGui::SetNextWindowSize(ImVec2(580.0f, 650.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("攝影構圖與夜間拍攝窗口規劃", &state.show_planner_window);

        ImGui::Checkbox("於主畫面顯示攝影構圖框", &state.show_camera_frame);
        ImGui::SameLine();
        ImGui::Checkbox("三分構圖線", &state.show_thirds_grid);
        ImGui::SameLine();
        ImGui::Checkbox("直拍 (Portrait)", &state.camera_portrait);

        const char* sensor_names[] = {
            "Full Frame (36x24mm, 5.9um)",
            "APS-C (23.5x15.6mm, 3.9um)",
            "Micro 4/3 (17.3x13mm, 3.7um)",
            "1-inch (13.2x8.8mm, 2.4um)"};
        ImGui::Combo("感光元件片幅", &state.sensor_preset_idx, sensor_names, 4);
        ImGui::SliderFloat("鏡頭焦距 (mm)", &state.focal_length_mm, 10.0f, 400.0f, "%.0f mm");
        const float quick_focals[] = {14.0f, 24.0f, 35.0f, 50.0f, 85.0f, 135.0f, 200.0f};
        for (int fi = 0; fi < 7; ++fi) {
            if (fi > 0) ImGui::SameLine();
            char fbtn[16];
            std::snprintf(fbtn, sizeof(fbtn), "%.0fmm", quick_focals[fi]);
            if (ImGui::Button(fbtn)) {
                state.focal_length_mm = quick_focals[fi];
            }
        }
        ImGui::SliderFloat("光圈 f/", &state.aperture_f_stop, 1.2f, 11.0f, "f/%.1f");
        ImGui::SliderFloat("相機旋轉角 (Roll)", &state.camera_roll_deg, -180.0f, 180.0f, "%.1f°");

        ImGui::Text("視場角: 水平 %.1f° x 垂直 %.1f° (對角 %.1f°) | 像元尺度: %.2f \"/px",
            active_cam_fov.hfov_deg, active_cam_fov.vfov_deg, active_cam_fov.dfov_deg, active_cam_fov.pixel_scale_arcsec_px);
        ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.65f, 1.0f),
            "NPF 安全快門: %.1f 秒 (嚴謹) / %.1f 秒 (寬鬆) | 500 法則: %.1f 秒",
            active_cam_exp.npf_pinpoint_sec, active_cam_exp.npf_relaxed_sec, active_cam_exp.rule500_sec);

        ImGui::Checkbox("固定腳架星軌弧線預覽", &state.show_star_trail_preview);
        if (state.show_star_trail_preview) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180.0f);
            ImGui::SliderFloat("曝光累積 (分)", &state.trail_exposure_min, 5.0f, 120.0f, "%.0f 分");
        }

        ImGui::Separator();
        ImGui::Text("當晚最佳拍攝窗口掃描 (自當日 18:00 起 12 小時，每 15 分鐘):");
        const char* target_modes[] = {
            "銀河中心 (Galactic Center)",
            "目前選取天體",
            "目前鏡頭視線中心天區"};
        if (ImGui::Combo("規劃目標", &state.planner_target_idx, target_modes, 3)) {
            state.planner_dirty = true;
        }
        if (ImGui::SliderFloat("最低有效仰角 (°)", &state.planner_min_alt_deg, 0.0f, 30.0f, "%.0f°")) {
            state.planner_dirty = true;
        }

        star_core::EquatorialCoord plan_eq = star_core::galactic_to_equatorial(0.0, 0.0);
        std::string plan_name = "Galactic Center";
        if (state.planner_target_idx == 1 && state.has_selected) {
            plan_eq = state.selected_target.eq;
            plan_name = state.selected_target.name;
        } else if (state.planner_target_idx == 2) {
            plan_eq = center_eq;
            plan_name = "Camera Center";
        }

        if (ImGui::Button("立即重新掃描當晚窗口")) {
            state.planner_dirty = true;
            state.multi_night_dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("匯出拍攝計畫 (.md / .csv)")) {
            char base_name[64];
            std::snprintf(base_name, sizeof(base_name), "shooting_plan_%04d%02d%02d",
                state.local_year, state.local_month, state.local_day);
            const std::filesystem::path md_path = ctx.data_dir / (std::string(base_name) + ".md");
            const std::filesystem::path csv_path = ctx.data_dir / (std::string(base_name) + ".csv");
            std::ofstream mdo(md_path, std::ios::trunc);
            std::ofstream cso(csv_path, std::ios::trunc);
            if (mdo.is_open() && cso.is_open()) {
                mdo << "# 夜間天文拍攝計畫 (" << state.local_year << "-" << state.local_month << "-" << state.local_day << ")\n\n";
                mdo << "- **觀測座標**: 緯度 " << state.lat_deg << "°, 經度 " << state.lon_deg << "°, 海拔 " << (state.elev_m + state.roof_offset_m) << " m\n";
                mdo << "- **規劃目標**: " << plan_name << " (RA " << format_ra_hms(plan_eq.ra_hours) << ", Dec " << format_dec_dms(plan_eq.dec_deg) << ")\n";
                mdo << "- **器材設定**: " << active_cam.focal_length_mm << "mm f/" << active_cam.aperture_f_stop
                    << " | 視場 " << active_cam_fov.hfov_deg << "° x " << active_cam_fov.vfov_deg << "° | NPF 安全快門 " << active_cam_exp.npf_pinpoint_sec << "s\n";
                const auto& psum_exp = state.planner_summary;
                if (psum_exp.has_shootable_window) {
                    mdo << "- **今晚可拍總時間**: " << psum_exp.total_shootable_minutes << " 分 (無月天文黑夜 " << psum_exp.total_ideal_minutes << " 分)\n";
                    mdo << "- **最佳仰角**: +" << psum_exp.best_alt_deg << "°\n\n";
                } else {
                    mdo << "- **今晚可拍窗口**: 無符合條件時段\n\n";
                }
                mdo << "## 未來 30 天拍攝日評估\n\n| 日期 | 評分 | 無月黑夜(分) | 總可拍(分) | 月相(%) | 最高仰角(°) |\n|---|---:|---:|---:|---:|---:|\n";
                cso << "date,score_100,ideal_dark_min,shootable_min,moon_illum_pct,best_alt_deg\n";
                for (const auto& d : state.multi_night_summary) {
                    char dbuf[32];
                    std::snprintf(dbuf, sizeof(dbuf), "%04d-%02d-%02d", d.night_start_utc.year, d.night_start_utc.month, d.night_start_utc.day);
                    mdo << "| " << dbuf << " | " << d.score_100 << " | " << d.ideal_dark_minutes << " | " << d.shootable_minutes
                        << " | " << d.moon_illum_pct << " | " << d.best_alt_deg << " |\n";
                    cso << dbuf << "," << d.score_100 << "," << d.ideal_dark_minutes << "," << d.shootable_minutes
                        << "," << d.moon_illum_pct << "," << d.best_alt_deg << "\n";
                }
                state.plan_export_status = std::string("已匯出至 data/") + base_name + ".md 與 .csv";
            } else {
                state.plan_export_status = "匯出拍攝計畫失敗";
            }
        }
        if (!state.plan_export_status.empty()) {
            ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", state.plan_export_status.c_str());
        }

        auto make_effective_horizon = [&]() {
            star_core::HorizonProfile eff = ctx.horizon_profile;
            if (state.pure_sky_mode) {
                std::fill(eff.max_altitude_deg.begin(), eff.max_altitude_deg.end(), -90.0);
                return eff;
            }
            if (!state.sea_level_mode && state.terrain_shading_mode == 4 && state.layer_buildings && ctx.bldg_horizon_bins.size() == 720) {
                for (std::size_t i = 0; i < eff.max_altitude_deg.size(); ++i) {
                    const double az = static_cast<double>(i) * eff.azimuth_step_deg;
                    eff.max_altitude_deg[i] = std::max(eff.max_altitude_deg[i], query_building_horizon(ctx.bldg_horizon_bins, az));
                }
            }
            return eff;
        };

        if (state.planner_dirty) {
            AppState evening = state;
            evening.local_hour = 18;
            evening.local_minute = 0;
            evening.local_second = 0.0;
            normalize_local_datetime(evening);
            const star_core::UtcDateTime start_u = local_to_utc(evening);
            const star_core::HorizonProfile eff_hor = make_effective_horizon();
            state.planner_summary = star_core::scan_nightly_window(
                plan_eq, obs, eff_hor, state.sea_level_mode, start_u, 12, static_cast<double>(state.planner_min_alt_deg));
            state.planner_dirty = false;
        }
        if (state.multi_night_dirty) {
            AppState evening = state;
            evening.local_hour = 18;
            evening.local_minute = 0;
            evening.local_second = 0.0;
            normalize_local_datetime(evening);
            const star_core::UtcDateTime start_u = local_to_utc(evening);
            const star_core::HorizonProfile eff_hor = make_effective_horizon();
            state.multi_night_summary = star_core::scan_multi_night_windows(
                plan_eq, obs, eff_hor, state.sea_level_mode, start_u, 30, 12, static_cast<double>(state.planner_min_alt_deg));
            state.multi_night_dirty = false;
        }

        const auto& psum = state.planner_summary;
        auto utc_to_local_str = [&](const star_core::UtcDateTime& u) -> std::string {
            const int tz_m = static_cast<int>(std::round(state.tz_offset_hours * 60.0));
            int tot_m = u.hour * 60 + u.minute + tz_m;
            int d_off = 0;
            while (tot_m >= 1440) { tot_m -= 1440; ++d_off; }
            while (tot_m < 0) { tot_m += 1440; --d_off; }
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%02d:%02d%s", tot_m / 60, tot_m % 60, (d_off > 0 ? "(+1d)" : (d_off < 0 ? "(-1d)" : "")));
            return std::string(buf);
        };

        if (ImGui::BeginTabBar("PlannerSubTabs")) {
            if (ImGui::BeginTabItem("今晚窗口與高度曲線")) {
                if (psum.has_shootable_window) {
                    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f),
                        "目標 [%s] 可拍窗口: %s ~ %s (共 %d 分 | 無月黑夜 %d 分)",
                        plan_name.c_str(),
                        utc_to_local_str(psum.window_start_utc).c_str(),
                        utc_to_local_str(psum.window_end_utc).c_str(),
                        psum.total_shootable_minutes,
                        psum.total_ideal_minutes);
                    ImGui::Text("最佳時刻: %s (仰角 +%.1f°)",
                        utc_to_local_str(psum.best_utc).c_str(), psum.best_alt_deg);
                    ImGui::SameLine();
                    if (ImGui::Button("跳轉至最佳時刻並對準")) {
                        const int tz_m = static_cast<int>(std::round(state.tz_offset_hours * 60.0));
                        state.local_year = psum.best_utc.year;
                        state.local_month = psum.best_utc.month;
                        state.local_day = psum.best_utc.day;
                        state.local_hour = psum.best_utc.hour;
                        state.local_minute = psum.best_utc.minute + tz_m;
                        state.local_second = 0.0;
                        normalize_local_datetime(state);
                        const star_core::HorizontalCoord b_hz = star_core::equatorial_to_horizontal(plan_eq, obs, local_to_utc(state));
                        state.yaw_deg = static_cast<float>(b_hz.azimuth_deg);
                        state.pitch_deg = std::clamp(static_cast<float>(b_hz.altitude_deg), -85.0f, 85.0f);
                    }
                } else {
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f),
                        "目標 [%s] 今晚無符合條件之可拍時段", plan_name.c_str());
                }

                if (psum.slots.size() >= 2) {
                    const ImVec2 chart_pos = ImGui::GetCursorScreenPos();
                    const ImVec2 chart_sz(std::max(240.0f, ImGui::GetContentRegionAvail().x), 130.0f);
                    ImGui::InvisibleButton("##AltHorizonChart", chart_sz);
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->AddRectFilled(chart_pos, ImVec2(chart_pos.x + chart_sz.x, chart_pos.y + chart_sz.y), IM_COL32(14, 18, 28, 235));
                    dl->AddRect(chart_pos, ImVec2(chart_pos.x + chart_sz.x, chart_pos.y + chart_sz.y), IM_COL32(75, 95, 130, 180));

                    const int n_slots = static_cast<int>(psum.slots.size());
                    auto slot_x = [&](int idx) {
                        return chart_pos.x + (static_cast<float>(idx) / static_cast<float>(n_slots - 1)) * chart_sz.x;
                    };
                    auto alt_y = [&](double alt_deg) {
                        const float norm = static_cast<float>(std::clamp((alt_deg + 10.0) / 100.0, 0.0, 1.0));
                        return chart_pos.y + chart_sz.y - norm * chart_sz.y;
                    };

                    for (int i = 0; i < n_slots - 1; ++i) {
                        const auto& s0 = psum.slots[static_cast<std::size_t>(i)];
                        const float x0 = slot_x(i);
                        const float x1 = slot_x(i + 1);
                        if (s0.is_astro_dark) {
                            dl->AddRectFilled(ImVec2(x0, chart_pos.y), ImVec2(x1, chart_pos.y + chart_sz.y),
                                s0.moon_clear ? IM_COL32(25, 65, 55, 90) : IM_COL32(25, 40, 85, 80));
                        } else if (s0.is_dark) {
                            dl->AddRectFilled(ImVec2(x0, chart_pos.y), ImVec2(x1, chart_pos.y + chart_sz.y), IM_COL32(55, 50, 30, 55));
                        }
                        const float hy0 = alt_y(s0.horizon_alt_deg);
                        const float hy1 = alt_y(psum.slots[static_cast<std::size_t>(i + 1)].horizon_alt_deg);
                        dl->AddQuadFilled(
                            ImVec2(x0, hy0), ImVec2(x1, hy1),
                            ImVec2(x1, chart_pos.y + chart_sz.y), ImVec2(x0, chart_pos.y + chart_sz.y),
                            IM_COL32(50, 55, 65, 190));

                        const float my0 = alt_y(s0.moon_alt_deg);
                        const float my1 = alt_y(psum.slots[static_cast<std::size_t>(i + 1)].moon_alt_deg);
                        dl->AddLine(ImVec2(x0, my0), ImVec2(x1, my1), IM_COL32(235, 210, 95, 140), 1.2f);

                        const float ty0 = alt_y(s0.target_alt_deg);
                        const float ty1 = alt_y(psum.slots[static_cast<std::size_t>(i + 1)].target_alt_deg);
                        const ImU32 tcol = s0.above_terrain ? IM_COL32(85, 240, 175, 255) : IM_COL32(240, 90, 90, 220);
                        dl->AddLine(ImVec2(x0, ty0), ImVec2(x1, ty1), tcol, 2.2f);
                    }
                    dl->AddLine(ImVec2(chart_pos.x, alt_y(0.0)), ImVec2(chart_pos.x + chart_sz.x, alt_y(0.0)), IM_COL32(110, 150, 200, 120), 1.0f);

                    const double start_jd = star_core::compute_julian_date(psum.slots.front().utc);
                    const double end_jd = star_core::compute_julian_date(psum.slots.back().utc);
                    const double t_norm = (jd - start_jd) / std::max(1e-6, end_jd - start_jd);
                    if (t_norm >= 0.0 && t_norm <= 1.0) {
                        const float cur_x = chart_pos.x + static_cast<float>(t_norm) * chart_sz.x;
                        dl->AddLine(ImVec2(cur_x, chart_pos.y), ImVec2(cur_x, chart_pos.y + chart_sz.y), IM_COL32(255, 110, 90, 235), 2.0f);
                        const star_core::HorizontalCoord cur_hz = star_core::equatorial_to_horizontal(plan_eq, obs, utc);
                        const float cur_y = alt_y(cur_hz.altitude_deg);
                        dl->AddCircleFilled(ImVec2(cur_x, cur_y), 4.0f, IM_COL32(255, 130, 100, 255));
                        char cur_tbuf[16];
                        std::snprintf(cur_tbuf, sizeof(cur_tbuf), "%02d:%02d", state.local_hour, state.local_minute);
                        const float tx = std::min(cur_x + 4.0f, chart_pos.x + chart_sz.x - 38.0f);
                        dl->AddText(ImVec2(tx, chart_pos.y + 18.0f), IM_COL32(255, 150, 130, 245), cur_tbuf);
                    }

                    dl->AddText(ImVec2(chart_pos.x + 6, chart_pos.y + 4), IM_COL32(180, 220, 255, 210), "綠線=目標仰角 | 灰區=地形/建築遮蔽 | 紅線=目前時刻 (點擊跳轉)");

                    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        const float rel_x = std::clamp((ImGui::GetMousePos().x - chart_pos.x) / chart_sz.x, 0.0f, 1.0f);
                        const int pick_i = std::clamp(static_cast<int>(std::round(rel_x * static_cast<float>(n_slots - 1))), 0, n_slots - 1);
                        const auto& sl = psum.slots[static_cast<std::size_t>(pick_i)];
                        const int tz_m = static_cast<int>(std::round(state.tz_offset_hours * 60.0));
                        state.local_year = sl.utc.year;
                        state.local_month = sl.utc.month;
                        state.local_day = sl.utc.day;
                        state.local_hour = sl.utc.hour;
                        state.local_minute = sl.utc.minute + tz_m;
                        state.local_second = 0.0;
                        normalize_local_datetime(state);
                    }
                }

                ImGui::BeginChild("PlannerSlotsList", ImVec2(0.0f, 150.0f), true);
                for (int i = 0; i < static_cast<int>(psum.slots.size()); ++i) {
                    const auto& sl = psum.slots[static_cast<std::size_t>(i)];
                    const char* tag = sl.ideal_dark ? "[極佳暗空]" : (sl.shootable ? "[可拍(有月/微光)]" : (sl.is_dark ? "[地形/建築遮蔽]" : "[白天/暮光]"));
                    const double sl_jd = star_core::compute_julian_date(sl.utc);
                    const bool is_cur_slot = std::abs(sl_jd - jd) < (7.5 / 1440.0);
                    const ImVec4 col = sl.ideal_dark
                        ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f)
                        : (sl.shootable ? ImVec4(1.0f, 0.85f, 0.30f, 1.0f) : ImVec4(0.55f, 0.60f, 0.68f, 1.0f));
                    char row[160];
                    std::snprintf(row, sizeof(row), "%s %s | 方位 %.0f° 仰角 %+.1f° (遮蔽 %.1f°) | 太陽 %+.0f° 月 %+.0f°##slot%d",
                        utc_to_local_str(sl.utc).c_str(), tag, sl.target_az_deg, sl.target_alt_deg,
                        sl.horizon_alt_deg, sl.sun_alt_deg, sl.moon_alt_deg, i);
                    ImGui::PushStyleColor(ImGuiCol_Text, col);
                    if (ImGui::Selectable(row, is_cur_slot)) {
                        const int tz_m = static_cast<int>(std::round(state.tz_offset_hours * 60.0));
                        state.local_year = sl.utc.year;
                        state.local_month = sl.utc.month;
                        state.local_day = sl.utc.day;
                        state.local_hour = sl.utc.hour;
                        state.local_minute = sl.utc.minute + tz_m;
                        state.local_second = 0.0;
                        normalize_local_datetime(state);
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("未來 30 天最佳拍攝日掃描")) {
                ImGui::Text("目標 [%s] 未來 30 晚無月天文黑夜與月相評估 (點擊日期跳轉至該夜最佳時刻):", plan_name.c_str());
                ImGui::BeginChild("MultiNightList", ImVec2(0.0f, 290.0f), true);
                for (int di = 0; di < static_cast<int>(state.multi_night_summary.size()); ++di) {
                    const auto& d = state.multi_night_summary[static_cast<std::size_t>(di)];
                    const ImVec4 col = (d.score_100 >= 75.0)
                        ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f)
                        : ((d.score_100 >= 45.0) ? ImVec4(1.0f, 0.85f, 0.30f, 1.0f) : ImVec4(0.58f, 0.62f, 0.70f, 1.0f));
                    char drow[160];
                    std::snprintf(drow, sizeof(drow), "%04d-%02d-%02d | 指數 %.0f | 無月黑夜 %3d分 (總可拍 %3d分) | 月相 %3.0f%% | 最高 %+.0f°##day%d",
                        d.night_start_utc.year, d.night_start_utc.month, d.night_start_utc.day,
                        d.score_100, d.ideal_dark_minutes, d.shootable_minutes, d.moon_illum_pct, d.best_alt_deg, di);
                    ImGui::PushStyleColor(ImGuiCol_Text, col);
                    if (ImGui::Selectable(drow)) {
                        const int tz_m = static_cast<int>(std::round(state.tz_offset_hours * 60.0));
                        state.local_year = d.best_utc.year;
                        state.local_month = d.best_utc.month;
                        state.local_day = d.best_utc.day;
                        state.local_hour = d.best_utc.hour;
                        state.local_minute = d.best_utc.minute + tz_m;
                        state.local_second = 0.0;
                        normalize_local_datetime(state);
                        const star_core::HorizontalCoord b_hz = star_core::equatorial_to_horizontal(plan_eq, obs, local_to_utc(state));
                        state.yaw_deg = static_cast<float>(b_hz.azimuth_deg);
                        state.pitch_deg = std::clamp(static_cast<float>(b_hz.altitude_deg), -85.0f, 85.0f);
                        state.mount_target_eq = plan_eq;
                        state.planner_dirty = true;
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::End();
    }
}

}  // namespace astro_ui
