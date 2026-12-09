#include "native_surface_sync.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <zlib.h>

namespace astro_ui {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;

bool decompress_auto(const std::vector<std::uint8_t>& in, std::vector<std::uint8_t>& out) {
    if (in.size() >= 2 && in[0] == 0x1F && in[1] == 0x8B) {
        z_stream zs{};
        if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return false;
        zs.next_in = const_cast<Bytef*>(in.data());
        zs.avail_in = static_cast<uInt>(in.size());
        std::uint8_t buf[32768];
        int ret = Z_OK;
        out.clear();
        do {
            zs.next_out = buf;
            zs.avail_out = sizeof(buf);
            ret = inflate(&zs, 0);
            if (out.size() < zs.total_out) {
                out.insert(out.end(), buf, buf + (zs.total_out - out.size()));
            }
        } while (ret == Z_OK);
        inflateEnd(&zs);
        return ret == Z_STREAM_END;
    }
    if (!in.empty() && in[0] == 0x78) {
        z_stream zs{};
        if (inflateInit(&zs) != Z_OK) return false;
        zs.next_in = const_cast<Bytef*>(in.data());
        zs.avail_in = static_cast<uInt>(in.size());
        std::uint8_t buf[32768];
        int ret = Z_OK;
        out.clear();
        do {
            zs.next_out = buf;
            zs.avail_out = sizeof(buf);
            ret = inflate(&zs, 0);
            if (out.size() < zs.total_out) {
                out.insert(out.end(), buf, buf + (zs.total_out - out.size()));
            }
        } while (ret == Z_OK);
        inflateEnd(&zs);
        return ret == Z_STREAM_END;
    }
    out = in;
    return true;
}

uint64_t read_varint(const uint8_t* buf, size_t len, size_t& pos) {
    uint64_t res = 0;
    int shift = 0;
    while (pos < len) {
        uint8_t b = buf[pos++];
        res |= static_cast<uint64_t>(b & 0x7F) << shift;
        if (!(b & 0x80)) return res;
        shift += 7;
        if (shift > 63) break;
    }
    return res;
}

int64_t zigzag(uint64_t n) {
    return static_cast<int64_t>((n >> 1) ^ (~(n & 1) + 1));
}

void skip_field(const uint8_t* buf, size_t len, size_t& pos, uint64_t wt) {
    if (wt == 0) {
        read_varint(buf, len, pos);
    } else if (wt == 1) {
        pos = std::min(len, pos + 8);
    } else if (wt == 2) {
        uint64_t ln = read_varint(buf, len, pos);
        pos = std::min(len, pos + static_cast<size_t>(ln));
    } else if (wt == 5) {
        pos = std::min(len, pos + 4);
    } else {
        pos = len;
    }
}

struct MvtVal {
    enum Type { NONE, STR, NUM, BOOL } type = NONE;
    std::string s;
    double num = 0.0;
    bool b = false;
};

MvtVal decode_mvt_value(const uint8_t* buf, size_t len) {
    MvtVal v;
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = read_varint(buf, len, pos);
        uint64_t fn = tag >> 3;
        uint64_t wt = tag & 7;
        if (fn == 1 && wt == 2) {
            uint64_t ln = read_varint(buf, len, pos);
            size_t n = std::min(len - pos, static_cast<size_t>(ln));
            v.type = MvtVal::STR;
            v.s.assign(reinterpret_cast<const char*>(buf + pos), n);
            return v;
        }
        if (fn == 2 && wt == 5 && pos + 4 <= len) {
            float f = 0.0f;
            std::memcpy(&f, buf + pos, 4);
            v.type = MvtVal::NUM;
            v.num = f;
            return v;
        }
        if (fn == 3 && wt == 1 && pos + 8 <= len) {
            double d = 0.0;
            std::memcpy(&d, buf + pos, 8);
            v.type = MvtVal::NUM;
            v.num = d;
            return v;
        }
        if ((fn == 4 || fn == 5) && wt == 0) {
            v.type = MvtVal::NUM;
            v.num = static_cast<double>(read_varint(buf, len, pos));
            return v;
        }
        if (fn == 6 && wt == 0) {
            v.type = MvtVal::NUM;
            v.num = static_cast<double>(zigzag(read_varint(buf, len, pos)));
            return v;
        }
        if (fn == 7 && wt == 0) {
            v.type = MvtVal::BOOL;
            v.b = (read_varint(buf, len, pos) != 0);
            return v;
        }
        skip_field(buf, len, pos, wt);
    }
    return v;
}

