#include "vulkan_renderer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <shaderc/shaderc.hpp>

namespace astro_ui {

namespace {

constexpr VkDeviceSize kDynVboSizeBytes = 16ull * 1024ull * 1024ull;
constexpr VkDeviceSize kUboRingSizeBytes = 256ull * 1024ull;

const char* kBasicVertGlsl = R"(
#version 450
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
layout(location = 2) in float aSize;

layout(set = 0, binding = 0) uniform BasicUbo {
    mat4 uView;
    mat4 uProj;
    int uProjMode;
    float uStereoScale;
    float uAspect;
    float uPad0;
} ubo;

layout(location = 0) out vec4 vColor;

void main() {
    vec4 pv = ubo.uView * vec4(aPos, 1.0);
    if (ubo.uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        gl_ClipDistance[0] = 0.95 - u.z;
        float denom = max(0.05, 1.0 - u.z);
        float sx = (u.x / denom) * ubo.uStereoScale / ubo.uAspect;
        float sy = (u.y / denom) * ubo.uStereoScale;
        float sz = clamp(log2(max(1.0, d)) / 17.0, 0.005, 0.995);
        gl_Position = vec4(sx, sy, sz, 1.0);
    } else {
        gl_ClipDistance[0] = 1.0;
        vec4 p = ubo.uProj * pv;
        p.z = 0.5 * (p.z + p.w);
        gl_Position = p;
    }
    gl_PointSize = max(2.2, aSize * 1.35);
    vColor = aColor;
}
)";

const char* kSkyPlateVertGlsl = R"(
#version 450
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;

layout(set = 0, binding = 0) uniform BasicUbo {
    mat4 uView;
    mat4 uProj;
    int uProjMode;
    float uStereoScale;
    float uAspect;
    float uPad0;
} ubo;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;

void main() {
    vec4 pv = ubo.uView * vec4(aPos, 1.0);
    if (ubo.uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        gl_ClipDistance[0] = 0.95 - u.z;
        float denom = max(0.05, 1.0 - u.z);
        float sx = (u.x / denom) * ubo.uStereoScale / ubo.uAspect;
        float sy = (u.y / denom) * ubo.uStereoScale;
        float sz = clamp(log2(max(1.0, d)) / 17.0, 0.005, 0.995);
        gl_Position = vec4(sx, sy, sz, 1.0);
    } else {
        gl_ClipDistance[0] = 1.0;
        vec4 p = ubo.uProj * pv;
        p.z = 0.5 * (p.z + p.w);
        gl_Position = p;
    }
    vUv = aUv;
    vColor = aColor;
}
)";

const char* kSkyPlateFragGlsl = R"(
#version 450
layout(set = 0, binding = 0) uniform BasicUbo {
    mat4 uView;
    mat4 uProj;
    int uProjMode;
    float uStereoScale;
    float uAspect;
    float uPad0;
} ubo;

layout(set = 1, binding = 0) uniform sampler2D uPlateTex;
layout(location = 0) in vec2 vUv;
layout(location = 1) in vec4 vColor;
layout(location = 0) out vec4 FragColor;

void main() {
    vec4 tex = texture(uPlateTex, vUv);
    if (ubo.uPad0 > 1.5) {
        // 銀河氣體與塵埃專用：直接單次雙線性採樣避免十字偽影，還原線性光並扣除分通道底噪
        vec3 lin = pow(max(tex.rgb, vec3(0.0)), vec3(2.2));
        vec3 bg_sub = max(lin - vec3(0.010, 0.015, 0.024), vec3(0.0));
        vec3 gas_dust = pow(bg_sub, vec3(0.92)) * 1.85;
        float lum = dot(gas_dust, vec3(0.299, 0.587, 0.114));
        float sat_keep = smoothstep(0.006, 0.090, lum);
        vec3 clean_col = mix(vec3(lum), gas_dust, sat_keep);
        float cloud_fade = smoothstep(0.002, 0.045, lum);
        FragColor = vec4(clean_col * vColor.rgb * cloud_fade, tex.a * vColor.a * cloud_fade);
    } else if (ubo.uPad0 > 0.5) {
        vec3 bg_sub = max(tex.rgb - vec3(0.048), vec3(0.0));
        vec3 stretched = pow(bg_sub, vec3(0.76)) * 1.42;
        float lum = dot(stretched, vec3(0.299, 0.587, 0.114));
        float lum_fade = smoothstep(0.008, 0.085, lum);
        float dist = length(vUv - vec2(0.5));
        float radial_vig = 1.0 - smoothstep(0.30, 0.495, dist);
        float edge_x = smoothstep(0.0, 0.14, min(vUv.x, 1.0 - vUv.x));
        float edge_y = smoothstep(0.0, 0.14, min(vUv.y, 1.0 - vUv.y));
        float vig = radial_vig * edge_x * edge_y * lum_fade;
        FragColor = vec4(stretched * vColor.rgb * vig, tex.a * vColor.a * vig);
    } else {
        vec3 bg_sub = max(tex.rgb - vec3(0.042), vec3(0.0));
        vec3 stretched = pow(bg_sub, vec3(0.80)) * 1.25;
        FragColor = vec4(stretched * vColor.rgb, tex.a * vColor.a);
    }
}
)";

const char* kBasicFragGlsl = R"(
#version 450
layout(location = 0) in vec4 vColor;
layout(location = 0) out vec4 FragColor;

void main() {
    FragColor = vColor;
}
)";

const char* kPointFragGlsl = R"(
#version 450
layout(location = 0) in vec4 vColor;
layout(location = 0) out vec4 FragColor;

void main() {
    vec2 uv = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(uv, uv);
    if (r2 > 1.0) {
        discard;
    }
    float core = exp(-r2 * 6.5);
    float halo = 0.45 * exp(-r2 * 2.3);
    float edge = 1.0 - smoothstep(0.60, 1.0, r2);
    float psf = (1.0 - exp(-(core * 1.35 + halo))) * edge;
    vec3 rgb = mix(vColor.rgb, vec3(1.0), core * 0.55 * vColor.a);
    FragColor = vec4(rgb, vColor.a * clamp(psf, 0.0, 1.0));
}
)";

const char* kFullscreenQuadVertGlsl = R"(
#version 450
layout(location = 0) in vec2 aPos;
layout(location = 0) out vec2 vNdc;

void main() {
    vNdc = aPos;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

const char* kSkyScatterFragGlsl = R"(
#version 450
layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 FragColor;

layout(set = 0, binding = 1) uniform SkyScatterUbo {
    vec4 uInvRotC0;
    vec4 uInvRotC1;
    vec4 uInvRotC2;
    vec4 uSunDirAlt;
    vec4 uMoonDirAlt;
    vec4 uBaseSkyMoonIllum;
    int uProjMode;
    float uStereoScale;
    float uTanHalfFov;
    float uAspect;
} ubo;

void main() {
    vec3 u_cam;
    if (ubo.uProjMode == 0) {
        float px = (vNdc.x * ubo.uAspect) / ubo.uStereoScale;
        float py = vNdc.y / ubo.uStereoScale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * ubo.uAspect * ubo.uTanHalfFov, vNdc.y * ubo.uTanHalfFov, -1.0));
    }
    mat3 inv_rot = mat3(ubo.uInvRotC0.xyz, ubo.uInvRotC1.xyz, ubo.uInvRotC2.xyz);
    vec3 d_world = normalize(inv_rot * u_cam);

    float elev = clamp(d_world.y, -0.25, 1.0);
    float hor_k = pow(1.0 - clamp(elev, 0.0, 1.0), 2.4);

    float sun_alt = ubo.uSunDirAlt.w;
    float moon_alt = ubo.uMoonDirAlt.w;
    float moon_illum = ubo.uBaseSkyMoonIllum.w;

    float day_k = smoothstep(-2.0, 16.0, sun_alt);
    float twi_k = smoothstep(-16.0, -1.0, sun_alt) * (1.0 - smoothstep(1.0, 14.0, sun_alt));
    float moon_k = smoothstep(-2.0, 22.0, moon_alt) * moon_illum * (1.0 - day_k);

    vec3 zenith = ubo.uBaseSkyMoonIllum.rgb;
    vec3 horizon = zenith * vec3(1.15, 1.25, 1.35) + vec3(0.015, 0.025, 0.045) * (0.4 + 0.6 * day_k);
    vec3 sky = mix(zenith, horizon, hor_k);

    float cos_sun = max(0.0, dot(d_world, normalize(ubo.uSunDirAlt.xyz)));
    float sun_glow = pow(cos_sun, 6.0) * twi_k * 0.55 + pow(cos_sun, 42.0) * max(day_k, twi_k) * 0.45;
    vec3 warm_glow = mix(vec3(0.95, 0.42, 0.16), vec3(1.0, 0.92, 0.72), day_k);
    sky += warm_glow * sun_glow * (0.35 + 0.65 * hor_k);

    float cos_moon = max(0.0, dot(d_world, normalize(ubo.uMoonDirAlt.xyz)));
    float moon_halo = pow(cos_moon, 12.0) * 0.14 + pow(cos_moon, 96.0) * 0.35;
    sky += vec3(0.38, 0.48, 0.68) * moon_k * (0.04 + moon_halo);

    // ACES Filmic Tone Mapping 防止晨昏高光與月暈色塊過曝
    vec3 x = sky;
    vec3 mapped = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    sky = mix(sky, mapped, 0.65);

    FragColor = vec4(sky, 1.0);
}
)";

const char* kMoonDiscFragGlsl = R"(
#version 450
layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 FragColor;

layout(set = 0, binding = 5) uniform MoonDiscUbo {
    vec4 uInvRotC0;
    vec4 uInvRotC1;
    vec4 uInvRotC2;
    vec4 uMoonDirRad;
    vec4 uSunDirIllum;
    int uProjMode;
    float uStereoScale;
    float uTanHalfFov;
    float uAspect;
    float uAlphaScale;
    float uPad0;
    float uPad1;
    float uPad2;
} ubo;

float m_hash(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float m_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(m_hash(i), m_hash(i + vec2(1.0, 0.0)), u.x),
        mix(m_hash(i + vec2(0.0, 1.0)), m_hash(i + vec2(1.0, 1.0)), u.x),
        u.y);
}

void main() {
    vec3 u_cam;
    if (ubo.uProjMode == 0) {
        float px = (vNdc.x * ubo.uAspect) / ubo.uStereoScale;
        float py = vNdc.y / ubo.uStereoScale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * ubo.uAspect * ubo.uTanHalfFov, vNdc.y * ubo.uTanHalfFov, -1.0));
    }
    mat3 inv_rot = mat3(ubo.uInvRotC0.xyz, ubo.uInvRotC1.xyz, ubo.uInvRotC2.xyz);
    vec3 d_world = normalize(inv_rot * u_cam);

    vec3 m_dir = normalize(ubo.uMoonDirRad.xyz);
    float m_rad = max(0.0025, ubo.uMoonDirRad.w);
    float cos_ang = clamp(dot(d_world, m_dir), -1.0, 1.0);
    float r_ang = acos(cos_ang);
    if (r_ang > m_rad * 2.4) {
        discard;
    }

    vec3 up_ref = (abs(m_dir.y) < 0.99) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
    vec3 m_right = normalize(cross(up_ref, m_dir));
    vec3 m_up = normalize(cross(m_dir, m_right));

    float halo = exp(-r_ang / (m_rad * 0.72)) * (0.06 + 0.14 * ubo.uSunDirIllum.w);
    vec3 halo_col = vec3(0.72, 0.80, 0.96);

    if (r_ang <= m_rad) {
        float lx = dot(d_world, m_right) / m_rad;
        float ly = dot(d_world, m_up) / m_rad;
        float r2_d = clamp(lx * lx + ly * ly, 0.0, 1.0);
        float lz = sqrt(max(0.0, 1.0 - r2_d));
        vec3 n_sph = normalize(m_right * lx + m_up * ly - m_dir * lz);

        vec3 s_dir = normalize(ubo.uSunDirIllum.xyz);
        float ndl = dot(n_sph, s_dir);
        float lit = smoothstep(-0.04, 0.09, ndl);

        vec2 tex_uv = vec2(lx, ly) * 3.4 + vec2(1.7, 2.3);
        float maria = m_noise(tex_uv) * 0.65 + m_noise(tex_uv * 2.6) * 0.35;
        vec3 albedo = mix(vec3(0.56, 0.57, 0.60), vec3(0.95, 0.94, 0.91), smoothstep(0.30, 0.72, maria));
        float limb = 0.78 + 0.22 * lz;
        float earthshine = 0.045 * (1.0 - 0.65 * ubo.uSunDirIllum.w);
        vec3 disc_col = albedo * limb * (earthshine + lit * 1.10);

        float edge = smoothstep(m_rad, m_rad * 0.88, r_ang);
        vec3 out_rgb = mix(halo_col, disc_col, edge);
        float out_a = clamp(max(edge, halo), 0.0, 1.0) * ubo.uAlphaScale;
        FragColor = vec4(out_rgb, out_a);
    } else {
        float a_h = halo * smoothstep(m_rad * 2.4, m_rad, r_ang) * ubo.uAlphaScale;
        if (a_h < 0.004) discard;
        FragColor = vec4(halo_col, a_h);
    }
}
)";

const char* kCloudFragGlsl = R"(
#version 450
layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 FragColor;

layout(set = 0, binding = 2) uniform CloudUbo {
    vec4 uInvRotC0;
    vec4 uInvRotC1;
    vec4 uInvRotC2;
    vec4 uLightDirTime;
    vec4 uCloudParams;
    vec4 uMoonParams;
    int uProjMode;
    float uAspect;
    float uPad0;
    float uPad1;
} ubo;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float value_noise2d(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    for (int i = 0; i < 5; ++i) {
        v += a * value_noise2d(p);
        p = rot * p * 2.03 + vec2(17.1, 31.7);
        a *= 0.5;
    }
    return v;
}

