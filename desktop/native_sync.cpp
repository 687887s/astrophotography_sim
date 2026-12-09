#include "native_sync.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>
#include <zlib.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#pragma comment(lib, "winhttp.lib")

namespace astro_ui {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool gunzip_bytes(const std::vector<std::uint8_t>& compressed, std::string& out_text) {
    if (compressed.empty()) return false;
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        return false;
    }
    zs.next_in = const_cast<Bytef*>(compressed.data());
    zs.avail_in = static_cast<uInt>(compressed.size());

    char buf[65536];
    int ret = Z_OK;
    out_text.clear();
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        ret = inflate(&zs, 0);
        if (out_text.size() < zs.total_out) {
            out_text.append(buf, zs.total_out - out_text.size());
        }
    } while (ret == Z_OK);

    inflateEnd(&zs);
    return ret == Z_STREAM_END;
}

std::string trim_copy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> split_csv_line(const std::string& line, char delim) {
    std::vector<std::string> fields;
    std::string cur;
    bool in_quotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            if (in_quotes && i + 1 < line.size() && line[i + 1] == '"') {
                cur.push_back('"');
                ++i;
            } else {
                in_quotes = !in_quotes;
            }
        } else if (c == delim && !in_quotes) {
            fields.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    fields.push_back(std::move(cur));
    return fields;
}

bool parse_double_opt(const std::string& s, double& out) {
    std::string t = trim_copy(s);
    if (t.empty()) return false;
    char* end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool parse_hms(const std::string& s, double& out_hours) {
    std::string t = trim_copy(s);
    if (t.empty()) return false;
    double h = 0.0, m = 0.0, sec = 0.0;
    if (std::sscanf(t.c_str(), "%lf:%lf:%lf", &h, &m, &sec) != 3) {
        return false;
    }
    out_hours = h + m / 60.0 + sec / 3600.0;
    return true;
}

bool parse_dms(const std::string& s, double& out_deg) {
    std::string t = trim_copy(s);
    if (t.empty()) return false;
    double sign = 1.0;
    if (t[0] == '-') {
        sign = -1.0;
        t.erase(t.begin());
    } else if (t[0] == '+') {
        t.erase(t.begin());
    }
    double d = 0.0, m = 0.0, sec = 0.0;
    if (std::sscanf(t.c_str(), "%lf:%lf:%lf", &d, &m, &sec) != 3) {
        return false;
    }
    out_deg = sign * (d + m / 60.0 + sec / 3600.0);
    return true;
}

void write_cstr(std::ofstream& ofs, const std::string& s, size_t size) {
    std::vector<char> buf(size, '\0');
    size_t n = std::min(s.size(), size - 1);
    std::memcpy(buf.data(), s.data(), n);
    ofs.write(buf.data(), static_cast<std::streamsize>(size));
}

template <typename T>
void write_pod(std::ofstream& ofs, const T& val) {
    ofs.write(reinterpret_cast<const char*>(&val), sizeof(T));
}

double iso_to_jd(const std::string& iso) {
    int y = 2026, mo = 1, d = 1, hh = 0, mm = 0;
    double ss = 0.0;
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%lf", &y, &mo, &d, &hh, &mm, &ss) < 3) {
        return 2460000.5;
    }
    if (mo <= 2) {
        y -= 1;
        mo += 12;
    }
    int a = y / 100;
    int b = 2 - a + (a / 4);
    double day_frac = (hh + (mm + ss / 60.0) / 60.0) / 24.0;
    return std::floor(365.25 * (y + 4716)) + std::floor(30.6001 * (mo + 1)) + d + day_frac + b - 1524.5;
}

const char* map_openngc_type(const std::string& t) {
    static const std::unordered_map<std::string, const char*> kMap = {
        {"G", "Galaxy"}, {"GPair", "Galaxy Pair"}, {"GTrpl", "Galaxy Triplet"}, {"GGroup", "Galaxy Group"},
        {"OCl", "Open Cluster"}, {"GCl", "Globular Cluster"}, {"Cl+N", "Cluster + Nebula"},
        {"PN", "Planetary Nebula"}, {"HII", "HII Nebula"}, {"DrkN", "Dark Nebula"},
        {"EmN", "Emission Nebula"}, {"Neb", "Nebula"}, {"RfN", "Reflection Nebula"},
        {"SNR", "Supernova Remnant"}, {"Nova", "Nova"}, {"Other", "Deep Sky Object"},
    };
    auto it = kMap.find(t);
    return (it != kMap.end()) ? it->second : t.c_str();
}

}  // namespace

