# Astrographer-sim 架構與跨平台移植規範 (`ARCHITECTURE.md`)

## 1. 專案架構總覽

本專案採用「核心演算與平台渲染完全分離」的分層架構，確保天文與地形遮蔽演算法只需撰寫與驗證一次，即可同時服務 Windows 桌面原型、Android 原生 App 與 WebAssembly 前端。

```text
Astrographer-sim/
├── CMakeLists.txt              # 根目錄建置設定 (C++17, STAR_BUILD_DESKTOP / STAR_BUILD_TESTS)
├── vcpkg.json                  # Windows 桌面端相依套件清單 (glfw3, glad, imgui, catch2, nlohmann-json)
├── core/                       # [純 C++17] 靜態庫 star_core（嚴禁引入 OS / OpenGL API）
│   ├── include/star_core/
│   │   ├── astro_math.hpp      # 儒略日 JD、GMST/LST、RA/Dec -> Az/Alt 座標轉換
│   │   ├── dem_horizon.hpp     # SDEM 二進位高程讀取、雙線性內插、360° 光線步進遮蔽曲線
│   │   └── weather_types.hpp   # 氣象雲量資料結構與觀星清晰度計算
│   └── src/
├── desktop/                    # [Windows 原型] GLFW + GLAD + OpenGL 3.3 Core + Dear ImGui
│   └── main.cpp
├── scripts/                    # [Python 工具] DEM 轉檔 (.bin + .json) 與 CWA 氣象 API 介接
│   ├── dem_to_bin.py
│   └── cwa_weather_stub.py
└── tests/                      # [單元測試] 驗證亮星方位仰角與模擬山脈遮蔽精度
    └── test_astro_and_horizon.cpp
```

---

## 2. 編譯與執行指令（Windows 11）

### 2.1 僅建置純核心層 `star_core` 與單元測試（無需 vcpkg / OpenGL）

適用於快速驗證演算法或無圖形環境：

```powershell
cmake -B build -G Ninja -DSTAR_BUILD_DESKTOP=OFF -DSTAR_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

### 2.2 完整建置含 Windows OpenGL 桌面原型（MSVC + vcpkg）

前置需求：已安裝 **Visual Studio 2022（C++ 桌面開發）** 與 **vcpkg**（設定環境變數 `VCPKG_ROOT`）。

```powershell
# 從 Visual Studio x64 Native Tools Command Prompt 或已載入 MSVC 環境的終端執行
cmake -B build-desktop -G Ninja `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DSTAR_BUILD_DESKTOP=ON `
  -DSTAR_BUILD_TESTS=ON

