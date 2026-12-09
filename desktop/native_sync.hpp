#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace astro_ui {

using SyncProgressFn = std::function<void(float pct, const std::string& msg)>;

bool http_get_bytes(
    const std::string& url,
    std::vector<std::uint8_t>& out_bytes,
    int timeout_ms,
    std::string& out_error);

int sync_satellites_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

int sync_openngc_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

int sync_hyg_native(
    const std::filesystem::path& out_bin_path,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

bool sync_weather_native(
    double lat_deg,
    double lon_deg,
    const std::string& name,
    const std::filesystem::path& out_dir,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

bool sync_dem_terrarium_native(
    double center_lat_deg,
    double center_lon_deg,
    double radius_km,
    int zoom,
    const std::filesystem::path& out_dir,
    const std::string& name,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

}  // namespace astro_ui