using RingI = std::vector<std::pair<int, int>>;

std::vector<RingI> decode_mvt_geom(const std::vector<uint32_t>& geom_ints) {
    std::vector<RingI> rings;
    RingI cur;
    int cx = 0, cy = 0;
    size_t i = 0;
    const size_t n = geom_ints.size();
    while (i < n) {
        uint32_t cmd_int = geom_ints[i++];
        uint32_t cmd = cmd_int & 7u;
        uint32_t cnt = cmd_int >> 3u;
        if (cmd == 1) {
            if (!cur.empty()) {
                rings.push_back(std::move(cur));
                cur.clear();
            }
            for (uint32_t k = 0; k < cnt && i + 1 < n; ++k) {
                cx += static_cast<int>(zigzag(geom_ints[i]));
                cy += static_cast<int>(zigzag(geom_ints[i + 1]));
                i += 2;
                cur.emplace_back(cx, cy);
            }
        } else if (cmd == 2) {
            for (uint32_t k = 0; k < cnt && i + 1 < n; ++k) {
                cx += static_cast<int>(zigzag(geom_ints[i]));
                cy += static_cast<int>(zigzag(geom_ints[i + 1]));
                i += 2;
                cur.emplace_back(cx, cy);
            }
        } else if (cmd == 7) {
            if (!cur.empty()) {
                rings.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            break;
        }
    }
    if (!cur.empty()) {
        rings.push_back(std::move(cur));
    }
    return rings;
}

struct MvtFeature {
    int ftype = 0;
    std::unordered_map<std::string, MvtVal> props;
    std::vector<RingI> rings;
};

struct MvtLayer {
    int extent = 4096;
    std::vector<MvtFeature> feats;
};

std::unordered_map<std::string, MvtLayer> decode_mvt_tile(const std::vector<uint8_t>& raw_compressed) {
    std::unordered_map<std::string, MvtLayer> layers;
    std::vector<uint8_t> raw;
    if (!decompress_auto(raw_compressed, raw)) return layers;

    size_t pos = 0;
    const size_t end = raw.size();
    while (pos < end) {
        uint64_t tag = read_varint(raw.data(), end, pos);
        uint64_t fn = tag >> 3;
        uint64_t wt = tag & 7;
        if (fn == 3 && wt == 2) {
            uint64_t ln = read_varint(raw.data(), end, pos);
            size_t llen = std::min(end - pos, static_cast<size_t>(ln));
            const uint8_t* lbuf = raw.data() + pos;
            pos += llen;

            std::string lname;
            int extent = 4096;
            std::vector<std::string> keys;
            std::vector<MvtVal> vals;
            std::vector<std::pair<size_t, size_t>> raw_feats;

            size_t lpos = 0;
            while (lpos < llen) {
                uint64_t ltag = read_varint(lbuf, llen, lpos);
                uint64_t lfn = ltag >> 3;
                uint64_t lwt = ltag & 7;
                if (lfn == 1 && lwt == 2) {
                    uint64_t fln = read_varint(lbuf, llen, lpos);
                    size_t n = std::min(llen - lpos, static_cast<size_t>(fln));
                    lname.assign(reinterpret_cast<const char*>(lbuf + lpos), n);
                    lpos += n;
                } else if (lfn == 2 && lwt == 2) {
                    uint64_t fln = read_varint(lbuf, llen, lpos);
                    size_t n = std::min(llen - lpos, static_cast<size_t>(fln));
                    raw_feats.emplace_back(lpos, n);
                    lpos += n;
                } else if (lfn == 3 && lwt == 2) {
                    uint64_t fln = read_varint(lbuf, llen, lpos);
                    size_t n = std::min(llen - lpos, static_cast<size_t>(fln));
                    keys.emplace_back(reinterpret_cast<const char*>(lbuf + lpos), n);
                    lpos += n;
                } else if (lfn == 4 && lwt == 2) {
                    uint64_t fln = read_varint(lbuf, llen, lpos);
                    size_t n = std::min(llen - lpos, static_cast<size_t>(fln));
                    vals.push_back(decode_mvt_value(lbuf + lpos, n));
                    lpos += n;
                } else if (lfn == 5 && lwt == 0) {
                    extent = static_cast<int>(read_varint(lbuf, llen, lpos));
                } else {
                    skip_field(lbuf, llen, lpos, lwt);
                }
            }

            if (lname != "building" && lname != "transportation" && lname != "water" && lname != "waterway") {
                continue;
            }

            MvtLayer layer;
            layer.extent = std::max(1, extent);
            for (const auto& rf : raw_feats) {
                const uint8_t* fb = lbuf + rf.first;
                size_t fe = rf.second;
                size_t fp = 0;
                std::vector<uint32_t> ftags;
                std::vector<uint32_t> fgeom;
                int ftype = 0;
                while (fp < fe) {
                    uint64_t ftag = read_varint(fb, fe, fp);
                    uint64_t ffn = ftag >> 3;
                    uint64_t fwt = ftag & 7;
                    if (ffn == 2 && fwt == 2) {
                        uint64_t fln = read_varint(fb, fe, fp);
                        size_t tend = std::min(fe, fp + static_cast<size_t>(fln));
                        while (fp < tend) ftags.push_back(static_cast<uint32_t>(read_varint(fb, fe, fp)));
                    } else if (ffn == 3 && fwt == 0) {
                        ftype = static_cast<int>(read_varint(fb, fe, fp));
                    } else if (ffn == 4 && fwt == 2) {
                        uint64_t fln = read_varint(fb, fe, fp);
                        size_t gend = std::min(fe, fp + static_cast<size_t>(fln));
                        while (fp < gend) fgeom.push_back(static_cast<uint32_t>(read_varint(fb, fe, fp)));
                    } else {
                        skip_field(fb, fe, fp, fwt);
                    }
                }
                MvtFeature feat;
                feat.ftype = ftype;
                for (size_t k = 0; k + 1 < ftags.size(); k += 2) {
                    uint32_t ki = ftags[k];
                    uint32_t vi = ftags[k + 1];
                    if (ki < keys.size() && vi < vals.size()) {
                        feat.props[keys[ki]] = vals[vi];
                    }
                }
                feat.rings = decode_mvt_geom(fgeom);
                if (!feat.rings.empty()) {
                    layer.feats.push_back(std::move(feat));
                }
            }
            layers[lname] = std::move(layer);
        } else {
            skip_field(raw.data(), end, pos, wt);
        }
    }
    return layers;
}

std::pair<int, int> latlon_to_tile(double lat, double lon, int z) {
    int n = 1 << z;
    int tx = static_cast<int>((lon + 180.0) / 360.0 * n);
    double lr = std::clamp(lat, -85.05, 85.05) * kDegToRad;
    int ty = static_cast<int>((1.0 - std::asinh(std::tan(lr)) / kPi) / 2.0 * n);
    return {std::clamp(tx, 0, n - 1), std::clamp(ty, 0, n - 1)};
}

std::pair<double, double> tile_xy_to_latlon(double px, double py, int extent, int z, int tx, int ty) {
    double n = static_cast<double>(1 << z);
    double lon = (tx + px / extent) / n * 360.0 - 180.0;
    double ny = (ty + py / extent) / n;
    double lat = std::atan(std::sinh(kPi * (1.0 - 2.0 * ny))) * kRadToDeg;
    return {lat, lon};
}

void draw_thick_line(std::vector<uint8_t>& img, int w, int h, float x0, float y0, float x1, float y1, int width, uint8_t val) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
    int r = std::max(0, width / 2);
    for (int s = 0; s <= steps; ++s) {
        float t = static_cast<float>(s) / steps;
        int cx = static_cast<int>(std::lround(x0 + dx * t));
        int cy = static_cast<int>(std::lround(y0 + dy * t));
        for (int oy = -r; oy <= r; ++oy) {
            int py = cy + oy;
            if (py < 0 || py >= h) continue;
            for (int ox = -r; ox <= r; ++ox) {
                int px = cx + ox;
                if (px < 0 || px >= w) continue;
                uint8_t& dst = img[static_cast<size_t>(py) * w + px];
                if (val > dst) dst = val;
            }
        }
    }
}

