#include "catalog_ephemeris.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "math_gl.hpp"

namespace astro_ui {

bool load_hyg_catalog(const std::filesystem::path& path, std::vector<HygStar>& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[4]{};
    uint32_t ver = 0, cnt = 0;
    ifs.read(magic, 4);
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    ifs.read(reinterpret_cast<char*>(&cnt), sizeof(cnt));
    if (!ifs.good() || std::memcmp(magic, "HYG1", 4) != 0 || ver != 1 || cnt == 0 || cnt > 2000000) {
        return false;
    }
#pragma pack(push, 1)
    struct Rec {
        char name[16];
        float ra_hours;
        float dec_deg;
        float mag;
        float bv;
        uint32_t hip;
    };
#pragma pack(pop)
    std::vector<Rec> recs(cnt);
    ifs.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(cnt * sizeof(Rec)));
    if (!ifs.good()) return false;
    out.clear();
    out.reserve(cnt);
    for (const Rec& r : recs) {
        HygStar s;
        s.name = std::string(r.name, strnlen(r.name, sizeof(r.name)));
        s.eq = {r.ra_hours, r.dec_deg};
        s.mag = r.mag;
        s.bv = r.bv;
        s.hip = r.hip;
        eq_to_unit_vec(r.ra_hours, r.dec_deg, s.ux, s.uy, s.uz);
        out.push_back(std::move(s));
    }
    return true;
}

bool load_openngc_catalog(const std::filesystem::path& path, std::vector<OpenNgcDso>& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[4]{};
    uint32_t ver = 0, cnt = 0;
    ifs.read(magic, 4);
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    ifs.read(reinterpret_cast<char*>(&cnt), sizeof(cnt));
    const bool is_v1 = (std::memcmp(magic, "DSO1", 4) == 0 && ver == 1);
    const bool is_v2 = (std::memcmp(magic, "DSO2", 4) == 0 && ver == 2);
    if (!ifs.good() || (!is_v1 && !is_v2) || cnt == 0 || cnt > 200000) {
        return false;
    }
    out.clear();
    out.reserve(cnt);
    if (is_v1) {
#pragma pack(push, 1)
        struct Rec1 {
            char id[16];
            char name[40];
            char type[24];
            float ra_hours;
            float dec_deg;
            float mag;
            float size_arcmin;
        };
#pragma pack(pop)
        std::vector<Rec1> recs(cnt);
        ifs.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(cnt * sizeof(Rec1)));
        if (!ifs.good()) return false;
        for (const Rec1& r : recs) {
            OpenNgcDso d;
            d.id = std::string(r.id, strnlen(r.id, sizeof(r.id)));
            d.name = std::string(r.name, strnlen(r.name, sizeof(r.name)));
            d.type = std::string(r.type, strnlen(r.type, sizeof(r.type)));
            d.eq = {r.ra_hours, r.dec_deg};
            d.mag = r.mag;
            d.size_arcmin = r.size_arcmin;
            d.min_ax_arcmin = r.size_arcmin * 0.65f;
            d.pos_ang_deg = -1.0f;
            if ((d.mag > 20.0f || d.mag < -5.0f) && d.size_arcmin >= 12.0f) {
                d.mag = std::clamp(11.5f - 2.2f * std::log2(d.size_arcmin / 12.0f), 4.5f, 11.5f);
            }
            eq_to_unit_vec(r.ra_hours, r.dec_deg, d.ux, d.uy, d.uz);
            out.push_back(std::move(d));
        }
    } else {
#pragma pack(push, 1)
        struct Rec2 {
            char id[16];
            char name[40];
            char type[24];
            float ra_hours;
            float dec_deg;
            float mag;
            float size_arcmin;
            float min_ax_arcmin;
            float pos_ang_deg;
        };
#pragma pack(pop)
        std::vector<Rec2> recs(cnt);
        ifs.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(cnt * sizeof(Rec2)));
        if (!ifs.good()) return false;
        for (const Rec2& r : recs) {
            OpenNgcDso d;
            d.id = std::string(r.id, strnlen(r.id, sizeof(r.id)));
            d.name = std::string(r.name, strnlen(r.name, sizeof(r.name)));
            d.type = std::string(r.type, strnlen(r.type, sizeof(r.type)));
            d.eq = {r.ra_hours, r.dec_deg};
            d.mag = r.mag;
            d.size_arcmin = r.size_arcmin;
            d.min_ax_arcmin = (r.min_ax_arcmin > 0.0f) ? r.min_ax_arcmin : (r.size_arcmin * 0.72f);
            d.pos_ang_deg = r.pos_ang_deg;
            if ((d.mag > 20.0f || d.mag < -5.0f) && d.size_arcmin >= 12.0f) {
                d.mag = std::clamp(11.5f - 2.2f * std::log2(d.size_arcmin / 12.0f), 4.5f, 11.5f);
            }
            eq_to_unit_vec(r.ra_hours, r.dec_deg, d.ux, d.uy, d.uz);
            out.push_back(std::move(d));
        }
    }
    return true;
}