bool http_get_bytes(
    const std::string& url,
    std::vector<std::uint8_t>& out_bytes,
    int timeout_ms,
    std::string& out_error) {
    out_bytes.clear();
    out_error.clear();

    std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        out_error = "Invalid URL: " + url;
        return false;
    }

    HINTERNET session = WinHttpOpen(L"Astrographer-sim/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(L"Astrographer-sim/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) {
        out_error = "WinHttpOpen failed";
        return false;
    }

    WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    if (!connect) {
        WinHttpCloseHandle(session);
        out_error = "WinHttpConnect failed";
        return false;
    }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        out_error = "WinHttpOpenRequest failed";
        return false;
    }

    BOOL ok = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(req, nullptr);
    if (!ok) {
        DWORD err = GetLastError();
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        out_error = "HTTP request failed (err=" + std::to_string(err) + ")";
        return false;
    }

    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        WinHttpCloseHandle(req);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        out_error = "HTTP status " + std::to_string(status);
        return false;
    }

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
        const size_t old_sz = out_bytes.size();
        out_bytes.resize(old_sz + avail);
        DWORD read_bytes = 0;
        if (!WinHttpReadData(req, out_bytes.data() + old_sz, avail, &read_bytes)) {
            WinHttpCloseHandle(req);
            WinHttpCloseHandle(connect);
            WinHttpCloseHandle(session);
            out_error = "WinHttpReadData failed";
            return false;
        }
        out_bytes.resize(old_sz + read_bytes);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return true;
}

int sync_satellites_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    const char* urls[2] = {
        "https://celestrak.org/NORAD/elements/gp.php?GROUP=stations&FORMAT=json",
        "https://celestrak.org/NORAD/elements/gp.php?GROUP=visual&FORMAT=json",
    };

    struct SatRec {
        std::string name;
        uint32_t nid = 0;
        double epoch_jd = 0.0;
        float inc = 0.0f, raan = 0.0f, ecc = 0.0f, argp = 0.0f, ma = 0.0f, mm = 0.0f, bstar = 0.0f;
    };
    std::map<uint32_t, SatRec> seen;

    for (int i = 0; i < 2; ++i) {
        if (progress_cb) progress_cb(10.0f + i * 35.0f, "Downloading CelesTrak GP...");
        std::vector<std::uint8_t> raw;
        std::string err;
        if (!http_get_bytes(urls[i], raw, 25000, err)) {
            out_log += "CelesTrak warning: " + err + "\n";
            continue;
        }
        try {
            auto j = nlohmann::json::parse(raw.begin(), raw.end());
            if (j.is_array()) {
                for (const auto& it : j) {
                    const uint32_t nid = it.value("NORAD_CAT_ID", 0u);
                    if (nid == 0 || seen.count(nid)) continue;
                    SatRec r{};
                    r.nid = nid;
                    r.name = trim_copy(it.value("OBJECT_NAME", std::string("SAT")));
                    r.epoch_jd = iso_to_jd(it.value("EPOCH", std::string("")));
                    r.inc = it.value("INCLINATION", 0.0f);
                    r.raan = it.value("RA_OF_ASC_NODE", 0.0f);
                    r.ecc = it.value("ECCENTRICITY", 0.0f);
                    r.argp = it.value("ARG_OF_PERICENTER", 0.0f);
                    r.ma = it.value("MEAN_ANOMALY", 0.0f);
                    r.mm = it.value("MEAN_MOTION", 0.0f);
                    r.bstar = it.value("BSTAR", 0.0f);
                    seen[nid] = std::move(r);
                }
            }
        } catch (const std::exception& e) {
            out_log += std::string("JSON parse error: ") + e.what() + "\n";
        }
    }

    if (seen.empty()) {
        out_log += "No satellite elements downloaded.\n";
        return 0;
    }

    std::filesystem::create_directories(out_bin_path.parent_path());
    std::ofstream ofs(out_bin_path, std::ios::binary);
    if (!ofs.is_open()) {
        out_log += "Failed to open output file: " + out_bin_path.string() + "\n";
        return 0;
    }

    const uint32_t ver = 1;
    const uint32_t cnt = static_cast<uint32_t>(seen.size());
    ofs.write("SAT1", 4);
    write_pod(ofs, ver);
    write_pod(ofs, cnt);
    for (const auto& kv : seen) {
        const SatRec& r = kv.second;
        write_cstr(ofs, r.name, 28);
        write_pod(ofs, r.nid);
        write_pod(ofs, r.epoch_jd);
        write_pod(ofs, r.inc);
        write_pod(ofs, r.raan);
        write_pod(ofs, r.ecc);
        write_pod(ofs, r.argp);
        write_pod(ofs, r.ma);
        write_pod(ofs, r.mm);
        write_pod(ofs, r.bstar);
    }

    if (progress_cb) progress_cb(100.0f, "Satellites synced");
    out_log += "Saved satellites catalog: " + out_bin_path.string() + " (" + std::to_string(cnt) + " satellites)\n";
    return static_cast<int>(cnt);
}