void fill_polygon(std::vector<uint8_t>& img, int w, int h, const std::vector<std::pair<float, float>>& pts, uint8_t val) {
    if (pts.size() < 3) return;
    float min_y = pts[0].second, max_y = pts[0].second;
    for (const auto& p : pts) {
        min_y = std::min(min_y, p.second);
        max_y = std::max(max_y, p.second);
    }
    int y0 = std::max(0, static_cast<int>(std::floor(min_y)));
    int y1 = std::min(h - 1, static_cast<int>(std::ceil(max_y)));
    std::vector<float> nodes;
    for (int y = y0; y <= y1; ++y) {
        float sy = static_cast<float>(y) + 0.5f;
        nodes.clear();
        size_t j = pts.size() - 1;
        for (size_t i = 0; i < pts.size(); ++i) {
            float yi = pts[i].second, yj = pts[j].second;
            if ((yi < sy && yj >= sy) || (yj < sy && yi >= sy)) {
                float xi = pts[i].first, xj = pts[j].first;
                nodes.push_back(xi + (sy - yi) / (yj - yi) * (xj - xi));
            }
            j = i;
        }
        std::sort(nodes.begin(), nodes.end());
        for (size_t i = 0; i + 1 < nodes.size(); i += 2) {
            int x_start = std::max(0, static_cast<int>(std::ceil(nodes[i])));
            int x_end = std::min(w - 1, static_cast<int>(std::floor(nodes[i + 1])));
            for (int x = x_start; x <= x_end; ++x) {
                img[static_cast<size_t>(y) * w + x] = val;
            }
        }
    }
}

