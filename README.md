# Astrographer-sim

跨平台 3D 天文觀星與星空攝影模擬規劃工具（C++17 / Vulkan / Dear ImGui / Python），結合真實全球數值地形（DEM）、地表覆蓋與 3D 建物道路環境、全天恆星／深空天體／太陽系／人造衛星模擬，以及氣象雲量與暗空光害評估。

---

## 主要功能

### 1. 星空與天體模擬
- **真實全天星表與深空天體**：
  - 支援 **HYG v4.1**（整合 Hipparcos、Yale Bright Star Catalog、Gliese，共 **119,625 顆恆星**，依 B-V 色指數計算恆星色溫 RGB）。
  - 支援 **OpenNGC**（整合 Messier、NGC、IC，共 **12,519 筆深空天體**）。
  - **依 FOV 縮放自適應顯示**：廣角（70°–220°）保持清爽，拉近長焦（如 35°–10°）時自動逐步浮現至 12.8 等恆星與 14.5 等深空天體，並支援全域點擊鎖定天體與快速搜尋。
  - **寫實天區影像疊加**：支援本地／線上串流銀河全景（Milky Way Panorama）與深空天體高解析影像圖磚（DSS2 / HiPS Survey）。
  - **晝夜與暮光真實可見度**：依太陽仰角於白天自動隱藏星星、星座與銀河，僅於暮光後依星等漸現。
- **太陽系天體與衛星**：
  - 離線推算太陽、月球（含月相與亮面照明）與七大行星（水星至海王星）即時位置與視星等。
  - 放大至 **FOV ≤ 25°** 時顯示木衛一～四（Io / Europa / Ganymede / Callisto）與土衛六（Titan）。
- **人造衛星軌道推算**：
  - 由 CelesTrak 下載空間站（ISS、CSS）與明亮衛星軌道根數，即時以開普勒＋$J_2$ 地球扁率進動計算站心位置，並自動判斷是否受陽光照射（未落入地球陰影）。

### 2. 真實 3D 地形、地表材質與環境
- **全球 DEM 數值地形下載與 360° 天際線遮擋**：
  - 支援 AWS Terrarium、Copernicus GLO-30 與 PyGMT 全球地形資料，內建地球曲率與大氣折射修正。
  - 支援**球極平面投影（魚眼 15°–220°）**與**針孔透視投影**。
- **4096×4096 真實地表材質與 3D 地景生成**：
  - 結合 **ESA WorldCover 10m** 地表分類與 **OpenFreeMap MVT（`.pbf`）**全地圖 `z=14` 向量圖磚。
  - 自動建立 **3D 樹木**（含樹幹與高度差異）、**3D 建築物**（含高度與夜晚窗燈）、**3D 電線桿與柔和局部路燈光暈**，並以「先水體、後道路」順序繪製橋樑與河川。
  - 提供各圖層獨立開關（植被/樹木、3D 建築物、道路/電線桿、河湖水體）與燈光開關（建築物燈光、路燈燈光）。

### 3. 天文攝影構圖、雲台規劃與氣象光害
- **攝影機與雲台模擬**：支援 Full Frame / APS-C / M4/3 / 1-inch 感光元件構圖框、焦段調整、三分線、NPF 法則建議快門，以及固定三腳架／經緯儀（含場旋計算）／赤道儀追蹤模式。
- **氣象預報與光害評估**：整合未來 7 天分層雲量（低／中／高雲）、過去 3 年 ERA5 夜間晴夜氣候統計，以及 NASA VIIRS Black Marble 全球夜間光害圖資（推算 Bortle 等級與 SQM）。
- **設定保存與圖資清理**：自動存取偏好設定至 `data/user_config.json`（排除雲台與構圖狀態），並於介面提供 MVT、DEM 圖磚、氣象／光害與材質建物快取一鍵清理功能。

---

## 建置與資料準備

