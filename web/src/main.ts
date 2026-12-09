import './style.css';
import {
  fetchMonthlyClimateStats,
  fetchStaticBytes,
  fetchTerrariumDem,
  fetchWeatherOpenMeteo,
  parseDsoBinary,
  parseHygBinary,
  PRESET_LOCATIONS,
  type DsoCatalogGpuData,
  type HygCatalogGpuData,
  type PresetLocation,
  type TerrariumDemResult,
} from './dataLoader';
import { horizontalToCartesian, makeLookAt, makePerspective } from './math3d';
import { WebGLSkyRenderer } from './renderer';
import {
  loadStarCore,
  type HorizonProfileHandle,
  type MonthlyClimateStats,
  type SatellitePoint,
  type SensorSpec,
  type SolarSystemBody,
  type StarCoreModule,
  type UtcDateTime,
  type WeatherForecast,
} from './starCore';
import type { DemWorkerRequest, DemWorkerResponse } from './demWorker';

interface SelectedTarget {
  label: string;
  subtitle: string;
  raHours: number;
  decDeg: number;
  mag: number;
}

const SENSOR_PRESETS: SensorSpec[] = [
  { name: 'Full-Frame 35mm', width_mm: 36, height_mm: 24, pixel_pitch_um: 5.9 },
  { name: 'APS-C (1.5x)', width_mm: 23.5, height_mm: 15.6, pixel_pitch_um: 3.9 },
  { name: 'Micro 4/3 (2.0x)', width_mm: 17.3, height_mm: 13.0, pixel_pitch_um: 3.7 },
];

interface AppState {
  location: PresetLocation;
  elevM: number;
  yawDeg: number;
  pitchDeg: number;
  fovDeg: number;
  projMode: number; // 0: Stereo, 1: Perspective, 2: Auto
  simUtcMs: number;
  timeSpeed: number;
  nelmLimit: number;
  showGrid: boolean;
  showEqGrid: boolean;
  showHorizonLine: boolean;
  showTerrain: boolean;
  seaLevelMode: boolean;
  pureSkyMode: boolean;
  clampAboveDem: boolean;
  showContours: boolean;
  enableFog: boolean;
  showConstellations: boolean;
  showDso: boolean;
  showPlanets: boolean;
  showSatellites: boolean;
  showLabels: boolean;
  showClouds: boolean;
  sensorIdx: number;
  focalLengthMm: number;
  apertureFStop: number;
  mountMode: number; // 0: 固定三腳架, 1: 經緯儀, 2: 赤道儀 EQ
  showCameraFrame: boolean;
  showThirdsGrid: boolean;
  cameraPortrait: boolean;
  showStarTrail: boolean;
  trailExposureSec: number;
  showMoonOrbit: boolean;
  frameTrackTarget: boolean;
  frameAnchorAzAlt: { azDeg: number; altDeg: number } | null;
  lockTarget: boolean;
  hideAllUi: boolean;
  selectedTarget: SelectedTarget | null;
}

const CFG_STORAGE_KEY = 'astrographer_web_cfg_v1';

interface SavedConfig {
  locId?: string;
  customLat?: number;
  customLon?: number;
  yawDeg?: number;
  pitchDeg?: number;
  fovDeg?: number;
  projMode?: number;
  nelmLimit?: number;
  sensorIdx?: number;
  focalLengthMm?: number;
  mountMode?: number;
  showGrid?: boolean;
  showEqGrid?: boolean;
  showConstellations?: boolean;
  showDso?: boolean;
  showPlanets?: boolean;
  showSatellites?: boolean;
  showLabels?: boolean;
  showClouds?: boolean;
  showTerrain?: boolean;
  showMoonOrbit?: boolean;
}

function loadSavedConfig(): SavedConfig {
  try {
    const raw = localStorage.getItem(CFG_STORAGE_KEY);
    return raw ? (JSON.parse(raw) as SavedConfig) : {};
  } catch {
    return {};
  }
}

function msToUtcDateTime(ms: number): UtcDateTime {
  const d = new Date(ms);
  return {
    year: d.getUTCFullYear(),
    month: d.getUTCMonth() + 1,
    day: d.getUTCDate(),
    hour: d.getUTCHours(),
    minute: d.getUTCMinutes(),
    second: d.getUTCSeconds() + d.getUTCMilliseconds() / 1000,
  };
}

function formatLocalDateTimeInput(ms: number, tzOffsetHours: number): string {
  const local = new Date(ms + tzOffsetHours * 3600 * 1000);
  const pad = (n: number) => String(n).padStart(2, '0');
  return `${local.getUTCFullYear()}-${pad(local.getUTCMonth() + 1)}-${pad(local.getUTCDate())}T${pad(local.getUTCHours())}:${pad(local.getUTCMinutes())}`;
}

function formatLocalDisplay(ms: number, tzOffsetHours: number): string {
  const local = new Date(ms + tzOffsetHours * 3600 * 1000);
  const pad = (n: number) => String(n).padStart(2, '0');
  const sign = tzOffsetHours >= 0 ? `+${tzOffsetHours}` : `${tzOffsetHours}`;
  return `${local.getUTCFullYear()}-${pad(local.getUTCMonth() + 1)}-${pad(local.getUTCDate())} ${pad(local.getUTCHours())}:${pad(local.getUTCMinutes())}:${pad(local.getUTCSeconds())} (UTC${sign})`;
}