struct BldgObb {
    float lat, lon, half_w, half_d, yaw, height_m;
};

bool extract_obb_from_latlon(const std::vector<double>& lats, const std::vector<double>& lons, float height_m, BldgObb& out) {
    if (lats.size() < 3 || lats.size() != lons.size()) return false;
    double mean_lat = 0.0, mean_lon = 0.0;
    for (size_t i = 0; i < lats.size(); ++i) {
        mean_lat += lats[i];
        mean_lon += lons[i];
    }
    mean_lat /= lats.size();
    mean_lon /= lons.size();

    double m_per_lat = 111320.0;
    double m_per_lon = 111320.0 * std::max(0.1, std::cos(mean_lat * kDegToRad));
    std::vector<std::pair<double, double>> xz(lats.size());
    for (size_t i = 0; i < lats.size(); ++i) {
        xz[i] = {(lons[i] - mean_lon) * m_per_lon, (lats[i] - mean_lat) * m_per_lat};
    }

    double best_len2 = 0.0;
    double yaw = 0.0;
    for (size_t i = 0; i < xz.size(); ++i) {
        size_t j = (i + 1) % xz.size();
        double dx = xz[j].first - xz[i].first;
        double dz = xz[j].second - xz[i].second;
        double l2 = dx * dx + dz * dz;
        if (l2 > best_len2) {
            best_len2 = l2;
            yaw = std::atan2(dz, dx);
        }
    }
    double cy = std::cos(yaw), sy = std::sin(yaw);
    double u_min = 1e9, u_max = -1e9, v_min = 1e9, v_max = -1e9;
    for (const auto& p : xz) {
        double u = p.first * cy + p.second * sy;
        double v = -p.first * sy + p.second * cy;
        u_min = std::min(u_min, u);
        u_max = std::max(u_max, u);
        v_min = std::min(v_min, v);
        v_max = std::max(v_max, v);
    }
    out.lat = static_cast<float>(mean_lat);
    out.lon = static_cast<float>(mean_lon);
    out.half_w = static_cast<float>(std::clamp(0.5 * (u_max - u_min), 2.0, 120.0));
    out.half_d = static_cast<float>(std::clamp(0.5 * (v_max - v_min), 2.0, 120.0));
    out.yaw = static_cast<float>(yaw);
    out.height_m = height_m;
    return true;
}