namespace {

struct PlanetElem {
    const char* id;
    const char* name;
    double a, da, e, de, I, dI, L, dL, wbar, dwbar, node, dnode;
    float H_mag, r, g, b;
    double radius_km;
    double pole_ra_deg;
    double pole_dec_deg;
    float oblateness;
    bool has_rings;
};

struct MoonElem {
    const char* id;
    const char* name;
    double a_km;
    double period_d;  // 負值代表逆行衛星 (如海衛一 Triton)
    double ecc;
    double inc_deg;
    double node_deg;
    double argp_deg;
    double m0_deg;
    float mag;
    float r, g, b;
};

static const PlanetElem kEarthElem = {
    "Earth", "Earth", 1.00000261, 0.00000562, 0.01671123, -0.00004392, -0.00001531, -0.01294668,
    100.46457166, 35999.37244981, 102.93768193, 0.32327364, 0.0, 0.0, 0.0f, 1, 1, 1,
    6378.137, 0.0, 90.0, 0.00335f, false};

static const PlanetElem kPlanets[] = {
    {"Mercury", "Mercury (水星)", 0.38709927, 0.00000037, 0.20563593, 0.00001906, 7.00497902, -0.00594749, 252.25032350, 149472.67411175, 77.45779628, 0.16047689, 48.33076593, -0.12534081, -0.42f, 0.78f, 0.75f, 0.72f, 2439.7, 281.01, 61.45, 0.0f, false},
    {"Venus",   "Venus (金星)",   0.72333566, 0.00000390, 0.00677672, -0.00004107, 3.39467605, -0.00078890, 181.97909950, 58517.81538729, 131.60246718, 0.00268329, 76.67984255, -0.27769418, -4.40f, 1.00f, 0.96f, 0.84f, 6051.8, 272.76, 67.16, 0.0f, false},
    {"Mars",    "Mars (火星)",    1.52371034, 0.00001847, 0.09339410, 0.00007882, 1.84969142, -0.00813131, -4.55343205, 19140.30268499, -23.94362959, 0.44441088, 49.55953891, -0.29257343, -1.52f, 1.00f, 0.56f, 0.36f, 3396.2, 317.681, 52.887, 0.0059f, false},
    {"Jupiter", "Jupiter (木星)", 5.20288700, -0.00011607, 0.04838624, -0.00013253, 1.30439695, -0.00183714, 34.39644051, 3034.74612775, 14.72847983, 0.21252668, 100.47390909, 0.20469106, -9.40f, 0.96f, 0.88f, 0.72f, 71492.0, 268.057, 64.495, 0.0649f, false},
    {"Saturn",  "Saturn (土星)",  9.53667594, -0.00125060, 0.05386179, -0.00050991, 2.48599187, 0.00193609, 49.95424423, 1222.49362201, 92.59887831, -0.41897216, 113.66242448, -0.28867794, -8.88f, 0.95f, 0.84f, 0.60f, 60268.0, 40.589, 83.537, 0.0980f, true},
    {"Uranus",  "Uranus (天王星)", 19.18916464, -0.00196176, 0.04725744, -0.00004397, 0.77263783, -0.00242939, 313.23810451, 428.48202785, 170.95427630, 0.40805281, 74.01692503, 0.04240589, -7.19f, 0.65f, 0.92f, 0.95f, 25559.0, 257.311, -15.175, 0.0229f, false},
    {"Neptune", "Neptune (海王星)", 30.06992276, 0.00026291, 0.00859048, 0.00005105, 1.77004347, 0.00035372, -55.12002969, 218.45945325, 44.96476227, -0.32241464, 131.78422574, -0.00508664, -6.87f, 0.42f, 0.64f, 1.00f, 24764.0, 299.360, 43.460, 0.0171f, false},
};

static const MoonElem kMarsMoons[] = {
    {"Phobos", "Phobos (火衛一)",  9376.0, 0.318910, 0.0151, 1.093,  47.0, 150.0,  92.0, 11.8f, 0.92f, 0.74f, 0.65f},
    {"Deimos", "Deimos (火衛二)", 23463.0, 1.262441, 0.0003, 0.930,  79.0, 260.0, 205.0, 12.9f, 0.90f, 0.80f, 0.72f},
};
static const MoonElem kJupiterMoons[] = {
    {"Io",       "Io (木衛一)",        421700.0,  1.769138, 0.0041, 0.050,  43.9,  84.1, 106.1, 5.0f, 1.00f, 0.90f, 0.55f},
    {"Europa",   "Europa (木衛二)",    671034.0,  3.551181, 0.0094, 0.470, 219.1,  88.9, 171.0, 5.3f, 0.94f, 0.95f, 0.98f},
    {"Ganymede", "Ganymede (木衛三)", 1070412.0,  7.154553, 0.0013, 0.204,  63.6, 192.4, 317.5, 4.6f, 0.92f, 0.89f, 0.80f},
    {"Callisto", "Callisto (木衛四)", 1882709.0, 16.689018, 0.0074, 0.192, 298.8,  52.6, 181.4, 5.7f, 0.82f, 0.80f, 0.76f},
};
static const MoonElem kSaturnMoons[] = {
    {"Mimas",     "Mimas (土衛一)",      185539.0,  0.942422, 0.0196,  1.574, 173.0, 332.5,  14.0, 12.9f, 0.90f, 0.92f, 0.95f},
    {"Enceladus", "Enceladus (土衛二)",  237948.0,  1.370218, 0.0047,  0.009, 342.0, 120.0, 199.0, 11.7f, 0.96f, 0.98f, 1.00f},
    {"Tethys",    "Tethys (土衛三)",     294619.0,  1.887802, 0.0001,  1.091, 259.8,  45.2,   9.0, 10.2f, 0.94f, 0.94f, 0.92f},
    {"Dione",     "Dione (土衛四)",      377396.0,  2.736915, 0.0022,  0.028, 169.0, 284.0,  95.0, 10.4f, 0.93f, 0.92f, 0.89f},
    {"Rhea",      "Rhea (土衛五)",       527108.0,  4.518212, 0.0013,  0.345, 351.0, 241.0, 235.0,  9.7f, 0.92f, 0.90f, 0.86f},
    {"Titan",     "Titan (土衛六)",     1221870.0, 15.945421, 0.0288,  0.348,  28.1, 180.5, 163.3,  8.3f, 0.98f, 0.78f, 0.45f},
    {"Hyperion",  "Hyperion (土衛七)",  1481009.0, 21.276609, 0.1230,  0.430,  65.0,  95.0, 248.0, 14.2f, 0.86f, 0.80f, 0.72f},
    {"Iapetus",   "Iapetus (土衛八)",   3560820.0, 79.321500, 0.0286, 15.470,  81.1, 271.6,  87.0, 11.0f, 0.88f, 0.84f, 0.76f},
};
static const MoonElem kUranusMoons[] = {
    {"Miranda", "Miranda (天衛五)", 129390.0,  1.413479, 0.0013, 4.232, 326.4,  68.3, 311.3, 15.8f, 0.82f, 0.88f, 0.92f},
    {"Ariel",   "Ariel (天衛一)",   191020.0,  2.520379, 0.0012, 0.260,  22.4, 115.3, 156.2, 14.4f, 0.86f, 0.92f, 0.96f},
    {"Umbriel", "Umbriel (天衛二)", 266300.0,  4.144177, 0.0039, 0.128,  33.5,  84.7,  12.1, 15.0f, 0.74f, 0.80f, 0.86f},
    {"Titania", "Titania (天衛三)", 435910.0,  8.705872, 0.0011, 0.340,  99.8, 284.4,  24.6, 13.9f, 0.88f, 0.90f, 0.94f},
    {"Oberon",  "Oberon (天衛四)",  583520.0, 13.463239, 0.0014, 0.058, 279.8, 104.4, 283.1, 14.1f, 0.84f, 0.86f, 0.90f},
};
static const MoonElem kNeptuneMoons[] = {
    {"Triton", "Triton (海衛一)", 354759.0, -5.876854, 0.000016, 23.1, 177.6, 220.4, 264.0, 13.5f, 0.84f, 0.90f, 0.98f},
};

void helio_ecl_pos(const PlanetElem& el, double T, double& xe, double& ye, double& ze, double& r_au) {
    const double a = el.a + el.da * T;
    const double e = std::clamp(el.e + el.de * T, 0.0, 0.95);
    const double I = (el.I + el.dI * T) * kDegToRad;
    const double L = (el.L + el.dL * T) * kDegToRad;
    const double wbar = (el.wbar + el.dwbar * T) * kDegToRad;
    const double node = (el.node + el.dnode * T) * kDegToRad;
    const double w = wbar - node;
    double M = std::fmod(L - wbar, 2.0 * 3.14159265358979323846);
    if (M > 3.14159265358979323846) M -= 2.0 * 3.14159265358979323846;
    if (M < -3.14159265358979323846) M += 2.0 * 3.14159265358979323846;
    double E = M + e * std::sin(M);
    for (int it = 0; it < 5; ++it) {
        const double dE = (E - e * std::sin(E) - M) / (1.0 - e * std::cos(E));
        E -= dE;
    }
    const double xp = a * (std::cos(E) - e);
    const double yp = a * std::sqrt(std::max(0.0, 1.0 - e * e)) * std::sin(E);
    const double cw = std::cos(w), sw = std::sin(w);
    const double co = std::cos(node), so = std::sin(node);
    const double cI = std::cos(I), sI = std::sin(I);
    xe = (cw * co - sw * so * cI) * xp + (-sw * co - cw * so * cI) * yp;
    ye = (cw * so + sw * co * cI) * xp + (-sw * so + cw * co * cI) * yp;
    ze = (sw * sI) * xp + (cw * sI) * yp;
    r_au = std::sqrt(xe * xe + ye * ye + ze * ze);
}

star_core::EquatorialCoord eval_moon_eq(
    const MoonElem& m,
    double xeq, double yeq, double zeq,
    double pole_ra_deg, double pole_dec_deg,
    double M_rad,
    double& out_dist_au) {
    constexpr double kAuKm = 149597870.7;
    const double a0 = pole_ra_deg * kDegToRad;
    const double d0 = pole_dec_deg * kDegToRad;
    const double nx = std::cos(d0) * std::cos(a0);
    const double ny = std::cos(d0) * std::sin(a0);
    const double nz = std::sin(d0);
    const double ux = -std::sin(a0);
    const double uy = std::cos(a0);
    const double uz = 0.0;
    const double vx = ny * uz - nz * uy;
    const double vy = nz * ux - nx * uz;
    const double vz = nx * uy - ny * ux;

    double E = M_rad + m.ecc * std::sin(M_rad);
    for (int it = 0; it < 4; ++it) {
        E -= (E - m.ecc * std::sin(E) - M_rad) / (1.0 - m.ecc * std::cos(E));
    }
    const double xp = m.a_km * (std::cos(E) - m.ecc);
    const double yp = m.a_km * std::sqrt(std::max(0.0, 1.0 - m.ecc * m.ecc)) * std::sin(E);

    const double cw = std::cos(m.argp_deg * kDegToRad);
    const double sw = std::sin(m.argp_deg * kDegToRad);
    const double co = std::cos(m.node_deg * kDegToRad);
    const double so = std::sin(m.node_deg * kDegToRad);
    const double ci = std::cos(m.inc_deg * kDegToRad);
    const double si = std::sin(m.inc_deg * kDegToRad);

    const double px_loc = (cw * co - sw * so * ci) * xp + (-sw * co - cw * so * ci) * yp;
    const double py_loc = (cw * so + sw * co * ci) * xp + (-sw * so + cw * co * ci) * yp;
    const double pz_loc = (sw * si) * xp + (cw * si) * yp;

    const double mx_eq = xeq + (px_loc * ux + py_loc * vx + pz_loc * nx) / kAuKm;
    const double my_eq = yeq + (px_loc * uy + py_loc * vy + pz_loc * ny) / kAuKm;
    const double mz_eq = zeq + (px_loc * uz + py_loc * vz + pz_loc * nz) / kAuKm;

    double m_ra = std::atan2(my_eq, mx_eq) * (12.0 / 3.14159265358979323846);
    if (m_ra < 0.0) m_ra += 24.0;
    const double m_dec = std::clamp(
        std::atan2(mz_eq, std::sqrt(mx_eq * mx_eq + my_eq * my_eq)) * (180.0 / 3.14159265358979323846),
        -89.9, 89.9);
    out_dist_au = std::sqrt(mx_eq * mx_eq + my_eq * my_eq + mz_eq * mz_eq);
    return {m_ra, m_dec};
}

}  // namespace

