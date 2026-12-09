"""
全球地表材質與向量圖層抓取腳本（Stage F）：
整合：
1. ESA WorldCover 10m v200 (2021) 公開 COG GeoTIFF（森林、灌木、草原、農地、都市、沙漠/裸岩、冰雪、水體）
2. OpenStreetMap Overpass API（真實道路網、建築物輪廓、湖泊/溪流向量，含多節點自動備援）

輸出：SURF v1 二進位材質磚 (<name>_surface.bin, RGBA8, 由南向北、由西向東排列)
- R: ESA WorldCover 分類碼 (10=森林, 20=灌木, 30=草原, 40=農地, 50=建築, 60=裸地/沙漠/岩石, 70=冰雪, 80=水體, 90=濕地)
- G: 道路強度 (0=無, 150=產業道路/林道, 210=一般公路, 255=主幹道)
- B: 水體強度 (0=陸地, 255=湖泊/溪流/海洋)
- A: OSM 建築物輪廓遮罩 (0=無建築, 255=建築物)
"""

from __future__ import annotations

import argparse
import concurrent.futures
import gzip
import json
import math
import os
import struct
import sys
import time
import urllib.parse
import urllib.request
import zlib
from pathlib import Path


def worldcover_tile_name(lat: float, lon: float) -> str:
    lat_sw = int(math.floor(lat / 3.0) * 3)
    lon_sw = int(math.floor(lon / 3.0) * 3)
    ns = "N" if lat_sw >= 0 else "S"
    ew = "E" if lon_sw >= 0 else "W"
    return f"{ns}{abs(lat_sw):02d}{ew}{abs(lon_sw):03d}"


def fetch_worldcover_window(
    south: float, north: float, west: float, east: float, out_w: int, out_h: int, ascii_log: bool
):
    import numpy as np

    grid = np.full((out_h, out_w), 60, dtype=np.uint8)
    try:
        import rasterio
        from rasterio.enums import Resampling
        from rasterio.windows import from_bounds
    except ImportError:
        print("rasterio not installed; skipping ESA WorldCover COG.", flush=True)
        return grid

    tiles: set[str] = set()
    for la in (south, 0.5 * (south + north), north):
        for lo in (west, 0.5 * (west + east), east):
            tiles.add(worldcover_tile_name(la, lo))

    env_kw: dict[str, str] = {
        "GDAL_DISABLE_READDIR_ON_OPEN": "EMPTY_DIR",
        "CPL_VSIL_CURL_ALLOWED_EXTENSIONS": ".tif",
        "GDAL_HTTP_UNSAFESSL": "YES",
    }

    for tile in sorted(tiles):
        url = f"https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/ESA_WorldCover_10m_2021_v200_{tile}_Map.tif"
        msg = f"Reading ESA WorldCover 10m COG ({tile})..." if ascii_log else f"正在裁切讀取 ESA WorldCover 10m 地表分類 ({tile})..."
        print(msg, flush=True)
        try:
            with rasterio.Env(**env_kw):
                with rasterio.open(url) as src:
                    b = src.bounds
                    i_west = max(west, b.left)
                    i_east = min(east, b.right)
                    i_south = max(south, b.bottom)
                    i_north = min(north, b.top)
                    if i_west >= i_east or i_south >= i_north:
                        continue
                    win = from_bounds(i_west, i_south, i_east, i_north, src.transform)
                    col0 = max(0, int(math.floor((i_west - west) / (east - west) * out_w)))
                    col1 = min(out_w, int(math.ceil((i_east - west) / (east - west) * out_w)))
                    row_n0 = max(0, int(math.floor((north - i_north) / (north - south) * out_h)))
                    row_n1 = min(out_h, int(math.ceil((north - i_south) / (north - south) * out_h)))
                    sub_w = max(1, col1 - col0)
                    sub_h = max(1, row_n1 - row_n0)
                    data = src.read(1, window=win, out_shape=(sub_h, sub_w), resampling=Resampling.nearest)
                    data_sn = data[::-1, :]
                    s_row0 = out_h - row_n1
                    s_row1 = out_h - row_n0
                    valid = data_sn > 0
                    sub_dst = grid[s_row0:s_row1, col0:col1]
                    sub_dst[valid] = data_sn[valid]
        except Exception as exc:
            print(f"WorldCover {tile} warning: {exc}", flush=True)
    return grid


def _read_varint(buf: bytes, pos: int) -> tuple[int, int]:
    res = 0
    shift = 0
    while pos < len(buf):
        b = buf[pos]
        pos += 1
        res |= (b & 0x7F) << shift
        if not (b & 0x80):
            return res, pos
        shift += 7
    return res, pos


def _zigzag(n: int) -> int:
    return (n >> 1) ^ -(n & 1)