template <typename T>
void write_pod(std::ofstream& ofs, const T& val) {
    ofs.write(reinterpret_cast<const char*>(&val), sizeof(T));
}

}  // namespace

bool sync_surface_mvt_native(
    const std::filesystem::path& dem_json_path,
    double obs_lat_deg,
    double obs_lon_deg,
    int out_size,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    std::ifstream jifs(dem_json_path);
    if (!jifs.is_open()) {
        out_log += "Missing DEM metadata: " + dem_json_path.string() + "\n";
        return false;
    }
    nlohmann::json meta;
    try {
        jifs >> meta;
    } catch (const std::exception& e) {
        out_log += std::string("DEM json parse error: ") + e.what() + "\n";
        return false;
    }

    const double south = meta.value("origin_lat_deg", 0.0);
    const double west = meta.value("origin_lon_deg", 0.0);
    const int mh = meta.value("height", 2);
    const int mw = meta.value("width", 2);
    const double cell_lat = meta.value("cell_size_lat_deg", 0.001);
    const double cell_lon = meta.value("cell_size_lon_deg", 0.001);
    const double north = south + (mh - 1) * cell_lat;
    const double east = west + (mw - 1) * cell_lon;
    const std::string name = dem_json_path.stem().string();
    const std::filesystem::path out_dir = dem_json_path.parent_path();

    const int out_w = std::clamp(out_size, 64, 4096);
    const int out_h = out_w;

    if (progress_cb) progress_cb(5.0f, "Fetching OpenFreeMap TileJSON...");
    std::vector<uint8_t> tj_raw;
    std::string err;
    if (!http_get_bytes("https://tiles.openfreemap.org/planet", tj_raw, 15000, err)) {
        out_log += "OpenFreeMap TileJSON error: " + err + "\n";
        return false;
    }
    std::string tile_tpl;
    try {
        auto tj = nlohmann::json::parse(tj_raw.begin(), tj_raw.end());
        tile_tpl = tj.at("tiles").at(0).get<std::string>();
    } catch (const std::exception& e) {
        out_log += std::string("TileJSON parse error: ") + e.what() + "\n";
        return false;
    }

    const std::filesystem::path mvt_cache = out_dir / "cache_mvt";
    std::filesystem::create_directories(mvt_cache);

    struct TileKey {
        int z, x, y;
        bool operator<(const TileKey& o) const { return std::tie(z, x, y) < std::tie(o.z, o.x, o.y); }
    };

    auto [tx0_14, ty1_14] = latlon_to_tile(south, west, 14);
    auto [tx1_14, ty0_14] = latlon_to_tile(north, east, 14);
    int y_min_14 = std::min(ty0_14, ty1_14);
    int y_max_14 = std::max(ty0_14, ty1_14);
    int nx_14 = tx1_14 - tx0_14 + 1;
    int ny_14 = y_max_14 - y_min_14 + 1;

    std::vector<TileKey> z12_coords, z14_coords;
    if (nx_14 * ny_14 <= 576) {
        for (int x = tx0_14; x <= tx1_14; ++x)
            for (int y = y_min_14; y <= y_max_14; ++y)
                z14_coords.push_back({14, x, y});
    } else {
        auto [tx0, ty1] = latlon_to_tile(south, west, 12);
        auto [tx1, ty0] = latlon_to_tile(north, east, 12);
        for (int x = tx0; x <= tx1; ++x)
            for (int y = std::min(ty0, ty1); y <= std::max(ty0, ty1); ++y)
                z12_coords.push_back({12, x, y});
        double c_lat = (obs_lat_deg >= south && obs_lat_deg <= north && obs_lon_deg >= west && obs_lon_deg <= east)
            ? obs_lat_deg : 0.5 * (south + north);
        double c_lon = (obs_lat_deg >= south && obs_lat_deg <= north && obs_lon_deg >= west && obs_lon_deg <= east)
            ? obs_lon_deg : 0.5 * (west + east);
        auto [ctx, cty] = latlon_to_tile(c_lat, c_lon, 14);
        int n14 = 1 << 14;
        for (int dx = -5; dx <= 5; ++dx)
            for (int dy = -5; dy <= 5; ++dy)
                z14_coords.push_back({14, (ctx + dx + n14) % n14, std::clamp(cty + dy, 0, n14 - 1)});
    }

    std::vector<TileKey> all_coords = z12_coords;
    all_coords.insert(all_coords.end(), z14_coords.begin(), z14_coords.end());

    std::map<TileKey, std::vector<uint8_t>> tile_blobs;
    std::mutex blob_mtx;
    std::atomic<size_t> next_idx{0};
    std::atomic<size_t> done_cnt{0};
    const size_t total = all_coords.size();
    const size_t n_workers = std::min<size_t>(10, std::max<size_t>(1, total));
    std::vector<std::thread> workers;

    for (size_t w = 0; w < n_workers; ++w) {
        workers.emplace_back([&]() {
            while (true) {
                size_t idx = next_idx.fetch_add(1);
                if (idx >= total) break;
                TileKey tk = all_coords[idx];
                std::filesystem::path cp = mvt_cache / (std::to_string(tk.z) + "_" + std::to_string(tk.x) + "_" + std::to_string(tk.y) + ".pbf");
                std::vector<uint8_t> data;
                if (std::filesystem::exists(cp) && std::filesystem::file_size(cp) > 0) {
                    std::ifstream ifs(cp, std::ios::binary);
                    data.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
                } else {
                    std::string url = tile_tpl;
                    auto rep = [&](const char* tok, int val) {
                        size_t p = url.find(tok);
                        if (p != std::string::npos) url.replace(p, std::strlen(tok), std::to_string(val));
                    };
                    rep("{z}", tk.z);
                    rep("{x}", tk.x);
                    rep("{y}", tk.y);
                    std::string terr;
                    if (http_get_bytes(url, data, 15000, terr) && !data.empty()) {
                        std::ofstream ofs(cp, std::ios::binary);
                        ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                    } else {
                        data.clear();
                    }
                }
                if (!data.empty()) {
                    std::lock_guard<std::mutex> lk(blob_mtx);
                    tile_blobs[tk] = std::move(data);
                }
                size_t d = done_cnt.fetch_add(1) + 1;
                if (progress_cb && total > 0) {
                    std::lock_guard<std::mutex> lk(blob_mtx);
                    progress_cb(10.0f + static_cast<float>(d) / total * 60.0f, "Downloading OpenFreeMap MVT tiles...");
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    if (tile_blobs.empty()) {
        out_log += "No MVT tiles downloaded.\n";
        return false;
    }

    if (progress_cb) progress_cb(75.0f, "Rasterizing roads, water, and buildings...");
    const size_t px_count = static_cast<size_t>(out_w) * out_h;
    std::vector<uint8_t> lc(px_count, 60);
    std::vector<uint8_t> roads(px_count, 0);
    std::vector<uint8_t> water(px_count, 0);
    std::vector<uint8_t> bldg(px_count, 0);
    std::vector<BldgObb> buildings;

    auto to_xy = [&](double la, double lo) -> std::pair<float, float> {
        float x = static_cast<float>((lo - west) / std::max(1e-9, east - west) * (out_w - 1));
        float y = static_cast<float>((la - south) / std::max(1e-9, north - south) * (out_h - 1));
        return {x, y};
    };

    auto process_tile = [&](const TileKey& tk, const std::vector<uint8_t>& raw, bool include_buildings) {
        auto layers = decode_mvt_tile(raw);
        if (auto it = layers.find("water"); it != layers.end()) {
            int ext = it->second.extent;
            for (const auto& feat : it->second.feats) {
                if (feat.ftype != 3) continue;
                for (const auto& ring : feat.rings) {
                    size_t m = ring.size();
                    if (m < 3) continue;
                    int64_t area2 = 0;
                    std::vector<std::pair<float, float>> pts;
                    pts.reserve(m);
                    for (size_t i = 0; i < m; ++i) {
                        size_t j = (i + 1) % m;
                        area2 += static_cast<int64_t>(ring[i].first) * ring[j].second - static_cast<int64_t>(ring[j].first) * ring[i].second;
                        auto [la, lo] = tile_xy_to_latlon(ring[i].first, ring[i].second, ext, tk.z, tk.x, tk.y);
                        pts.push_back(to_xy(la, lo));
                    }
                    fill_polygon(water, out_w, out_h, pts, (area2 >= 0) ? 255 : 0);
                }
            }
        }
        if (auto it = layers.find("waterway"); it != layers.end()) {
            int ext = it->second.extent;
            for (const auto& feat : it->second.feats) {
                std::string cls;
                if (auto pit = feat.props.find("class"); pit != feat.props.end()) cls = pit->second.s;
                int wid = (cls == "river") ? 6 : (cls == "canal" ? 4 : 2);
                for (const auto& ring : feat.rings) {
                    for (size_t i = 0; i + 1 < ring.size(); ++i) {
                        auto [la0, lo0] = tile_xy_to_latlon(ring[i].first, ring[i].second, ext, tk.z, tk.x, tk.y);
                        auto [la1, lo1] = tile_xy_to_latlon(ring[i + 1].first, ring[i + 1].second, ext, tk.z, tk.x, tk.y);
                        auto p0 = to_xy(la0, lo0);
                        auto p1 = to_xy(la1, lo1);
                        draw_thick_line(water, out_w, out_h, p0.first, p0.second, p1.first, p1.second, wid, 225);
                    }
                }
            }
        }
        if (auto it = layers.find("transportation"); it != layers.end()) {
            int ext = it->second.extent;
            for (const auto& feat : it->second.feats) {
                std::string cls;
                if (auto pit = feat.props.find("class"); pit != feat.props.end()) cls = pit->second.s;
                bool major = (cls == "motorway" || cls == "trunk" || cls == "primary" || cls == "secondary" || cls == "tertiary");
                if (!include_buildings && !major) continue;
                uint8_t val = 0;
                int wid = 2;
                if (cls == "motorway" || cls == "trunk" || cls == "primary") { val = 255; wid = 6; }
                else if (cls == "secondary" || cls == "tertiary") { val = 215; wid = 3; }
                else if (cls == "minor" || cls == "service" || cls == "track") { val = 165; wid = 2; }
                else continue;
                for (const auto& ring : feat.rings) {
                    for (size_t i = 0; i + 1 < ring.size(); ++i) {
                        auto [la0, lo0] = tile_xy_to_latlon(ring[i].first, ring[i].second, ext, tk.z, tk.x, tk.y);
                        auto [la1, lo1] = tile_xy_to_latlon(ring[i + 1].first, ring[i + 1].second, ext, tk.z, tk.x, tk.y);
                        auto p0 = to_xy(la0, lo0);
                        auto p1 = to_xy(la1, lo1);
                        draw_thick_line(roads, out_w, out_h, p0.first, p0.second, p1.first, p1.second, wid, val);
                    }
                }
            }
        }
        if (include_buildings) {
            if (auto it = layers.find("building"); it != layers.end()) {
                int ext = it->second.extent;
                for (const auto& feat : it->second.feats) {
                    if (feat.ftype != 3 || feat.rings.empty()) continue;
                    if (auto pit = feat.props.find("hide_3d"); pit != feat.props.end() && pit->second.b) continue;
                    float h_m = 8.5f;
                    if (auto pit = feat.props.find("render_height"); pit != feat.props.end() && pit->second.type == MvtVal::NUM && pit->second.num > 1.0) {
                        h_m = static_cast<float>(std::clamp(pit->second.num, 3.5, 180.0));
                    } else if (auto lit = feat.props.find("levels"); lit != feat.props.end() && lit->second.type == MvtVal::NUM && lit->second.num > 0.0) {
                        h_m = static_cast<float>(std::clamp(lit->second.num * 3.3, 3.5, 180.0));
                    }
                    for (const auto& ring : feat.rings) {
                        size_t m = ring.size();
                        if (m < 3) continue;
                        int64_t area2 = 0;
                        double cx = 0.0, cy = 0.0;
                        std::vector<double> lats, lons;
                        std::vector<std::pair<float, float>> pts;
                        lats.reserve(m); lons.reserve(m); pts.reserve(m);
                        for (size_t i = 0; i < m; ++i) {
                            size_t j = (i + 1) % m;
                            area2 += static_cast<int64_t>(ring[i].first) * ring[j].second - static_cast<int64_t>(ring[j].first) * ring[i].second;
                            cx += ring[i].first;
                            cy += ring[i].second;
                            auto [la, lo] = tile_xy_to_latlon(ring[i].first, ring[i].second, ext, tk.z, tk.x, tk.y);
                            lats.push_back(la);
                            lons.push_back(lo);
                            pts.push_back(to_xy(la, lo));
                        }
                        if (area2 <= 0) continue;
                        fill_polygon(bldg, out_w, out_h, pts, 255);
                        cx /= m; cy /= m;
                        if (cx >= 0.0 && cx < ext && cy >= 0.0 && cy < ext) {
                            BldgObb obb{};
                            if (extract_obb_from_latlon(lats, lons, h_m, obb)) {
                                buildings.push_back(obb);
                            }
                        }
                    }
                }
            }
        }
    };

    for (const auto& tk : z12_coords) {
        if (auto it = tile_blobs.find(tk); it != tile_blobs.end()) process_tile(tk, it->second, false);
    }
    for (const auto& tk : z14_coords) {
        if (auto it = tile_blobs.find(tk); it != tile_blobs.end()) process_tile(tk, it->second, true);
    }

    if (progress_cb) progress_cb(92.0f, "Writing SURF & BLDG binaries...");
    std::vector<uint8_t> rgba(px_count * 4);
    for (size_t i = 0; i < px_count; ++i) {
        rgba[i * 4 + 0] = lc[i];
        rgba[i * 4 + 1] = roads[i];
        rgba[i * 4 + 2] = water[i];
        rgba[i * 4 + 3] = bldg[i];
    }

    const std::filesystem::path surf_path = out_dir / (name + "_surface.bin");
    std::ofstream sofs(surf_path, std::ios::binary);
    if (!sofs.is_open()) return false;
    const uint32_t sver = 1;
    const int32_t sw = out_w, sh = out_h;
    sofs.write("SURF", 4);
    write_pod(sofs, sver);
    write_pod(sofs, sw);
    write_pod(sofs, sh);
    write_pod(sofs, south);
    write_pod(sofs, west);
    write_pod(sofs, north);
    write_pod(sofs, east);
    sofs.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));

    const std::filesystem::path bldg_path = out_dir / (name + "_buildings.bin");
    if (!buildings.empty() || !std::filesystem::exists(bldg_path)) {
        std::ofstream bofs(bldg_path, std::ios::binary);
        const uint32_t bver = 1;
        const uint32_t bcnt = static_cast<uint32_t>(buildings.size());
        bofs.write("BLDG", 4);
        write_pod(bofs, bver);
        write_pod(bofs, bcnt);
        bofs.write(reinterpret_cast<const char*>(buildings.data()), static_cast<std::streamsize>(buildings.size() * sizeof(BldgObb)));
    }

    if (progress_cb) progress_cb(100.0f, "Surface synced");
    out_log += "Saved native surface: " + surf_path.string() + " (" + std::to_string(buildings.size()) + " 3D buildings)\n";
    return true;
}

}  // namespace astro_ui