std::vector<SolarSystemBody> compute_solar_system_bodies(double jd, bool include_moons) {
    const double T = (jd - 2451545.0) / 36525.0;
    double ex = 0, ey = 0, ez = 0, er = 1.0;
    helio_ecl_pos(kEarthElem, T, ex, ey, ez, er);
    constexpr double kEpsRad = 23.43928 * (3.14159265358979323846 / 180.0);
    const double ce = std::cos(kEpsRad), se = std::sin(kEpsRad);

    std::vector<SolarSystemBody> out;
    out.reserve(28);
    struct PlanetState3D {
        bool valid = false;
        double xeq = 0.0, yeq = 0.0, zeq = 0.0;
        double dist_au = 1.0;
        double pole_ra = 0.0, pole_dec = 90.0;
    };
    PlanetState3D p_mars{}, p_jup{}, p_sat{}, p_ura{}, p_nep{};

    for (const PlanetElem& p : kPlanets) {
        double px = 0, py = 0, pz = 0, pr = 1.0;
        helio_ecl_pos(p, T, px, py, pz, pr);
        const double dx = px - ex;
        const double dy = py - ey;
        const double dz = pz - ez;
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        const double xeq = dx;
        const double yeq = dy * ce - dz * se;
        const double zeq = dy * se + dz * ce;
        double ra_h = std::atan2(yeq, xeq) * (12.0 / 3.14159265358979323846);
        if (ra_h < 0.0) ra_h += 24.0;
        const double dec_d = std::atan2(zeq, std::sqrt(xeq * xeq + yeq * yeq)) * (180.0 / 3.14159265358979323846);

        const double cos_ph = std::clamp((pr * pr + dist * dist - er * er) / std::max(1e-6, 2.0 * pr * dist), -1.0, 1.0);
        const double ph_deg = std::acos(cos_ph) * (180.0 / 3.14159265358979323846);
        const float vmag = p.H_mag + 5.0f * static_cast<float>(std::log10(std::max(0.05, pr * dist))) + 0.015f * static_cast<float>(ph_deg);

        SolarSystemBody sb;
        sb.id = p.id;
        sb.name = p.name;
        sb.type = "Planet";
        sb.eq = {ra_h, dec_d};
        sb.dist_au = dist;
        sb.mag = vmag;
        sb.r = p.r;
        sb.g = p.g;
        sb.b = p.b;
        sb.pt_scale = 1.25f;
        sb.radius_km = p.radius_km;
        sb.pole_ra_deg = p.pole_ra_deg;
        sb.pole_dec_deg = p.pole_dec_deg;
        sb.oblateness = p.oblateness;
        sb.has_rings = p.has_rings;
        out.push_back(sb);

        const PlanetState3D st3d{true, xeq, yeq, zeq, dist, p.pole_ra_deg, p.pole_dec_deg};
        if (std::strcmp(p.id, "Mars") == 0) p_mars = st3d;
        else if (std::strcmp(p.id, "Jupiter") == 0) p_jup = st3d;
        else if (std::strcmp(p.id, "Saturn") == 0) p_sat = st3d;
        else if (std::strcmp(p.id, "Uranus") == 0) p_ura = st3d;
        else if (std::strcmp(p.id, "Neptune") == 0) p_nep = st3d;
    }

    if (include_moons) {
        constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
        auto emit_moons = [&](const PlanetState3D& ps, const MoonElem* moons, std::size_t count) {
            if (!ps.valid) return;
            const double light_time_days = (ps.dist_au * 499.00478) / 86400.0;
            const double dt_days = (jd - 2451545.0) - light_time_days;
            for (std::size_t i = 0; i < count; ++i) {
                const MoonElem& m = moons[i];
                const double n_rad_d = kTwoPi / m.period_d;
                double M = std::fmod(m.m0_deg * kDegToRad + n_rad_d * dt_days, kTwoPi);
                if (M < 0.0) M += kTwoPi;
                double m_dist = ps.dist_au;
                const auto eq = eval_moon_eq(m, ps.xeq, ps.yeq, ps.zeq, ps.pole_ra, ps.pole_dec, M, m_dist);
                out.push_back({m.id, m.name, "Planetary Moon", eq, m_dist, m.mag, m.r, m.g, m.b, 0.78f});
            }
        };

        emit_moons(p_mars, kMarsMoons,    std::size(kMarsMoons));
        emit_moons(p_jup,  kJupiterMoons, std::size(kJupiterMoons));
        emit_moons(p_sat,  kSaturnMoons,  std::size(kSaturnMoons));
        emit_moons(p_ura,  kUranusMoons,  std::size(kUranusMoons));
        emit_moons(p_nep,  kNeptuneMoons, std::size(kNeptuneMoons));
    }
    return out;
}

