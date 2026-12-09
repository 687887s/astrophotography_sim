#include "shaders.hpp"

#include <cstdio>

namespace astro_ui {

GLuint compile_shader(GLenum type, const char* src) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Shader compile error: %s\n", log);
    }
    return shader;
}

GLuint create_program() {
    const char* vs_src = R"(
        #version 330 core
        layout(location = 0) in vec3 aPos;
        layout(location = 1) in vec4 aColor;
        layout(location = 2) in float aSize;
        uniform mat4 uView;
        uniform mat4 uProj;
        uniform int uProjMode;
        uniform float uStereoScale;
        uniform float uAspect;
        out vec4 vColor;
        void main() {
            vec4 pv = uView * vec4(aPos, 1.0);
            if (uProjMode == 0) {
                float d = max(0.001, length(pv.xyz));
                vec3 u = pv.xyz / d;
                gl_ClipDistance[0] = 0.95 - u.z;
                float denom = max(0.05, 1.0 - u.z);
                float sx = (u.x / denom) * uStereoScale / uAspect;
                float sy = (u.y / denom) * uStereoScale;
                float sz = clamp((log2(max(1.0, d)) / 17.0) * 2.0 - 1.0, -0.99, 0.99);
                gl_Position = vec4(sx, sy, sz, 1.0);
            } else {
                gl_ClipDistance[0] = 1.0;
                gl_Position = uProj * pv;
            }
            gl_PointSize = aSize;
            vColor = aColor;
        }
    )";

    const char* fs_src = R"(
        #version 330 core
        in vec4 vColor;
        out vec4 FragColor;
        void main() {
            FragColor = vColor;
        }
    )";

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

GLuint create_cloud_program() {
    const char* vs_src = R"(
        #version 330 core
        layout(location = 0) in vec2 aPos;
        out vec2 vNdc;
        void main() {
            vNdc = aPos;
            gl_Position = vec4(aPos, 0.0, 1.0);
        }
    )";

    const char* fs_src = R"(
        #version 330 core
        in vec2 vNdc;
        uniform mat3 uInvViewRot;
        uniform int uProjMode;
        uniform float uStereoScale;
        uniform float uTanHalfFov;
        uniform float uAspect;
        uniform float uTime;
        uniform float uCloudLow;
        uniform float uCloudMid;
        uniform float uCloudHigh;
        uniform float uSunAltDeg;
        uniform float uMoonAltDeg;
        uniform float uMoonIllum;
        uniform vec3 uLightDir;
        out vec4 FragColor;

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
            vec3 d_world = normalize(uInvViewRot * u_cam);

            if (d_world.y <= 0.002) {
                discard;
            }

            float horizon_fade = smoothstep(0.002, 0.13, d_world.y);

            float hi_cov = clamp(uCloudHigh, 0.0, 1.0);
            float hi_alpha = 0.0;
            if (hi_cov > 0.005) {
                vec2 uv_hi = (d_world.xz / max(d_world.y, 0.06)) * vec2(0.85, 0.42) + vec2(uTime * 0.012, uTime * 0.004);
                float warp = fbm(uv_hi * 2.0);
                float n_hi = fbm(uv_hi * 1.45 + vec2(warp, fbm(uv_hi * 2.2 + 5.3)) * 0.55);
                float hi_th = mix(0.86, 0.28, pow(hi_cov, 0.75));
                hi_alpha = smoothstep(hi_th - 0.15, hi_th + 0.25, n_hi) * mix(0.0, 0.48, hi_cov);
            }

            float lm_cov = clamp(max(uCloudLow, uCloudMid * 0.85), 0.0, 1.0);
            float lm_alpha = 0.0;
            float shade = 0.65;
            float lm_dens = 0.0;
            if (lm_cov > 0.005) {
                vec2 uv_lm = (d_world.xz / max(d_world.y, 0.045)) * 1.05 + vec2(uTime * 0.020, uTime * 0.008);
                float n_base = fbm(uv_lm);
                float n_det = fbm(uv_lm * 2.8 + vec2(3.1, 7.4));
                float f_lm = n_base * 0.76 + n_det * 0.24;
                float lm_th = mix(0.84, 0.22, pow(lm_cov, 0.72));
                lm_dens = smoothstep(lm_th - 0.14, lm_th + 0.20, f_lm);

                vec2 l_off = normalize(uLightDir.xz + vec2(0.001, 0.001)) * 0.07;
                float n_lit = fbm(uv_lm + l_off) * 0.76 + fbm((uv_lm + l_off) * 2.8 + vec2(3.1, 7.4)) * 0.24;
                shade = clamp(0.62 + (f_lm - n_lit) * 3.4, 0.18, 1.15);

                float opacity = mix(0.58, 0.96, clamp(uCloudLow * 0.82 + uCloudMid * 0.42, 0.0, 1.0));
                lm_alpha = lm_dens * opacity;
            }

            float day_k = smoothstep(-4.0, 14.0, uSunAltDeg);
            float twi_k = smoothstep(-15.0, -2.0, uSunAltDeg) * (1.0 - smoothstep(0.0, 10.0, uSunAltDeg));
            float moon_k = smoothstep(-2.0, 20.0, uMoonAltDeg) * uMoonIllum * (1.0 - day_k);

            vec3 base_col = vec3(0.032, 0.042, 0.075) + vec3(0.06, 0.08, 0.12) * moon_k;
            vec3 lit_col = vec3(0.105, 0.135, 0.210) + vec3(0.18, 0.23, 0.32) * moon_k;

            base_col = mix(base_col, vec3(0.18, 0.15, 0.26), twi_k);
            lit_col  = mix(lit_col,  vec3(0.95, 0.48, 0.30), twi_k);

            base_col = mix(base_col, vec3(0.52, 0.58, 0.68), day_k);
            lit_col  = mix(lit_col,  vec3(0.96, 0.97, 0.99), day_k);

            float cos_l = max(0.0, dot(d_world, normalize(uLightDir)));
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

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Cloud shader link error: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

