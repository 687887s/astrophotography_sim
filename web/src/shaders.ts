export const QUAD_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec2 aPos;
out vec2 vNdc;
void main() {
    vNdc = aPos;
    gl_Position = vec4(aPos, 0.9999, 1.0);
}
`;

export const SKY_SCATTER_FRAG = `#version 300 es
precision highp float;
in vec2 vNdc;
out vec4 FragColor;

uniform mat3 uInvRot;
uniform mat3 uHorToEq;
uniform vec4 uSunDirAlt;        // xyz + sun_alt_deg
uniform vec4 uMoonDirAlt;       // xyz + moon_alt_deg
uniform vec4 uBaseSkyMoonIllum; // rgb + moon_illum
uniform int uProjMode;          // 0: Stereographic, 1: Perspective
uniform float uStereoScale;
uniform float uTanHalfFov;
uniform float uAspect;
uniform float uClarity;
uniform int uShowMilkyWay;

float mw_hash(vec2 p) {
    p = fract(p * vec2(127.1, 311.7));
    p += dot(p, p + 34.23);
    return fract(p.x * p.y);
}

float mw_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(mw_hash(i), mw_hash(i + vec2(1.0, 0.0)), u.x),
        mix(mw_hash(i + vec2(0.0, 1.0)), mw_hash(i + vec2(1.0, 1.0)), u.x),
        u.y);
}

float mw_fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    for (int i = 0; i < 4; ++i) {
        v += a * mw_noise(p);
        p = p * 2.07 + vec2(13.7, 29.3);
        a *= 0.5;
    }
    return v;
}

void main() {
    vec3 u_cam;
    if (uProjMode == 0) {
        float px = (vNdc.x * uAspect) / uStereoScale;
        float py = vNdc.y / uStereoScale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * uAspect * uTanHalfFov, vNdc.y * uTanHalfFov, -1.0));
    }
    vec3 d_world = normalize(uInvRot * u_cam);

    float elev = clamp(d_world.y, -0.25, 1.0);
    float hor_k = pow(1.0 - clamp(elev, 0.0, 1.0), 2.4);

    float sun_alt = uSunDirAlt.w;
    float moon_alt = uMoonDirAlt.w;
    float moon_illum = uBaseSkyMoonIllum.w;

    float day_k = smoothstep(-2.0, 16.0, sun_alt);
    float twi_k = smoothstep(-16.0, -1.0, sun_alt) * (1.0 - smoothstep(1.0, 14.0, sun_alt));
    float moon_k = smoothstep(-2.0, 22.0, moon_alt) * moon_illum * (1.0 - day_k);

    vec3 zenith = uBaseSkyMoonIllum.rgb;
    vec3 horizon = zenith * vec3(1.15, 1.25, 1.35) + vec3(0.015, 0.025, 0.045) * (0.4 + 0.6 * day_k);
    vec3 sky = mix(zenith, horizon, hor_k);

    float cos_sun = max(0.0, dot(d_world, normalize(uSunDirAlt.xyz)));
    float sun_glow = pow(cos_sun, 6.0) * twi_k * 0.55 + pow(cos_sun, 42.0) * max(day_k, twi_k) * 0.45;
    vec3 warm_glow = mix(vec3(0.95, 0.42, 0.16), vec3(1.0, 0.92, 0.72), day_k);
    sky += warm_glow * sun_glow * (0.35 + 0.65 * hor_k);

    float cos_moon = max(0.0, dot(d_world, normalize(uMoonDirAlt.xyz)));
    float moon_halo = pow(cos_moon, 12.0) * 0.14 + pow(cos_moon, 96.0) * 0.35;
    sky += vec3(0.38, 0.48, 0.68) * moon_k * (0.04 + moon_halo);

    // Procedural Milky Way band in J2000 Galactic coordinates
    float night_vis = (1.0 - smoothstep(-16.0, -7.0, sun_alt)) * (1.0 - moon_k * 0.72) * smoothstep(-0.02, 0.16, d_world.y) * clamp(uClarity, 0.0, 1.0);
    if (uShowMilkyWay == 1 && night_vis > 0.01) {
        vec3 d_eq = normalize(uHorToEq * d_world);
        vec3 ngp = vec3(-0.867666, -0.198076, 0.455984);
        vec3 gc = vec3(-0.054876, -0.873437, -0.483835);
        vec3 g_east = normalize(cross(ngp, gc));
        float b = asin(clamp(dot(d_eq, ngp), -1.0, 1.0));
        float l = atan(dot(d_eq, g_east), dot(d_eq, gc));
        float band = exp(-pow(b / 0.21, 2.0));
        float core = exp(-pow(l / 0.65, 2.0)) * exp(-pow(b / 0.16, 2.0));
        float n1 = mw_fbm(vec2(l * 2.4, b * 6.5));
        float rift = smoothstep(0.36, 0.66, mw_fbm(vec2(l * 3.8 + 4.1, b * 11.0))) * exp(-pow(b / 0.055, 2.0));
        float mw_int = (band * (0.35 + 0.65 * n1) + core * 0.85) * (1.0 - 0.62 * rift);
        vec3 mw_col = mix(vec3(0.16, 0.22, 0.36), vec3(0.42, 0.36, 0.30), core * 0.65);
        sky += mw_col * mw_int * night_vis * 0.22;
    }

    vec3 x = sky;
    vec3 mapped = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    sky = mix(sky, mapped, 0.65);

    FragColor = vec4(sky, 1.0);
}
`;

export const MOON_DISC_FRAG = `#version 300 es
precision highp float;
in vec2 vNdc;
out vec4 FragColor;

