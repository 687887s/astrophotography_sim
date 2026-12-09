import type { MonthlyClimateStats, WeatherForecast } from './starCore';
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
  {
    id: 'pacific',
    label: '太平洋海平面 (無地形遮蔽)',
    demFile: '',
    latDeg: 20.0,
    lonDeg: 140.0,
    defaultElevM: 0,
    tzOffsetHours: 9,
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

export interface DsoEntry {
  id: string;
  name: string;
  type: string;
  raHours: number;
  decDeg: number;
  mag: number;
  sizeArcmin: number;
  minAxArcmin: number;
  posAngDeg: number;
  ux: number;
  uy: number;
  uz: number;
}

export interface DsoCatalogGpuData {
  count: number;
  /** Interleaved: ux, uy, uz, r, g, b, mag, size (8 floats) */
  buffer: Float32Array;
  entries: DsoEntry[];
}

export function parseDsoBinary(arrayBuffer: ArrayBuffer): DsoCatalogGpuData {
  const view = new DataView(arrayBuffer);
  const magic = String.fromCharCode(
    view.getUint8(0),
    view.getUint8(1),
    view.getUint8(2),
    view.getUint8(3),
  );
  const ver = view.getUint32(4, true);
  const cnt = view.getUint32(8, true);
  const isV1 = magic === 'DSO1' && ver === 1;
  const isV2 = magic === 'DSO2' && ver === 2;
  if ((!isV1 && !isV2) || cnt === 0 || cnt > 200_000) {
    throw new Error(`Invalid DSO binary header: ${magic} v${ver} cnt=${cnt}`);
  }

  const REC_SIZE = isV1 ? 96 : 104;
  const HEADER_SIZE = 12;
  const decoder = new TextDecoder('utf-8');
  const readStr = (offset: number, maxLen: number): string => {
    const slice = new Uint8Array(arrayBuffer, offset, maxLen);
    const end = slice.indexOf(0);
    return decoder.decode(end >= 0 ? slice.subarray(0, end) : slice).trim();
  };

  const entries: DsoEntry[] = [];
  for (let i = 0; i < cnt; i++) {
    const base = HEADER_SIZE + i * REC_SIZE;
    const raHours = view.getFloat32(base + 80, true);
    const decDeg = view.getFloat32(base + 84, true);
    let mag = view.getFloat32(base + 88, true);
    const sizeArcmin = view.getFloat32(base + 92, true);
    const rawMinAx = isV2 ? view.getFloat32(base + 96, true) : sizeArcmin * 0.65;
    const minAxArcmin = rawMinAx > 0 ? rawMinAx : sizeArcmin * 0.72;
    const posAngDeg = isV2 ? view.getFloat32(base + 100, true) : 0;
    if ((mag > 20 || mag < -5) && sizeArcmin >= 12) {
      mag = Math.max(4.5, Math.min(11.5, 11.5 - 2.2 * Math.log2(sizeArcmin / 12)));
    }
    if (mag > 11.2 && sizeArcmin < 10) continue;

    const id = readStr(base, 16);
    const name = readStr(base + 16, 40);
    const type = readStr(base + 56, 24);
    const raRad = raHours * 15 * DEG_TO_RAD;
    const decRad = decDeg * DEG_TO_RAD;
    const cosDec = Math.cos(decRad);
    entries.push({
      id,
      name: name || id,
      type,
      raHours,
      decDeg,
      mag,
      sizeArcmin,
      minAxArcmin,
      posAngDeg,
      ux: cosDec * Math.cos(raRad),
      uy: cosDec * Math.sin(raRad),
      uz: Math.sin(decRad),
    });
  }

  const buffer = new Float32Array(entries.length * 8);
  for (let i = 0; i < entries.length; i++) {
    const d = entries[i];
    const out = i * 8;
    buffer[out + 0] = d.ux;
    buffer[out + 1] = d.uy;
    buffer[out + 2] = d.uz;
    const isGal = d.type.includes('Gal');
    buffer[out + 3] = isGal ? 0.96 : 0.42;
    buffer[out + 4] = isGal ? 0.72 : 0.88;
    buffer[out + 5] = isGal ? 0.45 : 0.95;
    buffer[out + 6] = d.mag;
    buffer[out + 7] = Math.max(5.5, Math.min(13, 5.0 + Math.log2(Math.max(1, d.sizeArcmin)) * 1.4));
  }

  return { count: entries.length, buffer, entries };
}

const IDB_NAME = 'astrographer-cache-v1';
const IDB_STORE = 'static-files';

function openCacheDb(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const req = indexedDB.open(IDB_NAME, 1);
    req.onupgradeneeded = () => {
      if (!req.result.objectStoreNames.contains(IDB_STORE)) {
        req.result.createObjectStore(IDB_STORE);
      }
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error);
  });
}