std::vector<MoonOrbitLoop> compute_moon_orbit_loops(const std::string& parent_id, double jd, int segments) {
    std::vector<MoonOrbitLoop> loops;
    const PlanetElem* pe = nullptr;
    const MoonElem* moons = nullptr;
    std::size_t count = 0;
    if (parent_id == "Mars") { pe = &kPlanets[2]; moons = kMarsMoons; count = std::size(kMarsMoons); }
    else if (parent_id == "Jupiter") { pe = &kPlanets[3]; moons = kJupiterMoons; count = std::size(kJupiterMoons); }
    else if (parent_id == "Saturn") { pe = &kPlanets[4]; moons = kSaturnMoons; count = std::size(kSaturnMoons); }
    else if (parent_id == "Uranus") { pe = &kPlanets[5]; moons = kUranusMoons; count = std::size(kUranusMoons); }
    else if (parent_id == "Neptune") { pe = &kPlanets[6]; moons = kNeptuneMoons; count = std::size(kNeptuneMoons); }
    else return loops;

    const double T = (jd - 2451545.0) / 36525.0;
    double ex = 0, ey = 0, ez = 0, er = 1.0;
    helio_ecl_pos(kEarthElem, T, ex, ey, ez, er);
    double px = 0, py = 0, pz = 0, pr = 1.0;
    helio_ecl_pos(*pe, T, px, py, pz, pr);
    constexpr double kEpsRad = 23.43928 * (3.14159265358979323846 / 180.0);
    const double ce = std::cos(kEpsRad), se = std::sin(kEpsRad);
    const double dx = px - ex, dy = py - ey, dz = pz - ez;
    const double xeq = dx;
    const double yeq = dy * ce - dz * se;
    const double zeq = dy * se + dz * ce;

    const int n_seg = std::clamp(segments, 16, 128);
    constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
    loops.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        MoonOrbitLoop lp;
        lp.moon_id = moons[i].id;
        lp.parent_id = parent_id;
        lp.eq_pts.reserve(static_cast<std::size_t>(n_seg) + 1);
        for (int s = 0; s <= n_seg; ++s) {
            const double M = (static_cast<double>(s) / n_seg) * kTwoPi;
            double dummy_dist = 0.0;
            lp.eq_pts.push_back(eval_moon_eq(moons[i], xeq, yeq, zeq, pe->pole_ra_deg, pe->pole_dec_deg, M, dummy_dist));
        }
        loops.push_back(std::move(lp));
    }
    return loops;
}