uniform mat3 uInvRot;
uniform vec4 uMoonDirRad;   // xyz + angular_radius_rad
uniform vec4 uSunDirIllum;  // xyz + moon_illum
uniform int uProjMode;
uniform float uStereoScale;
uniform float uTanHalfFov;
uniform float uAspect;
uniform float uAlphaScale;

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
    if (uProjMode == 0) {
        float px = (vNdc.x * uAspect) / uStereoScale;
        float py = vNdc.y / uStereoScale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * uAspect * uTanHalfFov, vNdc.y * uTanHalfFov, -1.0));
    }
    vec3 d_world = normalize(uInvRot * u_cam);

    vec3 m_dir = normalize(uMoonDirRad.xyz);
    float m_rad = max(0.0025, uMoonDirRad.w);
    float cos_ang = clamp(dot(d_world, m_dir), -1.0, 1.0);
    float r_ang = acos(cos_ang);
    if (r_ang > m_rad * 2.4) {
        discard;
    }

    vec3 up_ref = (abs(m_dir.y) < 0.99) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
    vec3 m_right = normalize(cross(up_ref, m_dir));
    vec3 m_up = normalize(cross(m_dir, m_right));

    float halo = exp(-r_ang / (m_rad * 0.72)) * (0.06 + 0.14 * uSunDirIllum.w);
    vec3 halo_col = vec3(0.72, 0.80, 0.96);

    if (r_ang <= m_rad) {
        float lx = dot(d_world, m_right) / m_rad;
        float ly = dot(d_world, m_up) / m_rad;
        float r2_d = clamp(lx * lx + ly * ly, 0.0, 1.0);
        float lz = sqrt(max(0.0, 1.0 - r2_d));
        vec3 n_sph = normalize(m_right * lx + m_up * ly - m_dir * lz);

        vec3 s_dir = normalize(uSunDirIllum.xyz);
        float ndl = dot(n_sph, s_dir);
        float lit = smoothstep(-0.04, 0.09, ndl);

        vec2 tex_uv = vec2(lx, ly) * 3.4 + vec2(1.7, 2.3);
        float maria = m_noise(tex_uv) * 0.65 + m_noise(tex_uv * 2.6) * 0.35;
        vec3 albedo = mix(vec3(0.56, 0.57, 0.60), vec3(0.95, 0.94, 0.91), smoothstep(0.30, 0.72, maria));
        float limb = 0.78 + 0.22 * lz;
        float earthshine = 0.045 * (1.0 - 0.65 * uSunDirIllum.w);
        vec3 disc_col = albedo * limb * (earthshine + lit * 1.10);

        float edge = smoothstep(m_rad, m_rad * 0.88, r_ang);
        vec3 out_rgb = mix(halo_col, disc_col, edge);
        float out_a = clamp(max(edge, halo), 0.0, 1.0) * uAlphaScale;
        FragColor = vec4(out_rgb, out_a);
    } else {
        float a_h = halo * smoothstep(m_rad * 2.4, m_rad, r_ang) * uAlphaScale;
        if (a_h < 0.004) discard;
        FragColor = vec4(halo_col, a_h);
    }
}
`;

export const STAR_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aEqVec;
layout(location = 1) in vec3 aColor;
layout(location = 2) in float aMag;
layout(location = 3) in float aSize;

uniform mat3 uEqToHor;
uniform mat4 uView;
uniform mat4 uProj;
uniform int uProjMode;
uniform float uStereoScale;
uniform float uAspect;
uniform float uNelmLimit;
uniform float uClarity;
uniform float uSkyRadius;
uniform float uDpr;

out vec4 vColor;

void main() {
    if (aMag > uNelmLimit) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        gl_PointSize = 0.0;
        vColor = vec4(0.0);
        return;
    }

    vec3 hor_dir = uEqToHor * aEqVec;
    if (hor_dir.y < -0.05) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        gl_PointSize = 0.0;
        vColor = vec4(0.0);
        return;
    }

    vec3 world_pos = hor_dir * uSkyRadius;
    vec4 pv = uView * vec4(world_pos, 1.0);

    if (uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        if (u.z > 0.95) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            gl_PointSize = 0.0;
            vColor = vec4(0.0);
            return;
        }
        float denom = max(0.05, 1.0 - u.z);
        float sx = (u.x / denom) * uStereoScale / uAspect;
        float sy = (u.y / denom) * uStereoScale;
        gl_Position = vec4(sx, sy, 0.995, 1.0);
    } else {
        gl_Position = uProj * pv;
    }

    float mag_fade = clamp((uNelmLimit - aMag) / 2.2, 0.05, 1.0);
    float alpha = mag_fade * clamp(uClarity, 0.08, 1.0) * smoothstep(-0.04, 0.12, hor_dir.y);
    gl_PointSize = max(1.5, aSize * uDpr * (0.75 + 0.35 * mag_fade));
    vColor = vec4(aColor, alpha);
}
`;