async function idbGet(key: string): Promise<ArrayBuffer | null> {
  try {
    const db = await openCacheDb();
    return await new Promise((resolve) => {
      const tx = db.transaction(IDB_STORE, 'readonly');
      const req = tx.objectStore(IDB_STORE).get(key);
      req.onsuccess = () => resolve((req.result as ArrayBuffer | undefined) ?? null);
      req.onerror = () => resolve(null);
    });
  } catch {
    return null;
  }
}

async function idbPut(key: string, buf: ArrayBuffer): Promise<void> {
  try {
    const db = await openCacheDb();
    await new Promise<void>((resolve) => {
      const tx = db.transaction(IDB_STORE, 'readwrite');
      tx.objectStore(IDB_STORE).put(buf, key);
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  } catch {
    // Ignore quota or private-mode errors
  }
}

export async function clearStaticCache(): Promise<void> {
  try {
    const db = await openCacheDb();
    await new Promise<void>((resolve) => {
      const tx = db.transaction(IDB_STORE, 'readwrite');
      tx.objectStore(IDB_STORE).clear();
      tx.oncomplete = () => resolve();
      tx.onerror = () => resolve();
    });
  } catch {
    // Ignore
  }
}

export async function fetchStaticBytes(relativePath: string): Promise<Uint8Array> {
  const cached = await idbGet(relativePath);
  if (cached) {
    return new Uint8Array(cached);
  }
  const url = new URL(relativePath, document.baseURI).href;
  const resp = await fetch(url);
  if (!resp.ok) {
    throw new Error(`HTTP ${resp.status} loading ${url}`);
  }
  const buf = await resp.arrayBuffer();
  void idbPut(relativePath, buf);
  return new Uint8Array(buf);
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

export async function fetchMonthlyClimateStats(
  latDeg: number,
  lonDeg: number,
): Promise<MonthlyClimateStats[]> {
  const end = new Date();
  end.setUTCDate(end.getUTCDate() - 5);
  const start = new Date(end);
  start.setUTCFullYear(start.getUTCFullYear() - 3);
  const fmt = (d: Date) => d.toISOString().slice(0, 10);
  const url =
    `https://archive-api.open-meteo.com/v1/archive?latitude=${latDeg.toFixed(4)}&longitude=${lonDeg.toFixed(4)}` +
    `&start_date=${fmt(start)}&end_date=${fmt(end)}` +
    `&daily=cloud_cover_mean,temperature_2m_mean,relative_humidity_2m_mean&timezone=UTC`;
  const resp = await fetch(url);
  if (!resp.ok) throw new Error(`Archive HTTP ${resp.status}`);
  const data = (await resp.json()) as {
    daily?: {
      time: string[];
      cloud_cover_mean: Array<number | null>;
      temperature_2m_mean: Array<number | null>;
      relative_humidity_2m_mean: Array<number | null>;
    };
  };
  const d = data.daily;
  if (!d || !d.time) return [];

  const buckets = Array.from({ length: 12 }, () => ({
    cnt: 0,
    cloudSum: 0,
    clearCnt: 0,
    humSum: 0,
    tempSum: 0,
  }));
  for (let i = 0; i < d.time.length; i++) {
    const m = Number(d.time[i].slice(5, 7)) - 1;
    const c = d.cloud_cover_mean[i];
    if (m < 0 || m >= 12 || c === null || c === undefined) continue;
    const b = buckets[m];
    b.cnt++;
    b.cloudSum += c;
    if (c < 30) b.clearCnt++;
    b.humSum += d.relative_humidity_2m_mean[i] ?? 70;
    b.tempSum += d.temperature_2m_mean[i] ?? 12;
  }

  return buckets.map((b, idx) => ({
    month: idx + 1,
    avg_night_cloud_pct: b.cnt > 0 ? b.cloudSum / b.cnt : 50,
    clear_night_prob_pct: b.cnt > 0 ? (b.clearCnt / b.cnt) * 100 : 50,
    avg_humidity_pct: b.cnt > 0 ? b.humSum / b.cnt : 70,
    avg_temp_c: b.cnt > 0 ? b.tempSum / b.cnt : 12,
  }));
}

export interface TerrariumDemResult {
  width: number;
  height: number;
  originLatDeg: number;
  originLonDeg: number;
  cellSizeLatDeg: number;
  cellSizeLonDeg: number;
  elevations: Float32Array;
}

export async function fetchTerrariumDem(
  centerLatDeg: number,
  centerLonDeg: number,
  radiusKm = 18,
  zoom = 11,
): Promise<TerrariumDemResult> {
  const nTiles = 1 << zoom;
  const latToTileY = (lat: number) => {
    const r = (lat * Math.PI) / 180;
    return ((1 - Math.log(Math.tan(r) + 1 / Math.cos(r)) / Math.PI) / 2) * nTiles;
  };
  const lonToTileX = (lon: number) => ((lon + 180) / 360) * nTiles;
  const tileXToLon = (x: number) => (x / nTiles) * 360 - 180;
  const tileYToLat = (y: number) => {
    const n = Math.PI - (2 * Math.PI * y) / nTiles;
    return (180 / Math.PI) * Math.atan(0.5 * (Math.exp(n) - Math.exp(-n)));
  };

  const dLat = radiusKm / 111.32;
  const dLon = radiusKm / (111.32 * Math.max(0.1, Math.cos((centerLatDeg * Math.PI) / 180)));
  const xMin = Math.floor(lonToTileX(centerLonDeg - dLon));
  const xMax = Math.floor(lonToTileX(centerLonDeg + dLon));
  const yMin = Math.floor(latToTileY(centerLatDeg + dLat));
  const yMax = Math.floor(latToTileY(centerLatDeg - dLat));

  const txCnt = Math.max(1, xMax - xMin + 1);
  const tyCnt = Math.max(1, yMax - yMin + 1);
  const TILE_PX = 256;
  const step = Math.max(1, Math.ceil((Math.max(txCnt, tyCnt) * TILE_PX) / 320));
  const subW = Math.floor(TILE_PX / step);
  const width = txCnt * subW;
  const height = tyCnt * subW;
  const elevations = new Float32Array(width * height);

  const canvas = document.createElement('canvas');
  canvas.width = TILE_PX;
  canvas.height = TILE_PX;
  const ctx = canvas.getContext('2d', { willReadFrequently: true })!;

  const jobs: Array<Promise<void>> = [];
  for (let ty = yMin; ty <= yMax; ty++) {
    for (let tx = xMin; tx <= xMax; tx++) {
      const wrappedX = ((tx % nTiles) + nTiles) % nTiles;
      const url = `https://s3.amazonaws.com/elevation-tiles-prod/terrarium/${zoom}/${wrappedX}/${ty}.png`;
      jobs.push(
        fetch(url)
          .then((r) => {
            if (!r.ok) throw new Error(`Terrarium HTTP ${r.status}`);
            return r.blob();
          })
          .then((blob) => createImageBitmap(blob))
          .then((bmp) => {
            ctx.drawImage(bmp, 0, 0);
            bmp.close();
            const img = ctx.getImageData(0, 0, TILE_PX, TILE_PX).data;
            const ox = (tx - xMin) * subW;
            // SDEM is South-to-North (row 0 = south), tile Y is North-to-South
            const oy = (yMax - ty) * subW;
            for (let py = 0; py < subW; py++) {
              const srcY = Math.min(TILE_PX - 1, (subW - 1 - py) * step);
              for (let px = 0; px < subW; px++) {
                const srcX = Math.min(TILE_PX - 1, px * step);
                const pIdx = (srcY * TILE_PX + srcX) * 4;
                const elev = img[pIdx] * 256 + img[pIdx + 1] + img[pIdx + 2] / 256 - 32768;
                elevations[(oy + py) * width + (ox + px)] = elev;
              }
            }
          }),
      );
    }
  }
  await Promise.all(jobs);

  const originLonDeg = tileXToLon(xMin);
  const maxLonDeg = tileXToLon(xMax + 1);
  const originLatDeg = tileYToLat(yMax + 1);
  const maxLatDeg = tileYToLat(yMin);
  return {
    width,
    height,
    originLatDeg,
    originLonDeg,
    cellSizeLatDeg: (maxLatDeg - originLatDeg) / Math.max(1, height - 1),
    cellSizeLonDeg: (maxLonDeg - originLonDeg) / Math.max(1, width - 1),
    elevations,
  };
}
