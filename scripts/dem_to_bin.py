"""
全球陸地 DEM 高程資料（Copernicus DEM / SRTM GeoTIFF / Open-Meteo 全球高程）前處理腳本。
將指定經緯度與半徑範圍裁切並轉存為 star_core 可快速讀取的二進位高程磚（.bin + .json metadata）。

二進位格式 (.bin) 規格（SDEM v1, Little-Endian）：
- magic: 4 bytes ("SDEM")
- version: uint32 (1)
- width: int32
- height: int32
- origin_lat_deg: float64 (西南角緯度，Row 0 對應最南端)
- origin_lon_deg: float64 (西南角經度，Col 0 對應最西端)
- cell_size_lat_deg: float64
- cell_size_lon_deg: float64
- nodata_value: float32
- elevations_m: width * height * float32 (Row-major，由南至北、由西至東)
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import struct
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path


def save_sdem_tile(
    output_dir: Path,
    name: str,
    elevations_row_major_south_to_north: list[float],
    width: int,
    height: int,
    origin_lat: float,
    origin_lon: float,
    cell_lat: float,
    cell_lon: float,
    nodata: float = -9999.0,
    progress_ascii: bool = False,
) -> None:
    """寫出 SDEM v1 .bin 與 .json metadata。"""
    output_dir.mkdir(parents=True, exist_ok=True)
    bin_path = output_dir / f"{name}.bin"
    json_path = output_dir / f"{name}.json"

    header = struct.pack(
        "<4sIii4df",
        b"SDEM",
        1,
        width,
        height,
        origin_lat,
        origin_lon,
        cell_lat,
        cell_lon,
        nodata,
    )
    body = struct.pack(f"<{len(elevations_row_major_south_to_north)}f", *elevations_row_major_south_to_north)
    bin_path.write_bytes(header + body)

    metadata = {
        "name": name,
        "format": "SDEM-v1",
        "crs": "EPSG:4326 (WGS84)",
        "width": width,
        "height": height,
        "origin_lat_deg": origin_lat,
        "origin_lon_deg": origin_lon,
        "cell_size_lat_deg": cell_lat,
        "cell_size_lon_deg": cell_lon,
        "nodata_value": nodata,
        "bin_file": bin_path.name,
    }
    json_path.write_text(json.dumps(metadata, indent=2, ensure_ascii=False), encoding="utf-8")
    if progress_ascii:
        print(f"Saved SDEM tile: {bin_path} ({width}x{height}) and {json_path}")
    else:
        print(f"已輸出高程磚：{bin_path} ({width}x{height}) 與 {json_path}")


def fetch_terrarium_tiles(
    center_lat: float,
    center_lon: float,
    radius_km: float,
    zoom: int,
    output_dir: Path,
    name: str,
    ascii_log: bool = False,
) -> None:
    """
    從 AWS / Mapzen Terrain Tiles (Terrarium PNG, 免金鑰極速 CDN) 下載涵蓋範圍的 XYZ 瓦片，
    重採樣至 WGS84 等經緯度網格並輸出 SDEM v1。
    """
    try:
        from io import BytesIO
        import numpy as np
        from PIL import Image
    except ImportError as exc:
        raise RuntimeError("Terrarium mode requires Pillow and numpy (pip install pillow numpy).") from exc

    km_per_deg_lat = 111.32
    cos_lat = max(0.05, math.cos(math.radians(center_lat)))
    d_lat = radius_km / km_per_deg_lat
    d_lon = radius_km / (km_per_deg_lat * cos_lat)

    min_lat = max(-85.0, center_lat - d_lat)
    max_lat = min(85.0, center_lat + d_lat)
    min_lon = center_lon - d_lon
    max_lon = center_lon + d_lon

    n_tiles = 1 << zoom

    def deg_to_tile_float(lat_deg: float, lon_deg: float) -> tuple[float, float]:
        lat_rad = math.radians(lat_deg)
        tx = ((lon_deg + 180.0) / 360.0) * n_tiles
        ty = (1.0 - math.log(math.tan(lat_rad) + 1.0 / math.cos(lat_rad)) / math.pi) * 0.5 * n_tiles
        return tx, ty

    tx_min_f, ty_min_f = deg_to_tile_float(max_lat, min_lon)
    tx_max_f, ty_max_f = deg_to_tile_float(min_lat, max_lon)

    tx0 = max(0, math.floor(tx_min_f))
    tx1 = min(n_tiles - 1, math.floor(tx_max_f))
    ty0 = max(0, math.floor(ty_min_f))
    ty1 = min(n_tiles - 1, math.floor(ty_max_f))

    cols = tx1 - tx0 + 1
    rows = ty1 - ty0 + 1
    mosaic_elev = np.zeros((rows * 256, cols * 256), dtype=np.float32)

    total_tiles = cols * rows
    if ascii_log:
        print(f"Fetching {total_tiles} Terrarium tile(s) (z={zoom}, radius={radius_km} km)...")
    else:
        print(f"正在下載 {total_tiles} 張 Terrarium 全球瓦片 (z={zoom}, 半徑={radius_km} km)...")

    tile_cache = output_dir / "tiles_terrarium" / f"z{zoom}"
    tile_cache.mkdir(parents=True, exist_ok=True)

    done = 0
    for ty in range(ty0, ty1 + 1):
        for tx in range(tx0, tx1 + 1):
            done += 1
            local_png = tile_cache / f"{tx}_{ty}.png"
            if not local_png.exists():
                url = f"https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{zoom}/{tx}/{ty}.png"
                req = urllib.request.Request(url, headers={"User-Agent": "Astrographer-sim/0.1"})
                with urllib.request.urlopen(req, timeout=20) as resp:
                    local_png.write_bytes(resp.read())
                if ascii_log:
                    print(f"  [{done}/{total_tiles}] Downloaded {tx}_{ty}.png ({local_png.stat().st_size / 1024.0:.1f} KB)")
                else:
                    print(f"  [{done}/{total_tiles}] 已下載 {tx}_{ty}.png ({local_png.stat().st_size / 1024.0:.1f} KB)")
            else:
                if ascii_log:
                    print(f"  [{done}/{total_tiles}] Cached {tx}_{ty}.png")
                else:
                    print(f"  [{done}/{total_tiles}] 使用快取 {tx}_{ty}.png")

            img = Image.open(local_png).convert("RGB")
            rgb = np.asarray(img, dtype=np.float32)
            elev = (rgb[:, :, 0] * 256.0 + rgb[:, :, 1] + rgb[:, :, 2] / 256.0) - 32768.0
            r_off = (ty - ty0) * 256
            c_off = (tx - tx0) * 256
            mosaic_elev[r_off : r_off + 256, c_off : c_off + 256] = elev

    # 重採樣至均勻 WGS84 SDEM 網格 (201x201)
    out_w, out_h = 201, 201
    cell_lat = (max_lat - min_lat) / (out_h - 1)
    cell_lon = (max_lon - min_lon) / (out_w - 1)

    lats_deg = min_lat + np.arange(out_h, dtype=np.float64) * cell_lat
    lons_deg = min_lon + np.arange(out_w, dtype=np.float64) * cell_lon

    lats_rad = np.radians(lats_deg)
    ty_grid = (1.0 - np.log(np.tan(lats_rad) + 1.0 / np.cos(lats_rad)) / math.pi) * 0.5 * n_tiles
    tx_grid = ((lons_deg + 180.0) / 360.0) * n_tiles

    py = np.clip((ty_grid - ty0) * 256.0, 0.0, mosaic_elev.shape[0] - 1.001)
    px = np.clip((tx_grid - tx0) * 256.0, 0.0, mosaic_elev.shape[1] - 1.001)

    y0 = np.floor(py).astype(np.int32)
    x0 = np.floor(px).astype(np.int32)
    y1 = y0 + 1
    x1 = x0 + 1
    wy = (py - y0)[:, None]
    wx = (px - x0)[None, :]

    v00 = mosaic_elev[np.ix_(y0, x0)]
    v10 = mosaic_elev[np.ix_(y0, x1)]
    v01 = mosaic_elev[np.ix_(y1, x0)]
    v11 = mosaic_elev[np.ix_(y1, x1)]

    resampled = (v00 * (1.0 - wx) + v10 * wx) * (1.0 - wy) + (v01 * (1.0 - wx) + v11 * wx) * wy
    save_sdem_tile(
        output_dir=output_dir,
        name=name,
        elevations_row_major_south_to_north=resampled.astype(np.float32).ravel().tolist(),
        width=out_w,
        height=out_h,
        origin_lat=min_lat,
        origin_lon=min_lon,
        cell_lat=cell_lat,
        cell_lon=cell_lon,
        progress_ascii=ascii_log,
    )


def convert_global_geotiff(
    geotiff_paths: list[Path],
    center_lat: float,
    center_lon: float,
    radius_km: float,
    output_dir: Path,
    name: str,
) -> None:
    """讀取全球 WGS84 GeoTIFF（如 Copernicus DEM / SRTM），依緯度動態換算經度範圍並裁切輸出 SDEM。"""
    try:
        import numpy as np
        import rasterio
        from rasterio.merge import merge
        from rasterio.windows import from_bounds
    except ImportError as exc:
        raise RuntimeError(
            "讀取 GeoTIFF 需要安裝 rasterio 與 numpy（例如：pip install rasterio numpy）。"
        ) from exc

    km_per_deg_lat = 111.32
    cos_lat = max(0.05, math.cos(math.radians(center_lat)))
    d_lat = radius_km / km_per_deg_lat
    d_lon = radius_km / (km_per_deg_lat * cos_lat)

    min_lon = center_lon - d_lon
    max_lon = center_lon + d_lon
    min_lat = max(-89.99, center_lat - d_lat)
    max_lat = min(89.99, center_lat + d_lat)

    datasets = [rasterio.open(p) for p in geotiff_paths]
    try:
        if len(datasets) == 1:
            ds = datasets[0]
            window = from_bounds(min_lon, min_lat, max_lon, max_lat, ds.transform)
            arr = ds.read(1, window=window, boundless=True, fill_value=-9999.0)
            win_transform = ds.window_transform(window)
            nodata = float(ds.nodata) if ds.nodata is not None else -9999.0
        else:
            mosaic, win_transform = merge(
                datasets,
                bounds=(min_lon, min_lat, max_lon, max_lat),
                nodata=-9999.0,
            )
            arr = mosaic[0]
            nodata = -9999.0
    finally:
        for ds in datasets:
            ds.close()

    if win_transform.e < 0:
        arr = np.flipud(arr)
        cell_lat = abs(float(win_transform.e))
        origin_lat = float(win_transform.f) + float(win_transform.e) * (arr.shape[0] - 1)
    else:
        cell_lat = float(win_transform.e)
        origin_lat = float(win_transform.f)

    cell_lon = abs(float(win_transform.a))
    origin_lon = float(win_transform.c)
    height, width = arr.shape

    arr_f32 = arr.astype(np.float32)
    save_sdem_tile(
        output_dir=output_dir,
        name=name,
        elevations_row_major_south_to_north=arr_f32.ravel().tolist(),
        width=int(width),
        height=int(height),
        origin_lat=origin_lat,
        origin_lon=origin_lon,
        cell_lat=cell_lat,
        cell_lon=cell_lon,
        nodata=nodata,
    )


def download_file_with_progress(url: str, dest_path: Path, label: str) -> bool:
    """使用多線程 HTTP Range 分片加速下載檔案，並即時顯示進度與速度 (KB/s)。若 404 回傳 False。"""
    part_path = dest_path.with_suffix(dest_path.suffix + ".part")
    try:
        head_req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "Astrographer-sim/0.1"})
        with urllib.request.urlopen(head_req, timeout=15) as head_resp:
            total_header = head_resp.headers.get("Content-Length")
            accept_ranges = head_resp.headers.get("Accept-Ranges", "").lower()
            total_bytes = int(total_header) if total_header and total_header.isdigit() else 0

        start_t = time.monotonic()

        # 若伺服器支援 Range 且檔案大於 256 KB，使用 12 線程分片平行下載（突破單連線跨境限速）
        if total_bytes > 262144 and "bytes" in accept_ranges:
            part_size = 262144  # 256 KB per chunk
            ranges = [
                (i, s, min(total_bytes - 1, s + part_size - 1))
                for i, s in enumerate(range(0, total_bytes, part_size))
            ]
            chunks: list[bytes | None] = [None] * len(ranges)
            lock = threading.Lock()
            downloaded = 0

            def fetch_chunk(item: tuple[int, int, int]) -> None:
                nonlocal downloaded
                idx, s_byte, e_byte = item
                for attempt in range(4):
                    try:
                        c_req = urllib.request.Request(
                            url,
                            headers={
                                "User-Agent": "Astrographer-sim/0.1",
                                "Range": f"bytes={s_byte}-{e_byte}",
                            },
                        )
                        with urllib.request.urlopen(c_req, timeout=20) as c_resp:
                            data = c_resp.read()
                        chunks[idx] = data
                        with lock:
                            downloaded += len(data)
                            elapsed = max(0.001, time.monotonic() - start_t)
                            speed_kbs = (downloaded / 1024.0) / elapsed
                            dl_mb = downloaded / (1024.0 * 1024.0)
                            tot_mb = total_bytes / (1024.0 * 1024.0)
                            pct = min(100.0, (downloaded / total_bytes) * 100.0)
                            print(
                                f"\r  [{label}] {dl_mb:.2f} / {tot_mb:.2f} MB ({pct:5.1f}%) | {speed_kbs:6.1f} KB/s (12x)",
                                end="",
                                flush=True,
                            )
                        return
                    except Exception:
                        if attempt == 3:
                            raise
                        time.sleep(0.5 * (attempt + 1))

            with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
                list(pool.map(fetch_chunk, ranges))
            print()

            with part_path.open("wb") as fp:
                for c in chunks:
                    if c is None:
                        raise RuntimeError("分片下載不完整")
                    fp.write(c)
            part_path.replace(dest_path)
            return True

        # 單線程備援
        req = urllib.request.Request(url, headers={"User-Agent": "Astrographer-sim/0.1"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            downloaded = 0
            chunk_size = 65536
            with part_path.open("wb") as fp:
                while True:
                    chunk = resp.read(chunk_size)
                    if not chunk:
                        break
                    fp.write(chunk)
                    downloaded += len(chunk)
                    elapsed = max(0.001, time.monotonic() - start_t)
                    speed_kbs = (downloaded / 1024.0) / elapsed
                    dl_mb = downloaded / (1024.0 * 1024.0)
                    print(
                        f"\r  [{label}] 已下載 {dl_mb:.2f} MB | {speed_kbs:6.1f} KB/s",
                        end="",
                        flush=True,
                    )
            print()
        part_path.replace(dest_path)
        return True
    except urllib.error.HTTPError as exc:
        if part_path.exists():
            part_path.unlink()
        if exc.code == 404:
            print(f"  [略過] {label} 不存在（可能為純海洋區域）。")
            return False
        raise
    except Exception:
        if part_path.exists():
            part_path.unlink()
        raise


def fetch_copernicus_tiles(
    center_lat: float,
    center_lon: float,
    radius_km: float,
    res_m: int,
    output_dir: Path,
    name: str,
) -> None:
    """
    直接從 AWS S3 公開 Copernicus DEM（90m GLO-90 或 30m GLO-30，免金鑰無 429 限制）
    下載涵蓋指定範圍的 1°x1° GeoTIFF Tile，並裁切輸出 SDEM v1。
    """
    try:
        import numpy  # noqa: F401
        import rasterio  # noqa: F401
    except ImportError as exc:
        raise RuntimeError(
            "讀取 GeoTIFF 需要安裝 rasterio 與 numpy，請先執行：pip install rasterio"
        ) from exc

    if res_m not in (30, 90):
        raise ValueError("--res 僅支援 30 或 90（公尺）。")

    bucket = "copernicus-dem-90m.s3.amazonaws.com" if res_m == 90 else "copernicus-dem-30m.s3.amazonaws.com"
    arcsec_tag = "30" if res_m == 90 else "10"

    km_per_deg_lat = 111.32
    cos_lat = max(0.05, math.cos(math.radians(center_lat)))
    d_lat = radius_km / km_per_deg_lat
    d_lon = radius_km / (km_per_deg_lat * cos_lat)

    lat_min_idx = math.floor(max(-89.99, center_lat - d_lat))
    lat_max_idx = math.floor(min(89.99, center_lat + d_lat))
    lon_min_idx = math.floor(center_lon - d_lon)
    lon_max_idx = math.floor(center_lon + d_lon)

    coords = [
        (lat_i, lon_i)
        for lat_i in range(lat_min_idx, lat_max_idx + 1)
        for lon_i in range(lon_min_idx, lon_max_idx + 1)
    ]

    tile_dir = output_dir / "tiles"
    tile_dir.mkdir(parents=True, exist_ok=True)
    tif_paths: list[Path] = []

    print(f"需處理 {len(coords)} 張 {res_m}m DEM Tile (範圍半徑 {radius_km} km)...")
    for idx, (lat_i, lon_i) in enumerate(coords, start=1):
        ns = "N" if lat_i >= 0 else "S"
        ew = "E" if lon_i >= 0 else "W"
        tile_id = f"Copernicus_DSM_COG_{arcsec_tag}_{ns}{abs(lat_i):02d}_00_{ew}{abs(lon_i):03d}_00_DEM"
        local_tif = tile_dir / f"{tile_id}.tif"
        if local_tif.exists():
            print(f"  [Tile {idx}/{len(coords)}] 使用快取：{local_tif.name}")
            tif_paths.append(local_tif)
        else:
            url = f"https://{bucket}/{tile_id}/{tile_id}.tif"
            print(f"  [Tile {idx}/{len(coords)}] 連線下載：{url}")
            if download_file_with_progress(url, local_tif, f"Tile {idx}/{len(coords)}"):
                tif_paths.append(local_tif)

    if not tif_paths:
        raise RuntimeError("指定範圍內無陸地 DEM Tile（若位於海上請改用 App 內的 Sea Level 模式）。")

    convert_global_geotiff(
        geotiff_paths=tif_paths,
        center_lat=center_lat,
        center_lon=center_lon,
        radius_km=radius_km,
        output_dir=output_dir,
        name=name,
    )


def write_synthetic_dem_tile(output_dir: Path, name: str = "sample_hehuanshan") -> None:
    """產生一組測試用合成山脈高程磚 (.bin + .json)，方便無實體 DEM 時驗證流程。"""
    width, height = 64, 64
    origin_lat, origin_lon = 24.10, 121.25
    cell_lat, cell_lon = 0.0002, 0.0002

    elevations = []
    for r in range(height):
        for c in range(width):
            elev = 3000.0 + 400.0 * ((r / height) * 0.5 + (c / width) * 0.5)
            elevations.append(float(elev))

    save_sdem_tile(
        output_dir=output_dir,
        name=name,
        elevations_row_major_south_to_north=elevations,
        width=width,
        height=height,
        origin_lat=origin_lat,
        origin_lon=origin_lon,
        cell_lat=cell_lat,
        cell_lon=cell_lon,
    )


def fetch_pygmt_tiles(
    center_lat: float,
    center_lon: float,
    radius_km: float,
    res_m: int,
    output_dir: Path,
    name: str,
    ascii_log: bool = False,
) -> None:
    """透過 PyGMT (load_earth_relief + load_earth_mask) 抓取全球地形與水文參考。"""
    try:
        import numpy as np
        import pygmt
    except ImportError as exc:
        raise RuntimeError(
            "PyGMT source requires 'pygmt' and 'numpy'. Use the pygmt2025 Python environment."
        ) from exc

    res_str = "01s" if res_m <= 30 else "03s"
    lat_pad = radius_km / 111.0
    lon_pad = radius_km / (111.0 * max(0.2, math.cos(math.radians(center_lat))))
    west = center_lon - lon_pad
    east = center_lon + lon_pad
    south = center_lat - lat_pad
    north = center_lat + lat_pad

    msg = f"Fetching PyGMT earth_relief ({res_str}) & earth_mask for [{west:.3f}, {east:.3f}, {south:.3f}, {north:.3f}]..."
    print(msg if ascii_log else f"正在透過 PyGMT 下載 {res_str} 全球地形與水文資料...", flush=True)

    grid = pygmt.datasets.load_earth_relief(
        resolution=res_str,
        region=[west, east, south, north],
        registration="gridline",
    )
    arr = np.asarray(grid.values, dtype=np.float32)
    lats = np.asarray(grid.coords["lat"].values, dtype=np.float64)
    lons = np.asarray(grid.coords["lon"].values, dtype=np.float64)

    # 確保由南向北、由西向東排列
    if lats.size >= 2 and lats[0] > lats[-1]:
        lats = lats[::-1]
        arr = arr[::-1, :]
    if lons.size >= 2 and lons[0] > lons[-1]:
        lons = lons[::-1]
        arr = arr[:, ::-1]

    arr = np.where(np.isnan(arr), -9999.0, arr)
    h, w = arr.shape
    cell_lat = float((lats[-1] - lats[0]) / max(1, h - 1))
    cell_lon = float((lons[-1] - lons[0]) / max(1, w - 1))
    save_sdem_tile(
        output_dir=output_dir,
        name=name,
        elevations_row_major_south_to_north=arr.ravel().tolist(),
        width=w,
        height=h,
        origin_lat=float(lats[0]),
        origin_lon=float(lons[0]),
        cell_lat=cell_lat,
        cell_lon=cell_lon,
        nodata=-9999.0,
        progress_ascii=ascii_log,
    )

    # 同步抓取 PyGMT 水文遮罩 (earth_mask) 存為 SURF v1 基礎水體圖層
    try:
        mgrid = pygmt.datasets.load_earth_mask(resolution="15s", region=[west, east, south, north])
        m_arr = np.asarray(mgrid.values, dtype=np.float32)
        m_lats = np.asarray(mgrid.coords["lat"].values, dtype=np.float64)
        if m_lats.size >= 2 and m_lats[0] > m_lats[-1]:
            m_arr = m_arr[::-1, :]
        # PyGMT earth_mask: 0=ocean, 1=land, 2=lake, 3=island_in_lake, 4=pond_in_island
        water_mask = np.where((m_arr == 0) | (m_arr == 2) | (m_arr == 4), 255, 0).astype(np.uint8)
        mh, mw = water_mask.shape
        rgba = np.zeros((mh, mw, 4), dtype=np.uint8)
        rgba[..., 0] = 60
        rgba[..., 2] = water_mask
        rgba[..., 3] = 255
        surf_path = output_dir / f"{name}_surface.bin"
        surf_hdr = struct.pack(
            "<4sIii4d",
            b"SURF",
            1,
            mw,
            mh,
            float(lats[0]),
            float(lons[0]),
            float(lats[-1]),
            float(lons[-1]),
        )
        surf_path.write_bytes(surf_hdr + rgba.tobytes())
        print(f"Saved PyGMT earth_mask water layer: {surf_path}" if ascii_log else f"已寫出 PyGMT 水文遮罩：{surf_path}", flush=True)
    except Exception as exc:
        print(f"PyGMT earth_mask warning: {exc}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="全球 DEM 轉 SDEM 二進位高程磚工具")
    parser.add_argument("--tif", type=Path, nargs="+", help="輸入的一或多個 WGS84 GeoTIFF 檔案路徑")
    parser.add_argument("--fetch-global", action="store_true", help="下載全球真實 DEM 並裁切")
    parser.add_argument("--fetch-presets", action="store_true", help="預先下載 App 內建預設觀測點 (Hehuanshan/Atacama/Tekapo) 真實 DEM")
    parser.add_argument("--source", type=str, default="terrarium", choices=["terrarium", "copernicus", "pygmt"], help="資料源：terrarium、copernicus 或 pygmt")
    parser.add_argument("--res", type=int, default=90, choices=[30, 90], help="copernicus 解析度：90m 或 30m")
    parser.add_argument("--ascii", action="store_true", help="輸出純英文 ASCII 訊息 (供 GUI 管線讀取)")
    parser.add_argument("--lat", type=float, default=24.1420, help="中心緯度 (WGS84)")
    parser.add_argument("--lon", type=float, default=121.2750, help="中心經度 (WGS84)")
    parser.add_argument("--radius-km", type=float, default=15.0, help="裁切半徑 (公里)")
    parser.add_argument("--name", type=str, default="real_dem", help="輸出檔名前綴")
    parser.add_argument("--out", type=Path, default=Path("data"), help="輸出目錄")
    parser.add_argument("--synthetic", action="store_true", help="產生合成測試高程磚")
    args = parser.parse_args()

    if args.fetch_presets:
        presets = [
            ("hehuanshan", 24.1420, 121.2750),
            ("atacama", -23.0234, -67.7538),
            ("tekapo", -43.9850, 170.4647),
        ]
        for p_name, p_lat, p_lon in presets:
            print(f"\n=== Fetching preset: {p_name} ({p_lat}, {p_lon}) ===")
            if args.source == "terrarium":
                fetch_terrarium_tiles(
                    center_lat=p_lat,
                    center_lon=p_lon,
                    radius_km=args.radius_km,
                    zoom=11,
                    output_dir=args.out,
                    name=p_name,
                    ascii_log=args.ascii,
                )
            elif args.source == "pygmt":
                fetch_pygmt_tiles(
                    center_lat=p_lat,
                    center_lon=p_lon,
                    radius_km=args.radius_km,
                    res_m=args.res,
                    output_dir=args.out,
                    name=p_name,
                    ascii_log=args.ascii,
                )
            else:
                fetch_copernicus_tiles(
                    center_lat=p_lat,
                    center_lon=p_lon,
                    radius_km=args.radius_km,
                    res_m=args.res,
                    output_dir=args.out,
                    name=p_name,
                )
    elif args.tif:
        convert_global_geotiff(
            geotiff_paths=args.tif,
            center_lat=args.lat,
            center_lon=args.lon,
            radius_km=args.radius_km,
            output_dir=args.out,
            name=args.name,
        )
    elif args.fetch_global:
        if args.source == "terrarium":
            fetch_terrarium_tiles(
                center_lat=args.lat,
                center_lon=args.lon,
                radius_km=args.radius_km,
                zoom=11,
                output_dir=args.out,
                name=args.name,
                ascii_log=args.ascii,
            )
        elif args.source == "pygmt":
            fetch_pygmt_tiles(
                center_lat=args.lat,
                center_lon=args.lon,
                radius_km=args.radius_km,
                res_m=args.res,
                output_dir=args.out,
                name=args.name,
                ascii_log=args.ascii,
            )
        else:
            fetch_copernicus_tiles(
                center_lat=args.lat,
                center_lon=args.lon,
                radius_km=args.radius_km,
                res_m=args.res,
                output_dir=args.out,
                name=args.name,
            )
    else:
        write_synthetic_dem_tile(args.out, name="sample_hehuanshan" if args.synthetic else args.name)