export const STAR_FRAG = `#version 300 es
precision highp float;
in vec4 vColor;
out vec4 FragColor;

void main() {
    if (vColor.a <= 0.01) discard;
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(c, c);
    if (r2 > 1.0) discard;
    float psf = exp(-r2 * 3.2);
    FragColor = vec4(vColor.rgb * (0.85 + 0.65 * psf), vColor.a * psf);
}
`;

export const BASIC_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;

uniform mat4 uView;
uniform mat4 uProj;
uniform int uProjMode;
uniform float uStereoScale;
uniform float uAspect;

out vec4 vColor;
out float vClipZ;

void main() {
    vec4 pv = uView * vec4(aPos, 1.0);
    if (uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        vClipZ = 0.45 - u.z;
        float denom = max(0.25, 1.0 - min(u.z, 0.75));
        float sx = (u.x / denom) * uStereoScale / uAspect;
        float sy = (u.y / denom) * uStereoScale;
        float sz = clamp(log2(max(1.0, d)) / 17.0, 0.005, 0.994);
        gl_Position = vec4(sx, sy, sz, 1.0);
    } else {
        vClipZ = 1.0;
        gl_Position = uProj * pv;
    }
    vColor = aColor;
}
`;

export const BASIC_FRAG = `#version 300 es
precision highp float;
in vec4 vColor;
in float vClipZ;
out vec4 FragColor;