bool load_satellites_bin(const std::filesystem::path& path, std::vector<SatElement>& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    char magic[4]{};
    uint32_t ver = 0, cnt = 0;
    ifs.read(magic, 4);
    ifs.read(reinterpret_cast<char*>(&ver), sizeof(ver));
    ifs.read(reinterpret_cast<char*>(&cnt), sizeof(cnt));
    if (!ifs.good() || std::memcmp(magic, "SAT1", 4) != 0 || ver != 1 || cnt == 0 || cnt > 50000) {
        return false;
    }
#pragma pack(push, 1)
    struct Rec {
        char name[28];
        uint32_t norad_id;
        double epoch_jd;
        float inc_deg;
        float raan_deg;
        float ecc;
        float argp_deg;
        float ma_deg;
        float mean_motion;
        float bstar;
    };
#pragma pack(pop)
    std::vector<Rec> recs(cnt);
    ifs.read(reinterpret_cast<char*>(recs.data()), static_cast<std::streamsize>(cnt * sizeof(Rec)));
    if (!ifs.good()) return false;
    out.clear();
    out.reserve(cnt);
    for (const Rec& r : recs) {
        SatElement s;
        s.name = std::string(r.name, strnlen(r.name, sizeof(r.name)));
        s.norad_id = r.norad_id;
        s.epoch_jd = r.epoch_jd;
        s.inc_deg = r.inc_deg;
        s.raan_deg = r.raan_deg;
        s.ecc = r.ecc;
        s.argp_deg = r.argp_deg;
        s.ma_deg = r.ma_deg;
        s.mean_motion = r.mean_motion;
        s.bstar = r.bstar;
        out.push_back(std::move(s));
    }
    return true;
}