int sync_openngc_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    if (progress_cb) progress_cb(5.0f, "Downloading OpenNGC...");
    std::vector<std::uint8_t> raw;
    std::string err;
    if (!http_get_bytes("https://raw.githubusercontent.com/mattiaverga/OpenNGC/master/database_files/NGC.csv", raw, 45000, err)) {
        out_log += "OpenNGC download error: " + err + "\n";
        return 0;
    }

    if (progress_cb) progress_cb(60.0f, "Parsing OpenNGC...");
    std::string text(reinterpret_cast<const char*>(raw.data()), raw.size());
    std::istringstream iss(text);
    std::string header_line;
    if (!std::getline(iss, header_line)) return 0;
    auto cols = split_csv_line(header_line, ';');
    std::unordered_map<std::string, size_t> col_idx;
    for (size_t i = 0; i < cols.size(); ++i) {
        col_idx[trim_copy(cols[i])] = i;
    }

    auto get_col = [&](const std::vector<std::string>& row, const char* name) -> std::string {
        auto it = col_idx.find(name);
        if (it == col_idx.end() || it->second >= row.size()) return {};
        return row[it->second];
    };

    struct DsoRec {
        float mag, ra, dec, size_arcmin, min_ax_arcmin, pos_ang_deg;
        std::string obj_id, disp_name, type_str;
    };
    std::vector<DsoRec> dsos;

    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        auto row = split_csv_line(line, ';');
        std::string otype = trim_copy(get_col(row, "Type"));
        if (otype.empty() || otype == "Dup" || otype == "NonEx" || otype == "*" || otype == "**") continue;

        double ra = 0.0, dec = 0.0;
        if (!parse_hms(get_col(row, "RA"), ra) || !parse_dms(get_col(row, "Dec"), dec)) continue;

        std::string raw_name = trim_copy(get_col(row, "Name"));
        std::string m_num = trim_copy(get_col(row, "M"));
        std::string obj_id = raw_name;
        if (!m_num.empty()) {
            double mv = 0.0;
            if (parse_double_opt(m_num, mv)) {
                obj_id = "M" + std::to_string(static_cast<int>(mv));
            }
        }
        std::string common = get_col(row, "Common names");
        size_t comma = common.find(',');
        if (comma != std::string::npos) common.resize(comma);
        common = trim_copy(common);
        std::string disp = common.empty() ? raw_name : common;

        double mag = 14.0;
        if (!parse_double_opt(get_col(row, "V-Mag"), mag)) {
            parse_double_opt(get_col(row, "B-Mag"), mag);
        }
        double maj = 5.0;
        if (parse_double_opt(get_col(row, "MajAx"), maj)) {
            maj = std::max(0.5, maj);
        } else {
            maj = 5.0;
        }
        double min_ax = 0.0;
        if (parse_double_opt(get_col(row, "MinAx"), min_ax)) {
            min_ax = std::clamp(min_ax, 0.2, maj);
        } else {
            min_ax = maj * 0.72;
        }
        double pos_ang = -1.0;
        if (parse_double_opt(get_col(row, "PosAng"), pos_ang)) {
            pos_ang = std::fmod(pos_ang + 360.0, 180.0);
        } else {
            pos_ang = -1.0;
        }

        dsos.push_back({static_cast<float>(mag), static_cast<float>(ra), static_cast<float>(dec),
                        static_cast<float>(maj), static_cast<float>(min_ax), static_cast<float>(pos_ang),
                        std::move(obj_id), std::move(disp), map_openngc_type(otype)});
    }

    std::sort(dsos.begin(), dsos.end(), [](const DsoRec& a, const DsoRec& b) { return a.mag < b.mag; });
    std::filesystem::create_directories(out_bin_path.parent_path());
    std::ofstream ofs(out_bin_path, std::ios::binary);
    if (!ofs.is_open()) return 0;

    const uint32_t ver = 2;
    const uint32_t cnt = static_cast<uint32_t>(dsos.size());
    ofs.write("DSO2", 4);
    write_pod(ofs, ver);
    write_pod(ofs, cnt);
    for (const auto& d : dsos) {
        write_cstr(ofs, d.obj_id, 16);
        write_cstr(ofs, d.disp_name, 40);
        write_cstr(ofs, d.type_str, 24);
        write_pod(ofs, d.ra);
        write_pod(ofs, d.dec);
        write_pod(ofs, d.mag);
        write_pod(ofs, d.size_arcmin);
        write_pod(ofs, d.min_ax_arcmin);
        write_pod(ofs, d.pos_ang_deg);
    }

    if (progress_cb) progress_cb(100.0f, "OpenNGC synced");
    out_log += "Saved OpenNGC catalog: " + out_bin_path.string() + " (" + std::to_string(cnt) + " DSOs)\n";
    return static_cast<int>(cnt);
}