void main() {
    if (vClipZ < 0.0) discard;
    FragColor = vColor;
}
`;

export const EQ_LINE_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aEqVec;

uniform mat3 uEqToHor;
uniform mat4 uView;
uniform mat4 uProj;
uniform int uProjMode;
uniform float uStereoScale;
uniform float uAspect;
uniform float uSkyRadius;

out float vClipZ;
out float vHorY;

void main() {
    vec3 hor_dir = uEqToHor * aEqVec;
    vHorY = hor_dir.y;
    vec4 pv = uView * vec4(hor_dir * uSkyRadius, 1.0);
    if (uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        vClipZ = 0.45 - u.z;
        float denom = max(0.25, 1.0 - min(u.z, 0.75));
        float sx = (u.x / denom) * uStereoScale / uAspect;
        float sy = (u.y / denom) * uStereoScale;
        gl_Position = vec4(sx, sy, 0.994, 1.0);
    } else {
        vClipZ = 1.0;
        gl_Position = uProj * pv;
    }
}
`;

export const EQ_LINE_FRAG = `#version 300 es
precision highp float;
in float vClipZ;
in float vHorY;
out vec4 FragColor;

uniform vec4 uColor;

void main() {
    if (vClipZ < 0.0 || vHorY < -0.05) discard;
    float fade = smoothstep(-0.04, 0.14, vHorY);
    FragColor = vec4(uColor.rgb, uColor.a * fade);
}
`;

export const DSO_FRAG = `#version 300 es
precision highp float;
in vec4 vColor;
out vec4 FragColor;

void main() {
    if (vColor.a <= 0.01) discard;
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float r = length(c);
    if (r > 1.0) discard;
    float ring = exp(-pow((r - 0.62) / 0.18, 2.0));
    FragColor = vec4(vColor.rgb, vColor.a * ring * 0.85);
}
`;

export const CLOUD_FRAG = `#version 300 es
precision highp float;
in vec2 vNdc;
out vec4 FragColor;

uniform mat3 uInvRot;
uniform vec4 uLightDirTime;  // xyz + time_sec
uniform vec4 uCloudParams;   // low, mid, high, sun_alt_deg
uniform vec4 uMoonParams;    // moon_alt_deg, moon_illum, stereo_scale, tan_half_fov
uniform int uProjMode;
uniform float uAspect;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float value_noise2d(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(hash21(i), hash21(i + vec2(1.0, 0.0)), u.x),
        mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), u.x),
        u.y);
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
    float stereo_scale = uMoonParams.z;
    float tan_half_fov = uMoonParams.w;
    vec3 u_cam;
    if (uProjMode == 0) {
        float px = (vNdc.x * uAspect) / stereo_scale;
        float py = vNdc.y / stereo_scale;
        float r2 = px * px + py * py;
        float inv = 1.0 / (1.0 + r2);
        u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    } else {
        u_cam = normalize(vec3(vNdc.x * uAspect * tan_half_fov, vNdc.y * tan_half_fov, -1.0));
    }
    vec3 d_world = normalize(uInvRot * u_cam);
    if (d_world.y <= 0.002) discard;

    float horizon_fade = smoothstep(0.04, 0.18, d_world.y);
    float time_sec = uLightDirTime.w;
    vec3 light_dir = uLightDirTime.xyz;
    float cloud_low = uCloudParams.x;
    float cloud_mid = uCloudParams.y;
    float cloud_high = uCloudParams.z;
    float sun_alt = uCloudParams.w;
    float moon_alt = uMoonParams.x;
    float moon_illum = uMoonParams.y;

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
    lit_col = mix(lit_col, vec3(0.95, 0.48, 0.30), twi_k);

    base_col = mix(base_col, vec3(0.52, 0.58, 0.68), day_k);
    lit_col = mix(lit_col, vec3(0.96, 0.97, 0.99), day_k);

    float cos_l = max(0.0, dot(d_world, normalize(light_dir)));
    float silver = pow(cos_l, 8.0) * (1.0 - lm_dens * 0.55) * (day_k * 0.45 + twi_k * 0.65 + moon_k * 0.35);

    vec3 hi_col = mix(base_col, lit_col, 0.78) + lit_col * silver * 0.6;
    vec3 lm_col = mix(base_col, lit_col, clamp(shade, 0.0, 1.0)) + lit_col * silver;

    float out_alpha = clamp(lm_alpha + hi_alpha * (1.0 - lm_alpha), 0.0, 0.98) * horizon_fade;
    if (out_alpha < 0.005) discard;
    vec3 out_col = (lm_col * lm_alpha + hi_col * hi_alpha * (1.0 - lm_alpha)) / max(lm_alpha + hi_alpha * (1.0 - lm_alpha), 0.001);
    FragColor = vec4(out_col, out_alpha);
}
`;