bool propagate_satellite_topo(
    const SatElement& sat,
    double jd,
    const star_core::GeoLocation& obs,
    const star_core::EquatorialCoord& sun_eq,
    star_core::EquatorialCoord& out_eq,
    double& out_range_km,
    double& out_alt_km,
    bool& out_sunlit) {
    constexpr double kMu = 398600.4418;
    constexpr double kRe = 6378.137;
    constexpr double kJ2 = 1.08263e-3;
    constexpr double kTwoPi = 2.0 * 3.14159265358979323846;

    const double n_rad_s = static_cast<double>(sat.mean_motion) * kTwoPi / 86400.0;
    if (n_rad_s <= 1e-8) return false;
    const double a = std::cbrt(kMu / (n_rad_s * n_rad_s));
    const double e = std::clamp(static_cast<double>(sat.ecc), 0.0, 0.90);
    const double inc = static_cast<double>(sat.inc_deg) * kDegToRad;
    const double dt_s = (jd - sat.epoch_jd) * 86400.0;

    const double p_l = a * (1.0 - e * e);
    const double j2_fac = -1.5 * kJ2 * (kRe / p_l) * (kRe / p_l) * n_rad_s;
    const double raan = static_cast<double>(sat.raan_deg) * kDegToRad + j2_fac * std::cos(inc) * dt_s;
    const double argp = static_cast<double>(sat.argp_deg) * kDegToRad + j2_fac * (2.5 * std::sin(inc) * std::sin(inc) - 2.0) * dt_s;
    double M = std::fmod(static_cast<double>(sat.ma_deg) * kDegToRad + n_rad_s * dt_s, kTwoPi);
    if (M < 0.0) M += kTwoPi;

    double E = M + e * std::sin(M);
    for (int it = 0; it < 4; ++it) {
        E -= (E - e * std::sin(E) - M) / (1.0 - e * std::cos(E));
    }
    const double xo = a * (std::cos(E) - e);
    const double yo = a * std::sqrt(std::max(0.0, 1.0 - e * e)) * std::sin(E);

    const double cw = std::cos(argp), sw = std::sin(argp);
    const double co = std::cos(raan), so = std::sin(raan);
    const double ci = std::cos(inc), si = std::sin(inc);
    const double sx = (cw * co - sw * so * ci) * xo + (-sw * co - cw * so * ci) * yo;
    const double sy = (cw * so + sw * co * ci) * xo + (-sw * so + cw * co * ci) * yo;
    const double sz = (sw * si) * xo + (cw * si) * yo;
    const double r_sat = std::sqrt(sx * sx + sy * sy + sz * sz);
    out_alt_km = r_sat - kRe;

    const double gmst_rad = star_core::compute_gmst_deg(jd) * kDegToRad;
    const double lst = gmst_rad + obs.longitude_deg * kDegToRad;
    const double lat_r = obs.latitude_deg * kDegToRad;
    const double r_obs = kRe + obs.elevation_m * 0.001;
    const double ox = r_obs * std::cos(lat_r) * std::cos(lst);
    const double oy = r_obs * std::cos(lat_r) * std::sin(lst);
    const double oz = r_obs * std::sin(lat_r);

    const double rx = sx - ox;
    const double ry = sy - oy;
    const double rz = sz - oz;
    out_range_km = std::sqrt(rx * rx + ry * ry + rz * rz);
    double ra_h = std::atan2(ry, rx) * (12.0 / 3.14159265358979323846);
    if (ra_h < 0.0) ra_h += 24.0;
    const double dec_d = std::atan2(rz, std::sqrt(rx * rx + ry * ry)) * (180.0 / 3.14159265358979323846);
    out_eq = {ra_h, dec_d};

    float sun_ux = 0.0f, sun_uy = 0.0f, sun_uz = 0.0f;
    eq_to_unit_vec(sun_eq.ra_hours, sun_eq.dec_deg, sun_ux, sun_uy, sun_uz);
    const double proj = sx * sun_ux + sy * sun_uy + sz * sun_uz;
    if (proj >= 0.0) {
        out_sunlit = true;
    } else {
        const double perp2 = std::max(0.0, r_sat * r_sat - proj * proj);
        out_sunlit = (perp2 > (6371.0 * 6371.0));
    }
    return true;
}