int sync_hyg_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    if (progress_cb) progress_cb(5.0f, "Downloading HYG v4.1...");
    std::vector<std::uint8_t> raw_gz;
    std::string err;
    if (!http_get_bytes("https://www.astronexus.com/downloads/catalogs/hygdata_v41.csv.gz", raw_gz, 45000, err)) {
        out_log += "HYG download error: " + err + "\n";
        return 0;
    }

    if (progress_cb) progress_cb(45.0f, "Decompressing HYG...");
    std::string csv_text;
    if (!gunzip_bytes(raw_gz, csv_text)) {
        out_log += "HYG gunzip failed\n";
        return 0;
    }

    if (progress_cb) progress_cb(65.0f, "Parsing HYG stars...");
    std::istringstream iss(csv_text);
    std::string header_line;
    if (!std::getline(iss, header_line)) return 0;
    auto cols = split_csv_line(header_line, ',');
    std::unordered_map<std::string, size_t> col_idx;
    for (size_t i = 0; i < cols.size(); ++i) {
        col_idx[trim_copy(cols[i])] = i;
    }
    auto get_col = [&](const std::vector<std::string>& row, const char* name) -> std::string {
        auto it = col_idx.find(name);
        if (it == col_idx.end() || it->second >= row.size()) return {};
        return row[it->second];
    };

    struct StarRec {
        float ra, dec, mag, bv;
        uint32_t hip;
        std::string name;
    };
    std::vector<StarRec> stars;
    stars.reserve(120000);

    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        auto row = split_csv_line(line, ',');
        double mag = 0.0, ra = 0.0, dec = 0.0;
        if (!parse_double_opt(get_col(row, "mag"), mag) || mag < -10.0) continue;
        if (!parse_double_opt(get_col(row, "ra"), ra) || !parse_double_opt(get_col(row, "dec"), dec)) continue;

        double bv = 0.0;
        parse_double_opt(get_col(row, "ci"), bv);
        double hip_d = 0.0;
        uint32_t hip = parse_double_opt(get_col(row, "hip"), hip_d) ? static_cast<uint32_t>(hip_d) : 0u;

        std::string proper = trim_copy(get_col(row, "proper"));
        std::string bayer = trim_copy(get_col(row, "bayer"));
        std::string con = trim_copy(get_col(row, "con"));
        std::string flam = trim_copy(get_col(row, "flam"));
        std::string name;
        if (!proper.empty()) name = proper;
        else if (!bayer.empty() && !con.empty()) name = bayer + " " + con;
        else if (!flam.empty() && !con.empty()) name = flam + " " + con;
        else if (hip > 0) name = "HIP " + std::to_string(hip);
        else name = "HYG " + trim_copy(get_col(row, "id"));

        stars.push_back({static_cast<float>(ra), static_cast<float>(dec), static_cast<float>(mag), static_cast<float>(bv), hip, std::move(name)});
    }

    std::sort(stars.begin(), stars.end(), [](const StarRec& a, const StarRec& b) { return a.mag < b.mag; });
    std::filesystem::create_directories(out_bin_path.parent_path());
    std::ofstream ofs(out_bin_path, std::ios::binary);
    if (!ofs.is_open()) return 0;

    const uint32_t ver = 1;
    const uint32_t cnt = static_cast<uint32_t>(stars.size());
    ofs.write("HYG1", 4);
    write_pod(ofs, ver);
    write_pod(ofs, cnt);
    for (const auto& s : stars) {
        write_cstr(ofs, s.name, 16);
        write_pod(ofs, s.ra);
        write_pod(ofs, s.dec);
        write_pod(ofs, s.mag);
        write_pod(ofs, s.bv);
        write_pod(ofs, s.hip);
    }

    if (progress_cb) progress_cb(100.0f, "HYG synced");
    out_log += "Saved HYG catalog: " + out_bin_path.string() + " (" + std::to_string(cnt) + " stars)\n";
    return static_cast<int>(cnt);
}

