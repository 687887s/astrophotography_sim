#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "star_core/astro_math.hpp"

namespace astro_ui {

struct SkyPlateVertex;
struct BasicUbo;
class VulkanRenderer;

struct CuratedDsoDef {
    const char* id;
    const char* title;
    double ra_hours;
    double dec_deg;
    float w_arcmin;
    float h_arcmin;
    float pa_deg;
};

// 將天文影像四角/球面網格投影至當前觀測站地平天球座標
std::vector<SkyPlateVertex> build_sky_plate_mesh(
    double center_ra_hours,
    double center_dec_deg,
    float w_arcmin,
    float h_arcmin,
    float pa_deg,
    float r,
    float g,
    float b,
    float alpha,
    int subdiv,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius);

// 從本地 PNG/JPG 檔案解碼為 RGBA8
bool load_image_file_rgba(const std::filesystem::path& path, int& out_w, int& out_h, std::vector<std::uint8_t>& out_rgba);

// HEALPix NESTED 幾何工具（HiPS DSS2 圖磚對齊用）
std::int64_t healpix_ang2pix_nest(int order, double ra_hours, double dec_deg);
void healpix_pix_corners_nest(int order, std::int64_t ipix, star_core::EquatorialCoord out_corners[4]);
std::vector<SkyPlateVertex> build_healpix_tile_mesh(
    int order,
    std::int64_t ipix,
    float brightness,
    int subdiv,
    const star_core::GeoLocation& obs,
    const star_core::UtcDateTime& utc,
    float sky_radius);

// 精選梅西耶 / NGC 深空實景貼圖管理器
class DsoPlateManager {
public:
    struct PlateEntry {
        CuratedDsoDef def{};
        uint64_t tex_id = 0;
        bool failed = false;
    };

    ~DsoPlateManager();

    void init_catalog();
    void start_download_all(const std::filesystem::path& data_dir);
    void tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir, bool auto_fetch_if_empty = true);
    void clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir);
    void shutdown(VulkanRenderer& renderer);

    const std::vector<PlateEntry>& entries() const { return entries_; }
    std::size_t loaded_gpu_count() const;
    bool is_downloading() const { return downloading_.load(); }
    float progress() const { return progress_.load(); }
    std::string status_text() const;

private:
    struct DecodedPlate {
        std::size_t index = 0;
        int w = 0;
        int h = 0;
        std::vector<std::uint8_t> rgba;
    };

    std::vector<PlateEntry> entries_;
    std::atomic<bool> downloading_{false};
    std::atomic<bool> cancel_download_{false};
    std::atomic<float> progress_{0.0f};
    std::thread worker_;
    mutable std::mutex mtx_;
    std::string status_msg_;
    std::vector<DecodedPlate> ready_queue_;
    bool scanned_disk_ = false;
};

// DSS2 HiPS 全天區巡天圖磚串流與 LRU GPU 快取管理器
class HipsSurveyStreamer {
public:
    ~HipsSurveyStreamer();

    void tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir);
    void clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir);
    void update_and_draw(
        VulkanRenderer& renderer,
        const BasicUbo& basic_ubo,
        const std::filesystem::path& data_dir,
        double cam_ra_hours,
        double cam_dec_deg,
        float fov_deg,
        float aspect,
        float brightness,
        const star_core::GeoLocation& obs,
        const star_core::UtcDateTime& utc,
        float sky_radius);

    void shutdown(VulkanRenderer& renderer);

    int active_order() const { return last_order_; }
    std::size_t gpu_tile_count() const { return gpu_cache_.size(); }
    std::size_t pending_count() const;

private:
    struct TileKey {
        int order = 3;
        std::int64_t ipix = 0;
        bool operator==(const TileKey& o) const { return order == o.order && ipix == o.ipix; }
    };
    struct TileKeyHash {
        std::size_t operator()(const TileKey& k) const {
            return (static_cast<std::size_t>(k.order) << 40) ^ static_cast<std::size_t>(k.ipix);
        }
    };
    struct GpuTile {
        uint64_t tex_id = 0;
        uint64_t last_used_frame = 0;
    };
    struct DecodedTile {
        TileKey key;
        int w = 0;
        int h = 0;
        std::vector<std::uint8_t> rgba;
    };

    void ensure_worker(const std::filesystem::path& data_dir);

    std::unordered_map<TileKey, GpuTile, TileKeyHash> gpu_cache_;
    std::unordered_map<TileKey, bool, TileKeyHash> inflight_or_failed_;
    std::vector<TileKey> request_queue_;
    std::vector<DecodedTile> decoded_queue_;
    mutable std::mutex mtx_;
    std::thread worker_;
    std::atomic<bool> stop_worker_{false};
    std::filesystem::path cache_root_;
    uint64_t frame_counter_ = 0;
    int last_order_ = 3;
};

// 全天銀河盤面實景貼圖 (Mellinger Optical All-Sky CAR Panorama, 單張 2048x1024 無接縫)
class MilkyWayPanorama {
public:
    ~MilkyWayPanorama();

    void tick_upload(VulkanRenderer& renderer, const std::filesystem::path& data_dir, bool auto_fetch_if_empty = true);
    void draw(
        VulkanRenderer& renderer,
        const BasicUbo& basic_ubo,
        float brightness,
        const star_core::GeoLocation& obs,
        const star_core::UtcDateTime& utc,
        float sky_radius,
        bool edge_feather = true);
    void clear_cache(VulkanRenderer& renderer, const std::filesystem::path& data_dir);
    void shutdown(VulkanRenderer& renderer);

    bool is_ready() const { return tex_id_ != 0; }
    bool is_downloading() const { return downloading_.load(); }
    std::string status_text() const;

private:
    void start_download(const std::filesystem::path& data_dir);

    uint64_t tex_id_ = 0;
    bool scanned_disk_ = false;
    std::atomic<bool> downloading_{false};
    std::atomic<bool> cancel_download_{false};
    std::thread worker_;
    mutable std::mutex mtx_;
    std::string status_msg_;
    bool has_decoded_ = false;
    int decoded_w_ = 0;
    int decoded_h_ = 0;
    std::vector<std::uint8_t> decoded_rgba_;

    std::vector<SkyPlateVertex> cached_verts_;
    double cached_lat_ = 999.0;
    double cached_lon_ = 999.0;
    double cached_time_key_ = -1.0;
    float cached_brightness_ = -1.0f;
    bool cached_edge_feather_ = true;
};

}  // namespace astro_ui