void main() {
    float stereo_scale = ubo.uMoonParams.z;
    float tan_half_fov = ubo.uMoonParams.w;

    vec3 u_cam;
    if (ubo.uProjMode == 0) {
        float px = (vNdc.x * ubo.uAspect) / stereo_scale;
        float py = vNdc.y / stereo_scale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * ubo.uAspect * tan_half_fov, vNdc.y * tan_half_fov, -1.0));
    }
    mat3 inv_rot = mat3(ubo.uInvRotC0.xyz, ubo.uInvRotC1.xyz, ubo.uInvRotC2.xyz);
    vec3 d_world = normalize(inv_rot * u_cam);

    if (d_world.y <= 0.002) {
        discard;
    }

    float horizon_fade = smoothstep(0.002, 0.13, d_world.y);
    float time_sec = ubo.uLightDirTime.w;
    vec3 light_dir = ubo.uLightDirTime.xyz;
    float cloud_low = ubo.uCloudParams.x;
    float cloud_mid = ubo.uCloudParams.y;
    float cloud_high = ubo.uCloudParams.z;
    float sun_alt = ubo.uCloudParams.w;
    float moon_alt = ubo.uMoonParams.x;
    float moon_illum = ubo.uMoonParams.y;

    float hi_cov = clamp(cloud_high, 0.0, 1.0);
    float hi_alpha = 0.0;
    if (hi_cov > 0.005) {
        vec2 uv_hi = (d_world.xz / max(d_world.y, 0.06)) * vec2(0.85, 0.42) + vec2(time_sec * 0.018, time_sec * 0.007);
        float warp = fbm(uv_hi * 2.0 + vec2(time_sec * 0.011, -time_sec * 0.009));
        float n_hi = fbm(uv_hi * 1.45 + vec2(warp, fbm(uv_hi * 2.2 + 5.3 - time_sec * 0.014)) * 0.55);
        float hi_th = mix(0.68, 0.30, pow(hi_cov, 0.65));
        hi_alpha = smoothstep(hi_th - 0.10, hi_th + 0.14, n_hi) * mix(0.15, 0.58, hi_cov);
    }

    float lm_cov = clamp(max(cloud_low, cloud_mid * 0.85), 0.0, 1.0);
    float lm_alpha = 0.0;
    float shade = 0.65;
    float lm_dens = 0.0;
    if (lm_cov > 0.005) {
        vec2 uv_lm = (d_world.xz / max(d_world.y, 0.045)) * 1.05 + vec2(time_sec * 0.026, time_sec * 0.011);
        float n_base = fbm(uv_lm + vec2(0.0, time_sec * 0.006));
        float n_det = fbm(uv_lm * 2.8 + vec2(3.1 - time_sec * 0.018, 7.4 + time_sec * 0.022));
        float f_lm = n_base * 0.72 + n_det * 0.28;
        float lm_th = mix(0.66, 0.28, pow(lm_cov, 0.62));
        lm_dens = smoothstep(lm_th - 0.09, lm_th + 0.12, f_lm);

        vec2 l_off = normalize(light_dir.xz + vec2(0.001, 0.001)) * 0.07;
        float n_lit = fbm(uv_lm + l_off) * 0.76 + fbm((uv_lm + l_off) * 2.8 + vec2(3.1, 7.4)) * 0.24;
        shade = clamp(0.62 + (f_lm - n_lit) * 3.4, 0.18, 1.15);

        float opacity = mix(0.58, 0.96, clamp(cloud_low * 0.82 + cloud_mid * 0.42, 0.0, 1.0));
        lm_alpha = lm_dens * opacity;
    }

    float day_k = smoothstep(-4.0, 14.0, sun_alt);
    float twi_k = smoothstep(-15.0, -2.0, sun_alt) * (1.0 - smoothstep(0.0, 10.0, sun_alt));
    float moon_k = smoothstep(-2.0, 20.0, moon_alt) * moon_illum * (1.0 - day_k);

    vec3 base_col = vec3(0.032, 0.042, 0.075) + vec3(0.06, 0.08, 0.12) * moon_k;
    vec3 lit_col = vec3(0.105, 0.135, 0.210) + vec3(0.18, 0.23, 0.32) * moon_k;

    base_col = mix(base_col, vec3(0.18, 0.15, 0.26), twi_k);
    lit_col  = mix(lit_col,  vec3(0.95, 0.48, 0.30), twi_k);

    base_col = mix(base_col, vec3(0.52, 0.58, 0.68), day_k);
    lit_col  = mix(lit_col,  vec3(0.96, 0.97, 0.99), day_k);

    float cos_l = max(0.0, dot(d_world, normalize(light_dir)));
    float silver = pow(cos_l, 8.0) * (1.0 - lm_dens * 0.55) * (day_k * 0.45 + twi_k * 0.65 + moon_k * 0.35);

    vec3 hi_col = mix(base_col, lit_col, 0.78) + lit_col * silver * 0.6;
    vec3 lm_col = mix(base_col, lit_col, clamp(shade, 0.0, 1.0)) + lit_col * silver;

    float out_alpha = clamp(lm_alpha + hi_alpha * (1.0 - lm_alpha), 0.0, 0.98) * horizon_fade;
    if (out_alpha < 0.005) {
        discard;
    }
    vec3 out_col = (lm_col * lm_alpha + hi_col * hi_alpha * (1.0 - lm_alpha)) / max(lm_alpha + hi_alpha * (1.0 - lm_alpha), 0.001);
    FragColor = vec4(out_col, out_alpha);
}
)";

const char* kCubemapBlitFragGlsl = R"(
#version 450
layout(location = 0) in vec2 vNdc;
layout(location = 0) out vec4 FragColor;

layout(set = 0, binding = 3) uniform CubemapBlitUbo {
    vec4 uInvRotC0;
    vec4 uInvRotC1;
    vec4 uInvRotC2;
    float uStereoScale;
    float uAspect;
    float uPad0;
    float uPad1;
} ubo;

layout(set = 1, binding = 0) uniform samplerCube uTerrainCube;

void main() {
    float px = (vNdc.x * ubo.uAspect) / ubo.uStereoScale;
    float py = vNdc.y / ubo.uStereoScale;
    float r2 = px * px + py * py;
    float inv = 1.0 / (1.0 + r2);
    vec3 u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    mat3 inv_rot = mat3(ubo.uInvRotC0.xyz, ubo.uInvRotC1.xyz, ubo.uInvRotC2.xyz);
    vec3 d_world = normalize(inv_rot * u_cam);
    vec4 col = texture(uTerrainCube, d_world);
    float edge_a = smoothstep(0.08, 0.92, col.a);
    if (edge_a <= 0.002) {
        discard;
    }
    FragColor = vec4(col.rgb / max(col.a, 0.001), edge_a);
}
)";

const char* kTerrainVertGlsl = R"(
#version 450
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in float aElev;

layout(push_constant) uniform TerrainPush {
    mat4 uView;
    int uShadeMode;
    int uPad0;
    int uPad1;
    int uPad2;
} pc;

layout(set = 0, binding = 4) uniform TerrainUbo {
    mat4 uProj;
    vec4 uSkyColorMinElev;
    vec4 uSunDirAlt;
    vec4 uMoonDirAlt;
    vec4 uSurfBoundsXZ;
    vec4 uScalars;
    ivec4 uFlags0;
    ivec4 uFlags1;
    ivec4 uFlags2;
} ubo;

layout(location = 0) out vec3 vWorldPos;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out float vElev;

void main() {
    vec4 pv = pc.uView * vec4(aPos, 1.0);
    int proj_mode = ubo.uFlags0.x;
    if (proj_mode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        gl_ClipDistance[0] = 0.55 - u.z;
        float denom = max(0.20, 1.0 - u.z);
        float sx = (u.x / denom) * ubo.uScalars.y / ubo.uScalars.z;
        float sy = (u.y / denom) * ubo.uScalars.y;
        float sz = clamp(log2(max(1.0, d)) / 15.5, 0.005, 0.995);
        gl_Position = vec4(sx, sy, sz, 1.0);
    } else {
        gl_ClipDistance[0] = 1.0;
        vec4 p = ubo.uProj * pv;
        p.z = 0.5 * (p.z + p.w);
        gl_Position = p;
    }
    vWorldPos = aPos;
    vNormal = aNormal;
    vElev = aElev;
}
)";

const char* kTerrainFragGlsl = R"(
#version 450
layout(location = 0) in vec3 vWorldPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in float vElev;
layout(location = 0) out vec4 FragColor;

layout(push_constant) uniform TerrainPush {
    mat4 uView;
    int uShadeMode;
    int uPad0;
    int uPad1;
    int uPad2;
} pc;

layout(set = 0, binding = 4) uniform TerrainUbo {
    mat4 uProj;
    vec4 uSkyColorMinElev;
    vec4 uSunDirAlt;
    vec4 uMoonDirAlt;
    vec4 uSurfBoundsXZ;
    vec4 uScalars;
    ivec4 uFlags0;
    ivec4 uFlags1;
    ivec4 uFlags2;
} ubo;

layout(set = 1, binding = 1) uniform sampler2D uSurfaceTex;

float t_hash(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float t_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(t_hash(i), t_hash(i + vec2(1.0, 0.0)), u.x),
        mix(t_hash(i + vec2(0.0, 1.0)), t_hash(i + vec2(1.0, 1.0)), u.x),
        u.y);
}

vec3 eval_worldcover_col(float cls, float slope, float detail, float n1) {
    int layer_veg = ubo.uFlags1.x;
    int layer_water = ubo.uFlags1.z;
    if (cls >= 78.0 && cls <= 85.0) {
        if (layer_water == 0) {
            return mix(vec3(0.28, 0.27, 0.26), vec3(0.38, 0.36, 0.34), detail);
        }
        return mix(vec3(0.04, 0.14, 0.28), vec3(0.08, 0.22, 0.38), detail);
    } else if (cls >= 5.0 && cls <= 15.0) {
        if (layer_veg == 0) {
            return mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
        }
        float canopy = t_noise(vWorldPos.xz * 0.28);
        vec3 forest = mix(vec3(0.07, 0.21, 0.08), vec3(0.19, 0.43, 0.16), canopy * 0.7 + detail * 0.3);
        vec3 cliff = mix(vec3(0.26, 0.25, 0.24), vec3(0.38, 0.36, 0.34), detail);
        return mix(forest, cliff, smoothstep(0.45, 0.72, slope));
    } else if (cls <= 35.0) {
        if (layer_veg == 0) {
            return mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
        }
        vec3 grass = mix(vec3(0.22, 0.36, 0.14), vec3(0.34, 0.46, 0.19), detail);
        vec3 cliff = mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
        return mix(grass, cliff, smoothstep(0.32, 0.60, slope));
    } else if (cls <= 45.0) {
        if (layer_veg == 0) {
            return mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
        }
        return mix(vec3(0.24, 0.38, 0.16), vec3(0.38, 0.44, 0.20), detail);
    } else if (cls <= 55.0) {
        return mix(vec3(0.34, 0.35, 0.38), vec3(0.46, 0.46, 0.48), detail);
    } else if (cls <= 75.0 && cls >= 68.0) {
        return mix(vec3(0.78, 0.84, 0.92), vec3(0.94, 0.96, 0.99), detail);
    }
    float ripple = 0.5 + 0.5 * sin(vWorldPos.x * 0.08 + vWorldPos.z * 0.04 + n1 * 5.0);
    vec3 desert = mix(vec3(0.48, 0.39, 0.25), vec3(0.62, 0.51, 0.34), ripple * 0.6 + detail * 0.4);
    vec3 rock = mix(vec3(0.29, 0.28, 0.28), vec3(0.42, 0.40, 0.38), detail);
    return mix(desert, rock, smoothstep(0.16, 0.38, slope));
}