namespace {

template <typename ItemT>
SkySpatialIndex build_sky_index_impl(const std::vector<ItemT>& items) {
    SkySpatialIndex idx;
    if (items.empty()) {
        return idx;
    }
    idx.cells.resize(SkySpatialIndex::kCellCount);

    std::vector<double> sum_x(SkySpatialIndex::kCellCount, 0.0);
    std::vector<double> sum_y(SkySpatialIndex::kCellCount, 0.0);
    std::vector<double> sum_z(SkySpatialIndex::kCellCount, 0.0);

    for (std::size_t i = 0; i < items.size(); ++i) {
        const ItemT& it = items[i];
        int ra_bin = static_cast<int>(std::floor(it.eq.ra_hours * (SkySpatialIndex::kRaBins / 24.0)));
        ra_bin = std::clamp(ra_bin, 0, SkySpatialIndex::kRaBins - 1);
        int dec_bin = static_cast<int>(std::floor((it.eq.dec_deg + 90.0) * (SkySpatialIndex::kDecBins / 180.0)));
        dec_bin = std::clamp(dec_bin, 0, SkySpatialIndex::kDecBins - 1);

        const int cid = dec_bin * SkySpatialIndex::kRaBins + ra_bin;
        SkyCell& cell = idx.cells[static_cast<std::size_t>(cid)];
        if (cell.indices.empty()) {
            cell.min_mag = it.mag;
        } else if (it.mag < cell.min_mag) {
            cell.min_mag = it.mag;
        }
        cell.indices.push_back(static_cast<uint32_t>(i));
        sum_x[static_cast<std::size_t>(cid)] += static_cast<double>(it.ux);
        sum_y[static_cast<std::size_t>(cid)] += static_cast<double>(it.uy);
        sum_z[static_cast<std::size_t>(cid)] += static_cast<double>(it.uz);
    }

    for (int cid = 0; cid < SkySpatialIndex::kCellCount; ++cid) {
        SkyCell& cell = idx.cells[static_cast<std::size_t>(cid)];
        if (cell.indices.empty()) {
            continue;
        }
        const double sx = sum_x[static_cast<std::size_t>(cid)];
        const double sy = sum_y[static_cast<std::size_t>(cid)];
        const double sz = sum_z[static_cast<std::size_t>(cid)];
        const double len = std::sqrt(sx * sx + sy * sy + sz * sz);
        if (len > 1e-6) {
            cell.cx = static_cast<float>(sx / len);
            cell.cy = static_cast<float>(sy / len);
            cell.cz = static_cast<float>(sz / len);
        } else {
            const uint32_t first_idx = cell.indices[0];
            cell.cx = items[first_idx].ux;
            cell.cy = items[first_idx].uy;
            cell.cz = items[first_idx].uz;
        }

        float min_dot = 1.0f;
        for (uint32_t item_idx : cell.indices) {
            const ItemT& it = items[item_idx];
            const float d = it.ux * cell.cx + it.uy * cell.cy + it.uz * cell.cz;
            if (d < min_dot) {
                min_dot = d;
            }
        }
        min_dot = std::clamp(min_dot, -1.0f, 1.0f);
        cell.cos_radius = min_dot;
        cell.sin_radius = std::sqrt(std::max(0.0f, 1.0f - min_dot * min_dot));
    }
    return idx;
}

}  // namespace