export const TERRAIN_CUBEMAP_BLIT_FRAG = `#version 300 es
precision highp float;
in vec2 vNdc;
out vec4 FragColor;

uniform samplerCube uTerrainCube;
uniform mat3 uInvRot;
uniform float uStereoScale;
uniform float uAspect;

void main() {
    float px = (vNdc.x * uAspect) / uStereoScale;
    float py = vNdc.y / uStereoScale;
    float r2 = px * px + py * py;
    float inv = 1.0 / (1.0 + r2);
    vec3 u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
    vec3 d_world = normalize(uInvRot * u_cam);

    vec4 col = texture(uTerrainCube, d_world);
    if (col.a < 0.01) discard;
    FragColor = col;
}
`;

export const TERRAIN_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec4 aPosElev;
layout(location = 1) in vec3 aNormal;

uniform mat4 uView;
uniform mat4 uProj;
uniform int uProjMode;
uniform float uStereoScale;
uniform float uAspect;

out vec3 vWorldPos;
out vec3 vNormal;
out float vElev;
out float vClipZ;

void main() {
    vec3 pos = aPosElev.xyz;
    vec4 pv = uView * vec4(pos, 1.0);
    if (uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        vClipZ = 0.55 - u.z;
        float denom = max(0.20, 1.0 - u.z);
        float sx = (u.x / denom) * uStereoScale / uAspect;
        float sy = (u.y / denom) * uStereoScale;
        float sz = clamp(log2(max(1.0, d)) / 15.5, 0.005, 0.990) * 2.0 - 1.0;
        gl_Position = vec4(sx, sy, sz, 1.0);
    } else {
        vClipZ = 1.0;
        gl_Position = uProj * pv;
    }
    vWorldPos = pos;
    vNormal = aNormal;
    vElev = aPosElev.w;
}
`;

export const TERRAIN_FRAG = `#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec3 vNormal;
in float vElev;
in float vClipZ;
out vec4 FragColor;

uniform vec4 uSkyColorMinElev;
uniform vec4 uSunDirAlt;
uniform vec4 uMoonDirAlt;
uniform float uMaxElev;
uniform float uMoonIllum;
uniform int uShowContours;
uniform int uEnableFog;
uniform int uSeaLevelMode;
uniform int uShadeMode;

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