void main() {
    int shade_mode = pc.uShadeMode;
    int enable_fog = ubo.uFlags0.y;
    int building_lights = ubo.uFlags0.z;
    int street_lights = ubo.uFlags0.w;
    int layer_roads = ubo.uFlags1.y;
    int layer_water = ubo.uFlags1.z;
    int layer_bldg = ubo.uFlags1.w;
    int sea_level = ubo.uFlags2.x;
    int contours = ubo.uFlags2.y;
    int has_surface = ubo.uFlags2.z;

    vec3 sky_color = ubo.uSkyColorMinElev.rgb;
    float min_elev = ubo.uSkyColorMinElev.w;
    float max_elev = ubo.uScalars.x;
    float sun_alt = ubo.uSunDirAlt.w;
    float moon_alt = ubo.uMoonDirAlt.w;
    float moon_illum = ubo.uScalars.w;

    if (sea_level == 1) {
        float dist = length(vWorldPos.xz);
        float fog = (enable_fog == 1) ? clamp(1.0 - exp(-max(0.0, dist - 3000.0) / 14000.0), 0.0, 1.0) : 0.0;
        vec3 sea_col = mix(vec3(0.03, 0.08, 0.16), sky_color, fog);
        FragColor = vec4(sea_col, 0.92);
        return;
    }

    vec3 n = normalize(vNormal);
    vec3 sun_d = normalize(ubo.uSunDirAlt.xyz);
    vec3 moon_d = normalize(ubo.uMoonDirAlt.xyz);

    float sun_vis = smoothstep(-4.0, 12.0, sun_alt);
    float twi_k = smoothstep(-16.0, -1.0, sun_alt) * (1.0 - sun_vis);
    float golden = smoothstep(18.0, 0.0, sun_alt) * smoothstep(-5.0, 3.0, sun_alt);
    float moon_vis = smoothstep(-2.0, 16.0, moon_alt) * moon_illum * (1.0 - sun_vis * 0.85);

    float ndl_sun = max(0.0, dot(n, sun_d));
    float ndl_moon = max(0.0, dot(n, moon_d));

    vec3 sun_col = mix(vec3(1.0, 0.98, 0.93), vec3(1.0, 0.56, 0.28), golden) * (1.15 * sun_vis);
    vec3 moon_col = vec3(0.32, 0.42, 0.62) * (0.28 + 0.72 * moon_vis) * moon_vis;
    float slope_ao = mix(0.58, 1.0, clamp(n.y, 0.0, 1.0));
    float ridge_warm = golden * pow(ndl_sun, 1.4) * smoothstep(0.0, 0.45, 1.0 - clamp(n.y, 0.0, 1.0));
    vec3 ambient_col = (mix(vec3(0.06, 0.08, 0.13), vec3(0.16, 0.22, 0.34), twi_k)
                     + vec3(0.24, 0.32, 0.44) * sun_vis
                     + vec3(0.05, 0.07, 0.11) * moon_vis) * slope_ao;
    vec3 lighting = ambient_col + sun_col * ndl_sun + vec3(0.35, 0.14, 0.04) * ridge_warm + moon_col * ndl_moon;

    float span = max(50.0, max_elev - min_elev);
    float ht = clamp((vElev - min_elev) / span, 0.0, 1.0);

    vec3 base_col;
    if (vElev <= 1.0) {
        base_col = vec3(0.04, 0.09, 0.16);
    } else if (ht < 0.5) {
        base_col = mix(vec3(0.08, 0.17, 0.14), vec3(0.20, 0.31, 0.23), ht * 2.0);
    } else {
        base_col = mix(vec3(0.20, 0.31, 0.23), vec3(0.45, 0.48, 0.54), (ht - 0.5) * 2.0);
    }

    vec3 out_col;
    if (shade_mode == 0) {
        out_col = base_col * lighting;
    } else if (shade_mode == 4) {
        float slope = 1.0 - clamp(n.y, 0.0, 1.0);
        float n1 = t_noise(vWorldPos.xz * 0.035);
        float n2 = t_noise(vWorldPos.xz * 0.14);
        float detail = n1 * 0.65 + n2 * 0.35;

        vec3 mat_col = base_col;
        float spec_term = 0.0;
        vec3 emissive_col = vec3(0.0);

        if (has_surface == 1) {
            float su = (vWorldPos.x - ubo.uSurfBoundsXZ.x) / max(1.0, ubo.uSurfBoundsXZ.y - ubo.uSurfBoundsXZ.x);
            float sv = (ubo.uSurfBoundsXZ.w - vWorldPos.z) / max(1.0, ubo.uSurfBoundsXZ.w - ubo.uSurfBoundsXZ.z);
            if (su >= 0.0 && su <= 1.0 && sv >= 0.0 && sv <= 1.0) {
                vec2 tex_sz = vec2(textureSize(uSurfaceTex, 0));
                vec2 tc = vec2(su, sv) * tex_sz - 0.5;
                vec2 fl = floor(tc);
                vec2 fr = fract(tc);
                fr = fr * fr * (3.0 - 2.0 * fr);

                vec4 s00 = texture(uSurfaceTex, (fl + vec2(0.5, 0.5)) / tex_sz);
                vec4 s10 = texture(uSurfaceTex, (fl + vec2(1.5, 0.5)) / tex_sz);
                vec4 s01 = texture(uSurfaceTex, (fl + vec2(0.5, 1.5)) / tex_sz);
                vec4 s11 = texture(uSurfaceTex, (fl + vec2(1.5, 1.5)) / tex_sz);

                vec3 c00 = eval_worldcover_col(s00.r * 255.0, slope, detail, n1);
                vec3 c10 = eval_worldcover_col(s10.r * 255.0, slope, detail, n1);
                vec3 c01 = eval_worldcover_col(s01.r * 255.0, slope, detail, n1);
                vec3 c11 = eval_worldcover_col(s11.r * 255.0, slope, detail, n1);
                mat_col = mix(mix(c00, c10, fr.x), mix(c01, c11, fr.x), fr.y);

                vec4 s_lin = mix(mix(s00, s10, fr.x), mix(s01, s11, fr.x), fr.y);
                float road_v = s_lin.g;
                float water_v = s_lin.b;
                float bldg_v = s_lin.a;
                float cls0 = s00.r * 255.0;

                if (layer_bldg == 1 && bldg_v > 0.25) {
                    mat_col = mix(mat_col, vec3(0.50, 0.48, 0.46), smoothstep(0.25, 0.60, bldg_v));
                    if (building_lights == 1) {
                        float night_k = smoothstep(-3.0, -12.0, sun_alt);
                        emissive_col += vec3(1.0, 0.80, 0.42) * (night_k * 0.08 * smoothstep(0.35, 0.75, bldg_v));
                    }
                }

                if (layer_water == 1 && (water_v > 0.20 || (cls0 >= 78.0 && cls0 <= 85.0))) {
                    float w_mask = max(smoothstep(0.20, 0.55, water_v), (cls0 >= 78.0 && cls0 <= 85.0) ? 1.0 : 0.0);
                    vec3 water_col = vec3(0.05, 0.17, 0.30) + vec3(0.01, 0.03, 0.04) * detail;
                    mat_col = mix(mat_col, water_col, w_mask);
                    emissive_col *= (1.0 - w_mask);
                    vec3 view_d = normalize(-vWorldPos);
                    vec3 h_sun = normalize(sun_d + view_d);
                    vec3 h_moon = normalize(moon_d + view_d);
                    spec_term = (pow(max(0.0, dot(n, h_sun)), 48.0) * sun_vis * 1.25
                               + pow(max(0.0, dot(n, h_moon)), 64.0) * moon_vis * 0.85) * w_mask;
                }

                if (layer_roads == 1 && road_v > 0.12) {
                    float r_mask = smoothstep(0.12, 0.42, road_v);
                    vec3 road_col = (road_v > 0.70) ? vec3(0.14, 0.14, 0.16) : vec3(0.24, 0.22, 0.20);
                    mat_col = mix(mat_col, road_col, r_mask);
                    spec_term *= (1.0 - r_mask);
                    if (street_lights == 1) {
                        float night_k = smoothstep(-3.0, -12.0, sun_alt);
                        vec2 cell = floor(vWorldPos.xz / 42.0);
                        vec2 f_c = fract(vWorldPos.xz / 42.0) - 0.5;
                        vec2 jit = (vec2(t_hash(cell), t_hash(cell + vec2(17.3, 9.1))) - 0.5) * 0.24;
                        float d_lamp = length(f_c - jit) * 42.0;
                        float pool = exp(-(d_lamp * d_lamp) / (6.8 * 6.8));
                        emissive_col += vec3(1.0, 0.74, 0.34) * (night_k * 0.26 * pool * smoothstep(0.32, 0.78, road_v));
                    }
                }
            }
        }
        vec3 surf_light = max(lighting, vec3(0.15, 0.18, 0.23));
        out_col = mat_col * surf_light + vec3(0.85, 0.90, 1.0) * spec_term + emissive_col;
    } else if (shade_mode == 5) {
        vec3 tree_light = max(lighting, vec3(0.15, 0.18, 0.23));
        if (vElev < 0.0) {
            float bark_t = clamp(-vElev - 1.0, 0.0, 1.0);
            vec3 bark_col = mix(vec3(0.18, 0.11, 0.06), vec3(0.30, 0.20, 0.12), bark_t);
            out_col = bark_col * tree_light;
        } else {
            vec3 tree_col = mix(vec3(0.05, 0.17, 0.07), vec3(0.18, 0.39, 0.13), clamp(vElev, 0.0, 1.0));
            out_col = tree_col * tree_light;
        }
    } else if (shade_mode == 6) {
        vec3 bldg_light = max(lighting, vec3(0.15, 0.18, 0.23));
        float night_k = smoothstep(-2.0, -11.0, sun_alt);
        if (vElev < 0.0) {
            float roof_t = clamp(-vElev - 1.0, 0.0, 1.0);
            vec3 roof_col = mix(vec3(0.28, 0.28, 0.30), vec3(0.45, 0.35, 0.31), roof_t);
            out_col = roof_col * bldg_light;
        } else {
            float wall_t = clamp(vElev, 0.0, 1.0);
            vec3 wall_col = mix(vec3(0.46, 0.45, 0.43), vec3(0.66, 0.61, 0.54), wall_t);
            vec3 win_glow = vec3(0.0);
            if (building_lights == 1) {
                float win_y = step(0.38, fract(vWorldPos.y * 0.32));
                float win_x = step(0.42, fract((vWorldPos.x + vWorldPos.z) * 0.34));
                float win_rnd = step(0.42, t_noise(floor(vWorldPos.xz * 0.34) + floor(vWorldPos.y * 0.32) * 13.7));
                win_glow = vec3(1.0, 0.80, 0.42) * (night_k * 0.72 * win_y * win_x * win_rnd);
            }
            out_col = wall_col * bldg_light + win_glow;
        }
    } else if (shade_mode == 7) {
        vec3 pole_light = max(lighting, vec3(0.15, 0.18, 0.23));
        if (vElev < 0.0) {
            out_col = vec3(0.32, 0.33, 0.35) * pole_light;
        } else {
            float night_k = (street_lights == 1) ? smoothstep(-2.0, -10.0, sun_alt) : 0.0;
            vec3 bulb_base = vec3(0.55, 0.56, 0.58) * pole_light;
            vec3 bulb_glow = vec3(1.0, 0.82, 0.44) * (night_k * 1.25);
            out_col = bulb_base + bulb_glow;
        }
    } else if (shade_mode == 1) {
        out_col = vec3(0.10 + 0.75 * ht, 0.50 * (1.0 - abs(ht - 0.5) * 1.4), 0.75 * (1.0 - ht) + 0.15);
    } else if (shade_mode == 2) {
        out_col = n * 0.5 + 0.5;
    } else {
        out_col = vec3(0.22, 0.35, 0.30);
    }

    if (contours == 1 && shade_mode != 2 && shade_mode != 5 && shade_mode != 6 && shade_mode != 7) {
        float c_val = abs(fract(vElev / 200.0) - 0.5);
        float c_line = 1.0 - smoothstep(0.0, 0.04, c_val);
        out_col = mix(out_col, out_col * 1.35 + vec3(0.05), c_line * 0.45);
    }

    if (enable_fog == 1 && (shade_mode == 0 || shade_mode == 5 || shade_mode == 6 || shade_mode == 7)) {
        float dist = length(vWorldPos.xz);
        float fog = clamp(1.0 - exp(-max(0.0, dist - 2500.0) / 11000.0), 0.0, 0.96);
        out_col = mix(out_col, sky_color, fog);
    }

    vec3 mapped_col = clamp((out_col * (2.51 * out_col + 0.03)) / (out_col * (2.43 * out_col + 0.59) + 0.14), 0.0, 1.0);
    out_col = mix(out_col, mapped_col, 0.45);

    FragColor = vec4(out_col, 1.0);
}
)";

VkDeviceSize align_up(VkDeviceSize v, VkDeviceSize align) {
    if (align <= 1) {
        return v;
    }
    return ((v + align - 1) / align) * align;
}

}  // namespace

VulkanRenderer::~VulkanRenderer() {
    shutdown();
}

bool VulkanRenderer::init(GLFWwindow* window) {
    window_ = window;
    if (!create_instance()) return false;
    if (glfwCreateWindowSurface(instance_, window_, nullptr, &surface_) != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan: failed to create window surface\n");
        return false;
    }
    if (!select_physical_device()) return false;
    if (!create_device()) return false;

    VkCommandPoolCreateInfo up_cpci{};
    up_cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    up_cpci.queueFamilyIndex = graphics_family_;
    up_cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if (vkCreateCommandPool(device_, &up_cpci, nullptr, &upload_cmd_pool_) != VK_SUCCESS) return false;

    int fb_w = 1280;
    int fb_h = 800;
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    fb_w = std::max(1, fb_w);
    fb_h = std::max(1, fb_h);

    if (!create_swapchain(fb_w, fb_h)) return false;
    if (!create_render_passes()) return false;
    if (!create_swapchain_framebuffers()) return false;
    if (!create_cubemap_resources()) return false;
    if (!create_descriptor_resources()) return false;
    if (!create_pipelines()) return false;
    if (!create_frame_resources()) return false;
    if (!create_static_quad()) return false;
    if (!create_dummy_surface_texture()) return false;
    if (!init_imgui()) return false;

    return true;
}

