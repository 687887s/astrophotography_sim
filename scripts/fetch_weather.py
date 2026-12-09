"""
全球觀星氣象抓取腳本（即時短期預報 + 長期歷史氣候統計）。
- 短期預報（未來 7 天逐時）：Open-Meteo Forecast API（含低/中/高分層雲量、能見度、露點溫度）
- 長期氣候（1~12 月夜間晴夜機率）：Open-Meteo Archive ERA5 API（過去 3 年夜間統計）
- 預留 --cwa-key 供後續擴充串接台灣中央氣象署 Open Data
"""

from __future__ import annotations

import argparse
import datetime as dt
import io
import json
import math
import urllib.parse
import urllib.request
from collections import defaultdict
from pathlib import Path


def fetch_json(url: str, timeout: int = 30) -> dict:
    req = urllib.request.Request(url, headers={"User-Agent": "Astrographer-sim/0.1"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def fetch_short_term_forecast(lat: float, lon: float, ascii_log: bool) -> list[dict]:
    msg = f"Fetching 7-day hourly forecast ({lat:.4f}, {lon:.4f})..." if ascii_log else f"正在下載 7 天逐時預報 ({lat:.4f}, {lon:.4f})..."
    print(msg, flush=True)
    params = urllib.parse.urlencode({
        "latitude": f"{lat:.5f}",
        "longitude": f"{lon:.5f}",
        "hourly": "cloud_cover,cloud_cover_low,cloud_cover_mid,cloud_cover_high,visibility,relative_humidity_2m,temperature_2m,dew_point_2m",
        "forecast_days": 7,
        "timezone": "UTC",
    })
    data = fetch_json(f"https://api.open-meteo.com/v1/forecast?{params}")
    hourly = data.get("hourly", {})
    times = hourly.get("time", [])

    def get_arr(key: str, default: float) -> list[float]:
        arr = hourly.get(key)
        return arr if isinstance(arr, list) and len(arr) == len(times) else [default] * len(times)

    cc = get_arr("cloud_cover", 0.0)
    cl = get_arr("cloud_cover_low", 0.0)
    cm = get_arr("cloud_cover_mid", 0.0)
    ch = get_arr("cloud_cover_high", 0.0)
    vis = get_arr("visibility", 20000.0)
    hum = get_arr("relative_humidity_2m", 60.0)
    temp = get_arr("temperature_2m", 15.0)
    dew = get_arr("dew_point_2m", 8.0)

    records: list[dict] = []
    for i, t_str in enumerate(times):
        # 格式: "2026-12-07T14:00"
        year = int(t_str[0:4])
        month = int(t_str[5:7])
        day = int(t_str[8:10])
        hour = int(t_str[11:13])
        records.append({
            "timestamp_utc": t_str,
            "year": year,
            "month": month,
            "day": day,
            "hour": hour,
            "cloud_cover_pct": float(cc[i] if cc[i] is not None else 0.0),
            "cloud_low_pct": float(cl[i] if cl[i] is not None else 0.0),
            "cloud_mid_pct": float(cm[i] if cm[i] is not None else 0.0),
            "cloud_high_pct": float(ch[i] if ch[i] is not None else 0.0),
            "visibility_km": float((vis[i] if vis[i] is not None else 20000.0) / 1000.0),
            "humidity_pct": float(hum[i] if hum[i] is not None else 60.0),
            "temperature_c": float(temp[i] if temp[i] is not None else 15.0),
            "dew_point_c": float(dew[i] if dew[i] is not None else 8.0),
        })
    return records


def fetch_long_term_climatology(lat: float, lon: float, ascii_log: bool) -> list[dict]:
    end_date = dt.date.today() - dt.timedelta(days=5)
    start_date = dt.date(end_date.year - 3, 1, 1)
    if start_date >= end_date:
        end_date = dt.date(2025, 12, 31)
        start_date = dt.date(2023, 1, 1)

    # 確保不超過 ERA5 歷史存檔合理上限（避免本地時鐘為未來年份時超出存檔範圍）
    if end_date.year > 2025:
        end_date = dt.date(2025, 12, 31)
        start_date = dt.date(2023, 1, 1)

    msg = (
        f"Fetching 3-year ERA5 climatology ({start_date} ~ {end_date})..."
        if ascii_log
        else f"正在下載 3 年歷史氣候統計 ({start_date} ~ {end_date})..."
    )
    print(msg, flush=True)

    params = urllib.parse.urlencode({
        "latitude": f"{lat:.5f}",
        "longitude": f"{lon:.5f}",
        "start_date": start_date.isoformat(),
        "end_date": end_date.isoformat(),
        "hourly": "cloud_cover,relative_humidity_2m,temperature_2m",
        "timezone": "auto",
    })
    data = fetch_json(f"https://archive-api.open-meteo.com/v1/archive?{params}", timeout=45)
    hourly = data.get("hourly", {})
    times = hourly.get("time", [])
    cc = hourly.get("cloud_cover", [])
    hum = hourly.get("relative_humidity_2m", [])
    temp = hourly.get("temperature_2m", [])

    buckets: dict[int, dict[str, list[float]]] = {
        m: {"cloud": [], "hum": [], "temp": []} for m in range(1, 13)
    }

    for i, t_str in enumerate(times):
        hour = int(t_str[11:13])
        # 僅統計夜間時段 (20:00 ~ 04:00 當地時間)
        if not (hour >= 20 or hour <= 4):
            continue
        month = int(t_str[5:7])
        c_val = cc[i] if i < len(cc) else None
        h_val = hum[i] if i < len(hum) else None
        t_val = temp[i] if i < len(temp) else None
        if c_val is not None:
            buckets[month]["cloud"].append(float(c_val))
        if h_val is not None:
            buckets[month]["hum"].append(float(h_val))
        if t_val is not None:
            buckets[month]["temp"].append(float(t_val))

    monthly_stats: list[dict] = []
    for m in range(1, 13):
        c_list = buckets[m]["cloud"]
        h_list = buckets[m]["hum"]
        t_list = buckets[m]["temp"]
        avg_c = sum(c_list) / len(c_list) if c_list else 50.0
        clear_prob = (sum(1 for x in c_list if x < 30.0) / len(c_list) * 100.0) if c_list else 50.0
        avg_h = sum(h_list) / len(h_list) if h_list else 70.0
        avg_t = sum(t_list) / len(t_list) if t_list else 12.0
        monthly_stats.append({
            "month": m,
            "avg_night_cloud_pct": round(avg_c, 1),
            "clear_night_prob_pct": round(clear_prob, 1),
            "avg_humidity_pct": round(avg_h, 1),
            "avg_temp_c": round(avg_t, 1),
        })
    return monthly_stats


def fetch_viirs_light_pollution(lat: float, lon: float, cache_dir: Path, ascii_log: bool) -> dict | None:
    """從 NASA GIBS VIIRS Black Marble WMTS 圖磚抓取當地光害並推算 Bortle、SQM 與 360° 方位穹頂。"""
    try:
        from PIL import Image
    except ImportError:
        print("PIL not installed; skipping NASA VIIRS light pollution fetch.", flush=True)
        return None

    msg = f"Fetching NASA VIIRS Black Marble ({lat:.4f}, {lon:.4f})..." if ascii_log else f"正在抓取 NASA VIIRS 夜間燈光暗空資料 ({lat:.4f}, {lon:.4f})..."
    print(msg, flush=True)

    zoom = 8
    n_tiles = 1 << zoom
    cache_dir.mkdir(parents=True, exist_ok=True)
    tile_cache: dict[tuple[int, int], object] = {}

    def latlon_to_tile_pixel(la: float, lo: float) -> tuple[int, int, int, int]:
        la_c = max(-85.0, min(85.0, la))
        lo_n = ((lo + 180.0) % 360.0) - 180.0
        fx = (lo_n + 180.0) / 360.0 * n_tiles
        la_r = math.radians(la_c)
        fy = (1.0 - math.log(math.tan(la_r) + 1.0 / math.cos(la_r)) / math.pi) / 2.0 * n_tiles
        tx = int(math.floor(fx)) % n_tiles
        ty = max(0, min(n_tiles - 1, int(math.floor(fy))))
        px = max(0, min(255, int((fx - math.floor(fx)) * 256.0)))
        py = max(0, min(255, int((fy - math.floor(fy)) * 256.0)))
        return tx, ty, px, py

    def get_tile(tx: int, ty: int):
        key = (tx, ty)
        if key in tile_cache:
            return tile_cache[key]
        cpath = cache_dir / f"viirs_z{zoom}_{tx}_{ty}.png"
        if cpath.exists():
            img = Image.open(cpath).convert("RGB")
            tile_cache[key] = img
            return img
        url = (
            "https://gibs.earthdata.nasa.gov/wmts/epsg3857/best/"
            f"VIIRS_Black_Marble/default/2016-01-01/GoogleMapsCompatible_Level8/{zoom}/{ty}/{tx}.png"
        )
        req = urllib.request.Request(url, headers={"User-Agent": "Astrographer-sim/0.1"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            raw = resp.read()
        cpath.write_bytes(raw)
        img = Image.open(io.BytesIO(raw)).convert("RGB")
        tile_cache[key] = img
        return img

    def sample_luma(la: float, lo: float) -> float:
        tx, ty, px, py = latlon_to_tile_pixel(la, lo)
        img = get_tile(tx, ty)
        r, g, b = img.getpixel((px, py))
        return 0.299 * r + 0.587 * g + 0.114 * b

    try:
        center_luma = sample_luma(lat, lon)
        cos_lat = max(0.2, math.cos(math.radians(lat)))
        ring_samples = []
        for deg in range(0, 360, 45):
            rad = math.radians(deg)
            dla = (6.0 / 111.0) * math.cos(rad)
            dlo = (6.0 / (111.0 * cos_lat)) * math.sin(rad)
            ring_samples.append(sample_luma(lat + dla, lon + dlo))
        regional_luma = sum(ring_samples) / max(1, len(ring_samples))
        combined = 0.65 * center_luma + 0.35 * regional_luma

        # 將 VIIRS Black Marble 亮度映射為 Bortle 1~9 與 SQM 估算值
        thresholds = [
            (3.0, 1, 21.95),
            (8.0, 2, 21.80),
            (18.0, 3, 21.50),
            (35.0, 4, 20.90),
            (65.0, 5, 19.90),
            (110.0, 6, 19.10),
            (160.0, 7, 18.50),
            (210.0, 8, 18.00),
            (999.0, 9, 17.50),
        ]
        bortle = 9
        sqm = 17.50
        for th, bc, sq in thresholds:
            if combined < th:
                bortle = bc
                sqm = sq
                break

        # 掃描 360° 周邊光害穹頂 (每 5° 一點，取 12/28/50 km 加權)
        az_dome_72: list[float] = []
        for az_deg in range(0, 360, 5):
            rad = math.radians(az_deg)
            acc = 0.0
            w_sum = 0.0
            for dist_km in (12.0, 28.0, 50.0):
                dla = (dist_km / 111.0) * math.cos(rad)
                dlo = (dist_km / (111.0 * cos_lat)) * math.sin(rad)
                w = 1.0 / (1.0 + dist_km / 22.0)
                acc += sample_luma(lat + dla, lon + dlo) * w
                w_sum += w
            val = min(1.0, max(0.0, (acc / w_sum) / 140.0))
            az_dome_72.append(round(val, 4))

        return {
            "source": "NASA GIBS VIIRS_Black_Marble (2016-01-01, z=8)",
            "center_luma": round(center_luma, 2),
            "regional_luma": round(regional_luma, 2),
            "bortle_class": bortle,
            "estimated_sqm": sqm,
            "az_dome_72": az_dome_72,
        }
    except Exception as exc:
        print(f"NASA VIIRS fetch warning: {exc}", flush=True)
        return None


def main() -> None:
    parser = argparse.ArgumentParser(description="觀星氣象抓取工具 (即時預報 + 長期歷史氣候)")
    parser.add_argument("--lat", type=float, default=24.1420, help="緯度")
    parser.add_argument("--lon", type=float, default=121.2750, help="經度")
    parser.add_argument("--name", type=str, default="weather", help="輸出名稱")
    parser.add_argument("--out", type=Path, default=Path("data"), help="輸出目錄")
    parser.add_argument("--cwa-key", type=str, default="", help="預留中央氣象署 Open Data API Key")
    parser.add_argument("--ascii", action="store_true", help="輸出純英文 ASCII 訊息")
    args = parser.parse_args()

    hourly = fetch_short_term_forecast(args.lat, args.lon, args.ascii)
    monthly = fetch_long_term_climatology(args.lat, args.lon, args.ascii)
    light_pollution = fetch_viirs_light_pollution(args.lat, args.lon, args.out / "cache_viirs", args.ascii)

    args.out.mkdir(parents=True, exist_ok=True)
    out_path = args.out / f"{args.name}.json"
    payload = {
        "location_name": args.name,
        "latitude_deg": args.lat,
        "longitude_deg": args.lon,
        "generated_utc": dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds"),
        "hourly_forecast_utc": hourly,
        "monthly_climatology": monthly,
    }
    if light_pollution is not None:
        payload["light_pollution"] = light_pollution
    out_path.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    if args.ascii:
        print(f"Saved weather dataset: {out_path} ({len(hourly)} hourly, {len(monthly)} monthly)")
    else:
        print(f"已儲存氣象資料：{out_path}（逐時 {len(hourly)} 筆，月氣候 {len(monthly)} 筆）")


if __name__ == "__main__":
    main()