GLuint create_sky_scatter_program() {
    const char* vs_src = R"(
        #version 330 core
        layout(location = 0) in vec2 aPos;
        out vec2 vNdc;
        void main() {
            vNdc = aPos;
            gl_Position = vec4(aPos, 0.0, 1.0);
        }
    )";

    const char* fs_src = R"(
        #version 330 core
        in vec2 vNdc;
        uniform mat3 uInvViewRot;
        uniform int uProjMode;
        uniform float uStereoScale;
        uniform float uTanHalfFov;
        uniform float uAspect;
        uniform vec3 uSunDir;
        uniform float uSunAltDeg;
        uniform vec3 uMoonDir;
        uniform float uMoonAltDeg;
        uniform float uMoonIllum;
        uniform vec3 uBaseSky;
        out vec4 FragColor;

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
            vec3 d_world = normalize(uInvViewRot * u_cam);

            float elev = clamp(d_world.y, -0.25, 1.0);
            float hor_k = pow(1.0 - clamp(elev, 0.0, 1.0), 2.4);

            float day_k = smoothstep(-2.0, 16.0, uSunAltDeg);
            float twi_k = smoothstep(-16.0, -1.0, uSunAltDeg) * (1.0 - smoothstep(1.0, 14.0, uSunAltDeg));
            float moon_k = smoothstep(-2.0, 22.0, uMoonAltDeg) * uMoonIllum * (1.0 - day_k);

            vec3 zenith = uBaseSky;
            vec3 horizon = uBaseSky * vec3(1.15, 1.25, 1.35) + vec3(0.015, 0.025, 0.045) * (0.4 + 0.6 * day_k);
            vec3 sky = mix(zenith, horizon, hor_k);

            float cos_sun = max(0.0, dot(d_world, normalize(uSunDir)));
            float sun_glow = pow(cos_sun, 6.0) * twi_k * 0.55 + pow(cos_sun, 42.0) * max(day_k, twi_k) * 0.45;
            vec3 warm_glow = mix(vec3(0.95, 0.42, 0.16), vec3(1.0, 0.92, 0.72), day_k);
            sky += warm_glow * sun_glow * (0.35 + 0.65 * hor_k);

            float cos_moon = max(0.0, dot(d_world, normalize(uMoonDir)));
            float moon_halo = pow(cos_moon, 12.0) * 0.14 + pow(cos_moon, 96.0) * 0.35;
            sky += vec3(0.38, 0.48, 0.68) * moon_k * (0.04 + moon_halo);

            FragColor = vec4(sky, 1.0);
        }
    )";

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[512];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "Sky scatter shader link error: %s\n", log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

