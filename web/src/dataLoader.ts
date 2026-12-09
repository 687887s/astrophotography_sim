import type { WeatherForecast } from './starCore';
import { bvToRgb } from './math3d';

export interface PresetLocation {
  id: string;
  label: string;
  demFile: string;
  latDeg: number;
  lonDeg: number;
  defaultElevM: number;
  tzOffsetHours: number;
  bortle: number;
}

export const PRESET_LOCATIONS: PresetLocation[] = [
  {
    id: 'hehuanshan',
    label: '合歡山暗空公園 (台灣)',
    demFile: 'hehuanshan.bin',
    latDeg: 24.142,
    lonDeg: 121.275,
    defaultElevM: 3275,
    tzOffsetHours: 8,
    bortle: 2,
  },
  {
    id: 'atacama',
    label: '阿塔卡馬沙漠 (智利)',
    demFile: 'atacama.bin',
    latDeg: -23.02,
    lonDeg: -67.75,
    defaultElevM: 2408,
    tzOffsetHours: -4,
    bortle: 1,
  },
  {
    id: 'tekapo',
    label: '蒂卡波湖暗空保護區 (紐西蘭)',
    demFile: 'tekapo.bin',
    latDeg: -43.986,
    lonDeg: 170.464,
    defaultElevM: 1029,
    tzOffsetHours: 12,
    bortle: 1,
  },
];

export interface NamedStarEntry {
  name: string;
  raHours: number;
  decDeg: number;
  mag: number;
  bv: number;
  ux: number;
  uy: number;
  uz: number;
}

export interface HygCatalogGpuData {
  count: number;
  /** Interleaved per star: ux, uy, uz, r, g, b, mag, size (8 floats) */
  buffer: Float32Array;
  namedStars: NamedStarEntry[];
}

const DEG_TO_RAD = Math.PI / 180;

export function parseHygBinary(arrayBuffer: ArrayBuffer): HygCatalogGpuData {
  const view = new DataView(arrayBuffer);
  const magic = String.fromCharCode(
    view.getUint8(0),
    view.getUint8(1),
    view.getUint8(2),
    view.getUint8(3),
  );
  const ver = view.getUint32(4, true);
  const cnt = view.getUint32(8, true);
  if (magic !== 'HYG1' || ver !== 1 || cnt === 0 || cnt > 2_000_000) {
    throw new Error(`Invalid HYG binary header: ${magic} v${ver} cnt=${cnt}`);
  }

  // struct Rec { char name[16]; float ra_hours; float dec_deg; float mag; float bv; uint32_t hip; } => 36 bytes
  const REC_SIZE = 36;
  const HEADER_SIZE = 12;
  const gpuBuf = new Float32Array(cnt * 8);
  const namedStars: NamedStarEntry[] = [];
  const decoder = new TextDecoder('utf-8');

  for (let i = 0; i < cnt; i++) {
    const base = HEADER_SIZE + i * REC_SIZE;
    const raHours = view.getFloat32(base + 16, true);
    const decDeg = view.getFloat32(base + 20, true);
    const mag = view.getFloat32(base + 24, true);
    const bv = view.getFloat32(base + 28, true);

    const raRad = raHours * 15 * DEG_TO_RAD;
    const decRad = decDeg * DEG_TO_RAD;
    const cosDec = Math.cos(decRad);
    const ux = cosDec * Math.cos(raRad);
    const uy = cosDec * Math.sin(raRad);
    const uz = Math.sin(decRad);

    const [r, g, b] = bvToRgb(bv);
    const size = Math.max(1.4, Math.min(9.5, 6.8 - mag * 0.85));

    const out = i * 8;
    gpuBuf[out + 0] = ux;
    gpuBuf[out + 1] = uy;
    gpuBuf[out + 2] = uz;
    gpuBuf[out + 3] = r;
    gpuBuf[out + 4] = g;
    gpuBuf[out + 5] = b;
    gpuBuf[out + 6] = mag;
    gpuBuf[out + 7] = size;

    if (mag <= 3.6) {
      const nameBytes = new Uint8Array(arrayBuffer, base, 16);
      let end = nameBytes.indexOf(0);
      if (end < 0) end = 16;
      const name = decoder.decode(nameBytes.subarray(0, end)).trim();
      if (name.length > 0) {
        namedStars.push({ name, raHours, decDeg, mag, bv, ux, uy, uz });
      }
    }
  }

  namedStars.sort((a, b) => a.mag - b.mag);
  return { count: cnt, buffer: gpuBuf, namedStars };
}

export async function fetchStaticBytes(relativePath: string): Promise<Uint8Array> {
  const url = new URL(relativePath, document.baseURI).href;
  const resp = await fetch(url);
  if (!resp.ok) {
    throw new Error(`HTTP ${resp.status} loading ${url}`);
  }
  return new Uint8Array(await resp.arrayBuffer());
}

export interface OpenMeteoResult {
  hourly: WeatherForecast[];
}

export async function fetchWeatherOpenMeteo(
  latDeg: number,
  lonDeg: number,
  locationName: string,
): Promise<OpenMeteoResult> {
  const url =
    `https://api.open-meteo.com/v1/forecast?latitude=${latDeg.toFixed(4)}&longitude=${lonDeg.toFixed(4)}` +
    `&hourly=temperature_2m,relative_humidity_2m,dew_point_2m,cloud_cover,cloud_cover_low,cloud_cover_mid,cloud_cover_high,visibility` +
    `&timezone=UTC&forecast_days=3`;
  const resp = await fetch(url);
  if (!resp.ok) {
    throw new Error(`Open-Meteo HTTP ${resp.status}`);
  }
  const data = (await resp.json()) as {
    hourly?: {
      time: string[];
      temperature_2m: number[];
      relative_humidity_2m: number[];
      dew_point_2m: number[];
      cloud_cover: number[];
      cloud_cover_low: number[];
      cloud_cover_mid: number[];
      cloud_cover_high: number[];
      visibility: number[];
    };
  };
  const h = data.hourly;
  if (!h || !h.time) {
    return { hourly: [] };
  }
  const hourly: WeatherForecast[] = [];
  for (let i = 0; i < h.time.length; i++) {
    const iso = h.time[i]; // e.g. "2026-12-10T12:00"
    const year = Number(iso.slice(0, 4));
    const month = Number(iso.slice(5, 7));
    const day = Number(iso.slice(8, 10));
    const hour = Number(iso.slice(11, 13));
    hourly.push({
      location_name: locationName,
      timestamp_iso8601: iso,
      year,
      month,
      day,
      hour,
      cloud_cover_pct: h.cloud_cover[i] ?? 0,
      cloud_low_pct: h.cloud_cover_low[i] ?? 0,
      cloud_mid_pct: h.cloud_cover_mid[i] ?? 0,
      cloud_high_pct: h.cloud_cover_high[i] ?? 0,
      visibility_km: (h.visibility[i] ?? 20000) / 1000,
      humidity_pct: h.relative_humidity_2m[i] ?? 60,
      temperature_c: h.temperature_2m[i] ?? 12,
      dew_point_c: h.dew_point_2m[i] ?? 6,
    });
  }
  return { hourly };
}