bool sync_weather_native(
    double lat_deg,
    double lon_deg,
    const std::string& name,
    const std::filesystem::path& out_dir,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    char coord_buf[128];
    std::snprintf(coord_buf, sizeof(coord_buf), "latitude=%.5f&longitude=%.5f", lat_deg, lon_deg);

    if (progress_cb) progress_cb(10.0f, "Fetching 7-day forecast...");
    const std::string fc_url = std::string("https://api.open-meteo.com/v1/forecast?") + coord_buf +
        "&hourly=cloud_cover,cloud_cover_low,cloud_cover_mid,cloud_cover_high,visibility,relative_humidity_2m,temperature_2m,dew_point_2m&forecast_days=7&timezone=UTC";
    std::vector<std::uint8_t> raw_fc;
    std::string err;
    if (!http_get_bytes(fc_url, raw_fc, 30000, err)) {
        out_log += "Open-Meteo forecast error: " + err + "\n";
        return false;
    }

    nlohmann::json hourly_records = nlohmann::json::array();
    try {
        auto j = nlohmann::json::parse(raw_fc.begin(), raw_fc.end());
        const auto& h = j.at("hourly");
        const auto& times = h.at("time");
        auto num_or = [&](const char* key, size_t idx, double def) -> double {
            if (!h.contains(key) || !h[key].is_array() || idx >= h[key].size() || h[key][idx].is_null()) return def;
            return h[key][idx].get<double>();
        };
        for (size_t i = 0; i < times.size(); ++i) {
            std::string ts = times[i].get<std::string>();
            int yy = 2026, mo = 1, dd = 1, hh = 0;
            std::sscanf(ts.c_str(), "%d-%d-%dT%d", &yy, &mo, &dd, &hh);
            hourly_records.push_back({
                {"timestamp_utc", ts},
                {"year", yy}, {"month", mo}, {"day", dd}, {"hour", hh},
                {"cloud_cover_pct", num_or("cloud_cover", i, 0.0)},
                {"cloud_low_pct", num_or("cloud_cover_low", i, 0.0)},
                {"cloud_mid_pct", num_or("cloud_cover_mid", i, 0.0)},
                {"cloud_high_pct", num_or("cloud_cover_high", i, 0.0)},
                {"visibility_km", num_or("visibility", i, 20000.0) / 1000.0},
                {"humidity_pct", num_or("relative_humidity_2m", i, 60.0)},
                {"temperature_c", num_or("temperature_2m", i, 15.0)},
                {"dew_point_c", num_or("dew_point_2m", i, 8.0)},
            });
        }
    } catch (const std::exception& e) {
        out_log += std::string("Forecast parse error: ") + e.what() + "\n";
        return false;
    }

    if (progress_cb) progress_cb(35.0f, "Fetching 3-year ERA5 climatology...");
    const std::string era_url = std::string("https://archive-api.open-meteo.com/v1/archive?") + coord_buf +
        "&start_date=2023-01-01&end_date=2025-12-31&hourly=cloud_cover,relative_humidity_2m,temperature_2m&timezone=auto";
    std::vector<std::uint8_t> raw_era;
    nlohmann::json monthly_stats = nlohmann::json::array();
    if (http_get_bytes(era_url, raw_era, 45000, err)) {
        try {
            auto j = nlohmann::json::parse(raw_era.begin(), raw_era.end());
            const auto& h = j.at("hourly");
            const auto& times = h.at("time");
            double c_sum[13]{}, h_sum[13]{}, t_sum[13]{};
            int c_cnt[13]{}, h_cnt[13]{}, t_cnt[13]{}, clear_cnt[13]{};
            for (size_t i = 0; i < times.size(); ++i) {
                std::string ts = times[i].get<std::string>();
                int yy = 0, mo = 0, dd = 0, hh = 0;
                if (std::sscanf(ts.c_str(), "%d-%d-%dT%d", &yy, &mo, &dd, &hh) != 4) continue;
                if (mo < 1 || mo > 12 || !(hh >= 20 || hh <= 4)) continue;
                if (h.contains("cloud_cover") && i < h["cloud_cover"].size() && !h["cloud_cover"][i].is_null()) {
                    double cv = h["cloud_cover"][i].get<double>();
                    c_sum[mo] += cv;
                    ++c_cnt[mo];
                    if (cv < 30.0) ++clear_cnt[mo];
                }
                if (h.contains("relative_humidity_2m") && i < h["relative_humidity_2m"].size() && !h["relative_humidity_2m"][i].is_null()) {
                    h_sum[mo] += h["relative_humidity_2m"][i].get<double>();
                    ++h_cnt[mo];
                }
                if (h.contains("temperature_2m") && i < h["temperature_2m"].size() && !h["temperature_2m"][i].is_null()) {
                    t_sum[mo] += h["temperature_2m"][i].get<double>();
                    ++t_cnt[mo];
                }
            }
            auto round1 = [](double v) { return std::round(v * 10.0) / 10.0; };
            for (int m = 1; m <= 12; ++m) {
                double avg_c = c_cnt[m] ? (c_sum[m] / c_cnt[m]) : 50.0;
                double clr = c_cnt[m] ? (static_cast<double>(clear_cnt[m]) / c_cnt[m] * 100.0) : 50.0;
                double avg_h = h_cnt[m] ? (h_sum[m] / h_cnt[m]) : 70.0;
                double avg_t = t_cnt[m] ? (t_sum[m] / t_cnt[m]) : 12.0;
                monthly_stats.push_back({
                    {"month", m},
                    {"avg_night_cloud_pct", round1(avg_c)},
                    {"clear_night_prob_pct", round1(clr)},
                    {"avg_humidity_pct", round1(avg_h)},
                    {"avg_temp_c", round1(avg_t)},
                });
            }
        } catch (...) {
        }
    } else {
        out_log += "ERA5 archive warning: " + err + "\n";
    }

    if (progress_cb) progress_cb(65.0f, "Fetching NASA VIIRS light pollution...");
    nlohmann::json lp_json;
    bool has_lp = false;
    {
        const int zoom = 8;
        const int n_tiles = 1 << zoom;
        const std::filesystem::path cache_dir = out_dir / "cache_viirs";
        std::filesystem::create_directories(cache_dir);
        struct RgbTile {
            int w = 0, h = 0;
            std::vector<unsigned char> rgb;
        };
        std::map<std::pair<int, int>, RgbTile> tile_cache;

        auto latlon_to_tp = [&](double la, double lo, int& tx, int& ty, int& px, int& py) {
            double la_c = std::clamp(la, -85.0, 85.0);
            double lo_n = std::fmod(lo + 180.0, 360.0);
            if (lo_n < 0.0) lo_n += 360.0;
            lo_n -= 180.0;
            double fx = (lo_n + 180.0) / 360.0 * n_tiles;
            double la_r = la_c * kDegToRad;
            double fy = (1.0 - std::log(std::tan(la_r) + 1.0 / std::cos(la_r)) / kPi) * 0.5 * n_tiles;
            tx = std::clamp(static_cast<int>(std::floor(fx)) % n_tiles, 0, n_tiles - 1);
            ty = std::clamp(static_cast<int>(std::floor(fy)), 0, n_tiles - 1);
            px = std::clamp(static_cast<int>((fx - std::floor(fx)) * 256.0), 0, 255);
            py = std::clamp(static_cast<int>((fy - std::floor(fy)) * 256.0), 0, 255);
        };

        auto sample_luma = [&](double la, double lo, bool& ok) -> double {
            int tx = 0, ty = 0, px = 0, py = 0;
            latlon_to_tp(la, lo, tx, ty, px, py);
            auto key = std::make_pair(tx, ty);
            auto it = tile_cache.find(key);
            if (it == tile_cache.end()) {
                std::filesystem::path cpath = cache_dir / ("viirs_z8_" + std::to_string(tx) + "_" + std::to_string(ty) + ".png");
                std::vector<std::uint8_t> png_bytes;
                if (std::filesystem::exists(cpath)) {
                    std::ifstream ifs(cpath, std::ios::binary);
                    png_bytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
                } else {
                    std::string turl = "https://gibs.earthdata.nasa.gov/wmts/epsg3857/best/VIIRS_Black_Marble/default/2016-01-01/GoogleMapsCompatible_Level8/8/" +
                        std::to_string(ty) + "/" + std::to_string(tx) + ".png";
                    std::string terr;
                    if (!http_get_bytes(turl, png_bytes, 20000, terr)) {
                        ok = false;
                        return 0.0;
                    }
                    std::ofstream ofs(cpath, std::ios::binary);
                    ofs.write(reinterpret_cast<const char*>(png_bytes.data()), static_cast<std::streamsize>(png_bytes.size()));
                }
                int w = 0, h = 0, comp = 0;
                unsigned char* dec = stbi_load_from_memory(png_bytes.data(), static_cast<int>(png_bytes.size()), &w, &h, &comp, 3);
                if (!dec || w <= 0 || h <= 0) {
                    if (dec) stbi_image_free(dec);
                    ok = false;
                    return 0.0;
                }
                RgbTile tile{w, h, std::vector<unsigned char>(dec, dec + static_cast<size_t>(w) * h * 3)};
                stbi_image_free(dec);
                it = tile_cache.emplace(key, std::move(tile)).first;
            }
            const RgbTile& t = it->second;
            int sx = std::clamp(px, 0, t.w - 1);
            int sy = std::clamp(py, 0, t.h - 1);
            size_t idx = (static_cast<size_t>(sy) * t.w + sx) * 3;
            return 0.299 * t.rgb[idx] + 0.587 * t.rgb[idx + 1] + 0.114 * t.rgb[idx + 2];
        };

        bool viirs_ok = true;
        double center_luma = sample_luma(lat_deg, lon_deg, viirs_ok);
        if (viirs_ok) {
            double cos_lat = std::max(0.2, std::cos(lat_deg * kDegToRad));
            double ring_sum = 0.0;
            for (int deg = 0; deg < 360; deg += 45) {
                double rad = deg * kDegToRad;
                ring_sum += sample_luma(lat_deg + (6.0 / 111.0) * std::cos(rad), lon_deg + (6.0 / (111.0 * cos_lat)) * std::sin(rad), viirs_ok);
            }
            double regional_luma = ring_sum / 8.0;
            double combined = 0.65 * center_luma + 0.35 * regional_luma;

            const double th[9] = {3.0, 8.0, 18.0, 35.0, 65.0, 110.0, 160.0, 210.0, 999.0};
            const double sqs[9] = {21.95, 21.80, 21.50, 20.90, 19.90, 19.10, 18.50, 18.00, 17.50};
            int bortle = 9;
            double sqm = 17.50;
            for (int k = 0; k < 9; ++k) {
                if (combined < th[k]) {
                    bortle = k + 1;
                    sqm = sqs[k];
                    break;
                }
            }

            std::vector<double> az_dome;
            az_dome.reserve(72);
            const double dists[3] = {12.0, 28.0, 50.0};
            for (int az_deg = 0; az_deg < 360; az_deg += 5) {
                double rad = az_deg * kDegToRad;
                double acc = 0.0, w_sum = 0.0;
                for (double dk : dists) {
                    double w = 1.0 / (1.0 + dk / 22.0);
                    acc += sample_luma(lat_deg + (dk / 111.0) * std::cos(rad), lon_deg + (dk / (111.0 * cos_lat)) * std::sin(rad), viirs_ok) * w;
                    w_sum += w;
                }
                double val = std::clamp((acc / w_sum) / 140.0, 0.0, 1.0);
                az_dome.push_back(std::round(val * 10000.0) / 10000.0);
            }

            lp_json = {
                {"source", "NASA GIBS VIIRS_Black_Marble (2016-01-01, z=8)"},
                {"center_luma", std::round(center_luma * 100.0) / 100.0},
                {"regional_luma", std::round(regional_luma * 100.0) / 100.0},
                {"bortle_class", bortle},
                {"estimated_sqm", sqm},
                {"az_dome_72", az_dome},
            };
            has_lp = true;
        }
    }

    std::time_t now_t = std::time(nullptr);
    std::tm gmt{};
    gmtime_s(&gmt, &now_t);
    char ts_buf[32];
    std::strftime(ts_buf, sizeof(ts_buf), "%Y-%m-%dT%H:%M:%SZ", &gmt);

    nlohmann::json payload = {
        {"location_name", name},
        {"latitude_deg", lat_deg},
        {"longitude_deg", lon_deg},
        {"generated_utc", ts_buf},
        {"hourly_forecast_utc", hourly_records},
        {"monthly_climatology", monthly_stats},
    };
    if (has_lp) {
        payload["light_pollution"] = lp_json;
    }

    std::filesystem::create_directories(out_dir);
    std::filesystem::path out_path = out_dir / (name + ".json");
    std::ofstream ofs(out_path);
    if (!ofs.is_open()) return false;
    ofs << payload.dump(2);

    if (progress_cb) progress_cb(100.0f, "Weather synced");
    out_log += "Saved weather dataset: " + out_path.string() + "\n";
    return true;
}