cmake --build build-desktop
.\build-desktop\desktop\desktop_app.exe
```

---

## 3. 座標系與數學定義

### 3.1 天文地平座標系（Horizontal Coordinate System）
- **方位角（Azimuth, $A$）**：由**正北起算，順時針遞增**，範圍 $[0^\circ, 360^\circ)$。
  - 正北 $N = 0^\circ$、正東 $E = 90^\circ$、正南 $S = 180^\circ$、正西 $W = 270^\circ$。
- **仰角（Altitude, $h$）**：由理論地平線起算，範圍 $[-90^\circ, +90^\circ]$。
  - 地平線 $= 0^\circ$、天頂 $= +90^\circ$、地平線下方為負值。

### 3.2 3D 渲染右手定則座標系（Right-Handed Cartesian）
OpenGL 渲染層（`desktop/main.cpp`）與未來行動端 OpenGL ES / WebGL 統一採用以下右手定則：
- $+X$：正東（East）
- $+Y$：天頂（Up / Zenith）
- $-Z$：正北（North），故 $+Z$ 為正南（South）
- 檢驗右手定則：$\vec{X} \times \vec{Y} = \vec{E} \times \vec{U} = \vec{S} = +Z$。

地平座標 $(A, h)$ 至半徑 $R$ 球面 3D 座標轉換公式：
$$
x = R \cos(h) \sin(A), \quad y = R \sin(h), \quad z = -R \cos(h) \cos(A)
$$

### 3.3 地形遮蔽與地球曲率 / 大氣折射修正
`dem_horizon.cpp` 沿每個方位角槽位進行光線步進（Ray-marching），在水平距離 $d$ 處的有效高度差計算如下：
$$
\Delta h_{\text{eff}} = (h_{\text{target}} - h_{\text{obs}}) - (c_{\text{curv}} - c_{\text{refr}}) \frac{d^2}{2 R_{\oplus}}
$$
- $R_{\oplus} = 6,371,000\text{ m}$（地球平均半徑）
- 地球曲率係數 $c_{\text{curv}} = 1.0$（啟用時）
- 標準大氣折射係數 $c_{\text{refr}} = 0.13$（啟用時，模擬光線向下彎曲使遠方山峰視仰角略升）
- 該採樣點仰角 $\theta = \operatorname{atan2}(\Delta h_{\text{eff}}, d)$。

### 3.4 二進位高程磚格式（`SDEM` v1）
由 `scripts/dem_to_bin.py` 產出，採用 Little-Endian 緊密排列：
| 欄位 | 型別 | 說明 |
| --- | --- | --- |
| `magic` | `char[4]` | 固定 `"SDEM"` |
| `version` | `uint32` | 版本號 `1` |
| `width`, `height` | `int32` × 2 | 網格寬度（經度方向）與高度（緯度方向） |
| `origin_lat_deg`, `origin_lon_deg` | `float64` × 2 | 起始格點（西南角）經緯度 |
| `cell_size_lat_deg`, `cell_size_lon_deg` | `float64` × 2 | 每格解析度（度） |
| `nodata_value` | `float32` | 無效值標記（預設 `-9999.0`） |
| `elevations_m` | `float32[width * height]` | Row-major 高程陣列（公尺） |

---

## 4. 未來跨平台移植介面規範

### 4.1 移植至 Android NDK (JNI)

1. **Gradle / CMake 整合**：
   在 Android Studio 的 `app/build.gradle` 指向核心庫，或透過 `add_subdirectory` 引入並強制關閉桌面端：
   ```cmake
   set(STAR_BUILD_DESKTOP OFF CACHE BOOL "" FORCE)
   set(STAR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
   add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../core star_core_build)
   target_link_libraries(native-lib PRIVATE star_core::star_core log)
   ```
2. **建議 JNI 橋接介面（C 函式封裝）**：
   - `Java_com_astrographer_StarCoreBridge_computeStarHorizontal(JNIEnv*, jclass, double raHours, double decDeg, double latDeg, double lonDeg, double elevM, int year, int month, int day, int hour, int min, double sec)` $\rightarrow$ 回傳 `double[2]`（`[azimuth_deg, altitude_deg]`）。
   - `Java_com_astrographer_StarCoreBridge_computeHorizonFromBin(JNIEnv*, jclass, jstring binPath, double latDeg, double lonDeg, double elevM, double azStepDeg)` $\rightarrow$ 建議從 Android `AssetManager` 先將 `.bin` 解壓至 `context.filesDir` 後傳入路徑，回傳 `floatArray`（360°/step 仰角陣列）供 Kotlin / OpenGL ES / ARCore 疊加繪製。

### 4.2 移植至 Emscripten (WebAssembly / Wasm)

1. **編譯指令**（需啟用 Emscripten SDK `emsdk`）：
   ```bash
   emcmake cmake -B build-wasm -DSTAR_BUILD_DESKTOP=OFF -DSTAR_BUILD_TESTS=OFF
   cmake --build build-wasm
   ```
2. **介面匯出規範（`Embind` 或 `extern "C"`）**：
   - 在獨立的 `wasm/bindings.cpp` 連結 `star_core::star_core`，使用 `EMSCRIPTEN_BINDINGS(star_core)` 匯出 `UtcDateTime`、`GeoLocation`、`EquatorialCoord`、`HorizontalCoord`、`equatorial_to_horizontal` 與 `compute_horizon_profile`。
   - **DEM 載入建議**：瀏覽器端無法直接存取本機檔案系統，可由 JS `fetch()` 下載 `.bin` `ArrayBuffer` 後，透過 `FS.writeFile("/dem.bin", uint8Array)` 寫入 Emscripten MEMFS 再呼叫 `load_dem_binary("/dem.bin", grid)`，或直接新增接受 `const float*` 記憶體緩衝區的重載介面以達成零複製傳入。

### 4.3 移植前檢核清單（Portability Checklist）
- [x] `core/` 內僅使用標準 C++17 標頭檔（`<cmath>`, `<vector>`, `<string>`, `<fstream>`, `<algorithm>`）。
- [x] `core/` 嚴禁 `#include <windows.h>`、`<GL/...>` 或任何平台相依 SDK。
- [x] 二進位檔案讀取採逐欄位 `read` 而非整塊 `struct` 映射，避免不同 ABI 對齊差異。
- [x] `CMakeLists.txt` 提供 `STAR_BUILD_DESKTOP` 與 `STAR_BUILD_TESTS` 隔離目標。