void VulkanRenderer::shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }

    if (imgui_initialized_) {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        imgui_initialized_ = false;
    }
    if (imgui_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, imgui_pool_, nullptr);
        imgui_pool_ = VK_NULL_HANDLE;
    }

    destroy_buffer(quad_vbo_);
    destroy_buffer(terrain_vbo_);
    destroy_buffer(terrain_ebo_);
    destroy_buffer(tree_vbo_);
    destroy_buffer(building_vbo_);
    destroy_buffer(pole_vbo_);

    for (auto& f : frames_) {
        destroy_buffer(f.dyn_vbo);
        destroy_buffer(f.ubo_ring);
        if (f.image_available != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.image_available, nullptr);
        if (f.render_finished != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.render_finished, nullptr);
        if (f.in_flight != VK_NULL_HANDLE) vkDestroyFence(device_, f.in_flight, nullptr);
        if (f.cmd_pool != VK_NULL_HANDLE) vkDestroyCommandPool(device_, f.cmd_pool, nullptr);
        f = FrameData{};
    }

    auto destroy_pipe = [&](VkPipeline& p) {
        if (p != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, p, nullptr);
            p = VK_NULL_HANDLE;
        }
    };
    destroy_pipe(sky_scatter_pipeline_);
    destroy_pipe(moon_disc_pipeline_);
    destroy_pipe(cloud_pipeline_);
    destroy_pipe(cubemap_blit_pipeline_);
    destroy_pipe(basic_lines_pipeline_);
    destroy_pipe(basic_line_strip_pipeline_);
    destroy_pipe(basic_tri_strip_pipeline_);
    destroy_pipe(basic_points_pipeline_);
    destroy_pipe(sky_plate_add_pipeline_);
    destroy_pipe(sky_plate_alpha_pipeline_);
    destroy_pipe(terrain_main_pipeline_);
    destroy_pipe(terrain_wire_pipeline_);
    destroy_pipe(terrain_cube_pipeline_);
    destroy_pipe(terrain_cube_wire_pipeline_);

    for (auto& kv : sky_textures_) {
        if (kv.second.view != VK_NULL_HANDLE) vkDestroyImageView(device_, kv.second.view, nullptr);
        if (kv.second.image != VK_NULL_HANDLE) vkDestroyImage(device_, kv.second.image, nullptr);
        if (kv.second.memory != VK_NULL_HANDLE) vkFreeMemory(device_, kv.second.memory, nullptr);
    }
    sky_textures_.clear();
    for (auto& t : pending_destroy_sky_textures_) {
        if (t.view != VK_NULL_HANDLE) vkDestroyImageView(device_, t.view, nullptr);
        if (t.image != VK_NULL_HANDLE) vkDestroyImage(device_, t.image, nullptr);
        if (t.memory != VK_NULL_HANDLE) vkFreeMemory(device_, t.memory, nullptr);
    }
    pending_destroy_sky_textures_.clear();

    if (basic_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, basic_layout_, nullptr);
    if (fullscreen_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, fullscreen_layout_, nullptr);
    if (terrain_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, terrain_layout_, nullptr);
    if (sky_plate_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, sky_plate_layout_, nullptr);
    basic_layout_ = fullscreen_layout_ = terrain_layout_ = sky_plate_layout_ = VK_NULL_HANDLE;

    if (sky_tex_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(device_, sky_tex_pool_, nullptr);
    if (descriptor_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
    if (ubo_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, ubo_set_layout_, nullptr);
    if (tex_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, tex_set_layout_, nullptr);
    if (sky_tex_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, sky_tex_set_layout_, nullptr);
    sky_tex_pool_ = descriptor_pool_ = VK_NULL_HANDLE;
    ubo_set_layout_ = tex_set_layout_ = sky_tex_set_layout_ = VK_NULL_HANDLE;

    if (surface_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, surface_view_, nullptr);
    if (surface_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, surface_image_, nullptr);
    if (surface_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, surface_memory_, nullptr);
    surface_view_ = VK_NULL_HANDLE;
    surface_image_ = VK_NULL_HANDLE;
    surface_memory_ = VK_NULL_HANDLE;

    for (int i = 0; i < 6; ++i) {
        if (cube_framebuffers_[i] != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, cube_framebuffers_[i], nullptr);
        if (cube_face_views_[i] != VK_NULL_HANDLE) vkDestroyImageView(device_, cube_face_views_[i], nullptr);
        cube_framebuffers_[i] = VK_NULL_HANDLE;
        cube_face_views_[i] = VK_NULL_HANDLE;
    }
    if (cube_depth_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, cube_depth_view_, nullptr);
    if (cube_depth_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, cube_depth_image_, nullptr);
    if (cube_depth_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, cube_depth_memory_, nullptr);
    if (cube_sample_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, cube_sample_view_, nullptr);
    if (cube_color_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, cube_color_image_, nullptr);
    if (cube_color_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, cube_color_memory_, nullptr);
    cube_depth_view_ = cube_sample_view_ = VK_NULL_HANDLE;
    cube_depth_image_ = cube_color_image_ = VK_NULL_HANDLE;
    cube_depth_memory_ = cube_color_memory_ = VK_NULL_HANDLE;

    if (linear_sampler_ != VK_NULL_HANDLE) vkDestroySampler(device_, linear_sampler_, nullptr);
    if (nearest_sampler_ != VK_NULL_HANDLE) vkDestroySampler(device_, nearest_sampler_, nullptr);
    linear_sampler_ = nearest_sampler_ = VK_NULL_HANDLE;

    destroy_swapchain();

    if (main_render_pass_ != VK_NULL_HANDLE) vkDestroyRenderPass(device_, main_render_pass_, nullptr);
    if (cube_render_pass_ != VK_NULL_HANDLE) vkDestroyRenderPass(device_, cube_render_pass_, nullptr);
    main_render_pass_ = cube_render_pass_ = VK_NULL_HANDLE;

    if (upload_cmd_pool_ != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device_, upload_cmd_pool_, nullptr);
        upload_cmd_pool_ = VK_NULL_HANDLE;
    }

    if (device_ != VK_NULL_HANDLE) {
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

bool VulkanRenderer::create_instance() {
    uint32_t glfw_ext_count = 0;
    const char** glfw_exts = glfwGetRequiredInstanceExtensions(&glfw_ext_count);
    if (!glfw_exts || glfw_ext_count == 0) {
        std::fprintf(stderr, "Vulkan: GLFW did not return required extensions\n");
        return false;
    }

    std::vector<const char*> extensions(glfw_exts, glfw_exts + glfw_ext_count);

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "Astrographer-sim";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "AstroVulkan";
    app_info.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app_info.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app_info;
    ci.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    ci.ppEnabledExtensionNames = extensions.data();

    if (vkCreateInstance(&ci, nullptr, &instance_) != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan: vkCreateInstance failed\n");
        return false;
    }
    return true;
}

bool VulkanRenderer::select_physical_device() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    if (count == 0) {
        std::fprintf(stderr, "Vulkan: no physical devices found\n");
        return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());

    int best_score = -1;
    for (VkPhysicalDevice dev : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(dev, &props);

        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, qprops.data());

        bool found_g = false;
        bool found_p = false;
        uint32_t gf = 0;
        uint32_t pf = 0;
        for (uint32_t i = 0; i < qcount; ++i) {
            if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                gf = i;
                found_g = true;
            }
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface_, &present);
            if (present) {
                pf = i;
                found_p = true;
            }
            if (found_g && found_p && gf == pf) {
                break;
            }
        }
        if (!found_g || !found_p) continue;

        uint32_t ext_count = 0;
        vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, nullptr);
        std::vector<VkExtensionProperties> exts(ext_count);
        vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, exts.data());
        bool has_swapchain = false;
        for (const auto& e : exts) {
            if (std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
                has_swapchain = true;
                break;
            }
        }
        if (!has_swapchain) continue;

        int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) ? 1000 : 100;
        if (score > best_score) {
            best_score = score;
            physical_device_ = dev;
            graphics_family_ = gf;
            present_family_ = pf;
            device_props_ = props;
        }
    }

    if (physical_device_ == VK_NULL_HANDLE) {
        std::fprintf(stderr, "Vulkan: no suitable GPU with swapchain support\n");
        return false;
    }

    std::snprintf(device_name_, sizeof(device_name_), "%s", device_props_.deviceName);
    const VkSampleCountFlags sample_counts =
        device_props_.limits.framebufferColorSampleCounts &
        device_props_.limits.framebufferDepthSampleCounts;
    if (sample_counts & VK_SAMPLE_COUNT_4_BIT) {
        msaa_samples_ = VK_SAMPLE_COUNT_4_BIT;
    } else if (sample_counts & VK_SAMPLE_COUNT_2_BIT) {
        msaa_samples_ = VK_SAMPLE_COUNT_2_BIT;
    } else {
        msaa_samples_ = VK_SAMPLE_COUNT_1_BIT;
    }
    return true;
}

bool VulkanRenderer::create_device() {
    std::vector<VkDeviceQueueCreateInfo> queue_cis;
    float priority = 1.0f;
    std::vector<uint32_t> unique_families;
    unique_families.push_back(graphics_family_);
    if (present_family_ != graphics_family_) {
        unique_families.push_back(present_family_);
    }
    for (uint32_t qf : unique_families) {
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = qf;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        queue_cis.push_back(qci);
    }

    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(physical_device_, &supported);
    wireframe_supported_ = (supported.fillModeNonSolid == VK_TRUE);
    clip_distance_supported_ = (supported.shaderClipDistance == VK_TRUE);
    sample_shading_supported_ = false;
    anisotropy_supported_ = (supported.samplerAnisotropy == VK_TRUE);

    VkPhysicalDeviceFeatures enabled{};
    enabled.fillModeNonSolid = supported.fillModeNonSolid;
    enabled.shaderClipDistance = supported.shaderClipDistance;
    enabled.samplerAnisotropy = supported.samplerAnisotropy;

    const char* device_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = static_cast<uint32_t>(queue_cis.size());
    dci.pQueueCreateInfos = queue_cis.data();
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = device_exts;
    dci.pEnabledFeatures = &enabled;

    if (vkCreateDevice(physical_device_, &dci, nullptr, &device_) != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan: vkCreateDevice failed\n");
        return false;
    }

    vkGetDeviceQueue(device_, graphics_family_, 0, &graphics_queue_);
    vkGetDeviceQueue(device_, present_family_, 0, &present_queue_);
    return true;
}

bool VulkanRenderer::create_swapchain(int fb_w, int fb_h) {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &caps);

    uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, fmts.data());

    VkSurfaceFormatKHR chosen_fmt = fmts[0];
    for (const auto& f : fmts) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen_fmt = f;
            break;
        }
    }
    swapchain_format_ = chosen_fmt.format;

    uint32_t pm_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &pm_count, nullptr);
    std::vector<VkPresentModeKHR> pms(pm_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &pm_count, pms.data());

    VkPresentModeKHR chosen_pm = VK_PRESENT_MODE_FIFO_KHR;
    for (VkPresentModeKHR pm : pms) {
        if (pm == VK_PRESENT_MODE_MAILBOX_KHR) {
            chosen_pm = pm;
            break;
        }
    }

    VkExtent2D extent{};
    if (caps.currentExtent.width != UINT32_MAX) {
        extent = caps.currentExtent;
    } else {
        extent.width = std::clamp(static_cast<uint32_t>(fb_w), caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(static_cast<uint32_t>(fb_h), caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    swapchain_extent_ = extent;

    uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
        img_count = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface_;
    sci.minImageCount = img_count;
    sci.imageFormat = chosen_fmt.format;
    sci.imageColorSpace = chosen_fmt.colorSpace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    uint32_t qfi[] = {graphics_family_, present_family_};
    if (graphics_family_ != present_family_) {
        sci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        sci.queueFamilyIndexCount = 2;
        sci.pQueueFamilyIndices = qfi;
    } else {
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = chosen_pm;
    sci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device_, &sci, nullptr, &swapchain_) != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan: vkCreateSwapchainKHR failed\n");
        return false;
    }

    uint32_t sc_count = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &sc_count, nullptr);
    swapchain_images_.resize(sc_count);
    vkGetSwapchainImagesKHR(device_, swapchain_, &sc_count, swapchain_images_.data());

    swapchain_views_.resize(sc_count);
    for (uint32_t i = 0; i < sc_count; ++i) {
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = swapchain_images_[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = swapchain_format_;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_, &ivci, nullptr, &swapchain_views_[i]) != VK_SUCCESS) {
            return false;
        }
    }

    // Create MSAA color buffer (if msaa_samples_ > 1)
    if (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) {
        VkImageCreateInfo mci{};
        mci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        mci.imageType = VK_IMAGE_TYPE_2D;
        mci.extent = {extent.width, extent.height, 1};
        mci.mipLevels = 1;
        mci.arrayLayers = 1;
        mci.format = swapchain_format_;
        mci.tiling = VK_IMAGE_TILING_OPTIMAL;
        mci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        mci.usage = VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        mci.samples = msaa_samples_;
        mci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateImage(device_, &mci, nullptr, &msaa_color_image_) != VK_SUCCESS) return false;

        VkMemoryRequirements mreq{};
        vkGetImageMemoryRequirements(device_, msaa_color_image_, &mreq);
        VkMemoryAllocateInfo mmai{};
        mmai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mmai.allocationSize = mreq.size;
        mmai.memoryTypeIndex = find_memory_type(mreq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (vkAllocateMemory(device_, &mmai, nullptr, &msaa_color_memory_) != VK_SUCCESS) return false;
        vkBindImageMemory(device_, msaa_color_image_, msaa_color_memory_, 0);

        VkImageViewCreateInfo mivci{};
        mivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        mivci.image = msaa_color_image_;
        mivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        mivci.format = swapchain_format_;
        mivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        mivci.subresourceRange.levelCount = 1;
        mivci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_, &mivci, nullptr, &msaa_color_view_) != VK_SUCCESS) return false;
    }

    // Create depth buffer
    VkImageCreateInfo dici{};
    dici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    dici.imageType = VK_IMAGE_TYPE_2D;
    dici.extent = {extent.width, extent.height, 1};
    dici.mipLevels = 1;
    dici.arrayLayers = 1;
    dici.format = depth_format_;
    dici.tiling = VK_IMAGE_TILING_OPTIMAL;
    dici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    dici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    dici.samples = msaa_samples_;
    dici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateImage(device_, &dici, nullptr, &depth_image_) != VK_SUCCESS) return false;

    VkMemoryRequirements mem_req{};
    vkGetImageMemoryRequirements(device_, depth_image_, &mem_req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mem_req.size;
    mai.memoryTypeIndex = find_memory_type(mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device_, &mai, nullptr, &depth_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, depth_image_, depth_memory_, 0);

    VkImageViewCreateInfo divci{};
    divci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    divci.image = depth_image_;
    divci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    divci.format = depth_format_;
    divci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    divci.subresourceRange.levelCount = 1;
    divci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &divci, nullptr, &depth_view_) != VK_SUCCESS) return false;

    return true;
}

void VulkanRenderer::destroy_swapchain() {
    for (VkFramebuffer fb : swapchain_framebuffers_) {
        if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, fb, nullptr);
    }
    swapchain_framebuffers_.clear();

    if (msaa_color_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, msaa_color_view_, nullptr);
    if (msaa_color_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, msaa_color_image_, nullptr);
    if (msaa_color_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, msaa_color_memory_, nullptr);
    msaa_color_view_ = VK_NULL_HANDLE;
    msaa_color_image_ = VK_NULL_HANDLE;
    msaa_color_memory_ = VK_NULL_HANDLE;

    if (depth_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, depth_view_, nullptr);
    if (depth_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, depth_image_, nullptr);
    if (depth_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, depth_memory_, nullptr);
    depth_view_ = VK_NULL_HANDLE;
    depth_image_ = VK_NULL_HANDLE;
    depth_memory_ = VK_NULL_HANDLE;

    for (VkImageView iv : swapchain_views_) {
        if (iv != VK_NULL_HANDLE) vkDestroyImageView(device_, iv, nullptr);
    }
    swapchain_views_.clear();
    swapchain_images_.clear();

    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

bool VulkanRenderer::recreate_swapchain() {
    int fb_w = 0;
    int fb_h = 0;
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    if (fb_w == 0 || fb_h == 0) {
        return false;
    }
    vkDeviceWaitIdle(device_);
    destroy_swapchain();
    if (!create_swapchain(fb_w, fb_h)) return false;
    if (!create_swapchain_framebuffers()) return false;
    framebuffer_resized_ = false;
    return true;
}

