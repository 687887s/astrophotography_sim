#pragma once

#include <utility>
#include <vector>

#include "star_core/astro_math.hpp"

namespace star_core {

/// 星表恆星條目
struct CatalogStar {
    const char* name = "";
    EquatorialCoord eq;
    float mag = 1.0f;  // 視星等
    float bv = 0.0f;   // B-V 色指數（負值偏藍白，正值偏橘紅）
};

/// 星座連線資料
struct ConstellationDef {
    const char* name = "";
    std::vector<std::pair<int, int>> segments;  // 對應 get_bright_star_catalog() 索引對
};

/// 深空天體條目 (DSO: 梅西耶 / NGC)
struct DeepSkyObject {
    const char* id = "";
    const char* name = "";
    const char* type = "";  // Galaxy, Nebula, Open Cluster, Globular Cluster
    EquatorialCoord eq;
    float mag = 5.0f;
    float size_arcmin = 10.0f;
    const char* description = "";
};

/// 取得全天主要亮星與星座骨幹星目錄（純靜態唯讀資料，無外部檔案依賴）
const std::vector<CatalogStar>& get_bright_star_catalog();

/// 取得主要星座連線定義
const std::vector<ConstellationDef>& get_constellations();

/// 取得精選深空天體 (DSO) 目錄
const std::vector<DeepSkyObject>& get_deep_sky_objects();

/// 取得銀道分布背景微星（模擬 3.5~6.0 等繁星與銀河帶星點密集區）
const std::vector<CatalogStar>& get_background_stars();

}  // namespace star_core
