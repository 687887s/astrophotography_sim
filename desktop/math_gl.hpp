#pragma once

#include <array>
#include <filesystem>
#include <string>

#include <imgui.h>

#include "star_core/astro_math.hpp"

namespace astro_ui {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDegToRad = kPi / 180.0f;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Mat4 {
    std::array<float, 16> m{};
};

struct VertexPosColor {
    float x, y, z;
    float r, g, b, a;
    float size;
};

struct TerrainVertex {
    float x, y, z;
    float nx, ny, nz;
    float elev_m;
};

Vec3 normalize_vec3(const Vec3& v);
Vec3 cross_vec3(const Vec3& a, const Vec3& b);
float dot_vec3(const Vec3& a, const Vec3& b);
Mat4 make_perspective(float fov_y_deg, float aspect, float z_near, float z_far);
Mat4 make_look_at(const Vec3& eye, const Vec3& center, const Vec3& up);
Mat4 multiply_mat4(const Mat4& a, const Mat4& b);
Vec3 horizontal_to_cartesian(double az_deg, double alt_deg, float radius = 100.0f);

bool project_to_screen(
    const Vec3& world,
    const Mat4& view,
    const Mat4& proj,
    int proj_mode,
    float stereo_scale,
    float aspect,
    int fb_w,
    int fb_h,
    ImVec2& out_pos);

std::string format_ra_hms(double ra_hours);
std::string format_dec_dms(double dec_deg);
void bv_to_rgb(float bv, float& r, float& g, float& b);
const char* twilight_label(star_core::TwilightPhase phase);
void eq_to_unit_vec(double ra_hours, double dec_deg, float& ux, float& uy, float& uz);
std::filesystem::path find_project_root();
float parse_percent_from_line(const char* line);

}  // namespace astro_ui