SkySpatialIndex build_hyg_spatial_index(const std::vector<HygStar>& stars) {
    return build_sky_index_impl(stars);
}

SkySpatialIndex build_dso_spatial_index(const std::vector<OpenNgcDso>& dsos) {
    return build_sky_index_impl(dsos);
}

void query_visible_sky_cells(
    const SkySpatialIndex& index,
    float cam_ux,
    float cam_uy,
    float cam_uz,
    float cos_view_cone,
    float max_mag,
    std::vector<int>& out_cells) {
    out_cells.clear();
    if (index.cells.empty()) {
        return;
    }
    const bool full_sky = (cos_view_cone <= -0.95f);
    const float sin_view = full_sky ? 0.0f : std::sqrt(std::max(0.0f, 1.0f - cos_view_cone * cos_view_cone));
    out_cells.reserve(128);

    for (int cid = 0; cid < static_cast<int>(index.cells.size()); ++cid) {
        const SkyCell& cell = index.cells[static_cast<std::size_t>(cid)];
        if (cell.indices.empty() || cell.min_mag > max_mag) {
            continue;
        }
        if (!full_sky) {
            const float cos_sum = cos_view_cone * cell.cos_radius - sin_view * cell.sin_radius;
            const float dotp = cell.cx * cam_ux + cell.cy * cam_uy + cell.cz * cam_uz;
            if (dotp < cos_sum) {
                continue;
            }
        }
        out_cells.push_back(cid);
    }
}

}  // namespace astro_ui