### 環境需求
- **C++ 建置**：CMake 3.20+、MSVC (Visual Studio 2022 Build Tools)、Ninja、支援 Vulkan 的顯示卡驅動程式
- **相依套件（透過 `vcpkg.json` Manifest 模式自動安裝）**：`glfw3`、`vulkan-headers`、`vulkan-loader`、`shaderc`、`imgui`（`glfw-binding`、`vulkan-binding`）、`nlohmann-json`、`zlib`、`stb`、`catch2`
- **Python 腳本**（僅選用離線／進階資料抓取，如 PyGMT、Copernicus GLO-30 時需要；一般使用已由 C++ 原生同步模組內建處理）：Python 3.10+（`numpy`、`Pillow`、`rasterio`，選用 `pygmt`）

### 編譯與測試
可使用 `CMakePresets.json` 快速建置（預設 Toolchain 路徑為 `C:/vcpkg/scripts/buildsystems/vcpkg.cmake`）：
```powershell
cmake --preset desktop-release
cmake --build --preset desktop-release
ctest --test-dir build-release --output-on-failure
```

或手動指定 vcpkg Toolchain：
```powershell
cmake -B build-desktop -S . -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure
```

### 操作快捷鍵
- **滑鼠左鍵拖曳**：旋轉視角方向（方位角／仰角）
- **滑鼠滾輪**：縮放視場角（FOV）
- **滑鼠左鍵點擊天體**：選取並鎖定目標天體
- **`H`**：隱藏／顯示操作介面面板
- **`F11` / `Alt + Enter`**：切換全螢幕
- **`Esc`**：退出全螢幕

### 下載／更新星表與衛星目錄
程式啟動與介面內已支援原生同步（OpenNGC、CelesTrak 衛星、AWS Terrarium DEM、ESA WorldCover + OpenFreeMap MVT、Open-Meteo 與 VIIRS 光害）；若需手動透過 Python 重建星表，可執行：
```powershell
python scripts/fetch_catalogs.py --out data
```

### 專案目錄結構
- `core/`：純 C++17 核心天文計算、DEM 天際線遮擋、攝影構圖與氣象資料結構（不依賴圖形 API）
- `desktop/`：桌面端 Vulkan 渲染器、Dear ImGui 介面、原生網路圖資同步與主程式
- `tests/`：Catch2 單元測試
- `scripts/`：Python 資料抓取與 DEM 轉換腳本
- `data/`：星表、預設觀測站 DEM 與執行期快取目錄

---

## 開源資料與引用來源 (Open-Source Data & Attribution)

本專案所使用的各項公開資料集與開源軟體皆依其授權規範使用與標註如下：