void main() {
    if (vClipZ < 0.0) discard;

    if (uSeaLevelMode == 1) {
        float dist = length(vWorldPos.xz);
        float fog = (uEnableFog == 1) ? clamp(1.0 - exp(-max(0.0, dist - 3000.0) / 14000.0), 0.0, 1.0) : 0.0;
        vec3 sea_col = mix(vec3(0.03, 0.08, 0.16), uSkyColorMinElev.rgb, fog);
        FragColor = vec4(sea_col, 0.92);
        return;
    }

    vec3 n = normalize(vNormal);
    vec3 sun_d = normalize(uSunDirAlt.xyz);
    vec3 moon_d = normalize(uMoonDirAlt.xyz);
    float sun_alt = uSunDirAlt.w;
    float moon_alt = uMoonDirAlt.w;

    float sun_vis = smoothstep(-4.0, 12.0, sun_alt);
    float twi_k = smoothstep(-16.0, -1.0, sun_alt) * (1.0 - sun_vis);
    float golden = smoothstep(18.0, 0.0, sun_alt) * smoothstep(-5.0, 3.0, sun_alt);
    float moon_vis = smoothstep(-2.0, 16.0, moon_alt) * uMoonIllum * (1.0 - sun_vis * 0.85);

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

    float span = max(50.0, uMaxElev - uSkyColorMinElev.w);
    float ht = clamp((vElev - uSkyColorMinElev.w) / span, 0.0, 1.0);
    float slope = 1.0 - clamp(n.y, 0.0, 1.0);
    float n1 = t_noise(vWorldPos.xz * 0.035);
    float n2 = t_noise(vWorldPos.xz * 0.14);
    float detail = n1 * 0.65 + n2 * 0.35;

    vec3 out_col;
    if (vElev <= 1.0 && uShadeMode == 0) {
        out_col = vec3(0.04, 0.09, 0.16) * lighting;
    } else if (uShadeMode == 0) {
        vec3 c0 = (ht < 0.5)
            ? mix(vec3(0.08, 0.17, 0.14), vec3(0.20, 0.31, 0.23), ht * 2.0)
            : mix(vec3(0.20, 0.31, 0.23), vec3(0.45, 0.48, 0.54), (ht - 0.5) * 2.0);
        out_col = c0 * lighting;
    } else if (uShadeMode == 1) {
        out_col = vec3(0.10 + 0.75 * ht, 0.50 * (1.0 - abs(ht - 0.5) * 1.4), 0.75 * (1.0 - ht) + 0.15);
    } else if (uShadeMode == 2) {
        out_col = n * 0.5 + 0.5;
    } else if (uShadeMode == 3) {
        out_col = vec3(0.22, 0.35, 0.30) * lighting;
    } else {
        float canopy = t_noise(vWorldPos.xz * 0.28);
        vec3 forest = mix(vec3(0.07, 0.21, 0.08), vec3(0.19, 0.43, 0.16), canopy * 0.7 + detail * 0.3);
        vec3 grass = mix(vec3(0.22, 0.36, 0.14), vec3(0.34, 0.46, 0.19), detail);
        vec3 cliff = mix(vec3(0.26, 0.25, 0.24), vec3(0.42, 0.40, 0.38), detail);
        vec3 veg = mix(forest, grass, smoothstep(0.45, 0.85, ht));
        vec3 base_col = mix(veg, cliff, smoothstep(0.35, 0.68, slope));
        out_col = base_col * lighting;
    }

    if (uShowContours == 1) {
        float c_val = abs(fract(vElev / 200.0) - 0.5);
        float c_line = 1.0 - smoothstep(0.0, 0.04, c_val);
        out_col = mix(out_col, out_col * 1.35 + vec3(0.05), c_line * 0.45);
    }

    if (uEnableFog == 1) {
        float dist = length(vWorldPos.xz);
        float fog = clamp(1.0 - exp(-max(0.0, dist - 2500.0) / 11000.0), 0.0, 0.96);
        out_col = mix(out_col, uSkyColorMinElev.rgb, fog);
    }

    vec3 mapped_col = clamp((out_col * (2.51 * out_col + 0.03)) / (out_col * (2.43 * out_col + 0.59) + 0.14), 0.0, 1.0);
    out_col = mix(out_col, mapped_col, 0.45);

    FragColor = vec4(out_col, 1.0);
}
`;

export const CUSTOM_PLATE_VERT = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aEqVec;
layout(location = 1) in vec2 aUv;

uniform mat3 uEqToHor;
uniform mat4 uView;
uniform mat4 uProj;
uniform int uProjMode;
uniform float uStereoScale;
uniform float uAspect;
uniform float uSkyRadius;

out vec2 vUv;
out float vClipZ;

void main() {
    vec3 hor_dir = uEqToHor * aEqVec;
    vec4 pv = uView * vec4(hor_dir * uSkyRadius, 1.0);
    if (uProjMode == 0) {
        float d = max(0.001, length(pv.xyz));
        vec3 u = pv.xyz / d;
        vClipZ = 0.60 - u.z;
        float denom = max(0.20, 1.0 - min(u.z, 0.80));
        float sx = (u.x / denom) * uStereoScale / uAspect;
        float sy = (u.y / denom) * uStereoScale;
        gl_Position = vec4(sx, sy, 0.993, 1.0);
    } else {
        vClipZ = 1.0;
        gl_Position = uProj * pv;
    }
    vUv = aUv;
}
`;

export const CUSTOM_PLATE_FRAG = `#version 300 es
precision highp float;
in vec2 vUv;
in float vClipZ;
out vec4 FragColor;

uniform sampler2D uPlateTex;
uniform float uAlpha;

void main() {
    if (vClipZ < 0.0) discard;
    vec4 c = texture(uPlateTex, vUv);
    FragColor = vec4(c.rgb, c.a * uAlpha);
}
`;