def _skip_field(buf: bytes, pos: int, wire_type: int) -> int:
    if wire_type == 0:
        _, pos = _read_varint(buf, pos)
        return pos
    if wire_type == 1:
        return pos + 8
    if wire_type == 2:
        ln, pos = _read_varint(buf, pos)
        return pos + ln
    if wire_type == 5:
        return pos + 4
    return len(buf)


def _decode_mvt_value(buf: bytes) -> object:
    pos = 0
    end = len(buf)
    while pos < end:
        tag, pos = _read_varint(buf, pos)
        fn = tag >> 3
        wt = tag & 7
        if fn == 1 and wt == 2:
            ln, pos = _read_varint(buf, pos)
            return buf[pos : pos + ln].decode("utf-8", "replace")
        if fn == 2 and wt == 5:
            return struct.unpack_from("<f", buf, pos)[0]
        if fn == 3 and wt == 1:
            return struct.unpack_from("<d", buf, pos)[0]
        if fn in (4, 5) and wt == 0:
            v, pos = _read_varint(buf, pos)
            return v
        if fn == 6 and wt == 0:
            v, pos = _read_varint(buf, pos)
            return _zigzag(v)
        if fn == 7 and wt == 0:
            v, pos = _read_varint(buf, pos)
            return v != 0
        pos = _skip_field(buf, pos, wt)
    return None


def _decode_mvt_geom(geom_ints: list[int], geom_type: int) -> list[list[tuple[int, int]]]:
    rings: list[list[tuple[int, int]]] = []
    cur: list[tuple[int, int]] = []
    cx, cy = 0, 0
    i = 0
    n = len(geom_ints)
    while i < n:
        cmd_int = geom_ints[i]
        i += 1
        cmd = cmd_int & 7
        cnt = cmd_int >> 3
        if cmd == 1:  # MoveTo
            if cur:
                rings.append(cur)
                cur = []
            for _ in range(cnt):
                if i + 1 >= n:
                    break
                cx += _zigzag(geom_ints[i])
                cy += _zigzag(geom_ints[i + 1])
                i += 2
                cur.append((cx, cy))
        elif cmd == 2:  # LineTo
            for _ in range(cnt):
                if i + 1 >= n:
                    break
                cx += _zigzag(geom_ints[i])
                cy += _zigzag(geom_ints[i + 1])
                i += 2
                cur.append((cx, cy))
        elif cmd == 7:  # ClosePath
            if cur:
                rings.append(cur)
                cur = []
        else:
            break
    if cur:
        rings.append(cur)
    return rings


def decode_mvt_tile(raw: bytes) -> dict[str, tuple[int, list[tuple[int, dict, list[list[tuple[int, int]]]]]]]:
    if raw[:2] == b"\x1f\x8b":
        raw = gzip.decompress(raw)
    elif raw[:1] == b"\x78":
        raw = zlib.decompress(raw)

    layers: dict[str, tuple[int, list[tuple[int, dict, list[list[tuple[int, int]]]]]]] = {}
    pos = 0
    end = len(raw)
    while pos < end:
        tag, pos = _read_varint(raw, pos)
        fn = tag >> 3
        wt = tag & 7
        if fn == 3 and wt == 2:
            ln, pos = _read_varint(raw, pos)
            lbuf = raw[pos : pos + ln]
            pos += ln
            lpos = 0
            lend = len(lbuf)
            lname = ""
            extent = 4096
            keys: list[str] = []
            vals: list[object] = []
            raw_feats: list[bytes] = []
            while lpos < lend:
                ltag, lpos = _read_varint(lbuf, lpos)
                lfn = ltag >> 3
                lwt = ltag & 7
                if lfn == 1 and lwt == 2:
                    fln, lpos = _read_varint(lbuf, lpos)
                    lname = lbuf[lpos : lpos + fln].decode("utf-8", "replace")
                    lpos += fln
                elif lfn == 2 and lwt == 2:
                    fln, lpos = _read_varint(lbuf, lpos)
                    raw_feats.append(lbuf[lpos : lpos + fln])
                    lpos += fln
                elif lfn == 3 and lwt == 2:
                    fln, lpos = _read_varint(lbuf, lpos)
                    keys.append(lbuf[lpos : lpos + fln].decode("utf-8", "replace"))
                    lpos += fln
                elif lfn == 4 and lwt == 2:
                    fln, lpos = _read_varint(lbuf, lpos)
                    vals.append(_decode_mvt_value(lbuf[lpos : lpos + fln]))
                    lpos += fln
                elif lfn == 5 and lwt == 0:
                    extent, lpos = _read_varint(lbuf, lpos)
                else:
                    lpos = _skip_field(lbuf, lpos, lwt)

            if lname not in ("building", "transportation", "water", "waterway"):
                continue

            feats: list[tuple[int, dict, list[list[tuple[int, int]]]]] = []
            for fb in raw_feats:
                fp = 0
                fe = len(fb)
                ftags: list[int] = []
                ftype = 0
                fgeom: list[int] = []
                while fp < fe:
                    ftag, fp = _read_varint(fb, fp)
                    ffn = ftag >> 3
                    fwt = ftag & 7
                    if ffn == 2 and fwt == 2:
                        fln, fp = _read_varint(fb, fp)
                        tend = fp + fln
                        while fp < tend:
                            tv, fp = _read_varint(fb, fp)
                            ftags.append(tv)
                    elif ffn == 3 and fwt == 0:
                        ftype, fp = _read_varint(fb, fp)
                    elif ffn == 4 and fwt == 2:
                        fln, fp = _read_varint(fb, fp)
                        gend = fp + fln
                        while fp < gend:
                            gv, fp = _read_varint(fb, fp)
                            fgeom.append(gv)
                    else:
                        fp = _skip_field(fb, fp, fwt)
                props: dict = {}
                for k_idx in range(0, len(ftags) - 1, 2):
                    ki = ftags[k_idx]
                    vi = ftags[k_idx + 1]
                    if ki < len(keys) and vi < len(vals):
                        props[keys[ki]] = vals[vi]
                rings = _decode_mvt_geom(fgeom, ftype)
                if rings:
                    feats.append((ftype, props, rings))
            layers[lname] = (max(1, extent), feats)
        else:
            pos = _skip_field(raw, pos, wt)
    return layers