### 天文星表與軌道資料
1. **HYG Database v4.1 (Hipparcos + Yale Bright Star Catalog + Gliese)**
   - 來源：Astronexus HYG Database (<https://www.astronexus.com/hyg>)
   - 授權：Creative Commons Attribution-ShareAlike 4.0 (CC BY-SA 4.0)
   - 引用：*Nash, D. (2024). The HYG Database v4.1. Astronexus. Incorporates data from ESA Hipparcos (1997), Yale Bright Star Catalog 5th Edition (Hoffleit & Warren, 1991), and Gliese Catalog of Nearby Stars.*
2. **OpenNGC**
   - 來源：<https://github.com/mattiaverga/OpenNGC>
   - 授權：Creative Commons Attribution-ShareAlike 4.0 (CC BY-SA 4.0)
   - 引用：*Verga, M. OpenNGC: An open-source database of NGC/IC and Messier deep-sky objects.*
3. **JPL Standish J2000.0 Planetary Ephemeris Elements**
   - 來源：NASA JPL Solar System Dynamics (<https://ssd.jpl.nasa.gov/planets/approx_pos.html>)
   - 引用：*Standish, E. M. "Keplerian Elements for Approximate Positions of the Major Planets", JPL Solar System Dynamics.*
4. **CelesTrak GP / OMM Satellite Orbital Elements**
   - 來源：<https://celestrak.org/>
   - 引用：*Kelso, T. S. CelesTrak NORAD General Perturbations (GP) Orbital Elements.*

### 地形、地表分類與向量地圖圖資
5. **ESA WorldCover 10m v200 (2021)**
   - 來源：<https://esa-worldcover.org/>
   - 授權：Creative Commons Attribution 4.0 (CC BY 4.0)
   - 引用：*Zanaga, D., Van De Kerchove, R., Daems, D., De Keersmaecker, W., Brockmann, C., Kirches, G., Wevers, J., Cartus, O., Santoro, M., Fritz, S., Lesiv, M., Herold, M., Tsendbazar, N. E., Xu, P., Ramoino, F., & Arino, O. (2022). ESA WorldCover 10 m 2021 v200. Zenodo. <https://doi.org/10.5281/zenodo.7254221>*
6. **OpenStreetMap & OpenFreeMap (OpenMapTiles Schema)**
   - 來源：<https://openfreemap.org/> / <https://www.openstreetmap.org/> / <https://overpass-api.de/>
   - 授權：Open Database License (ODbL 1.0)
   - 引用：*© OpenStreetMap contributors (<https://www.openstreetmap.org/copyright>). Vector tiles served by OpenFreeMap (<https://openfreemap.org/>).*
7. **AWS Open Data Terrain Tiles (Mapzen Terrarium)**
   - 來源：<https://registry.opendata.aws/terrain-tiles/>
   - 授權：彙整多種公開高程資料（Copernicus / SRTM / ETOPO1 / ArcticDEM 等），依各原始資料授權使用。
   - 引用：*Mapzen Terrain Tiles / AWS Open Data Registry (Elevation Tiles).*
8. **Copernicus DEM GLO-30**
   - 來源：<https://registry.opendata.aws/copernicus-dem/>
   - 授權：Copernicus DEM License (ESA)
   - 引用：*© DLR e.V. 2010–2014 and © Airbus Defence and Space GmbH 2014–2018 provided under COPERNICUS by the European Union and ESA.*
9. **PyGMT / Generic Mapping Tools (GMT)**
   - 來源：<https://www.pygmt.org/>
   - 授權：BSD-3-Clause (PyGMT) / LGPL-3.0 (GMT)
   - 引用：*Tian, D., Uieda, L., Leong, W. J., Fröhlich, Y., Schlitzer, W., Grund, M., Jones, M., Toney, L., Yao, J., Magen, Y., Tong, J.-H., Materna, K., Belem, A., Newton, T., Anant, A., Ziebarth, M., Quinn, J., & Wessel, P. (2024). PyGMT: A Python interface for the Generic Mapping Tools. Zenodo.*

### 氣象預報與夜間光害資料
10. **Open-Meteo Forecast & ERA5 Historical Weather API**
    - 來源：<https://open-meteo.com/>
    - 授權：Creative Commons Attribution 4.0 (CC BY 4.0)
    - 引用：*Zippenfenig, P. Open-Meteo.com Weather API. ERA5 data: Hersbach, H. et al., Copernicus Climate Change Service (C3S) Climate Data Store (CDS).*
11. **NASA GIBS / VIIRS Black Marble**
    - 來源：<https://earthdata.nasa.gov/gibs> / <https://blackmarble.gsfc.nasa.gov/>
    - 引用：*NASA Global Imagery Browse Services (GIBS) / Román, M. O. et al. (2018), NASA's Black Marble nighttime lights product suite, Remote Sensing of Environment.*

### 第三方開源程式庫
- **Vulkan** (<https://www.vulkan.org/>, Apache-2.0 License)
- **shaderc** (<https://github.com/google/shaderc>, Apache-2.0 License)
- **Dear ImGui** (<https://github.com/ocornut/imgui>, MIT License)
- **GLFW** (<https://www.glfw.org/>, zlib/libpng License)
- **nlohmann/json** (<https://github.com/nlohmann/json>, MIT License)
- **zlib** (<https://zlib.net/>, zlib License)
- **stb** (<https://github.com/nothings/stb>, MIT / Public Domain)
- **Catch2** (<https://github.com/catchorg/Catch2>, BSL-1.0 License)
- **Rasterio / GDAL / NumPy / Pillow** (BSD / MIT / X-MIT Licenses)