bool VulkanRenderer::create_render_passes() {
    // 1. Main swapchain render pass (with MSAA resolve when msaa_samples_ > 1)
    VkAttachmentDescription color_att{};
    color_att.format = swapchain_format_;
    color_att.samples = msaa_samples_;
    color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_att.storeOp = (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_att.finalLayout = (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentDescription depth_att{};
    depth_att.format = depth_format_;
    depth_att.samples = msaa_samples_;
    depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription resolve_att{};
    resolve_att.format = swapchain_format_;
    resolve_att.samples = VK_SAMPLE_COUNT_1_BIT;
    resolve_att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    resolve_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    resolve_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    resolve_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    resolve_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    resolve_att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference resolve_ref{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;
    if (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) {
        subpass.pResolveAttachments = &resolve_ref;
    }

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkAttachmentDescription atts[] = {color_att, depth_att, resolve_att};
    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) ? 3u : 2u;
    rpci.pAttachments = atts;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;
    if (vkCreateRenderPass(device_, &rpci, nullptr, &main_render_pass_) != VK_SUCCESS) return false;

    // 2. Cubemap face render pass (1x MSAA, renders into RGBA8_UNORM cubemap layer, transitions to SHADER_READ_ONLY_OPTIMAL)
    VkAttachmentDescription cube_depth_att = depth_att;
    cube_depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
    VkSubpassDescription cube_subpass{};
    cube_subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    cube_subpass.colorAttachmentCount = 1;
    cube_subpass.pColorAttachments = &color_ref;
    cube_subpass.pDepthStencilAttachment = &depth_ref;
    VkAttachmentDescription cube_col{};
    cube_col.format = VK_FORMAT_R8G8B8A8_UNORM;
    cube_col.samples = VK_SAMPLE_COUNT_1_BIT;
    cube_col.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    cube_col.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    cube_col.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    cube_col.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    cube_col.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    cube_col.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentDescription cube_atts[] = {cube_col, cube_depth_att};
    VkSubpassDependency cube_deps[2]{};
    cube_deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    cube_deps[0].dstSubpass = 0;
    cube_deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    cube_deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    cube_deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    cube_deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    cube_deps[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    cube_deps[1].srcSubpass = 0;
    cube_deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    cube_deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    cube_deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    cube_deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    cube_deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    cube_deps[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo crpci{};
    crpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    crpci.attachmentCount = 2;
    crpci.pAttachments = cube_atts;
    crpci.subpassCount = 1;
    crpci.pSubpasses = &cube_subpass;
    crpci.dependencyCount = 2;
    crpci.pDependencies = cube_deps;
    if (vkCreateRenderPass(device_, &crpci, nullptr, &cube_render_pass_) != VK_SUCCESS) return false;

    return true;
}

bool VulkanRenderer::create_swapchain_framebuffers() {
    swapchain_framebuffers_.resize(swapchain_views_.size());
    for (size_t i = 0; i < swapchain_views_.size(); ++i) {
        VkImageView atts[] = {
            (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) ? msaa_color_view_ : swapchain_views_[i],
            depth_view_,
            swapchain_views_[i]};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = main_render_pass_;
        fbci.attachmentCount = (msaa_samples_ != VK_SAMPLE_COUNT_1_BIT) ? 3u : 2u;
        fbci.pAttachments = atts;
        fbci.width = swapchain_extent_.width;
        fbci.height = swapchain_extent_.height;
        fbci.layers = 1;
        if (vkCreateFramebuffer(device_, &fbci, nullptr, &swapchain_framebuffers_[i]) != VK_SUCCESS) return false;
    }
    return true;
}

bool VulkanRenderer::create_cubemap_resources() {
    // Samplers
    VkSamplerCreateInfo lsci{};
    lsci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    lsci.magFilter = VK_FILTER_LINEAR;
    lsci.minFilter = VK_FILTER_LINEAR;
    lsci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    lsci.minLod = 0.0f;
    lsci.maxLod = VK_LOD_CLAMP_NONE;
    lsci.anisotropyEnable = anisotropy_supported_ ? VK_TRUE : VK_FALSE;
    lsci.maxAnisotropy = anisotropy_supported_ ? std::min(8.0f, device_props_.limits.maxSamplerAnisotropy) : 1.0f;
    lsci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    lsci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    lsci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device_, &lsci, nullptr, &linear_sampler_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo nsci = lsci;
    nsci.magFilter = VK_FILTER_NEAREST;
    nsci.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(device_, &nsci, nullptr, &nearest_sampler_) != VK_SUCCESS) return false;

    // Cubemap color image (6 layers)
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {static_cast<uint32_t>(kCubeSize), static_cast<uint32_t>(kCubeSize), 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 6;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ici, nullptr, &cube_color_image_) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(device_, cube_color_image_, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device_, &mai, nullptr, &cube_color_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, cube_color_image_, cube_color_memory_, 0);

    // Cube sample view
    VkImageViewCreateInfo cvci{};
    cvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    cvci.image = cube_color_image_;
    cvci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    cvci.format = VK_FORMAT_R8G8B8A8_UNORM;
    cvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    cvci.subresourceRange.levelCount = 1;
    cvci.subresourceRange.layerCount = 6;
    if (vkCreateImageView(device_, &cvci, nullptr, &cube_sample_view_) != VK_SUCCESS) return false;

    // Cubemap depth image
    VkImageCreateInfo dici{};
    dici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    dici.imageType = VK_IMAGE_TYPE_2D;
    dici.format = depth_format_;
    dici.extent = {static_cast<uint32_t>(kCubeSize), static_cast<uint32_t>(kCubeSize), 1};
    dici.mipLevels = 1;
    dici.arrayLayers = 1;
    dici.samples = VK_SAMPLE_COUNT_1_BIT;
    dici.tiling = VK_IMAGE_TILING_OPTIMAL;
    dici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    dici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &dici, nullptr, &cube_depth_image_) != VK_SUCCESS) return false;

    vkGetImageMemoryRequirements(device_, cube_depth_image_, &mr);
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device_, &mai, nullptr, &cube_depth_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(device_, cube_depth_image_, cube_depth_memory_, 0);

    VkImageViewCreateInfo dvci{};
    dvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    dvci.image = cube_depth_image_;
    dvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    dvci.format = depth_format_;
    dvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    dvci.subresourceRange.levelCount = 1;
    dvci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &dvci, nullptr, &cube_depth_view_) != VK_SUCCESS) return false;

    // Transition cubemap color image initially to SHADER_READ_ONLY_OPTIMAL so descriptors are valid even before first render
    VkCommandBuffer cmd = begin_single_time_commands();
    transition_image_layout(cmd, cube_color_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 6, VK_IMAGE_ASPECT_COLOR_BIT);
    end_single_time_commands(cmd);

    for (uint32_t face = 0; face < 6; ++face) {
        VkImageViewCreateInfo fvci{};
        fvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        fvci.image = cube_color_image_;
        fvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        fvci.format = VK_FORMAT_R8G8B8A8_UNORM;
        fvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        fvci.subresourceRange.levelCount = 1;
        fvci.subresourceRange.baseArrayLayer = face;
        fvci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_, &fvci, nullptr, &cube_face_views_[face]) != VK_SUCCESS) return false;

        VkImageView atts[] = {cube_face_views_[face], cube_depth_view_};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = cube_render_pass_;
        fbci.attachmentCount = 2;
        fbci.pAttachments = atts;
        fbci.width = static_cast<uint32_t>(kCubeSize);
        fbci.height = static_cast<uint32_t>(kCubeSize);
        fbci.layers = 1;
        if (vkCreateFramebuffer(device_, &fbci, nullptr, &cube_framebuffers_[face]) != VK_SUCCESS) return false;
    }

    return true;
}

bool VulkanRenderer::create_descriptor_resources() {
    // Set 0: 6 dynamic UBO bindings
    std::array<VkDescriptorSetLayoutBinding, 6> ubo_bindings{};
    for (uint32_t i = 0; i < 6; ++i) {
        ubo_bindings[i].binding = i;
        ubo_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        ubo_bindings[i].descriptorCount = 1;
        ubo_bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo uci{};
    uci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    uci.bindingCount = static_cast<uint32_t>(ubo_bindings.size());
    uci.pBindings = ubo_bindings.data();
    if (vkCreateDescriptorSetLayout(device_, &uci, nullptr, &ubo_set_layout_) != VK_SUCCESS) return false;

    // Set 1: cubemap + surface 2D texture
    std::array<VkDescriptorSetLayoutBinding, 2> tex_bindings{};
    tex_bindings[0].binding = 0;
    tex_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    tex_bindings[0].descriptorCount = 1;
    tex_bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    tex_bindings[1].binding = 1;
    tex_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    tex_bindings[1].descriptorCount = 1;
    tex_bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo tci{};
    tci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    tci.bindingCount = static_cast<uint32_t>(tex_bindings.size());
    tci.pBindings = tex_bindings.data();
    if (vkCreateDescriptorSetLayout(device_, &tci, nullptr, &tex_set_layout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, static_cast<uint32_t>(kMaxFramesInFlight * 6)},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4},
    };
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = static_cast<uint32_t>(kMaxFramesInFlight + 2);
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(device_, &dpci, nullptr, &descriptor_pool_) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = descriptor_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &tex_set_layout_;
    if (vkAllocateDescriptorSets(device_, &dsai, &tex_set_) != VK_SUCCESS) return false;

    // Sky Plate Set 1: single 2D combined image sampler + freeable descriptor pool (max 256 textures)
    VkDescriptorSetLayoutBinding sky_bind{};
    sky_bind.binding = 0;
    sky_bind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sky_bind.descriptorCount = 1;
    sky_bind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo stci{};
    stci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    stci.bindingCount = 1;
    stci.pBindings = &sky_bind;
    if (vkCreateDescriptorSetLayout(device_, &stci, nullptr, &sky_tex_set_layout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize sky_pool_sz{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256};
    VkDescriptorPoolCreateInfo spci{};
    spci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    spci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    spci.maxSets = 256;
    spci.poolSizeCount = 1;
    spci.pPoolSizes = &sky_pool_sz;
    if (vkCreateDescriptorPool(device_, &spci, nullptr, &sky_tex_pool_) != VK_SUCCESS) return false;

    return true;
}

VkShaderModule VulkanRenderer::compile_glsl_to_module(const char* glsl_src, int shader_kind, const char* debug_name) {
    const std::filesystem::path cache_dir = find_project_root() / "data" / ".shader_cache";
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(glsl_src); *p != 0; ++p) {
        hash ^= *p;
        hash *= 1099511628211ull;
    }
    hash ^= static_cast<uint64_t>(shader_kind) * 0x9e3779b97f4a7c15ull;

    char cache_name[128];
    std::snprintf(cache_name, sizeof(cache_name), "%s_%016llx.spv", debug_name, static_cast<unsigned long long>(hash));
    const std::filesystem::path spv_path = cache_dir / cache_name;

    std::vector<uint32_t> spirv;
    {
        std::ifstream ifs(spv_path, std::ios::binary | std::ios::ate);
        if (ifs.is_open()) {
            const std::streamsize byte_sz = ifs.tellg();
            if (byte_sz >= 20 && (byte_sz % 4) == 0) {
                spirv.resize(static_cast<std::size_t>(byte_sz) / 4);
                ifs.seekg(0, std::ios::beg);
                ifs.read(reinterpret_cast<char*>(spirv.data()), byte_sz);
                if (!ifs.good() || spirv[0] != 0x07230203u) {
                    spirv.clear();
                }
            }
        }
    }

    if (spirv.empty()) {
        static shaderc::Compiler s_compiler;
        shaderc::CompileOptions options;
        options.SetOptimizationLevel(shaderc_optimization_level_performance);
        options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_1);

        const shaderc::SpvCompilationResult result = s_compiler.CompileGlslToSpv(
            glsl_src,
            static_cast<shaderc_shader_kind>(shader_kind),
            debug_name,
            options);

        if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
            std::fprintf(stderr, "SPIR-V compile error (%s): %s\n", debug_name, result.GetErrorMessage().c_str());
            return VK_NULL_HANDLE;
        }

        spirv.assign(result.cbegin(), result.cend());
        std::error_code ec;
        std::filesystem::create_directories(cache_dir, ec);
        std::ofstream ofs(spv_path, std::ios::binary | std::ios::trunc);
        if (ofs.is_open()) {
            ofs.write(reinterpret_cast<const char*>(spirv.data()), static_cast<std::streamsize>(spirv.size() * sizeof(uint32_t)));
        }
    }

    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = spirv.size() * sizeof(uint32_t);
    smci.pCode = spirv.data();

    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device_, &smci, nullptr, &mod) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return mod;
}