def _latlon_to_tile(lat: float, lon: float, z: int) -> tuple[int, int]:
    n = 1 << z
    tx = int((lon + 180.0) / 360.0 * n)
    lat_r = math.radians(max(-85.05, min(85.05, lat)))
    ty = int((1.0 - math.asinh(math.tan(lat_r)) / math.pi) / 2.0 * n)
    return max(0, min(n - 1, tx)), max(0, min(n - 1, ty))


def _tile_xy_to_latlon(px: float, py: float, extent: int, z: int, tx: int, ty: int) -> tuple[float, float]:
    n = float(1 << z)
    lon = (tx + px / extent) / n * 360.0 - 180.0
    ny = (ty + py / extent) / n
    lat = math.degrees(math.atan(math.sinh(math.pi * (1.0 - 2.0 * ny))))
    return lat, lon


def _extract_obb_from_latlon(lats: list[float], lons: list[float], height_m: float) -> tuple[float, float, float, float, float, float] | None:
    if len(lats) < 3:
        return None
    mean_lat = sum(lats) / len(lats)
    mean_lon = sum(lons) / len(lons)
    m_per_lat = 111320.0
    m_per_lon = 111320.0 * max(0.1, math.cos(math.radians(mean_lat)))
    local_xz = [((lo - mean_lon) * m_per_lon, (la - mean_lat) * m_per_lat) for la, lo in zip(lats, lons)]
    best_len2 = 0.0
    yaw = 0.0
    for i in range(len(local_xz)):
        x0, z0 = local_xz[i]
        x1, z1 = local_xz[(i + 1) % len(local_xz)]
        dx, dz = x1 - x0, z1 - z0
        l2 = dx * dx + dz * dz
        if l2 > best_len2:
            best_len2 = l2
            yaw = math.atan2(dz, dx)
    cy, sy = math.cos(yaw), math.sin(yaw)
    us = [x * cy + z * sy for x, z in local_xz]
    vs = [-x * sy + z * cy for x, z in local_xz]
    half_w = max(2.0, min(120.0, 0.5 * (max(us) - min(us))))
    half_d = max(2.0, min(120.0, 0.5 * (max(vs) - min(vs))))
    return (mean_lat, mean_lon, half_w, half_d, yaw, height_m)