async function bootstrap(): Promise<void> {
  const canvas = document.getElementById('sky-canvas') as HTMLCanvasElement;
  const hudOverlay = document.getElementById('hud-overlay') as HTMLDivElement;
  const uiRoot = document.getElementById('ui-root') as HTMLDivElement;

  const renderer = new WebGLSkyRenderer(canvas);
  const onResize = () => renderer.resize(window.innerWidth, window.innerHeight, window.devicePixelRatio);
  window.addEventListener('resize', onResize);
  onResize();

  const saved = loadSavedConfig();
  const params = new URLSearchParams(window.location.search);
  const urlLocId = params.get('loc') ?? saved.locId;
  const baseLoc = PRESET_LOCATIONS.find((l) => l.id === urlLocId) ?? PRESET_LOCATIONS[0];
  const urlLoc: PresetLocation =
    urlLocId === 'custom' && saved.customLat !== undefined && saved.customLon !== undefined
      ? { ...baseLoc, id: 'custom', label: '自訂座標', demFile: '', latDeg: saved.customLat, lonDeg: saved.customLon }
      : { ...baseLoc };
  const parseNum = (k: string, fallback: number) => {
    const v = params.get(k);
    if (v === null) return fallback;
    const n = Number(v);
    return Number.isFinite(n) ? n : fallback;
  };

  const state: AppState = {
    location: urlLoc,
    elevM: urlLoc.defaultElevM,
    yawDeg: parseNum('yaw', saved.yawDeg ?? 165),
    pitchDeg: parseNum('pitch', saved.pitchDeg ?? 22),
    fovDeg: Math.max(12, Math.min(130, parseNum('fov', saved.fovDeg ?? 75))),
    projMode: saved.projMode ?? 2,
    simUtcMs: parseNum('t', Date.UTC(2026, 6, 15, 14, 30, 0)),
    timeSpeed: 0,
    nelmLimit: saved.nelmLimit ?? 6.2,
    showGrid: saved.showGrid ?? true,
    showEqGrid: saved.showEqGrid ?? false,
    showHorizonLine: true,
    showTerrain: saved.showTerrain ?? true,
    seaLevelMode: urlLoc.id === 'pacific',
    pureSkyMode: false,
    clampAboveDem: true,
    showContours: false,
    enableFog: true,
    showConstellations: saved.showConstellations ?? true,
    showDso: saved.showDso ?? true,
    showPlanets: saved.showPlanets ?? true,
    showSatellites: saved.showSatellites ?? true,
    showLabels: saved.showLabels ?? true,
    showClouds: saved.showClouds ?? true,
    sensorIdx: saved.sensorIdx ?? 0,
    focalLengthMm: saved.focalLengthMm ?? 24,
    apertureFStop: 2.8,
    mountMode: saved.mountMode ?? 0,
    showCameraFrame: false,
    showThirdsGrid: true,
    cameraPortrait: false,
    showStarTrail: false,
    trailExposureSec: 600,
    showMoonOrbit: saved.showMoonOrbit ?? false,
    frameTrackTarget: false,
    frameAnchorAzAlt: null,
    lockTarget: false,
    hideAllUi: false,
    selectedTarget: null,
  };

  const persistConfig = () => {
    try {
      const cfg: SavedConfig = {
        locId: state.location.id,
        customLat: state.location.latDeg,
        customLon: state.location.lonDeg,
        yawDeg: Number(state.yawDeg.toFixed(1)),
        pitchDeg: Number(state.pitchDeg.toFixed(1)),
        fovDeg: Math.round(state.fovDeg),
        projMode: state.projMode,
        nelmLimit: state.nelmLimit,
        sensorIdx: state.sensorIdx,
        focalLengthMm: state.focalLengthMm,
        mountMode: state.mountMode,
        showGrid: state.showGrid,
        showEqGrid: state.showEqGrid,
        showConstellations: state.showConstellations,
        showDso: state.showDso,
        showPlanets: state.showPlanets,
        showSatellites: state.showSatellites,
        showLabels: state.showLabels,
        showClouds: state.showClouds,
        showTerrain: state.showTerrain,
        showMoonOrbit: state.showMoonOrbit,
      };
      localStorage.setItem(CFG_STORAGE_KEY, JSON.stringify(cfg));
    } catch {
      // Ignore storage errors
    }
  };

  uiRoot.innerHTML = `
    <div class="top-bar" id="top-bar">
      <div class="status-pill" id="status-pill">正在載入 <strong>star_core.wasm</strong> 與星表...</div>
      <div style="display:flex;gap:8px;">
        <button class="toggle-btn" id="share-btn">複製分享連結</button>
        <button class="toggle-btn" id="toggle-panel-btn">隱藏面板</button>
      </div>
    </div>

    <div class="quick-bar" id="quick-bar">
      <button id="qb-m1mo">-1月</button>
      <button id="qb-p1mo">+1月</button>
      <button id="qb-m1h">-1h</button>
      <button id="qb-p1h">+1h</button>
      <button id="qb-now">現在</button>
      <button data-az="0">N</button>
      <button data-az="90">E</button>
      <button data-az="180">S</button>
      <button data-az="270">W</button>
      <button id="qb-pure">純淨</button>
    </div>

    <div class="control-panel" id="control-panel">
      <div>
        <div class="section-title">觀測地點與 DEM 地形</div>
        <div class="field">
          <label>預設暗空站點</label>
          <select id="loc-select">
            ${PRESET_LOCATIONS.map((l) => `<option value="${l.id}" ${l.id === state.location.id ? 'selected' : ''}>${l.label}</option>`).join('')}
          </select>
        </div>
        <div class="btn-row" style="margin-bottom:6px;">
          <input type="number" id="lat-input" step="0.001" value="${state.location.latDeg.toFixed(4)}" style="flex:1;" title="緯度" />
          <input type="number" id="lon-input" step="0.001" value="${state.location.lonDeg.toFixed(4)}" style="flex:1;" title="經度" />
        </div>
        <div class="btn-row" style="margin-bottom:6px;">
          <button class="chip-btn" id="btn-fetch-terrarium">抓取此處 Terrarium DEM</button>
          <label class="chip-btn" style="text-align:center;cursor:pointer;">匯入 .bin<input type="file" id="dem-file-input" accept=".bin" style="display:none;" /></label>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-clamp" checked /> 貼齊內插地表防穿模</label>
        <label class="check-row"><input type="checkbox" id="chk-puresky" /> 無地景模式（純天球）</label>
        <div class="info-box" id="loc-info">載入 DEM 中...</div>
      </div>

      <div>
        <div class="section-title">時間與動態流速</div>
        <div class="field">
          <label>當地時間</label>
          <input type="datetime-local" id="time-input" />
        </div>
        <div class="btn-row">
          <button class="chip-btn" data-speed="-60">-60x</button>
          <button class="chip-btn active" data-speed="0">暫停</button>
          <button class="chip-btn" data-speed="1">1x</button>
          <button class="chip-btn" data-speed="60">60x</button>
          <button class="chip-btn" data-speed="600">600x</button>
        </div>
      </div>

      <div>
        <div class="section-title">視角與投影</div>
        <div class="field">
          <label><span>FOV 視場角</span><span id="fov-val">${state.fovDeg.toFixed(0)}°</span></label>
          <input type="range" id="fov-slider" min="12" max="130" step="1" value="${state.fovDeg}" />
        </div>
        <div class="field">
          <label><span>極限星等 (NELM)</span><span id="nelm-val">6.2</span></label>
          <input type="range" id="nelm-slider" min="3.0" max="8.0" step="0.1" value="6.2" />
        </div>
        <div class="btn-row">
          <button class="chip-btn" data-proj="0">魚眼</button>
          <button class="chip-btn" data-proj="1">透視</button>
          <button class="chip-btn active" data-proj="2">自適應</button>
        </div>
      </div>

      <div>
        <div class="section-title">圖層顯示</div>
        <label class="check-row"><input type="checkbox" id="chk-planets" ${state.showPlanets ? 'checked' : ''} /> 太陽系行星與主要衛星</label>
        <label class="check-row"><input type="checkbox" id="chk-sats" ${state.showSatellites ? 'checked' : ''} /> 人造衛星軌道</label>
        <label class="check-row"><input type="checkbox" id="chk-labels" ${state.showLabels ? 'checked' : ''} /> 天體名稱標籤</label>
        <label class="check-row"><input type="checkbox" id="chk-const" ${state.showConstellations ? 'checked' : ''} /> 星座連線</label>
        <label class="check-row"><input type="checkbox" id="chk-dso" ${state.showDso ? 'checked' : ''} /> 深空天體 (DSO + 橢圓框)</label>
        <label class="check-row"><input type="checkbox" id="chk-moon-orbit" ${state.showMoonOrbit ? 'checked' : ''} /> 月行軌跡弧線 (±12h)</label>
        <label class="check-row"><input type="checkbox" id="chk-clouds" ${state.showClouds ? 'checked' : ''} /> 即時雲層模擬</label>
        <label class="check-row"><input type="checkbox" id="chk-terrain" ${state.showTerrain ? 'checked' : ''} /> 3D DEM 地形</label>
        <label class="check-row"><input type="checkbox" id="chk-horizon" checked /> 360° 遮蔽地平線</label>
        <label class="check-row"><input type="checkbox" id="chk-grid" ${state.showGrid ? 'checked' : ''} /> 地平網格 (Az/Alt)</label>
        <label class="check-row"><input type="checkbox" id="chk-eqgrid" ${state.showEqGrid ? 'checked' : ''} /> 赤道網格 (RA/Dec)</label>
        <label class="check-row"><input type="checkbox" id="chk-contours" /> 200m 等高線</label>
        <label class="check-row"><input type="checkbox" id="chk-fog" checked /> 大氣距離霧效</label>
      </div>

      <div>
        <div class="section-title">氣象與觀星評估 (Open-Meteo)</div>
        <div class="info-box" id="weather-box">正在查詢即時預報...</div>
      </div>

      <div>
        <div class="section-title">攝影構圖與雲台模式</div>
        <div class="field">
          <label>感光元件</label>
          <select id="sensor-select">
            ${SENSOR_PRESETS.map((s, idx) => `<option value="${idx}">${s.name}</option>`).join('')}
          </select>
        </div>
        <div class="field">
          <label><span>焦距</span><span id="focal-val">24 mm</span></label>
          <input type="range" id="focal-slider" min="14" max="200" step="1" value="24" />
        </div>
        <div class="btn-row" style="margin-bottom:6px;">
          ${[14, 24, 35, 50, 85, 135, 200].map((fl) => `<button class="chip-btn" data-fl="${fl}">${fl}</button>`).join('')}
        </div>
        <div class="btn-row" style="margin-bottom:6px;">
          <button class="chip-btn active" data-mount="0">固定腳架</button>
          <button class="chip-btn" data-mount="1">經緯儀</button>
          <button class="chip-btn" data-mount="2">赤道儀 EQ</button>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-cam-frame" /> 顯示相機取景框</label>
        <label class="check-row"><input type="checkbox" id="chk-frame-track" /> 構圖框獨立對準選定目標</label>
        <label class="check-row"><input type="checkbox" id="chk-thirds" checked /> 三分線構圖</label>
        <label class="check-row"><input type="checkbox" id="chk-portrait" /> 直拍構圖</label>
        <label class="check-row"><input type="checkbox" id="chk-trail" /> 固定腳架星軌弧線預覽</label>
        <div class="info-box" id="photo-box">—</div>
      </div>

      <div>
        <div class="section-title">天體搜尋、鎖定與 30 天規劃</div>
        <div class="field">
          <input type="text" id="target-search" placeholder="搜尋亮星 / 行星 / DSO / 衛星" />
          <div class="search-results" id="search-results" style="display:none;"></div>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-lock-target" /> 鎖定追蹤選定目標</label>
        <div class="info-box" id="target-box">點擊畫面上的天體可查詢方位、仰角、山脈遮蔽與 12h / 30天可拍窗口。</div>
      </div>
    </div>
  `;

  // Cardinal HUD labels
  const cardinals = [
    { label: 'N', az: 0 },
    { label: 'NE', az: 45 },
    { label: 'E', az: 90 },
    { label: 'SE', az: 135 },
    { label: 'S', az: 180 },
    { label: 'SW', az: 225 },
    { label: 'W', az: 270 },
    { label: 'NW', az: 315 },
  ];
  const cardinalEls = cardinals.map((c) => {
    const el = document.createElement('div');
    el.className = 'cardinal-label';
    el.textContent = c.label;
    hudOverlay.appendChild(el);
    return { ...c, el };
  });

  // Dynamic sky label pool
  const MAX_SKY_LABELS = 24;
  const skyLabelEls: HTMLDivElement[] = [];
  for (let i = 0; i < MAX_SKY_LABELS; i++) {
    const el = document.createElement('div');
    el.className = 'sky-label';
    el.style.display = 'none';
    hudOverlay.appendChild(el);
    skyLabelEls.push(el);
  }

  // Camera framing overlay
  const camFrameEl = document.createElement('div');
  camFrameEl.className = 'camera-frame';
  const camFrameLabel = document.createElement('div');
  camFrameLabel.className = 'camera-frame-label';
  const thirdsEl = document.createElement('div');
  thirdsEl.className = 'thirds-grid';
  camFrameEl.appendChild(camFrameLabel);
  camFrameEl.appendChild(thirdsEl);
  hudOverlay.appendChild(camFrameEl);

  const core: StarCoreModule = await loadStarCore();
  const demWorker = new Worker(new URL('./demWorker.ts', import.meta.url), { type: 'module' });
  let demReqSeq = 0;
  let horizonProfile: HorizonProfileHandle | null = null;
  let hygData: HygCatalogGpuData | null = null;
  let dsoData: DsoCatalogGpuData | null = null;
  let satBytes: Uint8Array | null = null;
  let hourlyWeather: WeatherForecast[] = [];
  let monthlyStats: MonthlyClimateStats[] = [];
  let cachedPlanets: SolarSystemBody[] = [];
  let cachedSats: SatellitePoint[] = [];
  let lastEphemUtcMs = -1e15;

  const statusPill = document.getElementById('status-pill') as HTMLDivElement;
  const locInfo = document.getElementById('loc-info') as HTMLDivElement;
  const weatherBox = document.getElementById('weather-box') as HTMLDivElement;
  const photoBox = document.getElementById('photo-box') as HTMLDivElement;
  const targetBox = document.getElementById('target-box') as HTMLDivElement;
  const timeInput = document.getElementById('time-input') as HTMLInputElement;

  const syncTimeInput = () => {
    timeInput.value = formatLocalDateTimeInput(state.simUtcMs, state.location.tzOffsetHours);
  };
  syncTimeInput();

  async function computeDemOnMainThread(
    loc: PresetLocation,
    bytes: Uint8Array,
    customGrid?: TerrariumDemResult,
  ): Promise<DemWorkerResponse> {
    const sea = state.seaLevelMode || (!loc.demFile && !customGrid && bytes.length === 0);
    const grid = new core.DemGrid();
    const ok = sea
      ? false
      : customGrid
        ? core.load_dem_from_float32_array(
            customGrid.width,
            customGrid.height,
            customGrid.originLatDeg,
            customGrid.originLonDeg,
            customGrid.cellSizeLatDeg,
            customGrid.cellSizeLonDeg,
            customGrid.elevations,
            grid,
          )
        : core.load_dem_from_uint8_array(bytes, grid);
    if (!sea && !ok) {
      grid.delete();
      return {
        requestId: 0,
        ok: false,
        elevM: loc.defaultElevM,
        width: 0,
        height: 0,
        horizonAltitudes: new Float64Array(0),
        mesh: {
          vertexCount: 0,
          groundElevM: loc.defaultElevM,
          minElev: 0,
          maxElev: 0,
          posElev: new Float32Array(0),
          normals: new Float32Array(0),
          indices: new Uint32Array(0),
        },
        error: 'Failed to decode SDEM binary',
      };
    }
    let elevM = sea ? 0 : loc.defaultElevM;
    if (!sea) {
      const sample = core.sample_dem_elevation(grid, loc.latDeg, loc.lonDeg);
      if (sample.ok) elevM = state.clampAboveDem ? Math.max(loc.defaultElevM, sample.elevation_m) : sample.elevation_m;
    }
    const obs = { latitude_deg: loc.latDeg, longitude_deg: loc.lonDeg, elevation_m: elevM };
    const profile = core.compute_horizon_profile(grid, obs, {
      azimuth_step_deg: 1.0,
      max_distance_m: 50000.0,
      ray_step_m: 50.0,
      observer_height_m: 1.7,
      enable_earth_curvature: true,
      enable_refraction: true,
      sea_level_mode: sea,
    });
    const horizonAltitudes = core.horizon_profile_altitudes(profile);
    const mesh = core.build_dem_mesh(grid, obs, 1.7, state.clampAboveDem, sea, true, true);
    const width = grid.width;
    const height = grid.height;
    profile.delete();
    grid.delete();
    return { requestId: 0, ok: true, elevM, width, height, horizonAltitudes, mesh };
  }

  async function loadLocationDem(
    loc: PresetLocation,
    customBytes?: Uint8Array,
    customGrid?: TerrariumDemResult,
  ): Promise<void> {
    const sea = state.seaLevelMode || (!loc.demFile && !customBytes && !customGrid);
    locInfo.textContent = sea
      ? '正在建立海平面網格...'
      : customGrid
        ? '正在背景計算 Terrarium DEM...'
        : `正在背景計算 ${loc.demFile || '自訂 DEM'}...`;
    const bytes = customBytes ?? (sea || customGrid ? new Uint8Array(0) : await fetchStaticBytes(`./data/${loc.demFile}`));
    const reqId = ++demReqSeq;

    let workerResult: DemWorkerResponse;
    try {
      workerResult = await new Promise<DemWorkerResponse>((resolve, reject) => {
        const cleanup = () => {
          demWorker.removeEventListener('message', onMsg);
          demWorker.removeEventListener('error', onErr);
          demWorker.removeEventListener('messageerror', onMsgErr);
        };
        const onMsg = (ev: MessageEvent<DemWorkerResponse>) => {
          if (ev.data.requestId === reqId) {
            cleanup();
            resolve(ev.data);
          }
        };
        const onErr = (ev: ErrorEvent) => {
          cleanup();
          reject(new Error(ev.message || 'Worker error'));
        };
        const onMsgErr = () => {
          cleanup();
          reject(new Error('Worker messageerror'));
        };
        demWorker.addEventListener('message', onMsg);
        demWorker.addEventListener('error', onErr);
        demWorker.addEventListener('messageerror', onMsgErr);
        const req: DemWorkerRequest = {
          requestId: reqId,
          baseUrl: document.baseURI,
          bytes,
          customGrid,
          latDeg: loc.latDeg,
          lonDeg: loc.lonDeg,
          defaultElevM: loc.defaultElevM,
          seaLevelMode: sea,
          clampAboveDem: state.clampAboveDem,
        };
        demWorker.postMessage(req);
      });
    } catch {
      workerResult = await computeDemOnMainThread(loc, bytes, customGrid);
    }

    if (reqId !== demReqSeq) return;
    if (!workerResult.ok) {
      locInfo.textContent = `DEM 載入失敗: ${workerResult.error ?? loc.demFile}`;
      return;
    }

    state.elevM = workerResult.elevM;
    if (!horizonProfile) horizonProfile = new core.HorizonProfile();
    core.set_horizon_profile_altitudes(horizonProfile, 1.0, workerResult.horizonAltitudes);
    renderer.uploadHorizonProfile(workerResult.horizonAltitudes, 1.0);
    renderer.uploadTerrainMesh(workerResult.mesh);

    locInfo.innerHTML = sea
      ? `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>模式：<strong>海平面模式 (0 m)</strong>`
      : `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>` +
        `地面高程：<strong>${state.elevM.toFixed(0)} m</strong>（網格 ${workerResult.width}×${workerResult.height}）`;

    weatherBox.textContent = '查詢 Open-Meteo 即時預報與 12 月氣候中...';
    void fetchWeatherOpenMeteo(loc.latDeg, loc.lonDeg, loc.label)
      .then((res) => {
        hourlyWeather = res.hourly;
      })
      .catch(() => {
        hourlyWeather = [];
      });
    void fetchMonthlyClimateStats(loc.latDeg, loc.lonDeg)
      .then((stats) => {
        monthlyStats = stats;
      })
      .catch(() => {
        monthlyStats = [];
      });
  }

  // Load HYG stars, DSOs, and satellites immediately
  const [hygBytes, dsoBytes, satRaw] = await Promise.all([
    fetchStaticBytes('./data/stars_hyg.bin'),
    fetchStaticBytes('./data/dso_openngc.bin'),
    fetchStaticBytes('./data/satellites_gp.bin'),
  ]);
  hygData = parseHygBinary(hygBytes.buffer as ArrayBuffer);
  renderer.uploadStars(hygData.buffer, hygData.count);
  dsoData = parseDsoBinary(dsoBytes.buffer as ArrayBuffer);
  renderer.uploadDsos(dsoData.buffer, dsoData.count);
  satBytes = satRaw;
  renderer.uploadConstellationLines(core.get_constellation_segments());
  void loadLocationDem(state.location);

  // Quick bar & UI wiring
  const topBar = document.getElementById('top-bar') as HTMLDivElement;
  const quickBar = document.getElementById('quick-bar') as HTMLDivElement;
  const panelEl = document.getElementById('control-panel') as HTMLDivElement;
  const toggleBtn = document.getElementById('toggle-panel-btn') as HTMLButtonElement;

  const setPureMode = (pure: boolean) => {
    state.hideAllUi = pure;
    topBar.style.display = pure ? 'none' : 'flex';
    panelEl.style.display = pure ? 'none' : '';
    quickBar.style.display = pure ? 'none' : 'flex';
  };

  window.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' || e.key.toLowerCase() === 'h') {
      setPureMode(!state.hideAllUi);
    }
  });

  document.getElementById('qb-pure')!.addEventListener('click', () => setPureMode(true));
  document.getElementById('qb-m1mo')!.addEventListener('click', () => {
    state.simUtcMs -= 30 * 86400 * 1000;
    syncTimeInput();
  });
  document.getElementById('qb-p1mo')!.addEventListener('click', () => {
    state.simUtcMs += 30 * 86400 * 1000;
    syncTimeInput();
  });
  document.getElementById('qb-m1h')!.addEventListener('click', () => {
    state.simUtcMs -= 3600 * 1000;
    syncTimeInput();
  });
  document.getElementById('qb-p1h')!.addEventListener('click', () => {
    state.simUtcMs += 3600 * 1000;
    syncTimeInput();
  });
  document.getElementById('qb-now')!.addEventListener('click', () => {
    state.simUtcMs = Date.now();
    syncTimeInput();
  });
  document.querySelectorAll<HTMLButtonElement>('[data-az]').forEach((b) => {
    b.addEventListener('click', () => {
      state.yawDeg = Number(b.dataset.az ?? 0);
    });
  });

  const shareBtn = document.getElementById('share-btn') as HTMLButtonElement;
  shareBtn.addEventListener('click', () => {
    const q = new URLSearchParams({
      loc: state.location.id,
      t: String(Math.round(state.simUtcMs)),
      yaw: state.yawDeg.toFixed(1),
      pitch: state.pitchDeg.toFixed(1),
      fov: state.fovDeg.toFixed(0),
    });
    const shareUrl = `${window.location.origin}${window.location.pathname}?${q.toString()}`;
    window.history.replaceState(null, '', `?${q.toString()}`);
    void navigator.clipboard?.writeText(shareUrl);
    shareBtn.textContent = '已複製連結!';
    setTimeout(() => {
      shareBtn.textContent = '複製分享連結';
    }, 1800);
  });

  toggleBtn.addEventListener('click', () => {
    const hidden = panelEl.classList.toggle('hidden');
    toggleBtn.textContent = hidden ? '顯示面板' : '隱藏面板';
  });

  const latInput = document.getElementById('lat-input') as HTMLInputElement;
  const lonInput = document.getElementById('lon-input') as HTMLInputElement;

  (document.getElementById('loc-select') as HTMLSelectElement).addEventListener('change', (e) => {
    const id = (e.target as HTMLSelectElement).value;
    const found = PRESET_LOCATIONS.find((l) => l.id === id);
    if (found) {
      state.location = { ...found };
      state.seaLevelMode = found.id === 'pacific';
      latInput.value = found.latDeg.toFixed(4);
      lonInput.value = found.lonDeg.toFixed(4);
      syncTimeInput();
      persistConfig();
      void loadLocationDem(state.location);
    }
  });

  document.getElementById('btn-fetch-terrarium')!.addEventListener('click', () => {
    const lat = Number(latInput.value);
    const lon = Number(lonInput.value);
    if (!Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 85 || Math.abs(lon) > 180) {
      locInfo.textContent = '請輸入有效經緯度（緯度 ±85°, 經度 ±180°）';
      return;
    }
    state.location = {
      id: 'custom',
      label: `自訂 (${lat.toFixed(2)}°, ${lon.toFixed(2)}°)`,
      demFile: '',
      latDeg: lat,
      lonDeg: lon,
      defaultElevM: 0,
      tzOffsetHours: Math.round(lon / 15),
      bortle: 3,
    };
    state.seaLevelMode = false;
    syncTimeInput();
    persistConfig();
    locInfo.textContent = '正在下載 AWS Terrarium 高程圖磚...';
    fetchTerrariumDem(lat, lon, 16, 11)
      .then((gridData) => loadLocationDem(state.location, undefined, gridData))
      .catch((err) => {
        locInfo.textContent = `Terrarium 下載失敗: ${err instanceof Error ? err.message : String(err)}`;
      });
  });

  (document.getElementById('dem-file-input') as HTMLInputElement).addEventListener('change', (e) => {
    const file = (e.target as HTMLInputElement).files?.[0];
    if (!file) return;
    const lat = Number(latInput.value);
    const lon = Number(lonInput.value);
    state.location = {
      id: 'custom',
      label: file.name,
      demFile: '',
      latDeg: Number.isFinite(lat) ? lat : state.location.latDeg,
      lonDeg: Number.isFinite(lon) ? lon : state.location.lonDeg,
      defaultElevM: 0,
      tzOffsetHours: Math.round((Number.isFinite(lon) ? lon : state.location.lonDeg) / 15),
      bortle: 3,
    };
    state.seaLevelMode = false;
    void file.arrayBuffer().then((buf) => loadLocationDem(state.location, new Uint8Array(buf)));
  });

  (document.getElementById('chk-clamp') as HTMLInputElement).addEventListener('change', (e) => {
    state.clampAboveDem = (e.target as HTMLInputElement).checked;
    void loadLocationDem(state.location);
  });

  (document.getElementById('chk-puresky') as HTMLInputElement).addEventListener('change', (e) => {
    state.pureSkyMode = (e.target as HTMLInputElement).checked;
  });

  timeInput.addEventListener('change', () => {
    const val = timeInput.value;
    if (!val) return;
    const [datePart, timePart] = val.split('T');
    const [y, m, d] = datePart.split('-').map(Number);
    const [hh, mm] = timePart.split(':').map(Number);
    state.simUtcMs = Date.UTC(y, m - 1, d, hh, mm, 0) - state.location.tzOffsetHours * 3600 * 1000;
  });

  document.querySelectorAll<HTMLButtonElement>('[data-speed]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.timeSpeed = Number(btn.dataset.speed ?? 0);
      document.querySelectorAll('[data-speed]').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
    });
  });

  const fovSlider = document.getElementById('fov-slider') as HTMLInputElement;
  const fovVal = document.getElementById('fov-val') as HTMLSpanElement;
  fovSlider.addEventListener('input', () => {
    state.fovDeg = Number(fovSlider.value);
    fovVal.textContent = `${state.fovDeg.toFixed(0)}°`;
  });

  const nelmSlider = document.getElementById('nelm-slider') as HTMLInputElement;
  const nelmVal = document.getElementById('nelm-val') as HTMLSpanElement;
  nelmSlider.addEventListener('input', () => {
    state.nelmLimit = Number(nelmSlider.value);
    nelmVal.textContent = state.nelmLimit.toFixed(1);
  });

  document.querySelectorAll<HTMLButtonElement>('[data-proj]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.projMode = Number(btn.dataset.proj ?? 2);
      document.querySelectorAll('[data-proj]').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
    });
  });

  const bindChk = (
    id: string,
    key:
      | 'showPlanets'
      | 'showSatellites'
      | 'showLabels'
      | 'showConstellations'
      | 'showDso'
      | 'showClouds'
      | 'showTerrain'
      | 'showHorizonLine'
      | 'showGrid'
      | 'showEqGrid'
      | 'showContours'
      | 'enableFog'
      | 'showMoonOrbit'
      | 'frameTrackTarget'
      | 'showCameraFrame'
      | 'showThirdsGrid'
      | 'cameraPortrait'
      | 'showStarTrail'
      | 'lockTarget',
  ) => {
    const el = document.getElementById(id) as HTMLInputElement;
    el.addEventListener('change', () => {
      state[key] = el.checked;
      persistConfig();
    });
  };
  bindChk('chk-planets', 'showPlanets');
  bindChk('chk-sats', 'showSatellites');
  bindChk('chk-labels', 'showLabels');
  bindChk('chk-const', 'showConstellations');
  bindChk('chk-dso', 'showDso');
  bindChk('chk-moon-orbit', 'showMoonOrbit');
  bindChk('chk-clouds', 'showClouds');
  bindChk('chk-terrain', 'showTerrain');
  bindChk('chk-horizon', 'showHorizonLine');
  bindChk('chk-grid', 'showGrid');
  bindChk('chk-eqgrid', 'showEqGrid');
  bindChk('chk-contours', 'showContours');
  bindChk('chk-fog', 'enableFog');
  bindChk('chk-cam-frame', 'showCameraFrame');
  bindChk('chk-frame-track', 'frameTrackTarget');
  bindChk('chk-thirds', 'showThirdsGrid');
  bindChk('chk-portrait', 'cameraPortrait');
  bindChk('chk-trail', 'showStarTrail');
  bindChk('chk-lock-target', 'lockTarget');

  (document.getElementById('sensor-select') as HTMLSelectElement).addEventListener('change', (e) => {
    state.sensorIdx = Number((e.target as HTMLSelectElement).value);
  });

  const focalSlider = document.getElementById('focal-slider') as HTMLInputElement;
  const focalVal = document.getElementById('focal-val') as HTMLSpanElement;
  focalSlider.addEventListener('input', () => {
    state.focalLengthMm = Number(focalSlider.value);
    focalVal.textContent = `${state.focalLengthMm} mm`;
  });
  document.querySelectorAll<HTMLButtonElement>('[data-fl]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.focalLengthMm = Number(btn.dataset.fl ?? 24);
      focalSlider.value = String(state.focalLengthMm);
      focalVal.textContent = `${state.focalLengthMm} mm`;
    });
  });

  document.querySelectorAll<HTMLButtonElement>('[data-mount]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.mountMode = Number(btn.dataset.mount ?? 0);
      document.querySelectorAll('[data-mount]').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
    });
  });

  const searchInput = document.getElementById('target-search') as HTMLInputElement;
  const searchResults = document.getElementById('search-results') as HTMLDivElement;
  const focusTarget = (target: SelectedTarget) => {
    state.selectedTarget = target;
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const hz = core.equatorial_to_horizontal({ ra_hours: target.raHours, dec_deg: target.decDeg }, obs, utc);
    state.yawDeg = hz.azimuth_deg;
    state.pitchDeg = Math.max(-35, Math.min(89, hz.altitude_deg));
    searchResults.style.display = 'none';
  };

  searchInput.addEventListener('input', () => {
    const q = searchInput.value.trim().toLowerCase();
    if (!q) {
      searchResults.style.display = 'none';
      return;
    }
    const matches: SelectedTarget[] = [];
    for (const p of cachedPlanets) {
      if (p.id.toLowerCase().includes(q) || p.name.toLowerCase().includes(q)) {
        matches.push({
          label: p.name,
          subtitle: `行星 · mag ${p.mag.toFixed(1)}`,
          raHours: p.ra_hours,
          decDeg: p.dec_deg,
          mag: p.mag,
        });
      }
    }
    if (hygData) {
      for (const s of hygData.namedStars) {
        if (s.name.toLowerCase().includes(q)) {
          matches.push({
            label: s.name,
            subtitle: `恆星 · mag ${s.mag.toFixed(2)}`,
            raHours: s.raHours,
            decDeg: s.decDeg,
            mag: s.mag,
          });
          if (matches.length >= 8) break;
        }
      }
    }
    if (dsoData && matches.length < 12) {
      for (const d of dsoData.entries) {
        if (d.id.toLowerCase().includes(q) || d.name.toLowerCase().includes(q)) {
          matches.push({
            label: d.name !== d.id ? `${d.id} (${d.name})` : d.id,
            subtitle: `${d.type} · mag ${d.mag.toFixed(1)}`,
            raHours: d.raHours,
            decDeg: d.decDeg,
            mag: d.mag,
          });
          if (matches.length >= 12) break;
        }
      }
    }
    if (matches.length === 0) {
      searchResults.style.display = 'none';
      return;
    }
    searchResults.innerHTML = '';
    for (const m of matches) {
      const div = document.createElement('div');
      div.className = 'search-item';
      div.textContent = `${m.label} (${m.subtitle})`;
      div.addEventListener('click', () => focusTarget(m));
      searchResults.appendChild(div);
    }
    searchResults.style.display = 'block';
  });

  // Pointer drag + multi-touch pinch-to-zoom + wheel + target picking
  const activePointers = new Map<number, { x: number; y: number }>();
  let movedDist = 0;
  let prevPinchDist: number | null = null;

  canvas.addEventListener('pointerdown', (e) => {
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
    if (activePointers.size === 1) {
      movedDist = 0;
      prevPinchDist = null;
    } else if (activePointers.size === 2) {
      const pts = Array.from(activePointers.values());
      prevPinchDist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
    }
    canvas.setPointerCapture(e.pointerId);
  });

  canvas.addEventListener('pointermove', (e) => {
    const prev = activePointers.get(e.pointerId);
    if (!prev) return;
    const dx = e.clientX - prev.x;
    const dy = e.clientY - prev.y;
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });

    if (activePointers.size === 1) {
      movedDist += Math.hypot(dx, dy);
      const sens = (state.fovDeg / 75) * 0.16;
      state.yawDeg = (state.yawDeg - dx * sens + 360) % 360;
      state.pitchDeg = Math.max(-35, Math.min(89, state.pitchDeg + dy * sens));
    } else if (activePointers.size === 2) {
      const pts = Array.from(activePointers.values());
      const dist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
      if (prevPinchDist !== null && dist > 10) {
        const scale = prevPinchDist / dist;
        state.fovDeg = Math.max(12, Math.min(130, state.fovDeg * scale));
        fovSlider.value = String(Math.round(state.fovDeg));
        fovVal.textContent = `${state.fovDeg.toFixed(0)}°`;
      }
      prevPinchDist = dist;
    }
  });

  canvas.addEventListener('pointerup', (e) => {
    const wasSingleTap = activePointers.size === 1 && movedDist < 5;
    activePointers.delete(e.pointerId);
    if (activePointers.size < 2) prevPinchDist = null;
    try {
      canvas.releasePointerCapture(e.pointerId);
    } catch {
      // Ignore
    }

    if (wasSingleTap && hygData) {
      const aspect = window.innerWidth / Math.max(1, window.innerHeight);
      const activeProj = state.projMode === 2 ? (state.fovDeg >= 80 ? 0 : 1) : state.projMode;
      const stereoScale = 1.0 / Math.max(0.15, Math.tan((state.fovDeg * Math.PI) / 180 * 0.25));
      const lookDir = horizontalToCartesian(state.yawDeg, state.pitchDeg, 1);
      const view = makeLookAt({ x: 0, y: 0, z: 0 }, lookDir, { x: 0, y: 1, z: 0 });
      const proj = makePerspective(state.fovDeg, aspect, 1.0, 200000.0);

      const utc = msToUtcDateTime(state.simUtcMs);
      const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
      let bestTarget: SelectedTarget | null = null;
      let bestDist = 28;

      const testCandidate = (raHours: number, decDeg: number, candidate: SelectedTarget) => {
        const hz = core.equatorial_to_horizontal({ ra_hours: raHours, dec_deg: decDeg }, obs, utc);
        if (hz.altitude_deg < -5) return;
        const w = horizontalToCartesian(hz.azimuth_deg, hz.altitude_deg, 80000);
        const vx = view[0] * w.x + view[4] * w.y + view[8] * w.z;
        const vy = view[1] * w.x + view[5] * w.y + view[9] * w.z;
        const vz = view[2] * w.x + view[6] * w.y + view[10] * w.z;
        let ndcX = 0;
        let ndcY = 0;
        if (activeProj === 0) {
          const d = Math.hypot(vx, vy, vz);
          const uz = vz / d;
          if (uz > 0.95) return;
          const denom = Math.max(0.05, 1 - uz);
          ndcX = ((vx / d / denom) * stereoScale) / aspect;
          ndcY = (vy / d / denom) * stereoScale;
        } else {
          if (vz >= -1) return;
          ndcX = (proj[0] * vx) / -vz;
          ndcY = (proj[5] * vy) / -vz;
        }
        const sx = (ndcX * 0.5 + 0.5) * window.innerWidth;
        const sy = (0.5 - ndcY * 0.5) * window.innerHeight;
        const dist = Math.hypot(sx - e.clientX, sy - e.clientY);
        if (dist < bestDist) {
          bestDist = dist;
          bestTarget = candidate;
        }
      };

      if (state.showPlanets) {
        for (const p of cachedPlanets) {
          testCandidate(p.ra_hours, p.dec_deg, {
            label: p.name,
            subtitle: `行星 · mag ${p.mag.toFixed(1)} · ${p.dist_au.toFixed(2)} AU`,
            raHours: p.ra_hours,
            decDeg: p.dec_deg,
            mag: p.mag,
          });
        }
      }
      if (state.showSatellites) {
        for (const sat of cachedSats) {
          testCandidate(sat.ra_hours, sat.dec_deg, {
            label: sat.name,
            subtitle: `人造衛星 NORAD ${sat.norad_id} · 高度 ${sat.alt_km.toFixed(0)} km`,
            raHours: sat.ra_hours,
            decDeg: sat.dec_deg,
            mag: 2.0,
          });
        }
      }
      for (const s of hygData.namedStars) {
        testCandidate(s.raHours, s.decDeg, {
          label: s.name,
          subtitle: `恆星 · mag ${s.mag.toFixed(2)}`,
          raHours: s.raHours,
          decDeg: s.decDeg,
          mag: s.mag,
        });
      }
      if (state.showDso && dsoData) {
        for (const d of dsoData.entries) {
          testCandidate(d.raHours, d.decDeg, {
            label: d.name !== d.id ? `${d.id} (${d.name})` : d.id,
            subtitle: `${d.type} · mag ${d.mag.toFixed(1)} · ${d.sizeArcmin.toFixed(0)}'`,
            raHours: d.raHours,
            decDeg: d.decDeg,
            mag: d.mag,
          });
        }
      }
      state.selectedTarget = bestTarget;
    }
    persistConfig();
  });

  canvas.addEventListener(
    'wheel',
    (e) => {
      e.preventDefault();
      state.fovDeg = Math.max(12, Math.min(130, state.fovDeg + e.deltaY * 0.05));
      fovSlider.value = String(Math.round(state.fovDeg));
      fovVal.textContent = `${state.fovDeg.toFixed(0)}°`;
      persistConfig();
    },
    { passive: false },
  );

  // Helper to project horizontal Az/Alt to screen
  const projectAzAlt = (
    azDeg: number,
    altDeg: number,
    view: Float32Array,
    proj: Float32Array,
    activeProj: number,
    stereoScale: number,
    aspect: number,
  ): { x: number; y: number } | null => {
    const w = horizontalToCartesian(azDeg, altDeg, 75000);
    const vx = view[0] * w.x + view[4] * w.y + view[8] * w.z;
    const vy = view[1] * w.x + view[5] * w.y + view[9] * w.z;
    const vz = view[2] * w.x + view[6] * w.y + view[10] * w.z;
    let ndcX = 0;
    let ndcY = 0;
    if (activeProj === 0) {
      const d = Math.hypot(vx, vy, vz);
      const uz = vz / d;
      if (uz > 0.45) return null;
      const denom = Math.max(0.25, 1 - Math.min(uz, 0.75));
      ndcX = ((vx / d / denom) * stereoScale) / aspect;
      ndcY = (vy / d / denom) * stereoScale;
    } else {
      if (vz >= -1) return null;
      ndcX = (proj[0] * vx) / -vz;
      ndcY = (proj[5] * vy) / -vz;
    }
    if (Math.abs(ndcX) > 1.02 || Math.abs(ndcY) > 1.02) return null;
    return {
      x: (ndcX * 0.5 + 0.5) * window.innerWidth,
      y: (0.5 - ndcY * 0.5) * window.innerHeight,
    };
  };

  let prevTime = performance.now();
  let lastHudUpdate = 0;

  const frame = (now: number) => {
    const dt = Math.min(0.1, (now - prevTime) / 1000);
    prevTime = now;
    if (state.timeSpeed !== 0) {
      state.simUtcMs += dt * state.timeSpeed * 1000;
    }

    const utc = msToUtcDateTime(state.simUtcMs);
    const jd = core.compute_julian_date(utc);
    const lstDeg = core.compute_lst_deg(jd, state.location.lonDeg);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const sunEq = core.compute_sun_equatorial(jd);
    const sunHz = core.equatorial_to_horizontal(sunEq, obs, utc);
    const moon = core.compute_moon_state(jd);
    const moonHz = core.equatorial_to_horizontal(moon.eq, obs, utc);

    // Update planets & satellites (~every 2s of sim time or 0.5s real time)
    if (Math.abs(state.simUtcMs - lastEphemUtcMs) > 1000) {
      lastEphemUtcMs = state.simUtcMs;
      cachedPlanets = core.compute_solar_system_bodies(jd, true);
      const pBuf = new Float32Array(cachedPlanets.length * 8);
      for (let i = 0; i < cachedPlanets.length; i++) {
        const p = cachedPlanets[i];
        const raR = (p.ra_hours * 15 * Math.PI) / 180;
        const decR = (p.dec_deg * Math.PI) / 180;
        const out = i * 8;
        pBuf[out + 0] = Math.cos(decR) * Math.cos(raR);
        pBuf[out + 1] = Math.cos(decR) * Math.sin(raR);
        pBuf[out + 2] = Math.sin(decR);
        pBuf[out + 3] = p.r;
        pBuf[out + 4] = p.g;
        pBuf[out + 5] = p.b;
        pBuf[out + 6] = p.mag;
        pBuf[out + 7] = Math.max(4.5, Math.min(11, 8.5 - p.mag * 0.7));
      }
      renderer.uploadPlanets(pBuf, cachedPlanets.length);

      if (satBytes) {
        cachedSats = core.propagate_satellites(satBytes, jd, obs, utc, sunEq);
        const sBuf = new Float32Array(cachedSats.length * 8);
        for (let i = 0; i < cachedSats.length; i++) {
          const sat = cachedSats[i];
          const raR = (sat.ra_hours * 15 * Math.PI) / 180;
          const decR = (sat.dec_deg * Math.PI) / 180;
          const out = i * 8;
          sBuf[out + 0] = Math.cos(decR) * Math.cos(raR);
          sBuf[out + 1] = Math.cos(decR) * Math.sin(raR);
          sBuf[out + 2] = Math.sin(decR);
          sBuf[out + 3] = sat.sunlit ? 0.45 : 0.35;
          sBuf[out + 4] = sat.sunlit ? 0.96 : 0.45;
          sBuf[out + 5] = sat.sunlit ? 0.62 : 0.55;
          sBuf[out + 6] = sat.sunlit ? 1.5 : 4.5;
          sBuf[out + 7] = sat.sunlit ? 4.8 : 2.8;
        }
        renderer.uploadSatellites(sBuf, cachedSats.length);
      }
    }

    // Weather matching
    let activeWf: WeatherForecast = {
      location_name: state.location.label,
      timestamp_iso8601: '',
      year: utc.year,
      month: utc.month,
      day: utc.day,
      hour: utc.hour,
      cloud_cover_pct: 8,
      cloud_low_pct: 4,
      cloud_mid_pct: 2,
      cloud_high_pct: 2,
      visibility_km: 30,
      humidity_pct: 55,
      temperature_c: 8,
      dew_point_c: 1,
    };
    let weatherMode = core.WeatherSourceMode.ManualOrDefault;
    if (hourlyWeather.length > 0) {
      let bestWf = hourlyWeather[0];
      let bestDiff = Infinity;
      for (const wf of hourlyWeather) {
        const t = Date.UTC(wf.year, wf.month - 1, wf.day, wf.hour, 0, 0);
        const diff = Math.abs(t - state.simUtcMs);
        if (diff < bestDiff) {
          bestDiff = diff;
          bestWf = wf;
        }
      }
      if (bestDiff <= 3 * 3600 * 1000) {
        activeWf = bestWf;
        weatherMode = core.WeatherSourceMode.ShortTermForecast;
      }
    }
    if (weatherMode === core.WeatherSourceMode.ManualOrDefault && monthlyStats.length === 12) {
      const mIdx = Math.max(0, Math.min(11, utc.month - 1));
      const ms = monthlyStats[mIdx];
      activeWf.cloud_cover_pct = ms.avg_night_cloud_pct;
      activeWf.cloud_low_pct = ms.avg_night_cloud_pct * 0.45;
      activeWf.cloud_mid_pct = ms.avg_night_cloud_pct * 0.35;
      activeWf.cloud_high_pct = ms.avg_night_cloud_pct * 0.20;
      activeWf.humidity_pct = ms.avg_humidity_pct;
      activeWf.temperature_c = ms.avg_temp_c;
      weatherMode = core.WeatherSourceMode.LongTermClimatology;
    }

    const clarity = core.compute_stargazing_clarity(activeWf);
    const sgEval = core.evaluate_stargazing_condition(
      activeWf,
      weatherMode,
      sunHz.altitude_deg,
      moonHz.altitude_deg,
      moon.illumination,
    );

    let selectedAzAlt: { azDeg: number; altDeg: number } | null = null;
    if (state.selectedTarget) {
      const hz = core.equatorial_to_horizontal(
        { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg },
        obs,
        utc,
      );
      selectedAzAlt = { azDeg: hz.azimuth_deg, altDeg: hz.altitude_deg };
      if (state.lockTarget) {
        state.yawDeg = hz.azimuth_deg;
        state.pitchDeg = Math.max(-35, Math.min(89, hz.altitude_deg));
      }
    }

    // Star trail arc preview for fixed tripod
    if (state.showStarTrail) {
      const trailEq = state.selectedTarget
        ? { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }
        : core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
      const steps = 16;
      const verts: number[] = [];
      for (let i = 0; i < steps; i++) {
        const u0 = msToUtcDateTime(state.simUtcMs + (i / steps) * state.trailExposureSec * 1000);
        const u1 = msToUtcDateTime(state.simUtcMs + ((i + 1) / steps) * state.trailExposureSec * 1000);
        const h0 = core.equatorial_to_horizontal(trailEq, obs, u0);
        const h1 = core.equatorial_to_horizontal(trailEq, obs, u1);
        const p0 = horizontalToCartesian(h0.azimuth_deg, h0.altitude_deg, 74500);
        const p1 = horizontalToCartesian(h1.azimuth_deg, h1.altitude_deg, 74500);
        verts.push(p0.x, p0.y, p0.z, 1.0, 0.72, 0.28, 0.9, p1.x, p1.y, p1.z, 1.0, 0.72, 0.28, 0.9);
      }
      renderer.uploadStarTrail(new Float32Array(verts));
    } else {
      renderer.uploadStarTrail(new Float32Array(0));
    }

    // Dynamic overlay lines: Moon ±12h orbit, DSO true angular ellipses, Planet disks & Saturn rings
    const ovVerts: number[] = [];
    const pushSeg = (az0: number, alt0: number, az1: number, alt1: number, r: number, g: number, b: number, a: number) => {
      const p0 = horizontalToCartesian(az0, alt0, 74200);
      const p1 = horizontalToCartesian(az1, alt1, 74200);
      ovVerts.push(p0.x, p0.y, p0.z, r, g, b, a, p1.x, p1.y, p1.z, r, g, b, a);
    };
    const drawSkyEllipse = (
      raH: number,
      decD: number,
      majRadDeg: number,
      minRadDeg: number,
      paDeg: number,
      segs: number,
      r: number,
      g: number,
      b: number,
      a: number,
    ) => {
      const cosDec = Math.max(0.05, Math.cos((decD * Math.PI) / 180));
      const pa = (paDeg * Math.PI) / 180;
      const cosPa = Math.cos(pa);
      const sinPa = Math.sin(pa);
      let prevHz: { azimuth_deg: number; altitude_deg: number } | null = null;
      for (let i = 0; i <= segs; i++) {
        const th = (i / segs) * Math.PI * 2;
        const lx = minRadDeg * Math.cos(th);
        const ly = majRadDeg * Math.sin(th);
        const dDec = ly * cosPa - lx * sinPa;
        const dRaDeg = (ly * sinPa + lx * cosPa) / cosDec;
        const hz = core.equatorial_to_horizontal({ ra_hours: raH + dRaDeg / 15, dec_deg: decD + dDec }, obs, utc);
        if (prevHz && hz.altitude_deg > -5 && prevHz.altitude_deg > -5) {
          pushSeg(prevHz.azimuth_deg, prevHz.altitude_deg, hz.azimuth_deg, hz.altitude_deg, r, g, b, a);
        }
        prevHz = hz;
      }
    };

    if (state.showMoonOrbit) {
      let prevMoonHz: { azimuth_deg: number; altitude_deg: number } | null = null;
      for (let h = -12; h <= 12; h += 1) {
        const u = msToUtcDateTime(state.simUtcMs + h * 3600 * 1000);
        const mState = core.compute_moon_state(core.compute_julian_date(u));
        const mHz = core.equatorial_to_horizontal(mState.eq, obs, u);
        if (prevMoonHz && (mHz.altitude_deg > -5 || prevMoonHz.altitude_deg > -5)) {
          pushSeg(prevMoonHz.azimuth_deg, prevMoonHz.altitude_deg, mHz.azimuth_deg, mHz.altitude_deg, 0.78, 0.85, 0.98, 0.45);
        }
        prevMoonHz = mHz;
      }
    }

    if (state.showDso && dsoData && state.fovDeg <= 45) {
      let drawn = 0;
      for (const d of dsoData.entries) {
        if (d.sizeArcmin < 8 && (!state.selectedTarget || !state.selectedTarget.label.includes(d.id))) continue;
        const hz = core.equatorial_to_horizontal({ ra_hours: d.raHours, dec_deg: d.decDeg }, obs, utc);
        if (hz.altitude_deg < -2) continue;
        const majDeg = Math.max(0.05, (d.sizeArcmin / 60) * 0.5);
        const minDeg = Math.max(0.03, (d.minAxArcmin / 60) * 0.5);
        const isGal = d.type.includes('Gal');
        drawSkyEllipse(d.raHours, d.decDeg, majDeg, minDeg, d.posAngDeg, 20, isGal ? 0.96 : 0.42, isGal ? 0.72 : 0.88, isGal ? 0.45 : 0.95, 0.7);
        if (++drawn >= 120) break;
      }
    }

    if (state.showPlanets && state.fovDeg <= 22) {
      for (const p of cachedPlanets) {
        if (p.type !== 'Planet') continue;
        const distKm = p.dist_au * 149597870.7;
        const angRadDeg = Math.max(0.012, (p.radius_km / Math.max(1, distKm)) * (180 / Math.PI));
        drawSkyEllipse(p.ra_hours, p.dec_deg, angRadDeg, angRadDeg, 0, 24, p.r, p.g, p.b, 0.88);
        if (p.has_rings) {
          drawSkyEllipse(p.ra_hours, p.dec_deg, angRadDeg * 2.25, angRadDeg * 0.85, 22, 28, 0.95, 0.86, 0.65, 0.8);
        }
      }
    }
    renderer.uploadOverlayLines(new Float32Array(ovVerts));

    renderer.render({
      yawDeg: state.yawDeg,
      pitchDeg: state.pitchDeg,
      fovDeg: state.fovDeg,
      projMode: state.projMode,
      lstDeg,
      latDeg: state.location.latDeg,
      sunAzDeg: sunHz.azimuth_deg,
      sunAltDeg: sunHz.altitude_deg,
      moonAzDeg: moonHz.azimuth_deg,
      moonAltDeg: moonHz.altitude_deg,
      moonIllum: moon.illumination,
      nelmLimit: state.nelmLimit,
      clarity,
      showGrid: state.showGrid,
      showEqGrid: state.showEqGrid,
      showHorizonLine: state.showHorizonLine,
      showTerrain: state.showTerrain,
      seaLevelMode: state.seaLevelMode,
      pureSkyMode: state.pureSkyMode,
      showContours: state.showContours,
      enableFog: state.enableFog,
      showConstellations: state.showConstellations,
      showDso: state.showDso,
      showPlanets: state.showPlanets,
      showSatellites: state.showSatellites,
      showClouds: state.showClouds,
      cloudLow: activeWf.cloud_low_pct / 100,
      cloudMid: activeWf.cloud_mid_pct / 100,
      cloudHigh: activeWf.cloud_high_pct / 100,
      timeSec: now / 1000,
      selectedStarAzAlt: selectedAzAlt,
    });

    // Update cardinal markers
    const aspect = window.innerWidth / Math.max(1, window.innerHeight);
    const activeProj = state.projMode === 2 ? (state.fovDeg >= 80 ? 0 : 1) : state.projMode;
    const stereoScale = 1.0 / Math.max(0.15, Math.tan((state.fovDeg * Math.PI) / 180 * 0.25));
    const lookDir = horizontalToCartesian(state.yawDeg, state.pitchDeg, 1);
    const view = makeLookAt({ x: 0, y: 0, z: 0 }, lookDir, { x: 0, y: 1, z: 0 });
    const proj = makePerspective(state.fovDeg, aspect, 1.0, 200000.0);

    for (const c of cardinalEls) {
      const pos = projectAzAlt(c.az, 1.5, view, proj, activeProj, stereoScale, aspect);
      if (!pos) {
        c.el.style.display = 'none';
      } else {
        c.el.style.display = 'block';
        c.el.style.left = `${pos.x}px`;
        c.el.style.top = `${pos.y}px`;
      }
    }

    // Update sky labels every frame so they stay locked to stars/planets/satellites during pan & time-lapse
    let lblIdx = 0;
    const placed: Array<{ x: number; y: number }> = [];
    const tryPlaceLabel = (text: string, cls: string, az: number, alt: number) => {
      if (!state.showLabels || lblIdx >= MAX_SKY_LABELS || alt < 0) return;
      const pos = projectAzAlt(az, alt, view, proj, activeProj, stereoScale, aspect);
      if (!pos) return;
      for (const p of placed) {
        if (Math.abs(p.x - pos.x) < 68 && Math.abs(p.y - pos.y) < 18) return;
      }
      placed.push(pos);
      const el = skyLabelEls[lblIdx++];
      el.className = `sky-label ${cls}`;
      el.textContent = text;
      el.style.left = `${pos.x}px`;
      el.style.top = `${pos.y}px`;
      el.style.display = 'block';
    };

    if (state.showLabels) {
      if (state.showPlanets && sunHz.altitude_deg < 10) {
        for (const p of cachedPlanets) {
          const hz = core.equatorial_to_horizontal({ ra_hours: p.ra_hours, dec_deg: p.dec_deg }, obs, utc);
          tryPlaceLabel(p.name, 'planet', hz.azimuth_deg, hz.altitude_deg);
        }
      }
      if (state.showSatellites && sunHz.altitude_deg < -4) {
        for (const sat of cachedSats) {
          if (sat.sunlit && sat.alt_deg > 5) {
            tryPlaceLabel(sat.name, 'sat', sat.az_deg, sat.alt_deg);
          }
        }
      }
      if (hygData && sunHz.altitude_deg < 2) {
        for (const s of hygData.namedStars) {
          if (s.mag > 2.2) break;
          const hz = core.equatorial_to_horizontal({ ra_hours: s.raHours, dec_deg: s.decDeg }, obs, utc);
          tryPlaceLabel(s.name, '', hz.azimuth_deg, hz.altitude_deg);
        }
      }
    }
    for (let i = lblIdx; i < MAX_SKY_LABELS; i++) {
      skyLabelEls[i].style.display = 'none';
    }

    // Update HUD text (~5 Hz)
    if (now - lastHudUpdate > 200) {
      lastHudUpdate = now;
      if (state.timeSpeed !== 0) syncTimeInput();

      statusPill.innerHTML =
        `<strong>${state.location.label}</strong> · ${formatLocalDisplay(state.simUtcMs, state.location.tzOffsetHours)}<br>` +
        `視角 Az ${state.yawDeg.toFixed(1)}° / Alt ${state.pitchDeg.toFixed(1)}° · 太陽 ${sunHz.altitude_deg.toFixed(1)}° · 月相 ${(moon.illumination * 100).toFixed(0)}% · 星表 ${hygData?.count.toLocaleString() ?? 0} 顆`;

      const modeLabel =
        weatherMode === core.WeatherSourceMode.ShortTermForecast
          ? '短期預報'
          : weatherMode === core.WeatherSourceMode.LongTermClimatology
            ? '多年歷史氣候'
            : '預設晴空';
      const climateBars =
        monthlyStats.length === 12
          ? `<div style="margin-top:4px;display:flex;align-items:flex-end;gap:2px;height:16px;" title="1–12月歷史晴夜機率">${monthlyStats
              .map((ms) => {
                const h = Math.max(2, Math.round((ms.clear_night_prob_pct / 100) * 16));
                const active = ms.month === utc.month ? '#ffd088' : '#56c2ff';
                return `<span title="${ms.month}月: 晴夜${ms.clear_night_prob_pct.toFixed(0)}%" style="flex:1;height:${h}px;background:${active};"></span>`;
              })
              .join('')}</div>`
          : '';
      weatherBox.innerHTML =
        `來源：<strong>${modeLabel}</strong> · 總雲量 ${activeWf.cloud_cover_pct.toFixed(0)}%<br>` +
        `低 ${activeWf.cloud_low_pct.toFixed(0)}% / 中 ${activeWf.cloud_mid_pct.toFixed(0)}% / 高 ${activeWf.cloud_high_pct.toFixed(0)}%<br>` +
        `綜合觀星評分：<strong>${sgEval.overall_score_100.toFixed(0)} / 100</strong>` +
        (sgEval.fog_dew_risk ? ` · <span class="badge-warn">起霧/結露風險</span>` : '') +
        climateBars;

      const camSetup = {
        sensor: SENSOR_PRESETS[state.sensorIdx],
        focal_length_mm: state.focalLengthMm,
        aperture_f_stop: state.apertureFStop,
        roll_deg: 0,
        portrait: state.cameraPortrait,
      };
      const fovRes = core.compute_camera_fov(camSetup);
      const expRes = core.compute_exposure_recommendation(camSetup, state.selectedTarget?.decDeg ?? 0);
      photoBox.innerHTML =
        `視場：${fovRes.hfov_deg.toFixed(1)}° × ${fovRes.vfov_deg.toFixed(1)}°（${fovRes.pixel_scale_arcsec_px.toFixed(1)}"/px）<br>` +
        `NPF 安全快門：<strong>${expRes.npf_pinpoint_sec.toFixed(1)}s</strong>（500法則 ${expRes.rule500_sec.toFixed(1)}s）`;

      if (state.showCameraFrame) {
        const halfFovRad = (state.fovDeg * Math.PI) / 360;
        const halfCamVRad = (fovRes.vfov_deg * Math.PI) / 360;
        const halfCamHRad = (fovRes.hfov_deg * Math.PI) / 360;
        const frameH =
          activeProj === 0
            ? (Math.tan(halfCamVRad * 0.5) / Math.max(0.05, Math.tan(halfFovRad * 0.5))) * window.innerHeight
            : (Math.tan(halfCamVRad) / Math.max(0.05, Math.tan(halfFovRad))) * window.innerHeight;
        const frameW =
          activeProj === 0
            ? (Math.tan(halfCamHRad * 0.5) / Math.max(0.05, Math.tan(halfFovRad * 0.5))) * window.innerHeight
            : (Math.tan(halfCamHRad) / Math.max(0.05, Math.tan(halfFovRad))) * window.innerHeight;

        let rollDeg = 0;
        if (state.mountMode === 2) {
          const centerEq = state.selectedTarget
            ? { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }
            : core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
          rollDeg = core.compute_parallactic_angle_deg(centerEq, obs, utc);
        }
        let frameX = window.innerWidth * 0.5;
        let frameY = window.innerHeight * 0.5;
        if (state.frameTrackTarget && selectedAzAlt) {
          const p = projectAzAlt(selectedAzAlt.azDeg, selectedAzAlt.altDeg, view, proj, activeProj, stereoScale, aspect);
          if (p) {
            frameX = p.x;
            frameY = p.y;
          }
        }
        camFrameEl.style.display = 'block';
        camFrameEl.style.left = `${frameX}px`;
        camFrameEl.style.top = `${frameY}px`;
        camFrameEl.style.width = `${Math.max(12, frameW)}px`;
        camFrameEl.style.height = `${Math.max(8, frameH)}px`;
        camFrameEl.style.transform = `translate(-50%, -50%) rotate(${rollDeg.toFixed(1)}deg)`;
        thirdsEl.style.display = state.showThirdsGrid ? 'block' : 'none';
        const mountLbl = state.mountMode === 2 ? `赤道儀 場旋 ${rollDeg.toFixed(1)}°` : state.mountMode === 1 ? '經緯儀' : '固定腳架';
        camFrameLabel.textContent = `${SENSOR_PRESETS[state.sensorIdx].name} ${state.focalLengthMm}mm · ${mountLbl}`;
      } else {
        camFrameEl.style.display = 'none';
      }

      if (state.selectedTarget && selectedAzAlt) {
        const horAlt =
          state.pureSkyMode || !horizonProfile
            ? -90
            : core.query_horizon_altitude(horizonProfile, selectedAzAlt.azDeg);
        const occluded = !state.pureSkyMode && selectedAzAlt.altDeg < horAlt;
        let windowInfo = '';
        if (horizonProfile) {
          const win = core.scan_nightly_window(
            { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg },
            obs,
            horizonProfile,
            state.pureSkyMode || state.seaLevelMode,
            utc,
            12,
            5.0,
          );
          const bars12 = win.slots
            .map((sl) => {
              const col = sl.ideal_dark ? '#6ce59c' : sl.shootable ? '#56c2ff' : '#33415c';
              const h = Math.max(2, Math.min(18, Math.round((Math.max(0, sl.target_alt_deg) / 90) * 18)));
              return `<span style="display:inline-block;width:2px;height:${h}px;background:${col};margin-right:1px;vertical-align:bottom;"></span>`;
            })
            .join('');

          const days30 = core.scan_multi_night_windows(
            { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg },
            obs,
            horizonProfile,
            state.pureSkyMode || state.seaLevelMode,
            utc,
            30,
            12,
            5.0,
          );
          let bestDay = days30[0];
          for (const d of days30) {
            if (d.score_100 > (bestDay?.score_100 ?? -1)) bestDay = d;
          }
          const bars30 = days30
            .map((d) => {
              const col = d.ideal_dark_minutes > 60 ? '#6ce59c' : d.shootable_minutes > 0 ? '#56c2ff' : '#33415c';
              const h = Math.max(2, Math.min(16, Math.round((d.score_100 / 100) * 16)));
              return `<span title="${d.night_start_utc.month}/${d.night_start_utc.day}: ${d.score_100.toFixed(0)}分" style="display:inline-block;width:4px;height:${h}px;background:${col};margin-right:2px;vertical-align:bottom;"></span>`;
            })
            .join('');

          windowInfo =
            `<br>12h 可拍：<strong>${win.total_shootable_minutes} 分</strong>（無月黑夜 ${win.total_ideal_minutes} 分 · 最高 ${win.best_alt_deg.toFixed(0)}°）` +
            `<div style="margin-top:3px;height:18px;display:flex;align-items:flex-end;">${bars12}</div>` +
            `30天最佳：<strong>${bestDay ? `${bestDay.night_start_utc.month}/${bestDay.night_start_utc.day} (${bestDay.score_100.toFixed(0)}分)` : '—'}</strong>` +
            `<div style="margin-top:3px;height:16px;display:flex;align-items:flex-end;">${bars30}</div>`;
        }
        targetBox.innerHTML =
          `<strong>${state.selectedTarget.label}</strong><br>` +
          `${state.selectedTarget.subtitle}<br>` +
          `Az ${selectedAzAlt.azDeg.toFixed(2)}° / Alt ${selectedAzAlt.altDeg.toFixed(2)}°` +
          (state.pureSkyMode
            ? ` · <span class="badge-ok">純天球無遮蔽</span>`
            : ` · 遮蔽 ${horAlt.toFixed(1)}° → ` +
              (occluded
                ? `<span class="badge-warn">已被地形遮蔽</span>`
                : `<span class="badge-ok">可見 (+${(selectedAzAlt.altDeg - horAlt).toFixed(1)}°)</span>`)) +
          windowInfo;
      }
    }

    requestAnimationFrame(frame);
  };

  requestAnimationFrame(frame);
}

bootstrap().catch((err) => {
  const pill = document.getElementById('status-pill');
  const msg = err instanceof Error ? err.message : String(err);
  if (pill) {
    pill.innerHTML = `<span class="badge-warn">載入失敗：</span>${msg}`;
  }
  console.error('Astrographer-sim bootstrap failed:', err);
});