bool VulkanRenderer::create_pipelines() {
    VkDescriptorSetLayout set_layouts[] = {ubo_set_layout_, tex_set_layout_};

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &ubo_set_layout_;
    if (vkCreatePipelineLayout(device_, &plci, nullptr, &basic_layout_) != VK_SUCCESS) return false;

    plci.setLayoutCount = 2;
    plci.pSetLayouts = set_layouts;
    if (vkCreatePipelineLayout(device_, &plci, nullptr, &fullscreen_layout_) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcr.offset = 0;
    pcr.size = sizeof(TerrainPushConstants);
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(device_, &plci, nullptr, &terrain_layout_) != VK_SUCCESS) return false;

    VkDescriptorSetLayout sky_plate_layouts[] = {ubo_set_layout_, sky_tex_set_layout_};
    VkPipelineLayoutCreateInfo splci{};
    splci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    splci.setLayoutCount = 2;
    splci.pSetLayouts = sky_plate_layouts;
    if (vkCreatePipelineLayout(device_, &splci, nullptr, &sky_plate_layout_) != VK_SUCCESS) return false;

    VkShaderModule basic_vs = compile_glsl_to_module(kBasicVertGlsl, shaderc_glsl_vertex_shader, "basic.vert");
    VkShaderModule basic_fs = compile_glsl_to_module(kBasicFragGlsl, shaderc_glsl_fragment_shader, "basic.frag");
    VkShaderModule point_fs = compile_glsl_to_module(kPointFragGlsl, shaderc_glsl_fragment_shader, "point.frag");
    VkShaderModule sky_plate_vs = compile_glsl_to_module(kSkyPlateVertGlsl, shaderc_glsl_vertex_shader, "sky_plate.vert");
    VkShaderModule sky_plate_fs = compile_glsl_to_module(kSkyPlateFragGlsl, shaderc_glsl_fragment_shader, "sky_plate.frag");
    VkShaderModule quad_vs = compile_glsl_to_module(kFullscreenQuadVertGlsl, shaderc_glsl_vertex_shader, "quad.vert");
    VkShaderModule sky_fs = compile_glsl_to_module(kSkyScatterFragGlsl, shaderc_glsl_fragment_shader, "sky.frag");
    VkShaderModule moon_fs = compile_glsl_to_module(kMoonDiscFragGlsl, shaderc_glsl_fragment_shader, "moon.frag");
    VkShaderModule cloud_fs = compile_glsl_to_module(kCloudFragGlsl, shaderc_glsl_fragment_shader, "cloud.frag");
    VkShaderModule blit_fs = compile_glsl_to_module(kCubemapBlitFragGlsl, shaderc_glsl_fragment_shader, "blit.frag");
    VkShaderModule terr_vs = compile_glsl_to_module(kTerrainVertGlsl, shaderc_glsl_vertex_shader, "terrain.vert");
    VkShaderModule terr_fs = compile_glsl_to_module(kTerrainFragGlsl, shaderc_glsl_fragment_shader, "terrain.frag");

    if (!basic_vs || !basic_fs || !point_fs || !sky_plate_vs || !sky_plate_fs ||
        !quad_vs || !sky_fs || !moon_fs || !cloud_fs || !blit_fs || !terr_vs || !terr_fs) {
        return false;
    }

    auto make_stage = [](VkShaderStageFlagBits stage, VkShaderModule mod) {
        VkPipelineShaderStageCreateInfo s{};
        s.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        s.stage = stage;
        s.module = mod;
        s.pName = "main";
        return s;
    };

    VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    auto make_blend = [](bool enable, bool additive = false) {
        VkPipelineColorBlendAttachmentState a{};
        a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        a.blendEnable = enable ? VK_TRUE : VK_FALSE;
        a.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        a.dstColorBlendFactor = additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        a.colorBlendOp = VK_BLEND_OP_ADD;
        a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        a.alphaBlendOp = VK_BLEND_OP_ADD;
        return a;
    };

    // Quad vertex input
    VkVertexInputBindingDescription quad_bind{0, 2 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription quad_attr{0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo quad_vi{};
    quad_vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    quad_vi.vertexBindingDescriptionCount = 1;
    quad_vi.pVertexBindingDescriptions = &quad_bind;
    quad_vi.vertexAttributeDescriptionCount = 1;
    quad_vi.pVertexAttributeDescriptions = &quad_attr;

    // SkyPlate vertex input (SkyPlateVertex)
    VkVertexInputBindingDescription sky_plate_bind{0, sizeof(SkyPlateVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription sky_plate_attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(SkyPlateVertex, x))},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(SkyPlateVertex, u))},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(SkyPlateVertex, r))},
    };
    VkPipelineVertexInputStateCreateInfo sky_plate_vi{};
    sky_plate_vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    sky_plate_vi.vertexBindingDescriptionCount = 1;
    sky_plate_vi.pVertexBindingDescriptions = &sky_plate_bind;
    sky_plate_vi.vertexAttributeDescriptionCount = 3;
    sky_plate_vi.pVertexAttributeDescriptions = sky_plate_attrs;

    // Basic vertex input (VertexPosColor)
    VkVertexInputBindingDescription basic_bind{0, sizeof(VertexPosColor), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription basic_attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(VertexPosColor, x))},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<uint32_t>(offsetof(VertexPosColor, r))},
        {2, 0, VK_FORMAT_R32_SFLOAT, static_cast<uint32_t>(offsetof(VertexPosColor, size))},
    };
    VkPipelineVertexInputStateCreateInfo basic_vi{};
    basic_vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    basic_vi.vertexBindingDescriptionCount = 1;
    basic_vi.pVertexBindingDescriptions = &basic_bind;
    basic_vi.vertexAttributeDescriptionCount = 3;
    basic_vi.pVertexAttributeDescriptions = basic_attrs;

    // Terrain vertex input (TerrainVertex)
    VkVertexInputBindingDescription terr_bind{0, sizeof(TerrainVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription terr_attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TerrainVertex, x))},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(TerrainVertex, nx))},
        {2, 0, VK_FORMAT_R32_SFLOAT, static_cast<uint32_t>(offsetof(TerrainVertex, elev_m))},
    };
    VkPipelineVertexInputStateCreateInfo terr_vi{};
    terr_vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    terr_vi.vertexBindingDescriptionCount = 1;
    terr_vi.pVertexBindingDescriptions = &terr_bind;
    terr_vi.vertexAttributeDescriptionCount = 3;
    terr_vi.pVertexAttributeDescriptions = terr_attrs;

    const std::filesystem::path pipe_cache_path = find_project_root() / "data" / ".shader_cache" / "vk_pipeline.cache";
    std::vector<char> pipe_cache_bytes;
    {
        std::ifstream pifs(pipe_cache_path, std::ios::binary | std::ios::ate);
        if (pifs.is_open()) {
            const std::streamsize sz = pifs.tellg();
            if (sz > 0) {
                pipe_cache_bytes.resize(static_cast<std::size_t>(sz));
                pifs.seekg(0, std::ios::beg);
                pifs.read(pipe_cache_bytes.data(), sz);
            }
        }
    }
    VkPipelineCacheCreateInfo pcci{};
    pcci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    pcci.initialDataSize = pipe_cache_bytes.size();
    pcci.pInitialData = pipe_cache_bytes.empty() ? nullptr : pipe_cache_bytes.data();
    VkPipelineCache pipeline_cache = VK_NULL_HANDLE;
    vkCreatePipelineCache(device_, &pcci, nullptr, &pipeline_cache);

    auto build_pipe = [&](
        VkShaderModule vs,
        VkShaderModule fs,
        const VkPipelineVertexInputStateCreateInfo& vi,
        VkPrimitiveTopology topo,
        bool depth_test,
        bool depth_write,
        bool blend_enable,
        bool wireframe,
        VkSampleCountFlagBits samples,
        VkPipelineLayout layout,
        VkRenderPass rp,
        bool additive_blend = false) -> VkPipeline {
        VkPipelineShaderStageCreateInfo stages[] = {
            make_stage(VK_SHADER_STAGE_VERTEX_BIT, vs),
            make_stage(VK_SHADER_STAGE_FRAGMENT_BIT, fs),
        };
        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = topo;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = (wireframe && wireframe_supported_) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
        ds.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendAttachmentState ba = make_blend(blend_enable, additive_blend);
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &ba;

        VkPipelineMultisampleStateCreateInfo ms_local = ms;
        ms_local.rasterizationSamples = samples;

        VkGraphicsPipelineCreateInfo gpci{};
        gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpci.stageCount = 2;
        gpci.pStages = stages;
        gpci.pVertexInputState = &vi;
        gpci.pInputAssemblyState = &ia;
        gpci.pViewportState = &vp;
        gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms_local;
        gpci.pDepthStencilState = &ds;
        gpci.pColorBlendState = &cb;
        gpci.pDynamicState = &dyn;
        gpci.layout = layout;
        gpci.renderPass = rp;

        VkPipeline pipe = VK_NULL_HANDLE;
        if (vkCreateGraphicsPipelines(device_, pipeline_cache, 1, &gpci, nullptr, &pipe) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        return pipe;
    };

    sky_scatter_pipeline_ = build_pipe(quad_vs, sky_fs, quad_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, false, false, msaa_samples_, fullscreen_layout_, main_render_pass_);
    moon_disc_pipeline_ = build_pipe(quad_vs, moon_fs, quad_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, true, false, msaa_samples_, fullscreen_layout_, main_render_pass_);
    cloud_pipeline_ = build_pipe(quad_vs, cloud_fs, quad_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, true, false, msaa_samples_, fullscreen_layout_, main_render_pass_);
    cubemap_blit_pipeline_ = build_pipe(quad_vs, blit_fs, quad_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, true, false, msaa_samples_, fullscreen_layout_, main_render_pass_);

    basic_lines_pipeline_ = build_pipe(basic_vs, basic_fs, basic_vi, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, false, false, true, false, msaa_samples_, basic_layout_, main_render_pass_);
    basic_line_strip_pipeline_ = build_pipe(basic_vs, basic_fs, basic_vi, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, false, false, true, false, msaa_samples_, basic_layout_, main_render_pass_);
    basic_tri_strip_pipeline_ = build_pipe(basic_vs, basic_fs, basic_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, false, false, true, false, msaa_samples_, basic_layout_, main_render_pass_);
    basic_points_pipeline_ = build_pipe(basic_vs, point_fs, basic_vi, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, false, false, true, false, msaa_samples_, basic_layout_, main_render_pass_);
    sky_plate_add_pipeline_ = build_pipe(sky_plate_vs, sky_plate_fs, sky_plate_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, true, false, msaa_samples_, sky_plate_layout_, main_render_pass_, true);
    sky_plate_alpha_pipeline_ = build_pipe(sky_plate_vs, sky_plate_fs, sky_plate_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false, false, true, false, msaa_samples_, sky_plate_layout_, main_render_pass_, false);

    terrain_main_pipeline_ = build_pipe(terr_vs, terr_fs, terr_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true, true, true, false, msaa_samples_, terrain_layout_, main_render_pass_);
    terrain_wire_pipeline_ = build_pipe(terr_vs, terr_fs, terr_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true, true, true, true, msaa_samples_, terrain_layout_, main_render_pass_);
    terrain_cube_pipeline_ = build_pipe(terr_vs, terr_fs, terr_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true, true, false, false, VK_SAMPLE_COUNT_1_BIT, terrain_layout_, cube_render_pass_);
    terrain_cube_wire_pipeline_ = build_pipe(terr_vs, terr_fs, terr_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, true, true, false, true, VK_SAMPLE_COUNT_1_BIT, terrain_layout_, cube_render_pass_);

    vkDestroyShaderModule(device_, basic_vs, nullptr);
    vkDestroyShaderModule(device_, basic_fs, nullptr);
    vkDestroyShaderModule(device_, point_fs, nullptr);
    vkDestroyShaderModule(device_, sky_plate_vs, nullptr);
    vkDestroyShaderModule(device_, sky_plate_fs, nullptr);
    vkDestroyShaderModule(device_, quad_vs, nullptr);
    vkDestroyShaderModule(device_, sky_fs, nullptr);
    vkDestroyShaderModule(device_, moon_fs, nullptr);
    vkDestroyShaderModule(device_, cloud_fs, nullptr);
    vkDestroyShaderModule(device_, blit_fs, nullptr);
    vkDestroyShaderModule(device_, terr_vs, nullptr);
    vkDestroyShaderModule(device_, terr_fs, nullptr);

    if (pipeline_cache != VK_NULL_HANDLE) {
        size_t cache_sz = 0;
        if (vkGetPipelineCacheData(device_, pipeline_cache, &cache_sz, nullptr) == VK_SUCCESS && cache_sz > 0) {
            std::vector<char> out_cache(cache_sz);
            if (vkGetPipelineCacheData(device_, pipeline_cache, &cache_sz, out_cache.data()) == VK_SUCCESS) {
                std::error_code ec;
                std::filesystem::create_directories(pipe_cache_path.parent_path(), ec);
                std::ofstream pofs(pipe_cache_path, std::ios::binary | std::ios::trunc);
                if (pofs.is_open()) {
                    pofs.write(out_cache.data(), static_cast<std::streamsize>(cache_sz));
                }
            }
        }
        vkDestroyPipelineCache(device_, pipeline_cache, nullptr);
    }

    return sky_scatter_pipeline_ && moon_disc_pipeline_ && cloud_pipeline_ && cubemap_blit_pipeline_ &&
           basic_lines_pipeline_ && basic_line_strip_pipeline_ && basic_tri_strip_pipeline_ && basic_points_pipeline_ &&
           terrain_main_pipeline_ && terrain_wire_pipeline_ && terrain_cube_pipeline_ && terrain_cube_wire_pipeline_;
}

bool VulkanRenderer::create_frame_resources() {
    for (int i = 0; i < kMaxFramesInFlight; ++i) {
        FrameData& f = frames_[i];

        VkCommandPoolCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.queueFamilyIndex = graphics_family_;
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (vkCreateCommandPool(device_, &cpci, nullptr, &f.cmd_pool) != VK_SUCCESS) return false;

        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = f.cmd_pool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device_, &cbai, &f.cmd) != VK_SUCCESS) return false;

        VkSemaphoreCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(device_, &sci, nullptr, &f.image_available) != VK_SUCCESS) return false;
        if (vkCreateSemaphore(device_, &sci, nullptr, &f.render_finished) != VK_SUCCESS) return false;

        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(device_, &fci, nullptr, &f.in_flight) != VK_SUCCESS) return false;

        if (!create_buffer(
                kDynVboSizeBytes,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                f.dyn_vbo,
                true)) {
            return false;
        }
        if (!create_buffer(
                kUboRingSizeBytes,
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                f.ubo_ring,
                true)) {
            return false;
        }

        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = descriptor_pool_;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts = &ubo_set_layout_;
        if (vkAllocateDescriptorSets(device_, &dsai, &f.ubo_set) != VK_SUCCESS) return false;

        std::array<VkDescriptorBufferInfo, 6> b_infos{};
        std::array<VkWriteDescriptorSet, 6> writes{};
        const VkDeviceSize ranges[6] = {
            sizeof(BasicUbo),
            sizeof(SkyScatterUbo),
            sizeof(CloudUbo),
            sizeof(CubemapBlitUbo),
            sizeof(TerrainUbo),
            sizeof(MoonDiscUbo),
        };
        for (uint32_t b = 0; b < 6; ++b) {
            b_infos[b].buffer = f.ubo_ring.buffer;
            b_infos[b].offset = 0;
            b_infos[b].range = ranges[b];
            writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[b].dstSet = f.ubo_set;
            writes[b].dstBinding = b;
            writes[b].descriptorCount = 1;
            writes[b].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            writes[b].pBufferInfo = &b_infos[b];
        }
        vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }
    return true;
}

bool VulkanRenderer::create_static_quad() {
    const float quad_verts[12] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
         1.0f,  1.0f,
        -1.0f, -1.0f,
         1.0f,  1.0f,
        -1.0f,  1.0f,
    };
    return upload_static_buffer(quad_verts, sizeof(quad_verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, quad_vbo_);
}