bool sync_dem_terrarium_native(
    double center_lat_deg,
    double center_lon_deg,
    double radius_km,
    int zoom,
    const std::filesystem::path& out_dir,
    const std::string& name,
    const SyncProgressFn& progress_cb,
    std::string& out_log) {
    const double km_per_deg_lat = 111.32;
    const double cos_lat = std::max(0.05, std::cos(center_lat_deg * kDegToRad));
    const double d_lat = radius_km / km_per_deg_lat;
    const double d_lon = radius_km / (km_per_deg_lat * cos_lat);

    const double min_lat = std::max(-85.0, center_lat_deg - d_lat);
    const double max_lat = std::min(85.0, center_lat_deg + d_lat);
    const double min_lon = center_lon_deg - d_lon;
    const double max_lon = center_lon_deg + d_lon;

    const int n_tiles = 1 << zoom;
    auto deg_to_tile_float = [&](double la, double lo, double& tx, double& ty) {
        double lr = la * kDegToRad;
        tx = ((lo + 180.0) / 360.0) * n_tiles;
        ty = (1.0 - std::log(std::tan(lr) + 1.0 / std::cos(lr)) / kPi) * 0.5 * n_tiles;
    };

    double txf0 = 0.0, tyf0 = 0.0, txf1 = 0.0, tyf1 = 0.0;
    deg_to_tile_float(max_lat, min_lon, txf0, tyf0);
    deg_to_tile_float(min_lat, max_lon, txf1, tyf1);

    const int tx0 = std::max(0, static_cast<int>(std::floor(txf0)));
    const int tx1 = std::min(n_tiles - 1, static_cast<int>(std::floor(txf1)));
    const int ty0 = std::max(0, static_cast<int>(std::floor(tyf0)));
    const int ty1 = std::min(n_tiles - 1, static_cast<int>(std::floor(tyf1)));
    const int cols = tx1 - tx0 + 1;
    const int rows = ty1 - ty0 + 1;
    const int total_tiles = cols * rows;
    if (total_tiles <= 0 || cols > 64 || rows > 64) {
        out_log += "DEM tile grid out of bounds\n";
        return false;
    }

    const int mos_w = cols * 256;
    const int mos_h = rows * 256;
    std::vector<float> mosaic(static_cast<size_t>(mos_w) * mos_h, 0.0f);
    std::atomic<int> done_count{0};
    std::atomic<int> next_idx{0};
    std::mutex log_mtx;

    const int num_threads = std::min(8, total_tiles);
    std::vector<std::thread> workers;
    for (int t = 0; t < num_threads; ++t) {
        workers.emplace_back([&]() {
            while (true) {
                int idx = next_idx.fetch_add(1);
                if (idx >= total_tiles) break;
                int r = idx / cols;
                int c = idx % cols;
                int tx = tx0 + c;
                int ty = ty0 + r;
                std::string url = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/" +
                    std::to_string(zoom) + "/" + std::to_string(tx) + "/" + std::to_string(ty) + ".png";
                std::vector<std::uint8_t> png_bytes;
                std::string err;
                if (http_get_bytes(url, png_bytes, 20000, err)) {
                    int w = 0, h = 0, comp = 0;
                    unsigned char* rgb = stbi_load_from_memory(png_bytes.data(), static_cast<int>(png_bytes.size()), &w, &h, &comp, 3);
                    if (rgb && w == 256 && h == 256) {
                        for (int py = 0; py < 256; ++py) {
                            float* dst = &mosaic[static_cast<size_t>(r * 256 + py) * mos_w + static_cast<size_t>(c * 256)];
                            const unsigned char* src = &rgb[static_cast<size_t>(py) * 256 * 3];
                            for (int px = 0; px < 256; ++px) {
                                double elev = (src[px * 3] * 256.0 + src[px * 3 + 1] + src[px * 3 + 2] / 256.0) - 32768.0;
                                dst[px] = static_cast<float>(elev);
                            }
                        }
                    }
                    if (rgb) stbi_image_free(rgb);
                } else {
                    std::lock_guard<std::mutex> lk(log_mtx);
                    out_log += "Terrarium tile warning: " + err + "\n";
                }
                int d = done_count.fetch_add(1) + 1;
                if (progress_cb) {
                    std::lock_guard<std::mutex> lk(log_mtx);
                    progress_cb(static_cast<float>(d) / total_tiles * 85.0f, "Downloading Terrarium tiles...");
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    if (progress_cb) progress_cb(90.0f, "Resampling WGS84 DEM grid...");
    const int out_w = 512;
    const int out_h = 512;
    const double cell_lat = (max_lat - min_lat) / (out_h - 1);
    const double cell_lon = (max_lon - min_lon) / (out_w - 1);
    std::vector<float> out_elev(static_cast<size_t>(out_w) * out_h, 0.0f);

    for (int row = 0; row < out_h; ++row) {
        double lat = min_lat + row * cell_lat;
        double lr = lat * kDegToRad;
        double ty_f = (1.0 - std::log(std::tan(lr) + 1.0 / std::cos(lr)) / kPi) * 0.5 * n_tiles;
        double py_f = std::clamp((ty_f - ty0) * 256.0, 0.0, static_cast<double>(mos_h - 1));
        int py0 = static_cast<int>(std::floor(py_f));
        int py1 = std::min(mos_h - 1, py0 + 1);
        double fy = py_f - py0;

        for (int col = 0; col < out_w; ++col) {
            double lon = min_lon + col * cell_lon;
            double tx_f = ((lon + 180.0) / 360.0) * n_tiles;
            double px_f = std::clamp((tx_f - tx0) * 256.0, 0.0, static_cast<double>(mos_w - 1));
            int px0 = static_cast<int>(std::floor(px_f));
            int px1 = std::min(mos_w - 1, px0 + 1);
            double fx = px_f - px0;

            float e00 = mosaic[static_cast<size_t>(py0) * mos_w + px0];
            float e10 = mosaic[static_cast<size_t>(py0) * mos_w + px1];
            float e01 = mosaic[static_cast<size_t>(py1) * mos_w + px0];
            float e11 = mosaic[static_cast<size_t>(py1) * mos_w + px1];
            double e0 = e00 + (e10 - e00) * fx;
            double e1 = e01 + (e11 - e01) * fx;
            out_elev[static_cast<size_t>(row) * out_w + col] = static_cast<float>(e0 + (e1 - e0) * fy);
        }
    }

    std::filesystem::create_directories(out_dir);
    std::filesystem::path bin_path = out_dir / (name + ".bin");
    std::filesystem::path json_path = out_dir / (name + ".json");

    std::ofstream bofs(bin_path, std::ios::binary);
    if (!bofs.is_open()) return false;
    const uint32_t ver = 1;
    const int32_t w32 = out_w, h32 = out_h;
    const float nodata = -9999.0f;
    bofs.write("SDEM", 4);
    write_pod(bofs, ver);
    write_pod(bofs, w32);
    write_pod(bofs, h32);
    write_pod(bofs, min_lat);
    write_pod(bofs, min_lon);
    write_pod(bofs, cell_lat);
    write_pod(bofs, cell_lon);
    write_pod(bofs, nodata);
    bofs.write(reinterpret_cast<const char*>(out_elev.data()), static_cast<std::streamsize>(out_elev.size() * sizeof(float)));

    nlohmann::json meta = {
        {"name", name},
        {"format", "SDEM-v1"},
        {"crs", "EPSG:4326 (WGS84)"},
        {"width", out_w},
        {"height", out_h},
        {"origin_lat_deg", min_lat},
        {"origin_lon_deg", min_lon},
        {"cell_size_lat_deg", cell_lat},
        {"cell_size_lon_deg", cell_lon},
        {"nodata_value", nodata},
        {"bin_file", bin_path.filename().string()},
    };
    std::ofstream jofs(json_path);
    jofs << meta.dump(2);

    if (progress_cb) progress_cb(100.0f, "Terrarium DEM synced");
    out_log += "Saved SDEM tile: " + bin_path.string() + " (" + std::to_string(out_w) + "x" + std::to_string(out_h) + ")\n";
    return true;
}

}  // namespace astro_ui
