"""
中央氣象署 (CWA) Open Data API 雲量預報介面預留腳本。
後續可串接 F-C0032-001 或鄉鎮逐時預報 (F-D0047-091 等)，輸出供 star_core / desktop_app 讀取的 JSON。
"""

from __future__ import annotations

import json
from dataclasses import asdict, dataclass


@dataclass
class WeatherForecastPayload:
    location_name: str
    timestamp_iso8601: str
    cloud_cover_pct: float
    visibility_km: float
    humidity_pct: float
    temperature_c: float


def get_mock_cwa_forecast(location_name: str = "合歡山暗空公園") -> dict:
    """回傳符合 star_core::WeatherForecast 介面的模擬氣象 JSON。"""
    payload = WeatherForecastPayload(
        location_name=location_name,
        timestamp_iso8601="2026-12-07T22:00:00+08:00",
        cloud_cover_pct=15.0,
        visibility_km=25.0,
        humidity_pct=62.0,
        temperature_c=4.5,
    )
    return asdict(payload)


if __name__ == "__main__":
    print(json.dumps(get_mock_cwa_forecast(), indent=2, ensure_ascii=False))