bool VulkanRenderer::create_dummy_surface_texture() {
    const unsigned char pixel[4] = {0, 0, 0, 0};
    BufferAlloc staging{};
    if (!create_buffer(4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging, true)) {
        return false;
    }
    std::memcpy(staging.mapped, pixel, 4);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {1, 1, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ici, nullptr, &surface_image_) != VK_SUCCESS) {
        destroy_buffer(staging);
        return false;
    }

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(device_, surface_image_, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device_, &mai, nullptr, &surface_memory_) != VK_SUCCESS) {
        destroy_buffer(staging);
        return false;
    }
    vkBindImageMemory(device_, surface_image_, surface_memory_, 0);

    VkCommandBuffer cmd = begin_single_time_commands();
    transition_image_layout(cmd, surface_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, surface_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    transition_image_layout(cmd, surface_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, VK_IMAGE_ASPECT_COLOR_BIT);
    end_single_time_commands(cmd);
    destroy_buffer(staging);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = surface_image_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &ivci, nullptr, &surface_view_) != VK_SUCCESS) return false;

    VkDescriptorImageInfo cube_info{linear_sampler_, cube_sample_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo surf_info{nearest_sampler_, surface_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = tex_set_;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &cube_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = tex_set_;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &surf_info;
    vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);

    return true;
}

bool VulkanRenderer::init_imgui() {
    VkDescriptorPoolSize pool_sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
    };
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpci.maxSets = 16;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = pool_sizes;
    if (vkCreateDescriptorPool(device_, &dpci, nullptr, &imgui_pool_) != VK_SUCCESS) return false;

    ImGui_ImplGlfw_InitForVulkan(window_, true);
    ImGui_ImplVulkan_InitInfo init_info{};
    init_info.ApiVersion = VK_API_VERSION_1_1;
    init_info.Instance = instance_;
    init_info.PhysicalDevice = physical_device_;
    init_info.Device = device_;
    init_info.QueueFamily = graphics_family_;
    init_info.Queue = graphics_queue_;
    init_info.DescriptorPool = imgui_pool_;
    init_info.MinImageCount = 2;
    init_info.ImageCount = static_cast<uint32_t>(swapchain_images_.size());
    init_info.PipelineInfoMain.RenderPass = main_render_pass_;
    init_info.PipelineInfoMain.Subpass = 0;
    init_info.PipelineInfoMain.MSAASamples = msaa_samples_;
    if (!ImGui_ImplVulkan_Init(&init_info)) {
        return false;
    }
    imgui_initialized_ = true;
    return true;
}

uint32_t VulkanRenderer::find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(physical_device_, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0;
}

bool VulkanRenderer::create_buffer(
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags props,
    BufferAlloc& out,
    bool map_memory) {
    destroy_buffer(out);
    if (size == 0) size = 64;

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &bci, nullptr, &out.buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetBufferMemoryRequirements(device_, out.buffer, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, props);
    if (vkAllocateMemory(device_, &mai, nullptr, &out.memory) != VK_SUCCESS) {
        vkDestroyBuffer(device_, out.buffer, nullptr);
        out.buffer = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(device_, out.buffer, out.memory, 0);
    out.size = size;
    if (map_memory) {
        vkMapMemory(device_, out.memory, 0, size, 0, &out.mapped);
    }
    return true;
}

void VulkanRenderer::destroy_buffer(BufferAlloc& buf) {
    if (buf.mapped && buf.memory != VK_NULL_HANDLE) {
        vkUnmapMemory(device_, buf.memory);
        buf.mapped = nullptr;
    }
    if (buf.buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, buf.buffer, nullptr);
        buf.buffer = VK_NULL_HANDLE;
    }
    if (buf.memory != VK_NULL_HANDLE) {
        vkFreeMemory(device_, buf.memory, nullptr);
        buf.memory = VK_NULL_HANDLE;
    }
    buf.size = 0;
}

bool VulkanRenderer::upload_static_buffer(
    const void* data,
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    BufferAlloc& out) {
    if (!data || size == 0) {
        destroy_buffer(out);
        return true;
    }
    if (!create_buffer(
            size,
            usage,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            out,
            true)) {
        return false;
    }
    std::memcpy(out.mapped, data, static_cast<size_t>(size));
    vkUnmapMemory(device_, out.memory);
    out.mapped = nullptr;
    return true;
}

VkCommandBuffer VulkanRenderer::begin_single_time_commands() {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = upload_cmd_pool_;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &ai, &cmd);

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VulkanRenderer::end_single_time_commands(VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(graphics_queue_, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphics_queue_);
    vkFreeCommandBuffers(device_, upload_cmd_pool_, 1, &cmd);
}

void VulkanRenderer::transition_image_layout(
    VkCommandBuffer cmd,
    VkImage image,
    VkImageLayout old_layout,
    VkImageLayout new_layout,
    uint32_t layer_count,
    VkImageAspectFlags aspect_mask) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = aspect_mask;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = layer_count;

    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void VulkanRenderer::notify_framebuffer_resized() {
    framebuffer_resized_ = true;
}

void VulkanRenderer::upload_terrain_mesh(const TerrainMesh& mesh) {
    vkDeviceWaitIdle(device_);
    upload_static_buffer(
        mesh.vertices.data(),
        mesh.vertices.size() * sizeof(TerrainVertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        terrain_vbo_);
    upload_static_buffer(
        mesh.indices.data(),
        mesh.indices.size() * sizeof(unsigned int),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        terrain_ebo_);
    terrain_index_count_ = static_cast<uint32_t>(mesh.indices.size());
}

void VulkanRenderer::upload_tree_vertices(const std::vector<TerrainVertex>& verts) {
    vkDeviceWaitIdle(device_);
    upload_static_buffer(
        verts.data(),
        verts.size() * sizeof(TerrainVertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        tree_vbo_);
    tree_vert_count_ = static_cast<uint32_t>(verts.size());
}

void VulkanRenderer::upload_building_vertices(const std::vector<TerrainVertex>& verts) {
    vkDeviceWaitIdle(device_);
    upload_static_buffer(
        verts.data(),
        verts.size() * sizeof(TerrainVertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        building_vbo_);
    building_vert_count_ = static_cast<uint32_t>(verts.size());
}

void VulkanRenderer::upload_pole_vertices(const std::vector<TerrainVertex>& verts) {
    vkDeviceWaitIdle(device_);
    upload_static_buffer(
        verts.data(),
        verts.size() * sizeof(TerrainVertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        pole_vbo_);
    pole_vert_count_ = static_cast<uint32_t>(verts.size());
}

void VulkanRenderer::upload_surface_texture(const SurfaceLayer& surf) {
    if (!surf.loaded || surf.width <= 0 || surf.height <= 0 || surf.cpu_rgba.empty()) {
        return;
    }
    if (surf.tex_generation == uploaded_surface_gen_) {
        return;
    }
    vkDeviceWaitIdle(device_);

    if (surface_view_ != VK_NULL_HANDLE) vkDestroyImageView(device_, surface_view_, nullptr);
    if (surface_image_ != VK_NULL_HANDLE) vkDestroyImage(device_, surface_image_, nullptr);
    if (surface_memory_ != VK_NULL_HANDLE) vkFreeMemory(device_, surface_memory_, nullptr);
    surface_view_ = VK_NULL_HANDLE;
    surface_image_ = VK_NULL_HANDLE;
    surface_memory_ = VK_NULL_HANDLE;

    const VkDeviceSize img_bytes = static_cast<VkDeviceSize>(surf.width) * static_cast<VkDeviceSize>(surf.height) * 4;
    BufferAlloc staging{};
    if (!create_buffer(img_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging, true)) {
        return;
    }
    std::memcpy(staging.mapped, surf.cpu_rgba.data(), static_cast<size_t>(img_bytes));

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {static_cast<uint32_t>(surf.width), static_cast<uint32_t>(surf.height), 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ici, nullptr, &surface_image_) != VK_SUCCESS) {
        destroy_buffer(staging);
        return;
    }

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(device_, surface_image_, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(device_, &mai, nullptr, &surface_memory_);
    vkBindImageMemory(device_, surface_image_, surface_memory_, 0);

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.queueFamilyIndex = graphics_family_;
    cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(device_, &cpci, nullptr, &pool);
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &ai, &cmd);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    transition_image_layout(cmd, surface_image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {static_cast<uint32_t>(surf.width), static_cast<uint32_t>(surf.height), 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, surface_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    transition_image_layout(cmd, surface_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, VK_IMAGE_ASPECT_COLOR_BIT);

    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(graphics_queue_, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphics_queue_);
    vkDestroyCommandPool(device_, pool, nullptr);
    destroy_buffer(staging);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = surface_image_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.layerCount = 1;
    vkCreateImageView(device_, &ivci, nullptr, &surface_view_);

    VkDescriptorImageInfo surf_info{nearest_sampler_, surface_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = tex_set_;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &surf_info;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);

    uploaded_surface_gen_ = surf.tex_generation;
}

uint32_t VulkanRenderer::alloc_ubo_slice(const void* data, std::size_t size) {
    FrameData& f = frames_[current_frame_];
    const VkDeviceSize align = std::max<VkDeviceSize>(64, device_props_.limits.minUniformBufferOffsetAlignment);
    const VkDeviceSize aligned = align_up(static_cast<VkDeviceSize>(size), align);
    if (f.ubo_ring_offset + aligned > f.ubo_ring.size) {
        return 0;
    }
    const uint32_t offset = static_cast<uint32_t>(f.ubo_ring_offset);
    std::memcpy(static_cast<char*>(f.ubo_ring.mapped) + offset, data, size);
    f.ubo_ring_offset += aligned;
    return offset;
}

bool VulkanRenderer::alloc_dyn_vertices(const VertexPosColor* verts, std::size_t count, VkDeviceSize& out_offset) {
    if (!verts || count == 0) {
        return false;
    }
    FrameData& f = frames_[current_frame_];
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(count) * sizeof(VertexPosColor);
    const VkDeviceSize aligned = align_up(bytes, 16);
    if (f.dyn_vbo_offset + aligned > f.dyn_vbo.size) {
        return false;
    }
    out_offset = f.dyn_vbo_offset;
    std::memcpy(static_cast<char*>(f.dyn_vbo.mapped) + out_offset, verts, static_cast<size_t>(bytes));
    f.dyn_vbo_offset += aligned;
    return true;
}

bool VulkanRenderer::begin_frame(int fb_w, int fb_h) {
    frame_active_ = false;
    main_pass_active_ = false;
    if (fb_w <= 0 || fb_h <= 0) {
        return false;
    }
    if (framebuffer_resized_) {
        if (!recreate_swapchain()) {
            return false;
        }
    }

    FrameData& f = frames_[current_frame_];
    vkWaitForFences(device_, 1, &f.in_flight, VK_TRUE, UINT64_MAX);
    ++frame_serial_;

    for (std::size_t i = 0; i < pending_destroy_sky_textures_.size();) {
        auto& t = pending_destroy_sky_textures_[i];
        if (frame_serial_ >= t.destroy_after_frame) {
            if (t.set != VK_NULL_HANDLE && sky_tex_pool_ != VK_NULL_HANDLE) {
                vkFreeDescriptorSets(device_, sky_tex_pool_, 1, &t.set);
            }
            if (t.view != VK_NULL_HANDLE) vkDestroyImageView(device_, t.view, nullptr);
            if (t.image != VK_NULL_HANDLE) vkDestroyImage(device_, t.image, nullptr);
            if (t.memory != VK_NULL_HANDLE) vkFreeMemory(device_, t.memory, nullptr);
            pending_destroy_sky_textures_[i] = pending_destroy_sky_textures_.back();
            pending_destroy_sky_textures_.pop_back();
        } else {
            ++i;
        }
    }

    VkResult res = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, f.image_available, VK_NULL_HANDLE, &current_image_index_);
    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain();
        return false;
    } else if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        return false;
    }

    vkResetFences(device_, 1, &f.in_flight);
    f.dyn_vbo_offset = 0;
    f.ubo_ring_offset = 0;

    vkResetCommandBuffer(f.cmd, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(f.cmd, &bi) != VK_SUCCESS) {
        return false;
    }

    frame_active_ = true;
    return true;
}

void VulkanRenderer::render_terrain_cubemap_passes(
    const TerrainUbo& ubo,
    int base_shade_mode,
    const Mat4 cube_views[6],
    bool wireframe,
    bool draw_trees,
    bool draw_buildings,
    bool draw_poles) {
    if (!frame_active_ || terrain_index_count_ == 0) return;

    FrameData& f = frames_[current_frame_];
    const uint32_t ubo_off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn_offsets[6] = {0, 0, 0, 0, ubo_off, 0};

    VkPipeline pipe = (wireframe && wireframe_supported_) ? terrain_cube_wire_pipeline_ : terrain_cube_pipeline_;

    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = static_cast<float>(kCubeSize);
    vp.height = static_cast<float>(kCubeSize);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    VkRect2D scissor{{0, 0}, {static_cast<uint32_t>(kCubeSize), static_cast<uint32_t>(kCubeSize)}};

    for (int face = 0; face < 6; ++face) {
        VkClearValue clears[2]{};
        clears[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rpbi{};
        rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass = cube_render_pass_;
        rpbi.framebuffer = cube_framebuffers_[face];
        rpbi.renderArea = scissor;
        rpbi.clearValueCount = 2;
        rpbi.pClearValues = clears;

        vkCmdBeginRenderPass(f.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(f.cmd, 0, 1, &vp);
        vkCmdSetScissor(f.cmd, 0, 1, &scissor);
        vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, terrain_layout_, 0, 1, &f.ubo_set, 6, dyn_offsets);
        vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, terrain_layout_, 1, 1, &tex_set_, 0, nullptr);

        TerrainPushConstants pc{};
        std::memcpy(pc.view, cube_views[face].m.data(), sizeof(pc.view));
        pc.shade_mode = base_shade_mode;
        vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);

        const VkDeviceSize zero_off = 0;
        vkCmdBindVertexBuffers(f.cmd, 0, 1, &terrain_vbo_.buffer, &zero_off);
        vkCmdBindIndexBuffer(f.cmd, terrain_ebo_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(f.cmd, terrain_index_count_, 1, 0, 0, 0);

        if (draw_trees && tree_vert_count_ > 0) {
            pc.shade_mode = 5;
            vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            vkCmdBindVertexBuffers(f.cmd, 0, 1, &tree_vbo_.buffer, &zero_off);
            vkCmdDraw(f.cmd, tree_vert_count_, 1, 0, 0);
        }
        if (draw_buildings && building_vert_count_ > 0) {
            pc.shade_mode = 6;
            vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            vkCmdBindVertexBuffers(f.cmd, 0, 1, &building_vbo_.buffer, &zero_off);
            vkCmdDraw(f.cmd, building_vert_count_, 1, 0, 0);
        }
        if (draw_poles && pole_vert_count_ > 0) {
            pc.shade_mode = 7;
            vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            vkCmdBindVertexBuffers(f.cmd, 0, 1, &pole_vbo_.buffer, &zero_off);
            vkCmdDraw(f.cmd, pole_vert_count_, 1, 0, 0);
        }

        vkCmdEndRenderPass(f.cmd);
    }
}

void VulkanRenderer::begin_main_render_pass(float clear_r, float clear_g, float clear_b) {
    if (!frame_active_ || main_pass_active_) return;

    FrameData& f = frames_[current_frame_];
    VkClearValue clears[2]{};
    clears[0].color = {{clear_r, clear_g, clear_b, 1.0f}};
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = main_render_pass_;
    rpbi.framebuffer = swapchain_framebuffers_[current_image_index_];
    rpbi.renderArea = {{0, 0}, swapchain_extent_};
    rpbi.clearValueCount = 2;
    rpbi.pClearValues = clears;

    vkCmdBeginRenderPass(f.cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    // Negative viewport height keeps OpenGL Y-up NDC coordinates & CCW winding intact
    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = static_cast<float>(swapchain_extent_.height);
    vp.width = static_cast<float>(swapchain_extent_.width);
    vp.height = -static_cast<float>(swapchain_extent_.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    VkRect2D scissor{{0, 0}, swapchain_extent_};
    vkCmdSetViewport(f.cmd, 0, 1, &vp);
    vkCmdSetScissor(f.cmd, 0, 1, &scissor);

    main_pass_active_ = true;
}

void VulkanRenderer::draw_sky_scatter(const SkyScatterUbo& ubo) {
    if (!main_pass_active_) return;
    FrameData& f = frames_[current_frame_];
    const uint32_t off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {0, off, 0, 0, 0, 0};
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_scatter_pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 1, 1, &tex_set_, 0, nullptr);
    const VkDeviceSize zero_off = 0;
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &quad_vbo_.buffer, &zero_off);
    vkCmdDraw(f.cmd, 6, 1, 0, 0);
}

void VulkanRenderer::draw_moon_disc(const MoonDiscUbo& ubo) {
    if (!main_pass_active_) return;
    FrameData& f = frames_[current_frame_];
    const uint32_t off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {0, 0, 0, 0, 0, off};
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, moon_disc_pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 1, 1, &tex_set_, 0, nullptr);
    const VkDeviceSize zero_off = 0;
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &quad_vbo_.buffer, &zero_off);
    vkCmdDraw(f.cmd, 6, 1, 0, 0);
}

