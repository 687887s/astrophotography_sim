#pragma once

#include <filesystem>
#include <string>

#include "native_sync.hpp"

namespace astro_ui {

bool sync_surface_mvt_native(
    const std::filesystem::path& dem_json_path,
    double obs_lat_deg,
    double obs_lon_deg,
    int out_size,
    const SyncProgressFn& progress_cb,
    std::string& out_log);

}  // namespace astro_ui