def fetch_openfreemap_mvt(
    south: float,
    north: float,
    west: float,
    east: float,
    out_w: int,
    out_h: int,
    ascii_log: bool,
    cache_dir: Path,
    obs_lat: float | None = None,
    obs_lon: float | None = None,
):
    import numpy as np
    from PIL import Image, ImageDraw

    msg = "Fetching OpenFreeMap MVT vector tiles..." if ascii_log else "正在透過 OpenFreeMap MVT 向量圖磚抓取道路、建築與水體..."
    print(msg, flush=True)

    try:
        tj_req = urllib.request.Request(
            "https://tiles.openfreemap.org/planet",
            headers={"User-Agent": "Astrographer-sim/0.1"},
        )
        with urllib.request.urlopen(tj_req, timeout=12) as resp:
            tj = json.loads(resp.read().decode("utf-8"))
        tile_tpl = tj["tiles"][0]
    except Exception as exc:
        print(f"OpenFreeMap TileJSON warning: {exc}", flush=True)
        return None

    mvt_cache = cache_dir / "cache_mvt"
    mvt_cache.mkdir(parents=True, exist_ok=True)

    def fetch_tile(z: int, tx: int, ty: int) -> bytes | None:
        cp = mvt_cache / f"{z}_{tx}_{ty}.pbf"
        if cp.exists() and cp.stat().st_size > 0:
            return cp.read_bytes()
        url = tile_tpl.replace("{z}", str(z)).replace("{x}", str(tx)).replace("{y}", str(ty))
        try:
            req = urllib.request.Request(
                url,
                headers={"User-Agent": "Astrographer-sim/0.1", "Accept-Encoding": "gzip"},
            )
            with urllib.request.urlopen(req, timeout=15) as r:
                raw = r.read()
                if r.headers.get("Content-Encoding", "").lower() == "gzip" and raw[:2] != b"\x1f\x8b":
                    raw = gzip.decompress(raw)
                if raw:
                    cp.write_bytes(raw)
                return raw
        except Exception:
            return None

    # 若 DEM 在合理尺度內 (<= 24x24 磚，約 50km x 50km)，直接以 z=14 抓取全地圖所有道路、水體與建築
    tx0_14, ty1_14 = _latlon_to_tile(south, west, 14)
    tx1_14, ty0_14 = _latlon_to_tile(north, east, 14)
    y_min_14, y_max_14 = min(ty0_14, ty1_14), max(ty0_14, ty1_14)
    nx_14 = tx1_14 - tx0_14 + 1
    ny_14 = y_max_14 - y_min_14 + 1

    z12_coords: list[tuple[int, int, int]] = []
    if nx_14 * ny_14 <= 576:
        z14_coords = [(14, x, y) for x in range(tx0_14, tx1_14 + 1) for y in range(y_min_14, y_max_14 + 1)]
    else:
        # 超大範圍 DEM：外圍以 z=12 補道路水系，觀測點周邊 11x11 (約 24km x 24km) 以 z=14 抓建築
        tx0, ty1 = _latlon_to_tile(south, west, 12)
        tx1, ty0 = _latlon_to_tile(north, east, 12)
        z12_coords = [(12, x, y) for x in range(tx0, tx1 + 1) for y in range(min(ty0, ty1), max(ty0, ty1) + 1)]
        c_lat = 0.5 * (south + north)
        c_lon = 0.5 * (west + east)
        if obs_lat is not None and obs_lon is not None and south <= obs_lat <= north and west <= obs_lon <= east:
            c_lat = obs_lat
            c_lon = obs_lon
        ctx, cty = _latlon_to_tile(c_lat, c_lon, 14)
        n14 = 1 << 14
        z14_coords = [
            (14, (ctx + dx) % n14, max(0, min(n14 - 1, cty + dy)))
            for dx in range(-5, 6)
            for dy in range(-5, 6)
        ]

    all_coords = z12_coords + z14_coords
    tile_blobs: dict[tuple[int, int, int], bytes] = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=12) as ex:
        futs = {ex.submit(fetch_tile, z, x, y): (z, x, y) for (z, x, y) in all_coords}
        for fut in concurrent.futures.as_completed(futs):
            key = futs[fut]
            res = fut.result()
            if res:
                tile_blobs[key] = res

    if not tile_blobs:
        return None

    road_img = Image.new("L", (out_w, out_h), 0)
    water_img = Image.new("L", (out_w, out_h), 0)
    bldg_img = Image.new("L", (out_w, out_h), 0)
    road_draw = ImageDraw.Draw(road_img)
    water_draw = ImageDraw.Draw(water_img)
    bldg_draw = ImageDraw.Draw(bldg_img)

    def to_xy(lat_v: float, lon_v: float) -> tuple[float, float]:
        x = (lon_v - west) / max(1e-9, east - west) * (out_w - 1)
        y = (lat_v - south) / max(1e-9, north - south) * (out_h - 1)
        return (x, y)

    road_cnt = 0
    water_cnt = 0
    bldg_cnt = 0
    buildings: list[tuple[float, float, float, float, float, float]] = []

    def process_tile(z: int, tx: int, ty: int, raw: bytes, include_buildings: bool) -> None:
        nonlocal road_cnt, water_cnt, bldg_cnt
        layers = decode_mvt_tile(raw)

        # 水體多邊形（支援外環填水、內環挖空島嶼）
        if "water" in layers:
            ext, feats = layers["water"]
            for ftype, props, rings in feats:
                if ftype != 3:
                    continue
                for ring in rings:
                    m = len(ring)
                    if m < 3:
                        continue
                    area2 = sum(ring[i][0] * ring[(i + 1) % m][1] - ring[(i + 1) % m][0] * ring[i][1] for i in range(m))
                    pts = [to_xy(*_tile_xy_to_latlon(px, py, ext, z, tx, ty)) for px, py in ring]
                    water_draw.polygon(pts, fill=255 if area2 >= 0 else 0)
                    if area2 >= 0:
                        water_cnt += 1

        # 河川溪流線段
        if "waterway" in layers:
            ext, feats = layers["waterway"]
            for ftype, props, rings in feats:
                cls = str(props.get("class", ""))
                wid = 6 if cls == "river" else (4 if cls == "canal" else 2)
                for ring in rings:
                    if len(ring) < 2:
                        continue
                    pts = [to_xy(*_tile_xy_to_latlon(px, py, ext, z, tx, ty)) for px, py in ring]
                    water_draw.line(pts, fill=225, width=wid)
                    water_cnt += 1

        # 道路網路
        if "transportation" in layers:
            ext, feats = layers["transportation"]
            for ftype, props, rings in feats:
                cls = str(props.get("class", ""))
                if not include_buildings and cls not in ("motorway", "trunk", "primary", "secondary", "tertiary"):
                    continue
                if cls in ("motorway", "trunk", "primary"):
                    val, wid = 255, 6
                elif cls in ("secondary", "tertiary"):
                    val, wid = 215, 3
                elif cls in ("minor", "service", "track"):
                    val, wid = 165, 2
                else:
                    continue
                for ring in rings:
                    if len(ring) < 2:
                        continue
                    pts = [to_xy(*_tile_xy_to_latlon(px, py, ext, z, tx, ty)) for px, py in ring]
                    road_draw.line(pts, fill=val, width=wid)
                    road_cnt += 1

        # 建築物（僅由 z=14 精細圖磚提取；MVT 常將同高度多棟建築打包為 MultiPolygon）
        if include_buildings and "building" in layers:
            ext, feats = layers["building"]
            for ftype, props, rings in feats:
                if ftype != 3 or not rings:
                    continue
                if props.get("hide_3d"):
                    continue

                rh = props.get("render_height")
                if isinstance(rh, (int, float)) and rh > 1.0:
                    h_m = max(3.5, min(180.0, float(rh)))
                else:
                    lv = props.get("levels")
                    h_m = max(3.5, min(180.0, float(lv) * 3.3)) if isinstance(lv, (int, float)) and lv > 0 else 8.5

                for ring in rings:
                    m = len(ring)
                    if m < 3:
                        continue
                    area2 = sum(ring[i][0] * ring[(i + 1) % m][1] - ring[(i + 1) % m][0] * ring[i][1] for i in range(m))
                    if area2 <= 0:
                        continue
                    latlons = [_tile_xy_to_latlon(px, py, ext, z, tx, ty) for px, py in ring]
                    lats = [p[0] for p in latlons]
                    lons = [p[1] for p in latlons]
                    pts = [to_xy(la, lo) for la, lo in latlons]
                    bldg_draw.polygon(pts, fill=255)

                    # 避免相鄰圖磚交界重複：只收錄重心落在本圖磚邊界內的建築
                    c_px = sum(p[0] for p in ring) / m
                    c_py = sum(p[1] for p in ring) / m
                    if 0.0 <= c_px < ext and 0.0 <= c_py < ext:
                        obb = _extract_obb_from_latlon(lats, lons, h_m)
                        if obb is not None:
                            buildings.append(obb)
                    bldg_cnt += 1

    for key in z12_coords:
        if key in tile_blobs:
            process_tile(key[0], key[1], key[2], tile_blobs[key], include_buildings=False)
    for key in z14_coords:
        if key in tile_blobs:
            process_tile(key[0], key[1], key[2], tile_blobs[key], include_buildings=True)

    print(
        f"MVT parsed ({len(tile_blobs)} tiles): {road_cnt} roads, {len(buildings)} 3D buildings, {water_cnt} water features"
        if ascii_log
        else f"OpenFreeMap MVT 解析完成（{len(tile_blobs)} 磚）：{road_cnt} 條道路、{len(buildings)} 棟 3D 建築物、{water_cnt} 筆水體",
        flush=True,
    )

    return (
        np.asarray(road_img, dtype=np.uint8),
        np.asarray(water_img, dtype=np.uint8),
        np.asarray(bldg_img, dtype=np.uint8),
        buildings,
    )