void VulkanRenderer::draw_cloud_mask(const CloudUbo& ubo) {
    if (!main_pass_active_) return;
    FrameData& f = frames_[current_frame_];
    const uint32_t off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {0, 0, off, 0, 0, 0};
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cloud_pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 1, 1, &tex_set_, 0, nullptr);
    const VkDeviceSize zero_off = 0;
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &quad_vbo_.buffer, &zero_off);
    vkCmdDraw(f.cmd, 6, 1, 0, 0);
}

void VulkanRenderer::draw_cubemap_blit(const CubemapBlitUbo& ubo) {
    if (!main_pass_active_) return;
    FrameData& f = frames_[current_frame_];
    const uint32_t off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {0, 0, 0, off, 0, 0};
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cubemap_blit_pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullscreen_layout_, 1, 1, &tex_set_, 0, nullptr);
    const VkDeviceSize zero_off = 0;
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &quad_vbo_.buffer, &zero_off);
    vkCmdDraw(f.cmd, 6, 1, 0, 0);
}

void VulkanRenderer::draw_basic_internal(
    VkPipeline pipeline,
    const BasicUbo& ubo,
    const VertexPosColor* verts,
    std::size_t count) {
    if (!main_pass_active_ || !verts || count == 0) return;
    VkDeviceSize vbo_off = 0;
    if (!alloc_dyn_vertices(verts, count, vbo_off)) return;

    FrameData& f = frames_[current_frame_];
    const uint32_t ubo_off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {ubo_off, 0, 0, 0, 0, 0};

    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, basic_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &f.dyn_vbo.buffer, &vbo_off);
    vkCmdDraw(f.cmd, static_cast<uint32_t>(count), 1, 0, 0);
}

void VulkanRenderer::draw_basic_lines(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count) {
    draw_basic_internal(basic_lines_pipeline_, ubo, verts, count);
}

void VulkanRenderer::draw_basic_line_strip(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count) {
    draw_basic_internal(basic_line_strip_pipeline_, ubo, verts, count);
}

void VulkanRenderer::draw_basic_triangle_strip(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count) {
    draw_basic_internal(basic_tri_strip_pipeline_, ubo, verts, count);
}

void VulkanRenderer::draw_basic_points(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count) {
    draw_basic_internal(basic_points_pipeline_, ubo, verts, count);
}

uint64_t VulkanRenderer::upload_sky_texture(int w, int h, const std::uint8_t* rgba, bool clamp_edge) {
    if (device_ == VK_NULL_HANDLE || !rgba || w <= 0 || h <= 0) return 0;
    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(w) * static_cast<VkDeviceSize>(h) * 4;

    BufferAlloc staging{};
    if (!create_buffer(
            byte_size,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            staging,
            true)) {
        return 0;
    }
    std::memcpy(staging.mapped, rgba, static_cast<std::size_t>(byte_size));

    const uint32_t mip_levels = static_cast<uint32_t>(std::floor(std::log2(static_cast<double>(std::max(w, h))))) + 1u;

    SkyTexAlloc alloc{};
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.extent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    ici.mipLevels = mip_levels;
    ici.arrayLayers = 1;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    if (vkCreateImage(device_, &ici, nullptr, &alloc.image) != VK_SUCCESS) {
        destroy_buffer(staging);
        return 0;
    }

    VkMemoryRequirements mem_req{};
    vkGetImageMemoryRequirements(device_, alloc.image, &mem_req);
    const uint32_t mem_idx = find_memory_type(mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_idx == UINT32_MAX) {
        vkDestroyImage(device_, alloc.image, nullptr);
        destroy_buffer(staging);
        return 0;
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mem_req.size;
    mai.memoryTypeIndex = mem_idx;
    if (vkAllocateMemory(device_, &mai, nullptr, &alloc.memory) != VK_SUCCESS) {
        vkDestroyImage(device_, alloc.image, nullptr);
        destroy_buffer(staging);
        return 0;
    }
    vkBindImageMemory(device_, alloc.image, alloc.memory, 0);

    VkCommandBuffer cmd = begin_single_time_commands();
    {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.image = alloc.image;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, 1};
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcAccessMask = 0;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, alloc.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // 產生完整 GPU Mipmap 鏈 (三線性過濾消除縮小時的鋸齒與閃爍)
    int32_t mip_w = w;
    int32_t mip_h = h;
    for (uint32_t i = 1; i < mip_levels; ++i) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = alloc.image;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 1, 0, 1};
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        const int32_t next_w = std::max(1, mip_w / 2);
        const int32_t next_h = std::max(1, mip_h / 2);
        VkImageBlit blit{};
        blit.srcOffsets[0] = {0, 0, 0};
        blit.srcOffsets[1] = {mip_w, mip_h, 1};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1};
        blit.dstOffsets[0] = {0, 0, 0};
        blit.dstOffsets[1] = {next_w, next_h, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        vkCmdBlitImage(cmd, alloc.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, alloc.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        mip_w = next_w;
        mip_h = next_h;
    }
    {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = alloc.image;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip_levels - 1, 1, 0, 1};
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    end_single_time_commands(cmd);
    destroy_buffer(staging);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = alloc.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, 1};
    if (vkCreateImageView(device_, &ivci, nullptr, &alloc.view) != VK_SUCCESS) {
        vkDestroyImage(device_, alloc.image, nullptr);
        vkFreeMemory(device_, alloc.memory, nullptr);
        return 0;
    }

    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = sky_tex_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &sky_tex_set_layout_;
    if (vkAllocateDescriptorSets(device_, &dsai, &alloc.set) != VK_SUCCESS) {
        vkDestroyImageView(device_, alloc.view, nullptr);
        vkDestroyImage(device_, alloc.image, nullptr);
        vkFreeMemory(device_, alloc.memory, nullptr);
        return 0;
    }

    VkDescriptorImageInfo dii{};
    dii.sampler = clamp_edge ? linear_sampler_ : linear_sampler_;
    dii.imageView = alloc.view;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = alloc.set;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(device_, 1, &wds, 0, nullptr);

    const uint64_t id = next_sky_tex_id_++;
    sky_textures_[id] = alloc;
    return id;
}

void VulkanRenderer::destroy_sky_texture(uint64_t tex_id) {
    auto it = sky_textures_.find(tex_id);
    if (it == sky_textures_.end()) return;
    SkyTexAlloc alloc = it->second;
    sky_textures_.erase(it);
    alloc.destroy_after_frame = frame_serial_ + kMaxFramesInFlight + 1;
    pending_destroy_sky_textures_.push_back(alloc);
}

void VulkanRenderer::draw_sky_plate_mesh(
    const BasicUbo& ubo,
    uint64_t tex_id,
    const SkyPlateVertex* verts,
    std::size_t count,
    bool additive) {
    if (!main_pass_active_ || !verts || count == 0 || tex_id == 0) return;
    auto it = sky_textures_.find(tex_id);
    if (it == sky_textures_.end()) return;

    FrameData& f = frames_[current_frame_];
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(count) * sizeof(SkyPlateVertex);
    const VkDeviceSize aligned = (bytes + 15) & ~VkDeviceSize(15);
    if (f.dyn_vbo_offset + aligned > f.dyn_vbo.size) return;
    const VkDeviceSize vbo_off = f.dyn_vbo_offset;
    std::memcpy(static_cast<char*>(f.dyn_vbo.mapped) + vbo_off, verts, static_cast<std::size_t>(bytes));
    f.dyn_vbo_offset += aligned;

    const uint32_t ubo_off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {ubo_off, 0, 0, 0, 0, 0};

    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, additive ? sky_plate_add_pipeline_ : sky_plate_alpha_pipeline_);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_plate_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_plate_layout_, 1, 1, &it->second.set, 0, nullptr);
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &f.dyn_vbo.buffer, &vbo_off);
    vkCmdDraw(f.cmd, static_cast<uint32_t>(count), 1, 0, 0);
}

void VulkanRenderer::draw_terrain_main(
    const TerrainUbo& ubo,
    const Mat4& view,
    int base_shade_mode,
    bool wireframe,
    bool draw_trees,
    bool draw_buildings,
    bool draw_poles) {
    if (!main_pass_active_ || terrain_index_count_ == 0) return;

    FrameData& f = frames_[current_frame_];
    const uint32_t ubo_off = alloc_ubo_slice(&ubo, sizeof(ubo));
    const uint32_t dyn[6] = {0, 0, 0, 0, ubo_off, 0};

    VkPipeline pipe = (wireframe && wireframe_supported_) ? terrain_wire_pipeline_ : terrain_main_pipeline_;
    vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, terrain_layout_, 0, 1, &f.ubo_set, 6, dyn);
    vkCmdBindDescriptorSets(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, terrain_layout_, 1, 1, &tex_set_, 0, nullptr);

    TerrainPushConstants pc{};
    std::memcpy(pc.view, view.m.data(), sizeof(pc.view));
    pc.shade_mode = base_shade_mode;
    vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);

    const VkDeviceSize zero_off = 0;
    vkCmdBindVertexBuffers(f.cmd, 0, 1, &terrain_vbo_.buffer, &zero_off);
    vkCmdBindIndexBuffer(f.cmd, terrain_ebo_.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(f.cmd, terrain_index_count_, 1, 0, 0, 0);

    if (draw_trees && tree_vert_count_ > 0) {
        pc.shade_mode = 5;
        vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(f.cmd, 0, 1, &tree_vbo_.buffer, &zero_off);
        vkCmdDraw(f.cmd, tree_vert_count_, 1, 0, 0);
    }
    if (draw_buildings && building_vert_count_ > 0) {
        pc.shade_mode = 6;
        vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(f.cmd, 0, 1, &building_vbo_.buffer, &zero_off);
        vkCmdDraw(f.cmd, building_vert_count_, 1, 0, 0);
    }
    if (draw_poles && pole_vert_count_ > 0) {
        pc.shade_mode = 7;
        vkCmdPushConstants(f.cmd, terrain_layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(f.cmd, 0, 1, &pole_vbo_.buffer, &zero_off);
        vkCmdDraw(f.cmd, pole_vert_count_, 1, 0, 0);
    }
}

void VulkanRenderer::draw_imgui(ImDrawData* draw_data) {
    if (!main_pass_active_ || !draw_data) return;
    ImGui_ImplVulkan_RenderDrawData(draw_data, frames_[current_frame_].cmd);
}

void VulkanRenderer::end_frame_and_present() {
    if (!frame_active_) return;
    FrameData& f = frames_[current_frame_];
    if (main_pass_active_) {
        vkCmdEndRenderPass(f.cmd);
        main_pass_active_ = false;
    }
    vkEndCommandBuffer(f.cmd);

    VkPipelineStageFlags wait_stages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &f.image_available;
    si.pWaitDstStageMask = wait_stages;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &f.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &f.render_finished;

    vkQueueSubmit(graphics_queue_, 1, &si, f.in_flight);

    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &f.render_finished;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &current_image_index_;

    VkResult res = vkQueuePresentKHR(present_queue_, &pi);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR || framebuffer_resized_) {
        recreate_swapchain();
    }

    frame_active_ = false;
    current_frame_ = (current_frame_ + 1) % kMaxFramesInFlight;
}

}  // namespace astro_ui