GLuint create_cubemap_blit_program() {
    const char* vs_src = R"(
        #version 330 core
        layout(location = 0) in vec2 aPos;
        out vec2 vNdc;
        void main() {
            vNdc = aPos;
            gl_Position = vec4(aPos, 0.0, 1.0);
        }
    )";

    const char* fs_src = R"(
        #version 330 core
        in vec2 vNdc;
        uniform samplerCube uTerrainCube;
        uniform mat3 uInvViewRot;
        uniform float uStereoScale;
        uniform float uAspect;
        out vec4 FragColor;

        void main() {
            float px = (vNdc.x * uAspect) / uStereoScale;
            float py = vNdc.y / uStereoScale;
            float r2 = px * px + py * py;
            float inv = 1.0 / (1.0 + r2);
            vec3 u_cam = vec3(2.0 * px * inv, 2.0 * py * inv, -(1.0 - r2) * inv);
            vec3 d_world = normalize(uInvViewRot * u_cam);
            vec4 col = texture(uTerrainCube, d_world);
            if (col.a < 0.01) {
                discard;
            }
            FragColor = col;
        }
    )";

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

GLuint create_terrain_program() {
    const char* vs_src = R"(
        #version 330 core
        layout(location = 0) in vec3 aPos;
        layout(location = 1) in vec3 aNormal;
        layout(location = 2) in float aElev;
        uniform mat4 uView;
        uniform mat4 uProj;
        uniform int uProjMode;
        uniform float uStereoScale;
        uniform float uAspect;
        out vec3 vWorldPos;
        out vec3 vNormal;
        out float vElev;
        void main() {
            vec4 pv = uView * vec4(aPos, 1.0);
            if (uProjMode == 0) {
                float d = max(0.001, length(pv.xyz));
                vec3 u = pv.xyz / d;
                gl_ClipDistance[0] = 0.55 - u.z;
                float denom = max(0.20, 1.0 - u.z);
                float sx = (u.x / denom) * uStereoScale / uAspect;
                float sy = (u.y / denom) * uStereoScale;
                float sz = clamp((log2(max(1.0, d)) / 15.5) * 2.0 - 1.0, -0.99, 0.99);
                gl_Position = vec4(sx, sy, sz, 1.0);
            } else {
                gl_ClipDistance[0] = 1.0;
                gl_Position = uProj * pv;
            }
            vWorldPos = aPos;
            vNormal = aNormal;
            vElev = aElev;
        }
    )";

    const char* fs_src = R"(
        #version 330 core
        in vec3 vWorldPos;
        in vec3 vNormal;
        in float vElev;
        uniform int uShadeMode;
        uniform int uEnableFog;
        uniform int uBuildingLights;
        uniform int uStreetLights;
        uniform int uLayerVeg;
        uniform int uLayerRoads;
        uniform int uLayerWater;
        uniform int uLayerBldg;
        uniform int uSeaLevel;
        uniform int uContours;
        uniform float uMinElev;
        uniform float uMaxElev;
        uniform vec3 uSkyColor;
        uniform vec3 uSunDir;
        uniform float uSunAltDeg;
        uniform vec3 uMoonDir;
        uniform float uMoonAltDeg;
        uniform float uMoonIllum;
        uniform int uHasSurface;
        uniform sampler2D uSurfaceTex;
        uniform vec4 uSurfBoundsXZ;
        out vec4 FragColor;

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
            if (cls >= 78.0 && cls <= 85.0) {
                if (uLayerWater == 0) {
                    return mix(vec3(0.28, 0.27, 0.26), vec3(0.38, 0.36, 0.34), detail);
                }
                return mix(vec3(0.04, 0.14, 0.28), vec3(0.08, 0.22, 0.38), detail);
            } else if (cls >= 5.0 && cls <= 15.0) {
                if (uLayerVeg == 0) {
                    return mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
                }
                float canopy = t_noise(vWorldPos.xz * 0.28);
                vec3 forest = mix(vec3(0.07, 0.21, 0.08), vec3(0.19, 0.43, 0.16), canopy * 0.7 + detail * 0.3);
                vec3 cliff = mix(vec3(0.26, 0.25, 0.24), vec3(0.38, 0.36, 0.34), detail);
                return mix(forest, cliff, smoothstep(0.45, 0.72, slope));
            } else if (cls <= 35.0) {
                if (uLayerVeg == 0) {
                    return mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
                }
                vec3 grass = mix(vec3(0.22, 0.36, 0.14), vec3(0.34, 0.46, 0.19), detail);
                vec3 cliff = mix(vec3(0.28, 0.27, 0.25), vec3(0.40, 0.38, 0.36), detail);
                return mix(grass, cliff, smoothstep(0.32, 0.60, slope));
            } else if (cls <= 45.0) {
                if (uLayerVeg == 0) {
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
            if (uSeaLevel == 1) {
                float dist = length(vWorldPos.xz);
                float fog = (uEnableFog == 1) ? clamp(1.0 - exp(-max(0.0, dist - 3000.0) / 14000.0), 0.0, 1.0) : 0.0;
                vec3 sea_col = mix(vec3(0.03, 0.08, 0.16), uSkyColor, fog);
                FragColor = vec4(sea_col, 0.92);
                return;
            }

            vec3 n = normalize(vNormal);
            vec3 sun_d = normalize(uSunDir);
            vec3 moon_d = normalize(uMoonDir);

            float sun_vis = smoothstep(-4.0, 12.0, uSunAltDeg);
            float twi_k = smoothstep(-16.0, -1.0, uSunAltDeg) * (1.0 - sun_vis);
            float golden = smoothstep(18.0, 0.0, uSunAltDeg) * smoothstep(-5.0, 3.0, uSunAltDeg);
            float moon_vis = smoothstep(-2.0, 16.0, uMoonAltDeg) * uMoonIllum * (1.0 - sun_vis * 0.85);

            float ndl_sun = max(0.0, dot(n, sun_d));
            float ndl_moon = max(0.0, dot(n, moon_d));

            vec3 sun_col = mix(vec3(1.0, 0.98, 0.93), vec3(1.0, 0.56, 0.28), golden) * (1.15 * sun_vis);
            vec3 moon_col = vec3(0.32, 0.42, 0.62) * (0.28 + 0.72 * moon_vis) * moon_vis;
            vec3 ambient_col = mix(vec3(0.06, 0.08, 0.13), vec3(0.16, 0.22, 0.34), twi_k)
                             + vec3(0.24, 0.32, 0.44) * sun_vis
                             + vec3(0.05, 0.07, 0.11) * moon_vis;
            vec3 lighting = ambient_col + sun_col * ndl_sun + moon_col * ndl_moon;

            float span = max(50.0, uMaxElev - uMinElev);
            float ht = clamp((vElev - uMinElev) / span, 0.0, 1.0);

            vec3 base_col;
            if (vElev <= 1.0) {
                base_col = vec3(0.04, 0.09, 0.16);
            } else if (ht < 0.5) {
                base_col = mix(vec3(0.08, 0.17, 0.14), vec3(0.20, 0.31, 0.23), ht * 2.0);
            } else {
                base_col = mix(vec3(0.20, 0.31, 0.23), vec3(0.45, 0.48, 0.54), (ht - 0.5) * 2.0);
            }

            vec3 out_col;
            if (uShadeMode == 0) {
                out_col = base_col * lighting;
            } else if (uShadeMode == 4) {
                float slope = 1.0 - clamp(n.y, 0.0, 1.0);
                float n1 = t_noise(vWorldPos.xz * 0.035);
                float n2 = t_noise(vWorldPos.xz * 0.14);
                float detail = n1 * 0.65 + n2 * 0.35;

                vec3 mat_col = base_col;
                float spec_term = 0.0;
                vec3 emissive_col = vec3(0.0);

                if (uHasSurface == 1) {
                    float su = (vWorldPos.x - uSurfBoundsXZ.x) / max(1.0, uSurfBoundsXZ.y - uSurfBoundsXZ.x);
                    float sv = (uSurfBoundsXZ.w - vWorldPos.z) / max(1.0, uSurfBoundsXZ.w - uSurfBoundsXZ.z);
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

                        if (uLayerBldg == 1 && bldg_v > 0.25) {
                            mat_col = mix(mat_col, vec3(0.50, 0.48, 0.46), smoothstep(0.25, 0.60, bldg_v));
                            if (uBuildingLights == 1) {
                                float night_k = smoothstep(-3.0, -12.0, uSunAltDeg);
                                emissive_col += vec3(1.0, 0.80, 0.42) * (night_k * 0.08 * smoothstep(0.35, 0.75, bldg_v));
                            }
                        }

                        if (uLayerWater == 1 && (water_v > 0.20 || (cls0 >= 78.0 && cls0 <= 85.0))) {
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

                        if (uLayerRoads == 1 && road_v > 0.12) {
                            float r_mask = smoothstep(0.12, 0.42, road_v);
                            vec3 road_col = (road_v > 0.70) ? vec3(0.14, 0.14, 0.16) : vec3(0.24, 0.22, 0.20);
                            mat_col = mix(mat_col, road_col, r_mask);
                            spec_term *= (1.0 - r_mask);
                            if (uStreetLights == 1) {
                                float night_k = smoothstep(-3.0, -12.0, uSunAltDeg);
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
            } else if (uShadeMode == 5) {
                vec3 tree_light = max(lighting, vec3(0.15, 0.18, 0.23));
                if (vElev < 0.0) {
                    float bark_t = clamp(-vElev - 1.0, 0.0, 1.0);
                    vec3 bark_col = mix(vec3(0.18, 0.11, 0.06), vec3(0.30, 0.20, 0.12), bark_t);
                    out_col = bark_col * tree_light;
                } else {
                    vec3 tree_col = mix(vec3(0.05, 0.17, 0.07), vec3(0.18, 0.39, 0.13), clamp(vElev, 0.0, 1.0));
                    out_col = tree_col * tree_light;
                }
            } else if (uShadeMode == 6) {
                vec3 bldg_light = max(lighting, vec3(0.15, 0.18, 0.23));
                float night_k = smoothstep(-2.0, -11.0, uSunAltDeg);
                if (vElev < 0.0) {
                    float roof_t = clamp(-vElev - 1.0, 0.0, 1.0);
                    vec3 roof_col = mix(vec3(0.28, 0.28, 0.30), vec3(0.45, 0.35, 0.31), roof_t);
                    out_col = roof_col * bldg_light;
                } else {
                    float wall_t = clamp(vElev, 0.0, 1.0);
                    vec3 wall_col = mix(vec3(0.46, 0.45, 0.43), vec3(0.66, 0.61, 0.54), wall_t);
                    vec3 win_glow = vec3(0.0);
                    if (uBuildingLights == 1) {
                        float win_y = step(0.38, fract(vWorldPos.y * 0.32));
                        float win_x = step(0.42, fract((vWorldPos.x + vWorldPos.z) * 0.34));
                        float win_rnd = step(0.42, t_noise(floor(vWorldPos.xz * 0.34) + floor(vWorldPos.y * 0.32) * 13.7));
                        win_glow = vec3(1.0, 0.80, 0.42) * (night_k * 0.72 * win_y * win_x * win_rnd);
                    }
                    out_col = wall_col * bldg_light + win_glow;
                }
            } else if (uShadeMode == 7) {
                vec3 pole_light = max(lighting, vec3(0.15, 0.18, 0.23));
                if (vElev < 0.0) {
                    out_col = vec3(0.32, 0.33, 0.35) * pole_light;
                } else {
                    float night_k = (uStreetLights == 1) ? smoothstep(-2.0, -10.0, uSunAltDeg) : 0.0;
                    vec3 bulb_base = vec3(0.55, 0.56, 0.58) * pole_light;
                    vec3 bulb_glow = vec3(1.0, 0.82, 0.44) * (night_k * 1.25);
                    out_col = bulb_base + bulb_glow;
                }
            } else if (uShadeMode == 1) {
                out_col = vec3(0.10 + 0.75 * ht, 0.50 * (1.0 - abs(ht - 0.5) * 1.4), 0.75 * (1.0 - ht) + 0.15);
            } else if (uShadeMode == 2) {
                out_col = n * 0.5 + 0.5;
            } else {
                out_col = vec3(0.22, 0.35, 0.30);
            }

            if (uContours == 1 && uShadeMode != 2 && uShadeMode != 5 && uShadeMode != 6 && uShadeMode != 7) {
                float c_val = abs(fract(vElev / 200.0) - 0.5);
                float c_line = 1.0 - smoothstep(0.0, 0.04, c_val);
                out_col = mix(out_col, out_col * 1.35 + vec3(0.05), c_line * 0.45);
            }

            if (uEnableFog == 1 && (uShadeMode == 0 || uShadeMode == 5 || uShadeMode == 6 || uShadeMode == 7)) {
                float dist = length(vWorldPos.xz);
                float fog = clamp(1.0 - exp(-max(0.0, dist - 2500.0) / 11000.0), 0.0, 0.96);
                out_col = mix(out_col, uSkyColor, fog);
            }

            FragColor = vec4(out_col, 1.0);
        }
    )";

    const GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    const GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    const GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

}  // namespace astro_ui