def fetch_osm_vectors(
    south: float,
    north: float,
    west: float,
    east: float,
    out_w: int,
    out_h: int,
    ascii_log: bool,
    obs_lat: float | None = None,
    obs_lon: float | None = None,
):
    import numpy as np
    from PIL import Image, ImageDraw

    road_img = Image.new("L", (out_w, out_h), 0)
    water_img = Image.new("L", (out_w, out_h), 0)
    bldg_img = Image.new("L", (out_w, out_h), 0)
    road_draw = ImageDraw.Draw(road_img)
    water_draw = ImageDraw.Draw(water_img)
    bldg_draw = ImageDraw.Draw(bldg_img)

    msg = "Fetching OpenStreetMap roads, buildings & water..." if ascii_log else "正在透過 OpenStreetMap 抓取道路、建築物與水體..."
    print(msg, flush=True)

    bbox = f"{south:.5f},{west:.5f},{north:.5f},{east:.5f}"
    c_lat = 0.5 * (south + north)
    c_lon = 0.5 * (west + east)
    if obs_lat is not None and obs_lon is not None and south <= obs_lat <= north and west <= obs_lon <= east:
        c_lat = obs_lat
        c_lon = obs_lon
    local_d = min(0.015, 0.20 * (north - south))
    local_bbox = f"{c_lat - local_d:.5f},{c_lon - local_d:.5f},{c_lat + local_d:.5f},{c_lon + local_d:.5f}"
    local_d_tight = min(0.007, 0.5 * local_d)
    local_bbox_tight = f"{c_lat - local_d_tight:.5f},{c_lon - local_d_tight:.5f},{c_lat + local_d_tight:.5f},{c_lon + local_d_tight:.5f}"

    bldg_d1 = min(0.012, 0.16 * (north - south))
    bldg_d2 = min(0.006, 0.5 * bldg_d1)
    bldg_boxes = [
        f"{c_lat - d:.5f},{c_lon - d:.5f},{c_lat + d:.5f},{c_lon + d:.5f}"
        for d in (bldg_d1, bldg_d2)
    ]

    # 拆分為輕量查詢，避免都會區大量建築/道路造成單次 Overpass 502/504 逾時
    q_main = (
        f"[out:json][timeout:45];"
        f"("
        f'way["highway"~"motorway|trunk|primary|secondary"]({bbox});'
        f'way["natural"="water"]({bbox});'
        f'way["landuse"~"reservoir|basin"]({bbox});'
        f'way["waterway"~"river|canal"]({bbox});'
        f");out geom;"
    )
    q_local_roads = (
        f"[out:json][timeout:25];"
        f"("
        f'way["highway"~"tertiary|unclassified|residential|track"]({local_bbox});'
        f");out geom;"
    )
    q_local_roads_tight = (
        f"[out:json][timeout:20];"
        f"("
        f'way["highway"~"tertiary|unclassified|residential|track"]({local_bbox_tight});'
        f");out geom;"
    )

    def to_xy(lat_v: float, lon_v: float) -> tuple[float, float]:
        # Row 0 = South -> y 軸直接由南向北遞增
        x = (lon_v - west) / max(1e-9, east - west) * (out_w - 1)
        y = (lat_v - south) / max(1e-9, north - south) * (out_h - 1)
        return (x, y)

    endpoints = [
        "https://maps.mail.ru/osm/tools/overpass/api/interpreter",
        "https://overpass-api.de/api/interpreter",
        "https://lz4.overpass-api.de/api/interpreter",
        "https://overpass.private.coffee/api/interpreter",
    ]

    def run_overpass(q_str: str, label: str, timeout_s: int = 35) -> dict | None:
        for ep in endpoints:
            try:
                data = urllib.parse.urlencode({"data": q_str}).encode("utf-8")
                req = urllib.request.Request(
                    ep,
                    data=data,
                    headers={
                        "User-Agent": "Astrographer-sim/0.1",
                        "Accept": "application/json",
                        "Accept-Encoding": "gzip",
                    },
                )
                with urllib.request.urlopen(req, timeout=timeout_s) as resp:
                    raw = resp.read()
                    if resp.headers.get("Content-Encoding", "").lower() == "gzip":
                        raw = gzip.decompress(raw)
                    stripped = raw.lstrip()
                    if not stripped:
                        raise ValueError("empty response")
                    if stripped.startswith(b"<"):
                        raise ValueError("server busy (HTML response)")
                    return json.loads(raw.decode("utf-8"))
            except Exception as exc:
                print(f"Overpass {label} ({ep}) warning: {exc}", flush=True)
                time.sleep(0.8)
        return None

    road_cnt = 0
    water_cnt = 0
    bldg_cnt = 0
    buildings: list[tuple[float, float, float, float, float, float]] = []

    def estimate_building_height(tags: dict) -> float:
        h_raw = tags.get("height")
        if isinstance(h_raw, str):
            num_str = "".join(ch for ch in h_raw if ch.isdigit() or ch == ".")
            if num_str:
                try:
                    return max(3.5, min(180.0, float(num_str)))
                except ValueError:
                    pass
        lvl_raw = tags.get("building:levels")
        if isinstance(lvl_raw, str):
            num_str = "".join(ch for ch in lvl_raw if ch.isdigit() or ch == ".")
            if num_str:
                try:
                    return max(3.5, min(180.0, float(num_str) * 3.3))
                except ValueError:
                    pass
        btype = str(tags.get("building", "yes")).lower()
        if btype in ("apartments", "commercial", "industrial", "school", "hospital", "hotel", "office"):
            return 12.5
        if btype in ("house", "residential", "cabin", "shed", "hut", "garage"):
            return 6.2
        return 8.0

    def extract_obb(geom_pts: list[dict], tags: dict) -> tuple[float, float, float, float, float, float] | None:
        if len(geom_pts) < 3:
            return None
        lats = [p["lat"] for p in geom_pts]
        lons = [p["lon"] for p in geom_pts]
        mean_lat = sum(lats) / len(lats)
        mean_lon = sum(lons) / len(lons)
        m_per_lat = 111320.0
        m_per_lon = 111320.0 * max(0.1, math.cos(math.radians(mean_lat)))
        local_xz = [((lo - mean_lon) * m_per_lon, (la - mean_lat) * m_per_lat) for la, lo in zip(lats, lons)]
        # 以最長邊方向作為建築物主軸朝向
        best_len2 = 0.0
        yaw = 0.0
        for i in range(len(local_xz)):
            x0, z0 = local_xz[i]
            x1, z1 = local_xz[(i + 1) % len(local_xz)]
            dx, dz = x1 - x0, z1 - z0
            l2 = dx * dx + dz * dz
            if l2 > best_len2:
                best_len2 = l2
                yaw = math.atan2(dz, dx)
        cy, sy = math.cos(yaw), math.sin(yaw)
        us = [x * cy + z * sy for x, z in local_xz]
        vs = [-x * sy + z * cy for x, z in local_xz]
        half_w = max(2.0, min(120.0, 0.5 * (max(us) - min(us))))
        half_d = max(2.0, min(120.0, 0.5 * (max(vs) - min(vs))))
        return (mean_lat, mean_lon, half_w, half_d, yaw, estimate_building_height(tags))

    osm_results: list[dict] = []
    q_combined_rw = (
        f"[out:json][timeout:45];"
        f"("
        f'way["highway"~"motorway|trunk|primary|secondary"]({bbox});'
        f'way["natural"="water"]({bbox});'
        f'way["landuse"~"reservoir|basin"]({bbox});'
        f'way["waterway"~"river|canal"]({bbox});'
        f'way["highway"~"tertiary|unclassified|residential|track"]({local_bbox});'
        f");out geom;"
    )
    rw_res = run_overpass(q_combined_rw, "roads_water", timeout_s=48)
    if rw_res is None:
        rw_res = run_overpass(q_main, "main", timeout_s=45)
    if rw_res is not None:
        osm_results.append(rw_res)

    time.sleep(1.0)
    bldg_res = None
    qb_geom = f'[out:json][timeout:25];way["building"]({bldg_boxes[0]});out geom;'
    bldg_res = run_overpass(qb_geom, "buildings_geom", timeout_s=28)
    if bldg_res is None:
        time.sleep(0.8)
        qb_ctr = f'[out:json][timeout:25];way["building"]({bldg_boxes[0]});out center;'
        bldg_res = run_overpass(qb_ctr, "buildings_center", timeout_s=28)
    if bldg_res is not None:
        osm_results.append(bldg_res)

    for osm in osm_results:
        for el in osm.get("elements", []):
            tags = el.get("tags", {})
            geom = el.get("geometry")
            center = el.get("center")
            if geom and len(geom) >= 2:
                pts = [to_xy(pt["lat"], pt["lon"]) for pt in geom]
                if "highway" in tags:
                    hw = tags["highway"]
                    if hw in ("motorway", "trunk", "primary"):
                        val, wid = 255, 6
                    elif hw in ("secondary", "tertiary"):
                        val, wid = 215, 3
                    else:
                        val, wid = 165, 2
                    road_draw.line(pts, fill=val, width=wid)
                    road_cnt += 1
                elif "building" in tags:
                    if len(pts) >= 3:
                        bldg_draw.polygon(pts, fill=255)
                        obb = extract_obb(geom, tags)
                        if obb is not None:
                            buildings.append(obb)
                        bldg_cnt += 1
                elif tags.get("natural") == "water" or tags.get("landuse") in ("reservoir", "basin"):
                    if len(pts) >= 3:
                        water_draw.polygon(pts, fill=255)
                        water_cnt += 1
                elif "waterway" in tags:
                    ww = tags["waterway"]
                    wid = 6 if ww == "river" else (4 if ww == "canal" else 2)
                    water_draw.line(pts, fill=225, width=wid)
                    water_cnt += 1
            elif center and "building" in tags:
                c_la = float(center["lat"])
                c_lo = float(center["lon"])
                px, py = to_xy(c_la, c_lo)
                bldg_draw.rectangle([px - 1, py - 1, px + 1, py + 1], fill=255)
                h_est = estimate_building_height(tags)
                hw_est = 7.5 if h_est >= 10.0 else 5.5
                hd_est = 6.0 if h_est >= 10.0 else 4.5
                buildings.append((c_la, c_lo, hw_est, hd_est, 0.0, h_est))
                bldg_cnt += 1

    print(
        f"OSM parsed: {road_cnt} roads, {bldg_cnt} buildings, {water_cnt} water features"
        if ascii_log
        else f"OSM 解析完成：{road_cnt} 條道路、{bldg_cnt} 棟建築物、{water_cnt} 筆水體",
        flush=True,
    )

    return (
        np.asarray(road_img, dtype=np.uint8),
        np.asarray(water_img, dtype=np.uint8),
        np.asarray(bldg_img, dtype=np.uint8),
        buildings,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description="抓取地表植被/沙漠/地質分類、OSM 道路、建築物與水體材質")
    parser.add_argument("--meta", type=Path, default=None, help="對應 DEM 的 .json metadata 路徑")
    parser.add_argument("--lat", type=float, default=24.1420, help="中心緯度")
    parser.add_argument("--lon", type=float, default=121.2750, help="中心經度")
    parser.add_argument("--obs-lat", type=float, default=None, help="觀測者緯度（用於優先抓取周邊建築物）")
    parser.add_argument("--obs-lon", type=float, default=None, help="觀測者經度（用於優先抓取周邊建築物）")
    parser.add_argument("--radius-km", type=float, default=15.0, help="範圍半徑 (km)")
    parser.add_argument("--size", type=int, default=4096, help="輸出材質寬高像素 (預設 4096，上限 4096)")
    parser.add_argument("--out", type=Path, default=Path("data"), help="輸出目錄")
    parser.add_argument("--name", type=str, default="hehuanshan", help="輸出名稱前綴")
    parser.add_argument("--ascii", action="store_true", help="輸出純英文 ASCII 訊息")
    args = parser.parse_args()

    import numpy as np

    if args.meta and args.meta.exists():
        meta = json.loads(args.meta.read_text(encoding="utf-8"))
        south = float(meta["origin_lat_deg"])
        west = float(meta["origin_lon_deg"])
        north = south + (int(meta["height"]) - 1) * float(meta["cell_size_lat_deg"])
        east = west + (int(meta["width"]) - 1) * float(meta["cell_size_lon_deg"])
        name = args.meta.stem
        out_dir = args.meta.parent
    else:
        lat_pad = args.radius_km / 111.0
        lon_pad = args.radius_km / (111.0 * max(0.2, math.cos(math.radians(args.lat))))
        south = args.lat - lat_pad
        north = args.lat + lat_pad
        west = args.lon - lon_pad
        east = args.lon + lon_pad
        name = args.name
        out_dir = args.out

    out_w = max(64, min(4096, args.size))
    out_h = out_w

    lc = fetch_worldcover_window(south, north, west, east, out_w, out_h, args.ascii)
    obs_la = args.obs_lat if args.obs_lat is not None else args.lat
    obs_lo = args.obs_lon if args.obs_lon is not None else args.lon
    mvt_res = fetch_openfreemap_mvt(
        south, north, west, east, out_w, out_h, args.ascii,
        cache_dir=out_dir,
        obs_lat=obs_la,
        obs_lon=obs_lo,
    )
    if mvt_res is not None:
        roads, water, bldg, buildings = mvt_res
    else:
        roads, water, bldg, buildings = fetch_osm_vectors(
            south, north, west, east, out_w, out_h, args.ascii,
            obs_lat=obs_la,
            obs_lon=obs_lo,
        )

    water = np.maximum(water, np.where(lc == 80, 255, 0).astype(np.uint8))

    rgba = np.zeros((out_h, out_w, 4), dtype=np.uint8)
    rgba[..., 0] = lc
    rgba[..., 1] = roads
    rgba[..., 2] = water
    rgba[..., 3] = bldg

    out_dir.mkdir(parents=True, exist_ok=True)
    out_path = out_dir / f"{name}_surface.bin"
    hdr = struct.pack("<4sIii4d", b"SURF", 1, out_w, out_h, south, west, north, east)
    out_path.write_bytes(hdr + rgba.tobytes())

    bldg_path = out_dir / f"{name}_buildings.bin"
    if len(buildings) > 0 or not bldg_path.exists():
        bldg_hdr = struct.pack("<4sII", b"BLDG", 1, len(buildings))
        bldg_body = b"".join(struct.pack("<6f", *b) for b in buildings)
        bldg_path.write_bytes(bldg_hdr + bldg_body)
    msg = f"Saved surface texture: {out_path} ({out_w}x{out_h})" if args.ascii else f"已儲存地表材質磚：{out_path} ({out_w}x{out_h})"
    print(msg, flush=True)


if __name__ == "__main__":
    main()
