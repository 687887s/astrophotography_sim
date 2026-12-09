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
uniform vec4 uSunDirAlt;        // xyz + sun_alt_deg
uniform vec4 uMoonDirAlt;       // xyz + moon_alt_deg
uniform vec4 uBaseSkyMoonIllum; // rgb + moon_illum
uniform int uProjMode;          // 0: Stereographic, 1: Perspective
uniform float uStereoScale;
uniform float uTanHalfFov;
uniform float uAspect;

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
        vClipZ = 0.95 - u.z;
        float denom = max(0.05, 1.0 - u.z);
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
        float sz = clamp(log2(max(1.0, d)) / 15.5, 0.005, 0.990);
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

void main() {
    if (vClipZ < 0.0) discard;

    vec3 n = normalize(vNormal);
    float slope = 1.0 - clamp(n.y, 0.0, 1.0);
    float elev_t = clamp((vElev - uSkyColorMinElev.w) / max(1.0, uMaxElev - uSkyColorMinElev.w), 0.0, 1.0);

    vec3 low_col = vec3(0.08, 0.12, 0.09);
    vec3 mid_col = vec3(0.18, 0.19, 0.16);
    vec3 ridge_col = vec3(0.32, 0.30, 0.28);
    vec3 albedo = mix(low_col, mid_col, smoothstep(0.05, 0.55, elev_t));
    albedo = mix(albedo, ridge_col, smoothstep(0.55, 0.95, elev_t) * (0.4 + 0.6 * slope));

    float sun_k = smoothstep(-4.0, 18.0, uSunDirAlt.w);
    float moon_k = smoothstep(-2.0, 22.0, uMoonDirAlt.w) * uMoonIllum * (1.0 - sun_k);

    float ndl_sun = max(0.0, dot(n, normalize(uSunDirAlt.xyz)));
    float ndl_moon = max(0.0, dot(n, normalize(uMoonDirAlt.xyz)));

    vec3 ambient = vec3(0.025, 0.032, 0.048) + vec3(0.12, 0.14, 0.18) * sun_k;
    vec3 sun_light = vec3(1.0, 0.92, 0.80) * ndl_sun * sun_k * 0.95;
    vec3 moon_light = vec3(0.45, 0.55, 0.78) * ndl_moon * moon_k * 0.32;

    vec3 lit = albedo * (ambient + sun_light + moon_light);

    if (uShowContours == 1) {
        float c100 = abs(fract(vElev / 100.0) - 0.5);
        float line = 1.0 - smoothstep(0.0, 0.035, c100);
        lit = mix(lit, vec3(0.28, 0.55, 0.45), line * 0.35);
    }

    if (uEnableFog == 1) {
        float dist = length(vWorldPos);
        float fog_t = 1.0 - exp(-dist / 28000.0);
        lit = mix(lit, uSkyColorMinElev.rgb, clamp(fog_t * 0.82, 0.0, 0.88));
    }

    FragColor = vec4(lit, 1.0);
}
`;
