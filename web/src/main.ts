import './style.css';
import {
  clearStaticCache,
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
  { name: '1-inch (13.2x8.8mm)', width_mm: 13.2, height_mm: 8.8, pixel_pitch_um: 2.4 },
];

interface AppState {
  activeTab: string;
  location: PresetLocation;
  elevM: number;
  eyeHeightM: number;
  autoTz: boolean;
  yawDeg: number;
  pitchDeg: number;
  fovDeg: number;
  projMode: number;
  simUtcMs: number;
  timeSpeed: number;
  bortleClass: number;
  nelmLimit: number;
  showStars: boolean;
  showMilkyWay: boolean;
  showDso: boolean;
  showDsoLabels: boolean;
  showPlanets: boolean;
  showSatellites: boolean;
  showConstellations: boolean;
  showLabels: boolean;
  showAzTicks: boolean;
  showGrid: boolean;
  showEqGrid: boolean;
  showMoonOrbit: boolean;
  hideOccludedStars: boolean;
  autoTwilight: boolean;
  showHorizonLine: boolean;
  showTerrain: boolean;
  terrainShadeMode: number;
  terrainWireframe: boolean;
  seaLevelMode: boolean;
  pureSkyMode: boolean;
  clampAboveDem: boolean;
  enableCurvature: boolean;
  enableRefraction: boolean;
  showContours: boolean;
  enableFog: boolean;
  showClouds: boolean;
  autoWeatherClouds: boolean;
  manualCloudPct: number;
  terrariumRadiusKm: number;
  terrariumZoom: number;
  sensorIdx: number;
  focalLengthMm: number;
  apertureFStop: number;
  mountMode: number; // 0: 固定三腳架, 1: 經緯儀, 2: 赤道儀 EQ
  cameraRollDeg: number;
  eqPaDeg: number;
  showCameraFrame: boolean;
  frameTrackTarget: boolean;
  cameraFollowFrame: boolean;
  showThirdsGrid: boolean;
  cameraPortrait: boolean;
  showStarTrail: boolean;
  trailExposureMin: number;
  plannerMinAltDeg: number;
  showCustomPlate: boolean;
  customPlateAdditive: boolean;
  customPlateRaH: number;
  customPlateDecDeg: number;
  customPlateWArcmin: number;
  customPlateHArcmin: number;
  customPlatePaDeg: number;
  customPlateAlpha: number;
  lockTarget: boolean;
  hideAllUi: boolean;
  evfMode: boolean;
  savedFovDeg: number;
  uiScale: number;
  showDownloadWin: boolean;
  showWeatherWin: boolean;
  showPlannerWin: boolean;
  plannerSubTab: 'tonight' | '30days';
  selectedTarget: SelectedTarget | null;
}

const CFG_STORAGE_KEY = 'astrographer_web_cfg_v4';

function loadSavedConfig(): Partial<AppState> & { locId?: string; customLat?: number; customLon?: number } {
  try {
    const raw = localStorage.getItem(CFG_STORAGE_KEY);
    return raw ? (JSON.parse(raw) as Partial<AppState> & { locId?: string; customLat?: number; customLon?: number }) : {};
  } catch {
    return {};
  }
}

function bortleToNelm(bortle: number): number {
  const table = [7.6, 7.1, 6.6, 6.2, 5.6, 5.1, 4.6, 4.1, 3.6];
  return table[Math.max(0, Math.min(8, Math.round(bortle) - 1))];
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
    activeTab: saved.activeTab ?? 'time',
    location: urlLoc,
    elevM: saved.elevM ?? urlLoc.defaultElevM,
    eyeHeightM: saved.eyeHeightM ?? 1.7,
    autoTz: saved.autoTz ?? true,
    yawDeg: parseNum('yaw', saved.yawDeg ?? 160),
    pitchDeg: parseNum('pitch', saved.pitchDeg ?? 22),
    fovDeg: Math.max(0.5, Math.min(200, parseNum('fov', saved.fovDeg ?? 70))),
    projMode: saved.projMode ?? 2,
    simUtcMs: parseNum('t', Date.UTC(2026, 6, 15, 14, 30, 0)),
    timeSpeed: 0,
    bortleClass: saved.bortleClass ?? urlLoc.bortle,
    nelmLimit: saved.nelmLimit ?? bortleToNelm(saved.bortleClass ?? urlLoc.bortle),
    showStars: saved.showStars ?? true,
    showMilkyWay: saved.showMilkyWay ?? true,
    showDso: saved.showDso ?? true,
    showDsoLabels: saved.showDsoLabels ?? true,
    showPlanets: saved.showPlanets ?? true,
    showSatellites: saved.showSatellites ?? true,
    showConstellations: saved.showConstellations ?? true,
    showLabels: saved.showLabels ?? true,
    showAzTicks: saved.showAzTicks ?? true,
    showGrid: saved.showGrid ?? true,
    showEqGrid: saved.showEqGrid ?? true,
    showMoonOrbit: saved.showMoonOrbit ?? false,
    hideOccludedStars: saved.hideOccludedStars ?? true,
    autoTwilight: saved.autoTwilight ?? true,
    showHorizonLine: saved.showHorizonLine ?? true,
    showTerrain: saved.showTerrain ?? true,
    terrainShadeMode: saved.terrainShadeMode ?? 0,
    terrainWireframe: saved.terrainWireframe ?? false,
    seaLevelMode: urlLoc.id === 'pacific',
    pureSkyMode: saved.pureSkyMode ?? false,
    clampAboveDem: saved.clampAboveDem ?? true,
    enableCurvature: saved.enableCurvature ?? true,
    enableRefraction: saved.enableRefraction ?? true,
    showContours: saved.showContours ?? true,
    enableFog: saved.enableFog ?? true,
    showClouds: saved.showClouds ?? false,
    autoWeatherClouds: saved.autoWeatherClouds ?? true,
    manualCloudPct: saved.manualCloudPct ?? 35,
    terrariumRadiusKm: saved.terrariumRadiusKm ?? 16,
    terrariumZoom: saved.terrariumZoom ?? 11,
    sensorIdx: saved.sensorIdx ?? 0,
    focalLengthMm: saved.focalLengthMm ?? 24,
    apertureFStop: saved.apertureFStop ?? 2.8,
    mountMode: saved.mountMode ?? 0,
    cameraRollDeg: saved.cameraRollDeg ?? 0,
    eqPaDeg: saved.eqPaDeg ?? 0,
    showCameraFrame: saved.showCameraFrame ?? false,
    frameTrackTarget: saved.frameTrackTarget ?? false,
    cameraFollowFrame: saved.cameraFollowFrame ?? false,
    showThirdsGrid: saved.showThirdsGrid ?? true,
    cameraPortrait: saved.cameraPortrait ?? false,
    showStarTrail: saved.showStarTrail ?? false,
    trailExposureMin: saved.trailExposureMin ?? 10,
    plannerMinAltDeg: saved.plannerMinAltDeg ?? 5,
    showCustomPlate: false,
    customPlateAdditive: true,
    customPlateRaH: 5.588,
    customPlateDecDeg: -5.39,
    customPlateWArcmin: 90,
    customPlateHArcmin: 60,
    customPlatePaDeg: 0,
    customPlateAlpha: 0.85,
    lockTarget: false,
    hideAllUi: false,
    evfMode: false,
    savedFovDeg: 95,
    uiScale: saved.uiScale ?? 1.0,
    showDownloadWin: false,
    showWeatherWin: false,
    showPlannerWin: false,
    plannerSubTab: 'tonight',
    selectedTarget: null,
  };

  const persistConfig = () => {
    try {
      const { selectedTarget: _s, hideAllUi: _h, showCustomPlate: _p, ...rest } = state;
      localStorage.setItem(
        CFG_STORAGE_KEY,
        JSON.stringify({
          ...rest,
          locId: state.location.id,
          customLat: state.location.latDeg,
          customLon: state.location.lonDeg,
        }),
      );
    } catch {
      // Ignore
    }
  };

  uiRoot.innerHTML = `
    <div class="top-bar" id="top-bar">
      <div class="status-pill" id="status-pill">正在載入 <strong>star_core.wasm</strong> 與星表...</div>
      <div style="display:flex;gap:8px;">
        <button class="toggle-btn" id="share-btn">分享</button>
        <button class="toggle-btn" id="toggle-panel-btn">隱藏面板</button>
      </div>
    </div>

    <div class="quick-bar" id="quick-bar">
      <button data-qspeed="-600">-600x</button>
      <button data-qspeed="-60">-60x</button>
      <button data-qspeed="0" class="active">暫停</button>
      <button data-qspeed="1">1x</button>
      <button data-qspeed="60">60x</button>
      <button data-qspeed="600">600x</button>
      <button data-qspeed="3600">3600x</button>
      <button id="qb-m1h">-1h</button>
      <button id="qb-p1h">+1h</button>
      <button id="qb-now">現在</button>
      <span class="qb-sep">|</span>
      <button data-qmount="0" class="${state.mountMode === 0 ? 'mount-active' : ''}">三腳架</button>
      <button data-qmount="1" class="${state.mountMode === 1 ? 'mount-active' : ''}">經緯儀</button>
      <button data-qmount="2" class="${state.mountMode === 2 ? 'mount-active' : ''}">赤道儀</button>
      <button id="qb-frame" class="${state.showCameraFrame ? 'active' : ''}">構圖框</button>
      <button id="qb-evf" class="${state.evfMode ? 'evf-active' : ''}">相機視角</button>
      <span class="qb-sep">|</span>
      <button id="qb-altaz" class="${state.showGrid ? 'active' : ''}">地平</button>
      <button id="qb-eq" class="${state.showEqGrid ? 'active' : ''}">赤道</button>
      <button id="qb-azticks" class="${state.showAzTicks ? 'active' : ''}">方位</button>
      <button id="qb-clouds" class="${state.showClouds ? 'active' : ''}">雲層</button>
      <button id="qb-puresky" class="${state.pureSkyMode ? 'active' : ''}">純天球</button>
      <button id="qb-dsolbl" class="${state.showDsoLabels ? 'active' : ''}">深空標註</button>
      <button id="qb-mw" class="${state.showMilkyWay ? 'active' : ''}">銀河實景</button>
      <button id="qb-dsoimg" class="${state.showDso ? 'active' : ''}">深空實景</button>
      <span class="qb-sep">|</span>
      <button id="btn-fullscreen">全螢幕</button>
      <button id="qb-pure">純淨</button>
    </div>

    <div class="control-panel" id="control-panel">
      <div class="panel-header" id="panel-drag-handle">
        <span>觀星模擬控制面板 (Astrographer-sim)</span>
      </div>
      <div class="panel-summary" id="panel-summary">當地 2026-07-15 22:30 | 天文黑夜 | 太陽 -39.3° | 月相 2%</div>
      <div class="panel-body">
        <div class="tab-bar">
          <button class="tab-btn ${state.activeTab === 'time' ? 'active' : ''}" data-tab="time">時間與地點</button>
          <button class="tab-btn ${state.activeTab === 'terrain' ? 'active' : ''}" data-tab="terrain">地形與投影</button>
          <button class="tab-btn ${state.activeTab === 'sky' ? 'active' : ''}" data-tab="sky">星空與座標</button>
          <button class="tab-btn ${state.activeTab === 'photo' ? 'active' : ''}" data-tab="photo">攝影與雲台</button>
          <button class="tab-btn ${state.activeTab === 'weather' ? 'active' : ''}" data-tab="weather">氣象與雲層</button>
          <button class="tab-btn ${state.activeTab === 'settings' ? 'active' : ''}" data-tab="settings">設定</button>
        </div>
        <div class="panel-content">

      <!-- TAB 1: 時間與地點 -->
      <div class="tab-pane ${state.activeTab === 'time' ? 'active' : ''}" data-pane="time">
        <div class="info-box" id="utc-line">UTC: 2026-07-15 14:30 (時區 UTC+8.0)</div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-now">現在時間</button>
          <button class="chip-btn" id="btn-m1mo">-1月</button>
          <button class="chip-btn" id="btn-p1mo">+1月</button>
          <button class="chip-btn" id="btn-m1h">-1時</button>
          <button class="chip-btn" id="btn-p1h">+1時</button>
        </div>
        <div class="field">
          <label><span>當地日期時間</span></label>
          <input type="datetime-local" id="time-input" />
        </div>
        <div class="field">
          <label><span>時間流速 (空白鍵暫停/恢復)</span></label>
          <div class="btn-row">
            <button class="chip-btn" data-speed="-600">-600x</button>
            <button class="chip-btn" data-speed="-60">-60x</button>
            <button class="chip-btn active" data-speed="0">暫停</button>
            <button class="chip-btn" data-speed="1">1x</button>
            <button class="chip-btn" data-speed="60">60x</button>
            <button class="chip-btn" data-speed="600">600x</button>
            <button class="chip-btn" data-speed="3600">3600x</button>
          </div>
        </div>
        <div class="btn-row">
          <input type="number" id="tz-input" step="0.5" min="-12" max="14" value="${state.location.tzOffsetHours}" style="width:90px;" title="時區 UTC+" />
          <label class="check-row" style="margin:0;"><input type="checkbox" id="chk-autotz" ${state.autoTz ? 'checked' : ''} /> 自動對齊</label>
        </div>

        <div class="section-title">地點與高程設定</div>
        <div class="btn-row">
          <button class="chip-btn" data-preset="hehuanshan">合歡山</button>
          <button class="chip-btn" data-preset="atacama">阿塔卡馬</button>
          <button class="chip-btn" data-preset="tekapo">蒂卡波</button>
          <button class="chip-btn" data-preset="pacific">太平洋 (海平面)</button>
        </div>
        <div class="btn-row">
          <label style="font-size:11px;color:var(--muted);flex:1;">緯度 (度)<input type="number" id="lat-input" step="0.001" value="${state.location.latDeg.toFixed(4)}" style="width:100%;" /></label>
          <label style="font-size:11px;color:var(--muted);flex:1;">經度 (度)<input type="number" id="lon-input" step="0.001" value="${state.location.lonDeg.toFixed(4)}" style="width:100%;" /></label>
        </div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-apply-coords">套用經緯度</button>
        </div>
        <div class="field">
          <label><span>地表海拔 (m)</span></label>
          <input type="number" id="elev-input" step="10" value="${state.elevM.toFixed(1)}" />
        </div>
        <div class="field">
          <label><span>離地高度 (m)</span><span id="eye-val">${state.eyeHeightM.toFixed(1)} m</span></label>
          <input type="range" id="eye-slider" min="1.7" max="300" step="0.5" value="${state.eyeHeightM}" />
        </div>
        <label class="check-row"><input type="checkbox" id="chk-clamp" ${state.clampAboveDem ? 'checked' : ''} /> 貼齊內插地表防穿模</label>
      </div>

      <!-- TAB 2: 地形與投影 -->
      <div class="tab-pane ${state.activeTab === 'terrain' ? 'active' : ''}" data-pane="terrain">
        <div class="section-title">投影模式與視場角</div>
        <div class="field">
          <label>投影模式</label>
          <select id="proj-select">
            <option value="0" ${state.projMode === 0 ? 'selected' : ''}>球極平面投影 (Stellarium 魚眼)</option>
            <option value="1" ${state.projMode === 1 ? 'selected' : ''}>針孔透視投影 (Perspective)</option>
            <option value="2" ${state.projMode === 2 ? 'selected' : ''}>自適應投影 (廣角魚眼 / 放大透視)</option>
          </select>
        </div>
        <div class="field">
          <label><span>視場角 FOV</span><span id="fov-val">${state.fovDeg.toFixed(1)}°</span></label>
          <input type="range" id="fov-slider" min="0.5" max="160" step="0.5" value="${state.fovDeg}" />
        </div>

        <div class="section-title">地形網格與著色</div>
        <label class="check-row"><input type="checkbox" id="chk-puresky" ${state.pureSkyMode ? 'checked' : ''} /> 無地景模式（純天球，隱藏地面並解除遮蔽）</label>
        <label class="check-row"><input type="checkbox" id="chk-terrain" ${state.showTerrain ? 'checked' : ''} /> 顯示 3D 地形網格</label>
        <div class="field">
          <label>著色模式</label>
          <select id="shade-select">
            <option value="0" ${state.terrainShadeMode === 0 ? 'selected' : ''}>光照 + 海拔分層</option>
            <option value="1" ${state.terrainShadeMode === 1 ? 'selected' : ''}>純海拔漸層</option>
            <option value="2" ${state.terrainShadeMode === 2 ? 'selected' : ''}>法向量除錯 (RGB)</option>
            <option value="3" ${state.terrainShadeMode === 3 ? 'selected' : ''}>純單色</option>
            <option value="4" ${state.terrainShadeMode === 4 ? 'selected' : ''}>真實地表材質 (程序化備援)</option>
          </select>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-wire" ${state.terrainWireframe ? 'checked' : ''} /> 線框模式</label>
        <label class="check-row"><input type="checkbox" id="chk-horizon" ${state.showHorizonLine ? 'checked' : ''} /> 360° 遮蔽地平線</label>
        <label class="check-row"><input type="checkbox" id="chk-contours" ${state.showContours ? 'checked' : ''} /> 200m 等高線</label>
        <label class="check-row"><input type="checkbox" id="chk-fog" ${state.enableFog ? 'checked' : ''} /> 地形距離霧效</label>
        <label class="check-row"><input type="checkbox" id="chk-curv" ${state.enableCurvature ? 'checked' : ''} /> 地球曲率修正</label>
        <label class="check-row"><input type="checkbox" id="chk-refr" ${state.enableRefraction ? 'checked' : ''} /> 大氣折射修正</label>
        <div class="btn-row">
          <button class="chip-btn" disabled title="網頁版暫無法使用（瀏覽器 CORS 限制無法直連地表向量圖磚服務）">抓取地表材質與 3D 建物 (暫無法使用)</button>
        </div>

        <div class="section-title">DEM 清單與下載</div>
        <div class="info-box" id="loc-info">載入 DEM 中...</div>
        <div class="field">
          <label>DEM 清單</label>
          <select id="loc-select">
            ${PRESET_LOCATIONS.map((l) => `<option value="${l.id}" ${l.id === state.location.id ? 'selected' : ''}>${l.demFile || l.label}</option>`).join('')}
            <option value="custom" ${state.location.id === 'custom' ? 'selected' : ''}>自訂 / 合成地形</option>
          </select>
        </div>
        <div class="btn-row">
          <label class="chip-btn" style="text-align:center;cursor:pointer;">載入 .bin<input type="file" id="dem-file-input" accept=".bin" style="display:none;" /></label>
          <button class="chip-btn" id="btn-dem-center">移回 DEM 中心</button>
          <button class="chip-btn" id="btn-demo-dem">模擬地形</button>
          <button class="chip-btn" id="btn-open-dem-win">下載全球 DEM...</button>
        </div>
      </div>

      <!-- TAB 3: 星空與座標 -->
      <div class="tab-pane ${state.activeTab === 'sky' ? 'active' : ''}" data-pane="sky">
        <div class="section-title">視角與光害設定</div>
        <div class="field">
          <label><span>方位角 Az</span><span id="yaw-val">${state.yawDeg.toFixed(1)}°</span></label>
          <input type="range" id="yaw-slider" min="0" max="360" step="0.5" value="${state.yawDeg}" />
        </div>
        <div class="field">
          <label><span>仰角 Alt</span><span id="pitch-val">${state.pitchDeg.toFixed(1)}°</span></label>
          <input type="range" id="pitch-slider" min="-85" max="85" step="0.5" value="${state.pitchDeg}" />
        </div>
        <div class="field">
          <label><span>Bortle 光害等級</span><span id="bortle-val">Class ${state.bortleClass} (NELM ${state.nelmLimit.toFixed(1)})</span></label>
          <input type="range" id="bortle-slider" min="1" max="9" step="1" value="${state.bortleClass}" />
        </div>
        <div class="field">
          <label><span>手動微調極限星等</span><span id="nelm-val">${state.nelmLimit.toFixed(1)}</span></label>
          <input type="range" id="nelm-slider" min="3.0" max="8.0" step="0.1" value="${state.nelmLimit}" />
        </div>

        <div class="section-title">搜尋天體與衛星更新</div>
        <div class="field">
          <input type="text" id="target-search" placeholder="搜尋亮星 / 行星 / DSO / 衛星" />
          <div class="search-results" id="search-results" style="display:none;"></div>
        </div>
        <div class="btn-row">
          <button class="chip-btn" disabled title="網頁版暫無法使用（瀏覽器 CORS 限制無法直連 CelesTrak，目前使用內建預載衛星軌道）">更新人造衛星軌道 (CelesTrak) (暫無法使用)</button>
        </div>

        <div class="section-title">天球圖層與標籤開關</div>
        <label class="check-row"><input type="checkbox" id="chk-stars" ${state.showStars ? 'checked' : ''} /> HYG 恆星 (11.9萬)</label>
        <label class="check-row"><input type="checkbox" id="chk-mw" ${state.showMilkyWay ? 'checked' : ''} /> 銀河光帶</label>
        <label class="check-row"><input type="checkbox" id="chk-planets" ${state.showPlanets ? 'checked' : ''} /> 太陽系行星與主要衛星</label>
        <label class="check-row"><input type="checkbox" id="chk-sats" ${state.showSatellites ? 'checked' : ''} /> 人造衛星軌道</label>
        <label class="check-row"><input type="checkbox" id="chk-const" ${state.showConstellations ? 'checked' : ''} /> 星座連線</label>
        <label class="check-row"><input type="checkbox" id="chk-dso" ${state.showDso ? 'checked' : ''} /> 深空天體 (DSO + 橢圓框)</label>
        <label class="check-row"><input type="checkbox" id="chk-labels" ${state.showLabels ? 'checked' : ''} /> 亮星/行星名稱標籤</label>
        <label class="check-row"><input type="checkbox" id="chk-dso-labels" ${state.showDsoLabels ? 'checked' : ''} /> DSO 深空標註</label>
        <label class="check-row"><input type="checkbox" id="chk-azticks" ${state.showAzTicks ? 'checked' : ''} /> 方位刻度 (每30°)</label>
        <label class="check-row"><input type="checkbox" id="chk-grid" ${state.showGrid ? 'checked' : ''} /> 地平網格 (Az/Alt)</label>
        <label class="check-row"><input type="checkbox" id="chk-eqgrid" ${state.showEqGrid ? 'checked' : ''} /> 赤道網格 (RA/Dec)</label>
        <label class="check-row"><input type="checkbox" id="chk-moon-orbit" ${state.showMoonOrbit ? 'checked' : ''} /> 月行軌跡弧線 (±12h)</label>
        <label class="check-row"><input type="checkbox" id="chk-hide-occ" ${state.hideOccludedStars ? 'checked' : ''} /> 隱藏山脈遮蔽標籤</label>
        <label class="check-row"><input type="checkbox" id="chk-twi" ${state.autoTwilight ? 'checked' : ''} /> 自動暮光變化</label>
      </div>

      <!-- TAB 4: 攝影與雲台 -->
      <div class="tab-pane ${state.activeTab === 'photo' ? 'active' : ''}" data-pane="photo">
        <div class="section-title">雲台模式與目標追蹤</div>
        <div class="btn-row">
          <button class="chip-btn ${state.mountMode === 0 ? 'active' : ''}" data-mount="0">固定腳架</button>
          <button class="chip-btn ${state.mountMode === 1 ? 'active' : ''}" data-mount="1">經緯儀</button>
          <button class="chip-btn ${state.mountMode === 2 ? 'active' : ''}" data-mount="2">赤道儀 EQ</button>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-frame-track" ${state.frameTrackTarget ? 'checked' : ''} /> 構圖框跟隨目標天體</label>
        <label class="check-row"><input type="checkbox" id="chk-cam-follow" ${state.cameraFollowFrame ? 'checked' : ''} /> 主鏡頭同步跟隨</label>
        <label class="check-row"><input type="checkbox" id="chk-lock-target" ${state.lockTarget ? 'checked' : ''} /> 鎖定追蹤選定目標</label>
        <div class="btn-row">
          <button class="chip-btn" id="btn-aim-center">對準視線中心</button>
          <button class="chip-btn" id="btn-aim-target">對準選定天體</button>
        </div>
        <div class="field">
          <label><span>相機旋轉 / 赤道儀 PA</span><span id="roll-val">${(state.mountMode === 2 ? state.eqPaDeg : state.cameraRollDeg).toFixed(1)}°</span></label>
          <input type="range" id="roll-slider" min="-180" max="180" step="1" value="${state.mountMode === 2 ? state.eqPaDeg : state.cameraRollDeg}" />
        </div>

        <div class="section-title">相機與鏡頭規格</div>
        <div class="field">
          <select id="sensor-select">
            ${SENSOR_PRESETS.map((s, idx) => `<option value="${idx}" ${idx === state.sensorIdx ? 'selected' : ''}>${s.name}</option>`).join('')}
          </select>
        </div>
        <div class="field">
          <label><span>焦距</span><span id="focal-val">${state.focalLengthMm} mm</span></label>
          <input type="range" id="focal-slider" min="10" max="400" step="1" value="${state.focalLengthMm}" />
        </div>
        <div class="btn-row">
          ${[14, 24, 35, 50, 85, 135, 200].map((fl) => `<button class="chip-btn" data-fl="${fl}">${fl}</button>`).join('')}
        </div>
        <div class="field">
          <label><span>光圈</span><span id="fstop-val">f/${state.apertureFStop.toFixed(1)}</span></label>
          <input type="range" id="fstop-slider" min="1.2" max="11" step="0.1" value="${state.apertureFStop}" />
        </div>
        <label class="check-row"><input type="checkbox" id="chk-cam-frame" ${state.showCameraFrame ? 'checked' : ''} /> 顯示攝影構圖框</label>
        <label class="check-row"><input type="checkbox" id="chk-thirds" ${state.showThirdsGrid ? 'checked' : ''} /> 三分線</label>
        <label class="check-row"><input type="checkbox" id="chk-portrait" ${state.cameraPortrait ? 'checked' : ''} /> 直拍 (Portrait)</label>
        <label class="check-row"><input type="checkbox" id="chk-trail" ${state.showStarTrail ? 'checked' : ''} /> 固定腳架星軌弧線預覽</label>
        <div class="field">
          <label><span>星軌曝光時間</span><span id="trail-val">${state.trailExposureMin} 分</span></label>
          <input type="range" id="trail-slider" min="5" max="120" step="5" value="${state.trailExposureMin}" />
        </div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-open-planner-win">開啟「攝影構圖與夜間拍攝窗口規劃」視窗</button>
        </div>
        <div class="info-box" id="photo-box">—</div>

        <div class="section-title">自訂疊圖 (Custom Plate)</div>
        <div class="btn-row">
          <button class="chip-btn" disabled title="網頁版暫無法使用（瀏覽器無法直接讀取本機磁碟路徑）">載入本地底片路徑 (暫無法使用)</button>
          <label class="chip-btn" style="text-align:center;cursor:pointer;">選擇本機星野圖<input type="file" id="plate-file-input" accept="image/*" style="display:none;" /></label>
          <button class="chip-btn" id="btn-plate-center">套用畫面中心</button>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-plate-show" /> 顯示自訂疊圖 <input type="checkbox" id="chk-plate-add" checked /> 疊亮</label>
        <div class="btn-row">
          <input type="number" id="plate-ra" step="0.01" value="${state.customPlateRaH}" title="RA (h)" style="flex:1;" />
          <input type="number" id="plate-dec" step="0.1" value="${state.customPlateDecDeg}" title="Dec (°)" style="flex:1;" />
        </div>
        <div class="btn-row">
          <input type="number" id="plate-w" step="5" min="1" max="1200" value="${state.customPlateWArcmin}" title="寬(角分)" style="flex:1;" />
          <input type="number" id="plate-h" step="5" min="1" max="1200" value="${state.customPlateHArcmin}" title="高(角分)" style="flex:1;" />
          <input type="number" id="plate-pa" step="1" min="-180" max="180" value="${state.customPlatePaDeg}" title="PA(°)" style="flex:1;" />
        </div>
      </div>

      <!-- TAB 5: 氣象與雲層 -->
      <div class="tab-pane ${state.activeTab === 'weather' ? 'active' : ''}" data-pane="weather">
        <div class="section-title">3D 雲層與氣象資料 (Open-Meteo)</div>
        <label class="check-row"><input type="checkbox" id="chk-clouds" ${state.showClouds ? 'checked' : ''} /> 顯示雲層遮罩</label>
        <label class="check-row"><input type="checkbox" id="chk-autoweather" ${state.autoWeatherClouds ? 'checked' : ''} /> 自動同步預報/歷史雲量</label>
        <div class="field">
          <label><span>手動雲量覆蓋</span><span id="cloud-val">${state.manualCloudPct.toFixed(0)}%</span></label>
          <input type="range" id="cloud-slider" min="0" max="100" step="1" value="${state.manualCloudPct}" />
        </div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-open-weather-win">開啟「氣象與觀星指數分析」視窗</button>
        </div>
        <div class="info-box" id="weather-box">正在查詢即時預報...</div>
      </div>

      <!-- TAB 6: 設定 -->
      <div class="tab-pane ${state.activeTab === 'settings' ? 'active' : ''}" data-pane="settings">
        <div class="section-title">介面與快取管理</div>
        <div class="field">
          <label><span>UI 縮放比例</span><span id="uiscale-val">${state.uiScale.toFixed(2)}x</span></label>
          <input type="range" id="uiscale-slider" min="0.8" max="1.4" step="0.05" value="${state.uiScale}" />
        </div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-save-cfg">儲存設定</button>
          <button class="chip-btn" id="btn-reset-cfg">重設為桌面版預設</button>
        </div>
        <div class="btn-row">
          <button class="chip-btn" id="btn-clear-cache">清除離線圖資快取 (IndexedDB)</button>
        </div>
        <div class="info-box">Astrographer-sim 網頁版 (1:1 桌面邏輯與結構對齊 · star_core WASM + WebGL2)</div>
      </div>
      </div>
      </div>
    </div>

    <!-- 獨立視窗 1: 選取天體資訊 -->
    <div class="floating-win" id="win-selected" style="right:16px;top:64px;">
      <div class="win-header"><span>選取天體資訊</span><button class="win-close" data-close="win-selected">✕</button></div>
      <div class="win-body">
        <div class="info-box" id="target-box">點擊畫面上的天體可查詢方位、仰角、山脈遮蔽與 12h / 30天可拍窗口。</div>
        <div class="btn-row" style="margin-top:8px;">
          <button class="chip-btn" id="btn-win-goto">移動視線至此 (GoTo)</button>
          <button class="chip-btn" id="btn-win-planner">開啟拍攝窗口規劃</button>
        </div>
      </div>
    </div>

    <!-- 獨立視窗 2: 下載全球真實 DEM -->
    <div class="floating-win ${state.showDownloadWin ? 'open' : ''}" id="win-dem" style="left:410px;top:64px;">
      <div class="win-header"><span>下載全球真實 DEM</span><button class="win-close" data-close="win-dem">✕</button></div>
      <div class="win-body">
        <div class="btn-row">
          <input type="number" id="terr-rad" min="5" max="40" step="1" value="${state.terrariumRadiusKm}" style="flex:1;" title="裁切半徑 km" />
          <select id="terr-zoom" style="flex:1;">
            <option value="10" ${state.terrariumZoom === 10 ? 'selected' : ''}>Zoom 10 (廣域)</option>
            <option value="11" ${state.terrariumZoom === 11 ? 'selected' : ''}>Zoom 11 (標準)</option>
            <option value="12" ${state.terrariumZoom === 12 ? 'selected' : ''}>Zoom 12 (精細)</option>
          </select>
        </div>
        <div class="btn-row" style="margin-top:6px;">
          <button class="chip-btn" id="btn-fetch-terrarium">下載此處 Terrarium DEM</button>
        </div>
        <div class="info-box" id="dem-dl-status" style="margin-top:6px;">使用 AWS S3 Terrarium 全球高程圖磚</div>
      </div>
    </div>

    <!-- 獨立視窗 3: 氣象與觀星指數分析 -->
    <div class="floating-win ${state.showWeatherWin ? 'open' : ''}" id="win-weather" style="left:410px;top:240px;">
      <div class="win-header"><span>氣象與觀星指數分析</span><button class="win-close" data-close="win-weather">✕</button></div>
      <div class="win-body">
        <div class="info-box" id="weather-win-box">已同步 Open-Meteo 7 天預報與 3 年 ERA5 氣候統計。</div>
        <div class="info-box" style="margin-top:6px;color:#ffd088;">NASA VIIRS 光害圖磚：網頁版暫無法使用（瀏覽器 CORS 限制），請手動調整 Bortle 等級。</div>
      </div>
    </div>

    <!-- 獨立視窗 4: 攝影構圖與夜間拍攝窗口規劃 -->
    <div class="floating-win ${state.showPlannerWin ? 'open' : ''}" id="win-planner" style="right:16px;bottom:56px;">
      <div class="win-header"><span>攝影構圖與夜間拍攝窗口規劃</span><button class="win-close" data-close="win-planner">✕</button></div>
      <div class="win-body">
        <div class="field">
          <label><span>最低有效仰角</span><span id="minalt-val">${state.plannerMinAltDeg}°</span></label>
          <input type="range" id="minalt-slider" min="0" max="30" step="1" value="${state.plannerMinAltDeg}" />
        </div>
        <div class="tab-bar" style="margin-bottom:6px;">
          <button class="tab-btn active" data-ptab="tonight">今晚窗口與高度曲線</button>
          <button class="tab-btn" data-ptab="30days">未來 30 天最佳拍攝日掃描</button>
        </div>
        <div class="info-box" id="planner-win-box">請點選天體以檢視今晚窗口與 30 天掃描。</div>
        <div class="btn-row" style="margin-top:6px;">
          <button class="chip-btn" id="btn-jump-best">跳轉最佳時刻並對準</button>
          <button class="chip-btn" id="btn-export-plan">匯出計畫 (.md)</button>
        </div>
      </div>
    </div>
  `;

  // Cardinal & Azimuth tick labels
  const cardinals = [
    { label: 'N', az: 0 }, { label: 'NE', az: 45 }, { label: 'E', az: 90 }, { label: 'SE', az: 135 },
    { label: 'S', az: 180 }, { label: 'SW', az: 225 }, { label: 'W', az: 270 }, { label: 'NW', az: 315 },
  ];
  const cardinalEls = cardinals.map((c) => {
    const el = document.createElement('div');
    el.className = 'cardinal-label';
    el.textContent = c.label;
    hudOverlay.appendChild(el);
    return { ...c, el };
  });

  const azTickEls: Array<{ az: number; el: HTMLDivElement }> = [];
  for (let az = 0; az < 360; az += 30) {
    if (az % 90 === 0) continue;
    const el = document.createElement('div');
    el.className = 'az-tick';
    el.textContent = `${az}°`;
    hudOverlay.appendChild(el);
    azTickEls.push({ az, el });
  }

  const MAX_SKY_LABELS = 30;
  const skyLabelEls: HTMLDivElement[] = [];
  for (let i = 0; i < MAX_SKY_LABELS; i++) {
    const el = document.createElement('div');
    el.className = 'sky-label';
    el.style.display = 'none';
    hudOverlay.appendChild(el);
    skyLabelEls.push(el);
  }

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
  let lastCustomBytes: Uint8Array | undefined;
  let lastCustomGrid: TerrariumDemResult | undefined;
  let lastDemoMountain = false;
  let lastDemCenter = { lat: state.location.latDeg, lon: state.location.lonDeg };
  let lastBestUtc: UtcDateTime | null = null;

  const statusPill = document.getElementById('status-pill') as HTMLDivElement;
  const locInfo = document.getElementById('loc-info') as HTMLDivElement;
  const weatherBox = document.getElementById('weather-box') as HTMLDivElement;
  const photoBox = document.getElementById('photo-box') as HTMLDivElement;
  const targetBox = document.getElementById('target-box') as HTMLDivElement;
  const timeInput = document.getElementById('time-input') as HTMLInputElement;
  const elevInput = document.getElementById('elev-input') as HTMLInputElement;
  const latInput = document.getElementById('lat-input') as HTMLInputElement;
  const lonInput = document.getElementById('lon-input') as HTMLInputElement;
  const tzInput = document.getElementById('tz-input') as HTMLInputElement;

  const syncTimeInput = () => {
    timeInput.value = formatLocalDateTimeInput(state.simUtcMs, state.location.tzOffsetHours);
  };
  syncTimeInput();

  async function computeDemOnMainThread(
    loc: PresetLocation,
    bytes: Uint8Array,
    customGrid?: TerrariumDemResult,
    demoMountain?: boolean,
    snapToGround = true,
  ): Promise<DemWorkerResponse> {
    const sea = state.seaLevelMode;
    const useDemo = demoMountain || (!sea && !loc.demFile && !customGrid && bytes.length === 0);
    const grid = new core.DemGrid();
    let ok = false;
    if (!sea) {
      if (useDemo) {
        core.create_demo_mountain_dem(loc.latDeg, loc.lonDeg, state.elevM, grid);
        ok = true;
      } else if (customGrid) {
        ok = core.load_dem_from_float32_array(
          customGrid.width,
          customGrid.height,
          customGrid.originLatDeg,
          customGrid.originLonDeg,
          customGrid.cellSizeLatDeg,
          customGrid.cellSizeLonDeg,
          customGrid.elevations,
          grid,
        );
      } else {
        ok = core.load_dem_from_uint8_array(bytes, grid);
      }
    }
    if (!sea && !ok) {
      grid.delete();
      return {
        requestId: 0,
        ok: false,
        insideDem: false,
        centerLatDeg: loc.latDeg,
        centerLonDeg: loc.lonDeg,
        elevM: state.elevM,
        width: 0,
        height: 0,
        horizonAltitudes: new Float64Array(0),
        mesh: { vertexCount: 0, groundElevM: state.elevM, minElev: 0, maxElev: 0, posElev: new Float32Array(0), normals: new Float32Array(0), indices: new Uint32Array(0) },
        error: 'Failed to decode SDEM binary',
      };
    }
    let elevM = sea ? 0 : state.elevM;
    let insideDem = sea;
    let centerLatDeg = loc.latDeg;
    let centerLonDeg = loc.lonDeg;
    if (!sea) {
      centerLatDeg = grid.origin_lat_deg + (grid.height - 1) * 0.5 * grid.cell_size_lat_deg;
      centerLonDeg = grid.origin_lon_deg + (grid.width - 1) * 0.5 * grid.cell_size_lon_deg;
      const sample = core.sample_dem_elevation(grid, loc.latDeg, loc.lonDeg);
      insideDem = sample.ok;
      if (sample.ok) {
        elevM = snapToGround
          ? sample.elevation_m
          : (state.clampAboveDem ? Math.max(state.elevM, sample.elevation_m) : state.elevM);
      }
    }
    const obs = { latitude_deg: loc.latDeg, longitude_deg: loc.lonDeg, elevation_m: elevM };
    const profile = core.compute_horizon_profile(grid, obs, {
      azimuth_step_deg: 1.0,
      max_distance_m: 50000.0,
      ray_step_m: 50.0,
      observer_height_m: state.eyeHeightM,
      enable_earth_curvature: state.enableCurvature,
      enable_refraction: state.enableRefraction,
      sea_level_mode: sea,
    });
    const horizonAltitudes = core.horizon_profile_altitudes(profile);
    const mesh = core.build_dem_mesh(grid, obs, state.eyeHeightM, state.clampAboveDem, sea, state.enableCurvature, state.enableRefraction);
    const width = grid.width;
    const height = grid.height;
    profile.delete();
    grid.delete();
    return { requestId: 0, ok: true, insideDem, centerLatDeg, centerLonDeg, elevM, width, height, horizonAltitudes, mesh };
  }

  async function reloadCurrentDem(snapToGround = true): Promise<void> {
    const loc = state.location;
    const sea = state.seaLevelMode;
    const useDemo = lastDemoMountain || (!sea && !loc.demFile && !lastCustomBytes && !lastCustomGrid);
    locInfo.textContent = sea ? '正在建立海平面網格...' : '正在背景計算地形與遮蔽...';
    const bytes = lastCustomBytes ?? (sea || lastCustomGrid || useDemo ? new Uint8Array(0) : await fetchStaticBytes(`./data/${loc.demFile}`));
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
          customGrid: lastCustomGrid,
          demoMountain: useDemo,
          latDeg: loc.latDeg,
          lonDeg: loc.lonDeg,
          defaultElevM: state.elevM,
          eyeHeightM: state.eyeHeightM,
          seaLevelMode: sea,
          clampAboveDem: state.clampAboveDem,
          snapToGround,
          enableCurvature: state.enableCurvature,
          enableRefraction: state.enableRefraction,
        };
        demWorker.postMessage(req);
      });
    } catch {
      workerResult = await computeDemOnMainThread(loc, bytes, lastCustomGrid, useDemo, snapToGround);
    }

    if (reqId !== demReqSeq) return;
    if (!workerResult.ok) {
      locInfo.textContent = `DEM 載入失敗: ${workerResult.error ?? loc.demFile}`;
      return;
    }

    state.elevM = workerResult.elevM;
    lastDemCenter = { lat: workerResult.centerLatDeg, lon: workerResult.centerLonDeg };
    elevInput.value = state.elevM.toFixed(1);
    if (!horizonProfile) horizonProfile = new core.HorizonProfile();
    core.set_horizon_profile_altitudes(horizonProfile, 1.0, workerResult.horizonAltitudes);
    renderer.uploadHorizonProfile(workerResult.horizonAltitudes, 1.0);
    renderer.uploadTerrainMesh(workerResult.mesh);

    const outOfRangeWarn =
      !sea && !useDemo && !workerResult.insideDem
        ? `<div style="margin-top:6px;color:#ffd088;">警告：觀測點超出已載入 DEM 範圍！</div>` +
          `<div class="btn-row" style="margin-top:4px;">` +
          `<button class="chip-btn" id="btn-inline-center">移回 DEM 中心</button>` +
          `<button class="chip-btn" id="btn-inline-terr">下載此處 DEM</button>` +
          `</div>`
        : '';

    locInfo.innerHTML =
      (sea
        ? `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>模式：<strong>海平面模式 (0 m)</strong>`
        : `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>` +
          `地面海拔：<strong>${state.elevM.toFixed(0)} m</strong> + 離地 <strong>${state.eyeHeightM.toFixed(1)} m</strong>（網格 ${workerResult.width}×${workerResult.height}）`) +
      outOfRangeWarn;

    document.getElementById('btn-inline-center')?.addEventListener('click', () => {
      document.getElementById('btn-dem-center')!.click();
    });
    document.getElementById('btn-inline-terr')?.addEventListener('click', () => {
      document.getElementById('btn-fetch-terrarium')!.click();
    });

    void fetchWeatherOpenMeteo(loc.latDeg, loc.lonDeg, loc.label).then((r) => { hourlyWeather = r.hourly; }).catch(() => { hourlyWeather = []; });
    void fetchMonthlyClimateStats(loc.latDeg, loc.lonDeg).then((s) => { monthlyStats = s; }).catch(() => { monthlyStats = []; });
  }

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
  void reloadCurrentDem();

  // Tab switching
  document.querySelectorAll<HTMLButtonElement>('.tab-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
      const tab = btn.dataset.tab ?? 'time';
      state.activeTab = tab;
      document.querySelectorAll('.tab-btn').forEach((b) => b.classList.toggle('active', b === btn));
      document.querySelectorAll('.tab-pane').forEach((p) => p.classList.toggle('active', (p as HTMLElement).dataset.pane === tab));
      persistConfig();
    });
  });

  // Top & quick bar
  const topBar = document.getElementById('top-bar') as HTMLDivElement;
  const quickBar = document.getElementById('quick-bar') as HTMLDivElement;
  const panelEl = document.getElementById('control-panel') as HTMLDivElement;
  const toggleBtn = document.getElementById('toggle-panel-btn') as HTMLButtonElement;
  const setPureMode = (pure: boolean) => {
    state.hideAllUi = pure;
    topBar.style.display = pure ? 'none' : 'flex';
    panelEl.style.display = pure ? 'none' : '';
    quickBar.style.display = pure ? 'none' : 'flex';
    document.querySelectorAll<HTMLElement>('.floating-win').forEach((w) => {
      if (pure) w.style.display = 'none';
      else w.style.display = '';
    });
  };
  window.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' || e.key.toLowerCase() === 'h') setPureMode(!state.hideAllUi);
  });
  document.getElementById('qb-pure')!.addEventListener('click', () => setPureMode(true));
  document.getElementById('btn-fullscreen')!.addEventListener('click', () => {
    if (!document.fullscreenElement) void document.documentElement.requestFullscreen?.();
    else void document.exitFullscreen?.();
  });

  const syncQuickBarUi = () => {
    document.querySelectorAll<HTMLButtonElement>('[data-qspeed]').forEach((b) => {
      b.classList.toggle('active', Math.abs(Number(b.dataset.qspeed) - state.timeSpeed) < 0.1);
    });
    document.querySelectorAll<HTMLButtonElement>('[data-speed]').forEach((b) => {
      b.classList.toggle('active', Math.abs(Number(b.dataset.speed) - state.timeSpeed) < 0.1);
    });
    document.querySelectorAll<HTMLButtonElement>('[data-qmount]').forEach((b) => {
      b.classList.toggle('mount-active', Number(b.dataset.qmount) === state.mountMode);
    });
    document.querySelectorAll<HTMLButtonElement>('[data-mount]').forEach((b) => {
      b.classList.toggle('active', Number(b.dataset.mount) === state.mountMode);
    });
    document.getElementById('qb-frame')?.classList.toggle('active', state.showCameraFrame);
    document.getElementById('qb-evf')?.classList.toggle('evf-active', state.evfMode);
    document.getElementById('qb-altaz')?.classList.toggle('active', state.showGrid);
    document.getElementById('qb-eq')?.classList.toggle('active', state.showEqGrid);
    document.getElementById('qb-azticks')?.classList.toggle('active', state.showAzTicks);
    document.getElementById('qb-clouds')?.classList.toggle('active', state.showClouds);
    document.getElementById('qb-puresky')?.classList.toggle('active', state.pureSkyMode);
    document.getElementById('qb-dsolbl')?.classList.toggle('active', state.showDsoLabels);
    document.getElementById('qb-mw')?.classList.toggle('active', state.showMilkyWay);
    document.getElementById('qb-dsoimg')?.classList.toggle('active', state.showDso);
  };

  document.querySelectorAll<HTMLButtonElement>('[data-qspeed]').forEach((b) => {
    b.addEventListener('click', () => {
      state.timeSpeed = Number(b.dataset.qspeed ?? 0);
      syncQuickBarUi();
    });
  });
  document.querySelectorAll<HTMLButtonElement>('[data-qmount]').forEach((b) => {
    b.addEventListener('click', () => {
      state.mountMode = Number(b.dataset.qmount ?? 0);
      if (state.mountMode !== 0) {
        state.frameTrackTarget = true;
        state.showCameraFrame = true;
        (document.getElementById('chk-frame-track') as HTMLInputElement).checked = true;
        (document.getElementById('chk-cam-frame') as HTMLInputElement).checked = true;
      }
      syncQuickBarUi();
      persistConfig();
    });
  });
  const bindQbToggle = (qbId: string, chkId: string, key: keyof AppState) => {
    document.getElementById(qbId)?.addEventListener('click', () => {
      (state[key] as boolean) = !(state[key] as boolean);
      const chk = document.getElementById(chkId) as HTMLInputElement | null;
      if (chk) chk.checked = Boolean(state[key]);
      syncQuickBarUi();
      persistConfig();
    });
  };
  bindQbToggle('qb-frame', 'chk-cam-frame', 'showCameraFrame');
  bindQbToggle('qb-altaz', 'chk-grid', 'showGrid');
  bindQbToggle('qb-eq', 'chk-eqgrid', 'showEqGrid');
  bindQbToggle('qb-azticks', 'chk-azticks', 'showAzTicks');
  bindQbToggle('qb-clouds', 'chk-clouds', 'showClouds');
  bindQbToggle('qb-puresky', 'chk-puresky', 'pureSkyMode');
  bindQbToggle('qb-dsolbl', 'chk-dso-labels', 'showDsoLabels');
  bindQbToggle('qb-mw', 'chk-mw', 'showMilkyWay');
  bindQbToggle('qb-dsoimg', 'chk-dso', 'showDso');

  document.getElementById('qb-evf')?.addEventListener('click', () => {
    state.evfMode = !state.evfMode;
    if (state.evfMode) {
      state.savedFovDeg = state.fovDeg;
      state.showCameraFrame = true;
      (document.getElementById('chk-cam-frame') as HTMLInputElement).checked = true;
      const camSetup = { sensor: SENSOR_PRESETS[state.sensorIdx], focal_length_mm: state.focalLengthMm, aperture_f_stop: state.apertureFStop, roll_deg: 0, portrait: state.cameraPortrait };
      const fovRes = core.compute_camera_fov(camSetup);
      state.fovDeg = Math.max(0.5, Math.min(180, fovRes.dfov_deg * 1.18));
      if (state.mountMode !== 0 && state.frameTrackTarget) state.cameraFollowFrame = true;
    } else {
      state.fovDeg = state.savedFovDeg;
      state.cameraFollowFrame = false;
    }
    (document.getElementById('fov-slider') as HTMLInputElement).value = String(state.fovDeg);
    (document.getElementById('fov-val') as HTMLSpanElement).textContent = `${state.fovDeg.toFixed(1)}°`;
    syncQuickBarUi();
  });

  document.getElementById('btn-m1mo')!.addEventListener('click', () => { state.simUtcMs -= 30 * 86400 * 1000; syncTimeInput(); });
  document.getElementById('btn-p1mo')!.addEventListener('click', () => { state.simUtcMs += 30 * 86400 * 1000; syncTimeInput(); });
  document.getElementById('btn-m1h')!.addEventListener('click', () => { state.simUtcMs -= 3600 * 1000; syncTimeInput(); });
  document.getElementById('btn-p1h')!.addEventListener('click', () => { state.simUtcMs += 3600 * 1000; syncTimeInput(); });
  document.getElementById('btn-now')!.addEventListener('click', () => { state.simUtcMs = Date.now(); syncTimeInput(); });
  document.getElementById('qb-m1h')!.addEventListener('click', () => { state.simUtcMs -= 3600 * 1000; syncTimeInput(); });
  document.getElementById('qb-p1h')!.addEventListener('click', () => { state.simUtcMs += 3600 * 1000; syncTimeInput(); });
  document.getElementById('qb-now')!.addEventListener('click', () => { state.simUtcMs = Date.now(); syncTimeInput(); });
  syncQuickBarUi();
  toggleBtn.addEventListener('click', () => {
    const hidden = panelEl.classList.toggle('hidden');
    toggleBtn.textContent = hidden ? '顯示面板' : '隱藏面板';
  });
  const shareBtn = document.getElementById('share-btn') as HTMLButtonElement;
  shareBtn.addEventListener('click', () => {
    const q = new URLSearchParams({ loc: state.location.id, t: String(Math.round(state.simUtcMs)), yaw: state.yawDeg.toFixed(1), pitch: state.pitchDeg.toFixed(1), fov: state.fovDeg.toFixed(1) });
    const url = `${window.location.origin}${window.location.pathname}?${q.toString()}`;
    window.history.replaceState(null, '', `?${q.toString()}`);
    void navigator.clipboard?.writeText(url);
    shareBtn.textContent = '已複製!';
    setTimeout(() => { shareBtn.textContent = '分享'; }, 1500);
  });

  // Tab 1 controls
  const selectPresetLocation = (locId: string) => {
    const found = PRESET_LOCATIONS.find((l) => l.id === locId);
    if (!found) return;
    state.location = { ...found };
    state.elevM = found.defaultElevM;
    state.bortleClass = found.bortle;
    state.nelmLimit = bortleToNelm(found.bortle);
    state.seaLevelMode = found.id === 'pacific';
    lastCustomBytes = undefined;
    lastCustomGrid = undefined;
    lastDemoMountain = false;
    (document.getElementById('loc-select') as HTMLSelectElement).value = found.id;
    latInput.value = found.latDeg.toFixed(4);
    lonInput.value = found.lonDeg.toFixed(4);
    elevInput.value = found.defaultElevM.toFixed(1);
    tzInput.value = String(found.tzOffsetHours);
    syncTimeInput();
    persistConfig();
    void reloadCurrentDem();
  };
  (document.getElementById('loc-select') as HTMLSelectElement).addEventListener('change', (e) => {
    selectPresetLocation((e.target as HTMLSelectElement).value);
  });
  document.querySelectorAll<HTMLButtonElement>('[data-preset]').forEach((btn) => {
    btn.addEventListener('click', () => selectPresetLocation(btn.dataset.preset ?? 'hehuanshan'));
  });
  const applyCoords = () => {
    const lat = Number(latInput.value);
    const lon = Number(lonInput.value);
    if (!Number.isFinite(lat) || !Number.isFinite(lon)) return;
    state.location.latDeg = Math.max(-85, Math.min(85, lat));
    state.location.lonDeg = Math.max(-180, Math.min(180, lon));
    state.seaLevelMode = false;
    if (state.autoTz) {
      state.location.tzOffsetHours = Math.round(state.location.lonDeg / 15);
      tzInput.value = String(state.location.tzOffsetHours);
      syncTimeInput();
    }
    persistConfig();
    void reloadCurrentDem(true);
  };
  document.getElementById('btn-apply-coords')!.addEventListener('click', applyCoords);
  latInput.addEventListener('change', applyCoords);
  lonInput.addEventListener('change', applyCoords);
  elevInput.addEventListener('change', () => {
    const v = Number(elevInput.value);
    if (Number.isFinite(v)) {
      state.elevM = v;
      persistConfig();
      void reloadCurrentDem(false);
    }
  });
  const eyeSlider = document.getElementById('eye-slider') as HTMLInputElement;
  const eyeVal = document.getElementById('eye-val') as HTMLSpanElement;
  eyeSlider.addEventListener('input', () => {
    state.eyeHeightM = Number(eyeSlider.value);
    eyeVal.textContent = `${state.eyeHeightM.toFixed(1)} m`;
  });
  eyeSlider.addEventListener('change', () => {
    persistConfig();
    void reloadCurrentDem();
  });
  tzInput.addEventListener('change', () => {
    state.autoTz = false;
    (document.getElementById('chk-autotz') as HTMLInputElement).checked = false;
    state.location.tzOffsetHours = Number(tzInput.value) || 0;
    syncTimeInput();
    persistConfig();
  });
  (document.getElementById('chk-autotz') as HTMLInputElement).addEventListener('change', (e) => {
    state.autoTz = (e.target as HTMLInputElement).checked;
    if (state.autoTz) {
      state.location.tzOffsetHours = Math.round(state.location.lonDeg / 15);
      tzInput.value = String(state.location.tzOffsetHours);
      syncTimeInput();
    }
    persistConfig();
  });
  timeInput.addEventListener('change', () => {
    if (!timeInput.value) return;
    const [d, t] = timeInput.value.split('T');
    const [y, m, day] = d.split('-').map(Number);
    const [hh, mm] = t.split(':').map(Number);
    state.simUtcMs = Date.UTC(y, m - 1, day, hh, mm, 0) - state.location.tzOffsetHours * 3600 * 1000;
  });
  document.querySelectorAll<HTMLButtonElement>('[data-speed]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.timeSpeed = Number(btn.dataset.speed ?? 0);
      document.querySelectorAll('[data-speed]').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
    });
  });

  // Tab 2 controls
  const fovSlider = document.getElementById('fov-slider') as HTMLInputElement;
  const fovVal = document.getElementById('fov-val') as HTMLSpanElement;
  fovSlider.addEventListener('input', () => {
    state.fovDeg = Number(fovSlider.value);
    fovVal.textContent = `${state.fovDeg.toFixed(1)}°`;
  });
  fovSlider.addEventListener('change', persistConfig);
  (document.getElementById('proj-select') as HTMLSelectElement).addEventListener('change', (e) => {
    state.projMode = Number((e.target as HTMLSelectElement).value);
    persistConfig();
  });
  (document.getElementById('shade-select') as HTMLSelectElement).addEventListener('change', (e) => {
    state.terrainShadeMode = Number((e.target as HTMLSelectElement).value);
    persistConfig();
  });
  document.getElementById('btn-fetch-terrarium')!.addEventListener('click', () => {
    const lat = Number(latInput.value);
    const lon = Number(lonInput.value);
    state.terrariumRadiusKm = Math.max(5, Math.min(40, Number((document.getElementById('terr-rad') as HTMLInputElement).value) || 16));
    state.terrariumZoom = Number((document.getElementById('terr-zoom') as HTMLSelectElement).value) || 11;
    state.location = { id: 'custom', label: `自訂 (${lat.toFixed(2)}°, ${lon.toFixed(2)}°)`, demFile: '', latDeg: lat, lonDeg: lon, defaultElevM: state.elevM, tzOffsetHours: Math.round(lon / 15), bortle: state.bortleClass };
    state.seaLevelMode = false;
    lastCustomBytes = undefined;
    lastDemoMountain = false;
    locInfo.textContent = '正在下載 AWS Terrarium 高程圖磚...';
    fetchTerrariumDem(lat, lon, state.terrariumRadiusKm, state.terrariumZoom)
      .then((g) => {
        lastCustomGrid = g;
        return reloadCurrentDem();
      })
      .catch((err) => {
        locInfo.textContent = `Terrarium 下載失敗: ${err instanceof Error ? err.message : String(err)}`;
      });
  });
  (document.getElementById('dem-file-input') as HTMLInputElement).addEventListener('change', (e) => {
    const file = (e.target as HTMLInputElement).files?.[0];
    if (!file) return;
    lastCustomGrid = undefined;
    lastDemoMountain = false;
    state.seaLevelMode = false;
    void file.arrayBuffer().then((buf) => {
      lastCustomBytes = new Uint8Array(buf);
      return reloadCurrentDem();
    });
  });
  document.getElementById('btn-dem-center')!.addEventListener('click', () => {
    state.location.latDeg = lastDemCenter.lat;
    state.location.lonDeg = lastDemCenter.lon;
    latInput.value = lastDemCenter.lat.toFixed(4);
    lonInput.value = lastDemCenter.lon.toFixed(4);
    persistConfig();
    void reloadCurrentDem(true);
  });
  document.getElementById('btn-demo-dem')!.addEventListener('click', () => {
    lastCustomBytes = undefined;
    lastCustomGrid = undefined;
    lastDemoMountain = true;
    state.seaLevelMode = false;
    void reloadCurrentDem();
  });

  // Tab 3 controls
  const yawSlider = document.getElementById('yaw-slider') as HTMLInputElement;
  const yawVal = document.getElementById('yaw-val') as HTMLSpanElement;
  const pitchSlider = document.getElementById('pitch-slider') as HTMLInputElement;
  const pitchVal = document.getElementById('pitch-val') as HTMLSpanElement;
  yawSlider.addEventListener('input', () => {
    state.yawDeg = Number(yawSlider.value);
    yawVal.textContent = `${state.yawDeg.toFixed(1)}°`;
  });
  pitchSlider.addEventListener('input', () => {
    state.pitchDeg = Number(pitchSlider.value);
    pitchVal.textContent = `${state.pitchDeg.toFixed(1)}°`;
  });
  const bortleSlider = document.getElementById('bortle-slider') as HTMLInputElement;
  const bortleVal = document.getElementById('bortle-val') as HTMLSpanElement;
  const nelmSlider = document.getElementById('nelm-slider') as HTMLInputElement;
  const nelmVal = document.getElementById('nelm-val') as HTMLSpanElement;
  bortleSlider.addEventListener('input', () => {
    state.bortleClass = Number(bortleSlider.value);
    state.nelmLimit = bortleToNelm(state.bortleClass);
    nelmSlider.value = state.nelmLimit.toFixed(1);
    nelmVal.textContent = state.nelmLimit.toFixed(1);
    bortleVal.textContent = `Class ${state.bortleClass} (NELM ${state.nelmLimit.toFixed(1)})`;
    persistConfig();
  });
  nelmSlider.addEventListener('input', () => {
    state.nelmLimit = Number(nelmSlider.value);
    nelmVal.textContent = state.nelmLimit.toFixed(1);
    persistConfig();
  });
  document.getElementById('btn-clear-cache')!.addEventListener('click', () => {
    void clearStaticCache().then(() => {
      statusPill.textContent = '已清除 IndexedDB 離線圖資快取。';
    });
  });

  // Checkbox bindings
  const bindChk = (id: string, key: keyof AppState, reloadDem = false) => {
    const el = document.getElementById(id) as HTMLInputElement;
    el.addEventListener('change', () => {
      (state[key] as boolean) = el.checked;
      persistConfig();
      if (reloadDem) void reloadCurrentDem();
    });
  };
  bindChk('chk-clamp', 'clampAboveDem', true);
  bindChk('chk-puresky', 'pureSkyMode');
  bindChk('chk-terrain', 'showTerrain');
  bindChk('chk-wire', 'terrainWireframe');
  bindChk('chk-horizon', 'showHorizonLine');
  bindChk('chk-contours', 'showContours');
  bindChk('chk-fog', 'enableFog');
  bindChk('chk-curv', 'enableCurvature', true);
  bindChk('chk-refr', 'enableRefraction', true);
  bindChk('chk-stars', 'showStars');
  bindChk('chk-mw', 'showMilkyWay');
  bindChk('chk-planets', 'showPlanets');
  bindChk('chk-sats', 'showSatellites');
  bindChk('chk-const', 'showConstellations');
  bindChk('chk-dso', 'showDso');
  bindChk('chk-labels', 'showLabels');
  bindChk('chk-dso-labels', 'showDsoLabels');
  bindChk('chk-azticks', 'showAzTicks');
  bindChk('chk-grid', 'showGrid');
  bindChk('chk-eqgrid', 'showEqGrid');
  bindChk('chk-moon-orbit', 'showMoonOrbit');
  bindChk('chk-hide-occ', 'hideOccludedStars');
  bindChk('chk-twi', 'autoTwilight');
  bindChk('chk-frame-track', 'frameTrackTarget');
  bindChk('chk-cam-follow', 'cameraFollowFrame');
  bindChk('chk-lock-target', 'lockTarget');
  bindChk('chk-cam-frame', 'showCameraFrame');
  bindChk('chk-thirds', 'showThirdsGrid');
  bindChk('chk-portrait', 'cameraPortrait');
  bindChk('chk-trail', 'showStarTrail');
  bindChk('chk-clouds', 'showClouds');
  bindChk('chk-autoweather', 'autoWeatherClouds');
  bindChk('chk-plate-show', 'showCustomPlate');
  bindChk('chk-plate-add', 'customPlateAdditive');

  // Tab 4 controls (camera & custom plate)
  document.querySelectorAll<HTMLButtonElement>('[data-mount]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.mountMode = Number(btn.dataset.mount ?? 0);
      document.querySelectorAll('[data-mount]').forEach((b) => b.classList.remove('active'));
      btn.classList.add('active');
      persistConfig();
    });
  });
  const rollSlider = document.getElementById('roll-slider') as HTMLInputElement;
  const rollVal = document.getElementById('roll-val') as HTMLSpanElement;
  rollSlider.addEventListener('input', () => {
    const v = Number(rollSlider.value);
    if (state.mountMode === 2) state.eqPaDeg = v;
    else state.cameraRollDeg = v;
    rollVal.textContent = `${v.toFixed(1)}°`;
  });
  (document.getElementById('sensor-select') as HTMLSelectElement).addEventListener('change', (e) => {
    state.sensorIdx = Number((e.target as HTMLSelectElement).value);
    persistConfig();
  });
  const focalSlider = document.getElementById('focal-slider') as HTMLInputElement;
  const focalVal = document.getElementById('focal-val') as HTMLSpanElement;
  focalSlider.addEventListener('input', () => {
    state.focalLengthMm = Number(focalSlider.value);
    focalVal.textContent = `${state.focalLengthMm} mm`;
    persistConfig();
  });
  document.querySelectorAll<HTMLButtonElement>('[data-fl]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.focalLengthMm = Number(btn.dataset.fl ?? 24);
      focalSlider.value = String(state.focalLengthMm);
      focalVal.textContent = `${state.focalLengthMm} mm`;
      persistConfig();
    });
  });
  const fstopSlider = document.getElementById('fstop-slider') as HTMLInputElement;
  const fstopVal = document.getElementById('fstop-val') as HTMLSpanElement;
  fstopSlider.addEventListener('input', () => {
    state.apertureFStop = Number(fstopSlider.value);
    fstopVal.textContent = `f/${state.apertureFStop.toFixed(1)}`;
    persistConfig();
  });
  const trailSlider = document.getElementById('trail-slider') as HTMLInputElement;
  const trailVal = document.getElementById('trail-val') as HTMLSpanElement;
  trailSlider.addEventListener('input', () => {
    state.trailExposureMin = Number(trailSlider.value);
    trailVal.textContent = `${state.trailExposureMin} 分`;
  });
  document.getElementById('btn-aim-center')!.addEventListener('click', () => {
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const eq = core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
    state.selectedTarget = { label: '自訂視線中心', subtitle: `RA ${eq.ra_hours.toFixed(2)}h Dec ${eq.dec_deg.toFixed(1)}°`, raHours: eq.ra_hours, decDeg: eq.dec_deg, mag: 0 };
    state.frameTrackTarget = true;
    (document.getElementById('chk-frame-track') as HTMLInputElement).checked = true;
  });
  document.getElementById('btn-aim-target')!.addEventListener('click', () => {
    if (!state.selectedTarget) return;
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const hz = core.equatorial_to_horizontal({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, utc);
    state.yawDeg = hz.azimuth_deg;
    state.pitchDeg = Math.max(-85, Math.min(85, hz.altitude_deg));
  });

  // Custom plate upload & alignment
  const updatePlateGeom = () => {
    state.customPlateRaH = Number((document.getElementById('plate-ra') as HTMLInputElement).value) || 0;
    state.customPlateDecDeg = Number((document.getElementById('plate-dec') as HTMLInputElement).value) || 0;
    state.customPlateWArcmin = Math.max(1, Number((document.getElementById('plate-w') as HTMLInputElement).value) || 60);
    state.customPlateHArcmin = Math.max(1, Number((document.getElementById('plate-h') as HTMLInputElement).value) || 40);
    state.customPlatePaDeg = Number((document.getElementById('plate-pa') as HTMLInputElement).value) || 0;
    renderer.updateCustomPlateGeometry(state.customPlateRaH, state.customPlateDecDeg, state.customPlateWArcmin, state.customPlateHArcmin, state.customPlatePaDeg);
  };
  ['plate-ra', 'plate-dec', 'plate-w', 'plate-h', 'plate-pa'].forEach((id) => {
    document.getElementById(id)!.addEventListener('change', updatePlateGeom);
  });
  (document.getElementById('plate-file-input') as HTMLInputElement).addEventListener('change', (e) => {
    const f = (e.target as HTMLInputElement).files?.[0];
    if (!f) return;
    void createImageBitmap(f).then((bmp) => {
      renderer.uploadCustomPlateImage(bmp);
      bmp.close();
      state.showCustomPlate = true;
      (document.getElementById('chk-plate-show') as HTMLInputElement).checked = true;
      updatePlateGeom();
    });
  });
  document.getElementById('btn-plate-center')!.addEventListener('click', () => {
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const eq = core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
    (document.getElementById('plate-ra') as HTMLInputElement).value = eq.ra_hours.toFixed(4);
    (document.getElementById('plate-dec') as HTMLInputElement).value = eq.dec_deg.toFixed(4);
    updatePlateGeom();
  });

  // Tab 5 controls (weather & planner)
  const cloudSlider = document.getElementById('cloud-slider') as HTMLInputElement;
  const cloudVal = document.getElementById('cloud-val') as HTMLSpanElement;
  cloudSlider.addEventListener('input', () => {
    state.manualCloudPct = Number(cloudSlider.value);
    state.autoWeatherClouds = false;
    (document.getElementById('chk-autoweather') as HTMLInputElement).checked = false;
    cloudVal.textContent = `${state.manualCloudPct.toFixed(0)}%`;
  });
  const minAltSlider = document.getElementById('minalt-slider') as HTMLInputElement;
  const minAltVal = document.getElementById('minalt-val') as HTMLSpanElement;
  minAltSlider.addEventListener('input', () => {
    state.plannerMinAltDeg = Number(minAltSlider.value);
    minAltVal.textContent = `${state.plannerMinAltDeg}°`;
  });
  document.getElementById('btn-jump-best')!.addEventListener('click', () => {
    if (!lastBestUtc || !state.selectedTarget) return;
    state.simUtcMs = Date.UTC(lastBestUtc.year, lastBestUtc.month - 1, lastBestUtc.day, lastBestUtc.hour, lastBestUtc.minute, Math.floor(lastBestUtc.second));
    syncTimeInput();
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const hz = core.equatorial_to_horizontal({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, lastBestUtc);
    state.yawDeg = hz.azimuth_deg;
    state.pitchDeg = Math.max(-85, Math.min(85, hz.altitude_deg));
  });
  document.getElementById('btn-export-plan')!.addEventListener('click', () => {
    if (!state.selectedTarget || !horizonProfile) return;
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const win = core.scan_nightly_window({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, horizonProfile, state.pureSkyMode || state.seaLevelMode, utc, 12, state.plannerMinAltDeg);
    const md =
      `# Astrographer-sim 拍攝計畫\n- 目標: ${state.selectedTarget.label}\n- 地點: ${state.location.label} (${state.location.latDeg.toFixed(4)}, ${state.location.lonDeg.toFixed(4)}, ${state.elevM.toFixed(0)}m)\n` +
      `- 12h 可拍分鐘: ${win.total_shootable_minutes} 分 (無月暗夜 ${win.total_ideal_minutes} 分, 最高仰角 ${win.best_alt_deg.toFixed(1)}°)\n`;
    const blob = new Blob([md], { type: 'text/markdown;charset=utf-8' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = `astro_plan_${state.selectedTarget.label.replace(/[^a-zA-Z0-9_-]/g, '_')}.md`;
    a.click();
    URL.revokeObjectURL(a.href);
  });

  // Standalone floating windows (open / close / drag) & Tab 6 settings
  const openWin = (id: string, open = true) => {
    document.getElementById(id)?.classList.toggle('open', open);
  };
  document.querySelectorAll<HTMLButtonElement>('[data-close]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const id = btn.dataset.close;
      if (id) openWin(id, false);
      if (id === 'win-dem') state.showDownloadWin = false;
      if (id === 'win-weather') state.showWeatherWin = false;
      if (id === 'win-planner') state.showPlannerWin = false;
    });
  });
  document.querySelectorAll<HTMLElement>('.win-header, #panel-drag-handle').forEach((hdr) => {
    let draggingWin = false, sx = 0, sy = 0, ox = 0, oy = 0;
    hdr.addEventListener('pointerdown', (e) => {
      if ((e.target as HTMLElement).closest('.win-close')) return;
      const win = hdr.parentElement as HTMLElement;
      draggingWin = true;
      const rect = win.getBoundingClientRect();
      win.style.left = `${rect.left}px`;
      win.style.top = `${rect.top}px`;
      win.style.right = 'auto';
      win.style.bottom = 'auto';
      sx = e.clientX; sy = e.clientY; ox = rect.left; oy = rect.top;
      hdr.setPointerCapture(e.pointerId);
    });
    hdr.addEventListener('pointermove', (e) => {
      if (!draggingWin) return;
      const win = hdr.parentElement as HTMLElement;
      win.style.left = `${Math.max(0, Math.min(window.innerWidth - 80, ox + e.clientX - sx))}px`;
      win.style.top = `${Math.max(0, Math.min(window.innerHeight - 40, oy + e.clientY - sy))}px`;
    });
    hdr.addEventListener('pointerup', () => { draggingWin = false; });
  });

  document.getElementById('btn-open-dem-win')?.addEventListener('click', () => {
    state.showDownloadWin = !state.showDownloadWin;
    openWin('win-dem', state.showDownloadWin);
  });
  document.getElementById('btn-open-weather-win')?.addEventListener('click', () => {
    state.showWeatherWin = !state.showWeatherWin;
    openWin('win-weather', state.showWeatherWin);
  });
  document.getElementById('btn-open-planner-win')?.addEventListener('click', () => {
    state.showPlannerWin = !state.showPlannerWin;
    openWin('win-planner', state.showPlannerWin);
  });
  document.getElementById('btn-win-goto')?.addEventListener('click', () => {
    document.getElementById('btn-aim-target')?.click();
  });
  document.getElementById('btn-win-planner')?.addEventListener('click', () => {
    state.showPlannerWin = true;
    openWin('win-planner', true);
  });
  document.querySelectorAll<HTMLButtonElement>('[data-ptab]').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.plannerSubTab = (btn.dataset.ptab as 'tonight' | '30days') ?? 'tonight';
      document.querySelectorAll('[data-ptab]').forEach((b) => b.classList.toggle('active', b === btn));
    });
  });

  const uiScaleSlider = document.getElementById('uiscale-slider') as HTMLInputElement | null;
  const uiScaleVal = document.getElementById('uiscale-val') as HTMLSpanElement | null;
  const applyUiScale = (s: number) => {
    state.uiScale = s;
    panelEl.style.transformOrigin = 'top left';
    panelEl.style.transform = `scale(${s})`;
    if (uiScaleVal) uiScaleVal.textContent = `${s.toFixed(2)}x`;
  };
  applyUiScale(state.uiScale);
  uiScaleSlider?.addEventListener('input', () => applyUiScale(Number(uiScaleSlider.value)));
  uiScaleSlider?.addEventListener('change', persistConfig);
  document.getElementById('btn-save-cfg')?.addEventListener('click', () => {
    persistConfig();
    statusPill.textContent = '已儲存使用者設定。';
  });
  document.getElementById('btn-reset-cfg')?.addEventListener('click', () => {
    localStorage.removeItem(CFG_STORAGE_KEY);
    window.location.reload();
  });

  // Search box
  const searchInput = document.getElementById('target-search') as HTMLInputElement;
  const searchResults = document.getElementById('search-results') as HTMLDivElement;
  const focusTarget = (target: SelectedTarget) => {
    state.selectedTarget = target;
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const hz = core.equatorial_to_horizontal({ ra_hours: target.raHours, dec_deg: target.decDeg }, obs, utc);
    state.yawDeg = hz.azimuth_deg;
    state.pitchDeg = Math.max(-85, Math.min(85, hz.altitude_deg));
    searchResults.style.display = 'none';
  };
  searchInput.addEventListener('input', () => {
    const q = searchInput.value.trim().toLowerCase();
    if (!q) { searchResults.style.display = 'none'; return; }
    const matches: SelectedTarget[] = [];
    for (const p of cachedPlanets) {
      if (p.id.toLowerCase().includes(q) || p.name.toLowerCase().includes(q)) {
        matches.push({ label: p.name, subtitle: `行星 · mag ${p.mag.toFixed(1)}`, raHours: p.ra_hours, decDeg: p.dec_deg, mag: p.mag });
      }
    }
    for (const sat of cachedSats) {
      if (sat.name.toLowerCase().includes(q)) {
        matches.push({ label: sat.name, subtitle: `衛星 · NORAD ${sat.norad_id}`, raHours: sat.ra_hours, decDeg: sat.dec_deg, mag: 2.0 });
      }
    }
    if (hygData) {
      for (const s of hygData.namedStars) {
        if (s.name.toLowerCase().includes(q)) {
          matches.push({ label: s.name, subtitle: `恆星 · mag ${s.mag.toFixed(2)}`, raHours: s.raHours, decDeg: s.decDeg, mag: s.mag });
          if (matches.length >= 10) break;
        }
      }
    }
    if (dsoData && matches.length < 14) {
      for (const d of dsoData.entries) {
        if (d.id.toLowerCase().includes(q) || d.name.toLowerCase().includes(q)) {
          matches.push({ label: d.name !== d.id ? `${d.id} (${d.name})` : d.id, subtitle: `${d.type} · mag ${d.mag.toFixed(1)}`, raHours: d.raHours, decDeg: d.decDeg, mag: d.mag });
          if (matches.length >= 14) break;
        }
      }
    }
    if (matches.length === 0) { searchResults.style.display = 'none'; return; }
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

  // Pointer drag + pinch-to-zoom + wheel + target picking
  const activePointers = new Map<number, { x: number; y: number }>();
  let movedDist = 0;
  let prevPinchDist: number | null = null;
  canvas.addEventListener('pointerdown', (e) => {
    activePointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
    if (activePointers.size === 1) { movedDist = 0; prevPinchDist = null; }
    else if (activePointers.size === 2) {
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
      state.pitchDeg = Math.max(-85, Math.min(85, state.pitchDeg + dy * sens));
      yawSlider.value = state.yawDeg.toFixed(1);
      yawVal.textContent = `${state.yawDeg.toFixed(1)}°`;
      pitchSlider.value = state.pitchDeg.toFixed(1);
      pitchVal.textContent = `${state.pitchDeg.toFixed(1)}°`;
    } else if (activePointers.size === 2) {
      const pts = Array.from(activePointers.values());
      const dist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
      if (prevPinchDist !== null && dist > 10) {
        state.fovDeg = Math.max(0.5, Math.min(160, state.fovDeg * (prevPinchDist / dist)));
        fovSlider.value = String(state.fovDeg);
        fovVal.textContent = `${state.fovDeg.toFixed(1)}°`;
      }
      prevPinchDist = dist;
    }
  });
  canvas.addEventListener('pointerup', (e) => {
    const wasSingleTap = activePointers.size === 1 && movedDist < 5;
    activePointers.delete(e.pointerId);
    if (activePointers.size < 2) prevPinchDist = null;
    try { canvas.releasePointerCapture(e.pointerId); } catch { /* ignore */ }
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
        let ndcX = 0, ndcY = 0;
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
        const dist = Math.hypot((ndcX * 0.5 + 0.5) * window.innerWidth - e.clientX, (0.5 - ndcY * 0.5) * window.innerHeight - e.clientY);
        if (dist < bestDist) { bestDist = dist; bestTarget = candidate; }
      };
      if (state.showPlanets) for (const p of cachedPlanets) testCandidate(p.ra_hours, p.dec_deg, { label: p.name, subtitle: `行星 · mag ${p.mag.toFixed(1)} · ${p.dist_au.toFixed(2)} AU`, raHours: p.ra_hours, decDeg: p.dec_deg, mag: p.mag });
      if (state.showSatellites) for (const sat of cachedSats) testCandidate(sat.ra_hours, sat.dec_deg, { label: sat.name, subtitle: `衛星 NORAD ${sat.norad_id} · ${sat.alt_km.toFixed(0)} km`, raHours: sat.ra_hours, decDeg: sat.dec_deg, mag: 2.0 });
      for (const s of hygData.namedStars) testCandidate(s.raHours, s.decDeg, { label: s.name, subtitle: `恆星 · mag ${s.mag.toFixed(2)}`, raHours: s.raHours, decDeg: s.decDeg, mag: s.mag });
      if (state.showDso && dsoData) for (const d of dsoData.entries) testCandidate(d.raHours, d.decDeg, { label: d.name !== d.id ? `${d.id} (${d.name})` : d.id, subtitle: `${d.type} · mag ${d.mag.toFixed(1)} · ${d.sizeArcmin.toFixed(0)}'`, raHours: d.raHours, decDeg: d.decDeg, mag: d.mag });
      state.selectedTarget = bestTarget;
      openWin('win-selected', bestTarget !== null);
    }
    persistConfig();
  });
  canvas.addEventListener('wheel', (e) => {
    e.preventDefault();
    const factor = e.deltaY > 0 ? 1.08 : 0.925;
    state.fovDeg = Math.max(0.5, Math.min(160, state.fovDeg * factor));
    fovSlider.value = String(state.fovDeg);
    fovVal.textContent = `${state.fovDeg.toFixed(1)}°`;
    persistConfig();
  }, { passive: false });

  const projectAzAlt = (azDeg: number, altDeg: number, view: Float32Array, proj: Float32Array, activeProj: number, stereoScale: number, aspect: number) => {
    const w = horizontalToCartesian(azDeg, altDeg, 75000);
    const vx = view[0] * w.x + view[4] * w.y + view[8] * w.z;
    const vy = view[1] * w.x + view[5] * w.y + view[9] * w.z;
    const vz = view[2] * w.x + view[6] * w.y + view[10] * w.z;
    let ndcX = 0, ndcY = 0;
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
    return { x: (ndcX * 0.5 + 0.5) * window.innerWidth, y: (0.5 - ndcY * 0.5) * window.innerHeight };
  };

  let prevTime = performance.now();
  let lastHudUpdate = 0;

  const frame = (now: number) => {
    const dt = Math.min(0.1, (now - prevTime) / 1000);
    prevTime = now;
    if (state.timeSpeed !== 0) state.simUtcMs += dt * state.timeSpeed * 1000;

    const utc = msToUtcDateTime(state.simUtcMs);
    const jd = core.compute_julian_date(utc);
    const lstDeg = core.compute_lst_deg(jd, state.location.lonDeg);
    const obs = { latitude_deg: state.location.latDeg, longitude_deg: state.location.lonDeg, elevation_m: state.elevM };
    const sunEq = core.compute_sun_equatorial(jd);
    const sunHz = core.equatorial_to_horizontal(sunEq, obs, utc);
    const moon = core.compute_moon_state(jd);
    const moonHz = core.equatorial_to_horizontal(moon.eq, obs, utc);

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
        pBuf[out + 3] = p.r; pBuf[out + 4] = p.g; pBuf[out + 5] = p.b;
        pBuf[out + 6] = p.mag;
        pBuf[out + 7] = p.type === 'Moon' ? 3.2 : Math.max(4.5, Math.min(11, 8.5 - p.mag * 0.7));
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

    let activeWf: WeatherForecast = {
      location_name: state.location.label, timestamp_iso8601: '', year: utc.year, month: utc.month, day: utc.day, hour: utc.hour,
      cloud_cover_pct: state.manualCloudPct, cloud_low_pct: state.manualCloudPct * 0.45, cloud_mid_pct: state.manualCloudPct * 0.35, cloud_high_pct: state.manualCloudPct * 0.2,
      visibility_km: 30, humidity_pct: 55, temperature_c: 8, dew_point_c: 1,
    };
    let weatherMode = core.WeatherSourceMode.ManualOrDefault;
    if (state.autoWeatherClouds && hourlyWeather.length > 0) {
      let bestWf = hourlyWeather[0], bestDiff = Infinity;
      for (const wf of hourlyWeather) {
        const diff = Math.abs(Date.UTC(wf.year, wf.month - 1, wf.day, wf.hour, 0, 0) - state.simUtcMs);
        if (diff < bestDiff) { bestDiff = diff; bestWf = wf; }
      }
      if (bestDiff <= 3 * 3600 * 1000) { activeWf = bestWf; weatherMode = core.WeatherSourceMode.ShortTermForecast; }
    }
    if (state.autoWeatherClouds && weatherMode === core.WeatherSourceMode.ManualOrDefault && monthlyStats.length === 12) {
      const ms = monthlyStats[Math.max(0, Math.min(11, utc.month - 1))];
      activeWf.cloud_cover_pct = ms.avg_night_cloud_pct;
      activeWf.cloud_low_pct = ms.avg_night_cloud_pct * 0.45;
      activeWf.cloud_mid_pct = ms.avg_night_cloud_pct * 0.35;
      activeWf.cloud_high_pct = ms.avg_night_cloud_pct * 0.2;
      activeWf.humidity_pct = ms.avg_humidity_pct;
      activeWf.temperature_c = ms.avg_temp_c;
      weatherMode = core.WeatherSourceMode.LongTermClimatology;
    }

    const clarity = core.compute_stargazing_clarity(activeWf);
    const sgEval = core.evaluate_stargazing_condition(activeWf, weatherMode, sunHz.altitude_deg, moonHz.altitude_deg, moon.illumination);

    let selectedAzAlt: { azDeg: number; altDeg: number } | null = null;
    if (state.selectedTarget) {
      const hz = core.equatorial_to_horizontal({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, utc);
      selectedAzAlt = { azDeg: hz.azimuth_deg, altDeg: hz.altitude_deg };
      if (state.lockTarget || (state.cameraFollowFrame && state.frameTrackTarget)) {
        state.yawDeg = hz.azimuth_deg;
        state.pitchDeg = Math.max(-85, Math.min(85, hz.altitude_deg));
      }
    }

    if (state.showStarTrail) {
      const trailEq = state.selectedTarget
        ? { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }
        : core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
      const steps = 20;
      const verts: number[] = [];
      for (let i = 0; i < steps; i++) {
        const u0 = msToUtcDateTime(state.simUtcMs + (i / steps) * state.trailExposureMin * 60000);
        const u1 = msToUtcDateTime(state.simUtcMs + ((i + 1) / steps) * state.trailExposureMin * 60000);
        const h0 = core.equatorial_to_horizontal(trailEq, obs, u0);
        const h1 = core.equatorial_to_horizontal(trailEq, obs, u1);
        const p0 = horizontalToCartesian(h0.azimuth_deg, h0.altitude_deg, 74500);
        const p1 = horizontalToCartesian(h1.azimuth_deg, h1.altitude_deg, 74500);
        verts.push(p0.x, p0.y, p0.z, 1, 0.72, 0.28, 0.9, p1.x, p1.y, p1.z, 1, 0.72, 0.28, 0.9);
      }
      renderer.uploadStarTrail(new Float32Array(verts));
    } else {
      renderer.uploadStarTrail(new Float32Array(0));
    }

    const ovVerts: number[] = [];
    const pushSeg = (az0: number, alt0: number, az1: number, alt1: number, r: number, g: number, b: number, a: number) => {
      const p0 = horizontalToCartesian(az0, alt0, 74200);
      const p1 = horizontalToCartesian(az1, alt1, 74200);
      ovVerts.push(p0.x, p0.y, p0.z, r, g, b, a, p1.x, p1.y, p1.z, r, g, b, a);
    };
    const drawSkyEllipse = (raH: number, decD: number, majRadDeg: number, minRadDeg: number, paDeg: number, segs: number, r: number, g: number, b: number, a: number) => {
      const cosDec = Math.max(0.05, Math.cos((decD * Math.PI) / 180));
      const pa = (paDeg * Math.PI) / 180;
      const cosPa = Math.cos(pa), sinPa = Math.sin(pa);
      let prevHz: { azimuth_deg: number; altitude_deg: number } | null = null;
      for (let i = 0; i <= segs; i++) {
        const th = (i / segs) * Math.PI * 2;
        const lx = minRadDeg * Math.cos(th), ly = majRadDeg * Math.sin(th);
        const hz = core.equatorial_to_horizontal({ ra_hours: raH + (ly * sinPa + lx * cosPa) / cosDec / 15, dec_deg: decD + (ly * cosPa - lx * sinPa) }, obs, utc);
        if (prevHz && hz.altitude_deg > -5 && prevHz.altitude_deg > -5) pushSeg(prevHz.azimuth_deg, prevHz.altitude_deg, hz.azimuth_deg, hz.altitude_deg, r, g, b, a);
        prevHz = hz;
      }
    };
    if (state.showMoonOrbit) {
      let prevMoonHz: { azimuth_deg: number; altitude_deg: number } | null = null;
      for (let h = -12; h <= 12; h++) {
        const u = msToUtcDateTime(state.simUtcMs + h * 3600000);
        const mHz = core.equatorial_to_horizontal(core.compute_moon_state(core.compute_julian_date(u)).eq, obs, u);
        if (prevMoonHz && (mHz.altitude_deg > -5 || prevMoonHz.altitude_deg > -5)) pushSeg(prevMoonHz.azimuth_deg, prevMoonHz.altitude_deg, mHz.azimuth_deg, mHz.altitude_deg, 0.78, 0.85, 0.98, 0.45);
        prevMoonHz = mHz;
      }
    }
    if (state.showDso && dsoData && state.fovDeg <= 45) {
      let drawn = 0;
      for (const d of dsoData.entries) {
        if (d.sizeArcmin < 8 && (!state.selectedTarget || !state.selectedTarget.label.includes(d.id))) continue;
        const hz = core.equatorial_to_horizontal({ ra_hours: d.raHours, dec_deg: d.decDeg }, obs, utc);
        if (hz.altitude_deg < -2) continue;
        const isGal = d.type.includes('Gal');
        drawSkyEllipse(d.raHours, d.decDeg, Math.max(0.04, (d.sizeArcmin / 60) * 0.5), Math.max(0.025, (d.minAxArcmin / 60) * 0.5), d.posAngDeg, 20, isGal ? 0.96 : 0.42, isGal ? 0.72 : 0.88, isGal ? 0.45 : 0.95, 0.7);
        if (++drawn >= 120) break;
      }
    }
    if (state.showPlanets && state.fovDeg <= 22) {
      for (const p of cachedPlanets) {
        if (p.type !== 'Planet') continue;
        const angRadDeg = Math.max(0.012, (p.radius_km / Math.max(1, p.dist_au * 149597870.7)) * (180 / Math.PI));
        drawSkyEllipse(p.ra_hours, p.dec_deg, angRadDeg, angRadDeg, 0, 24, p.r, p.g, p.b, 0.88);
        if (p.has_rings) drawSkyEllipse(p.ra_hours, p.dec_deg, angRadDeg * 2.25, angRadDeg * 0.85, 22, 28, 0.95, 0.86, 0.65, 0.8);
      }
    }
    renderer.uploadOverlayLines(new Float32Array(ovVerts));

    renderer.render({
      yawDeg: state.yawDeg, pitchDeg: state.pitchDeg, fovDeg: state.fovDeg, projMode: state.projMode,
      lstDeg, latDeg: state.location.latDeg, sunAzDeg: sunHz.azimuth_deg, sunAltDeg: sunHz.altitude_deg,
      moonAzDeg: moonHz.azimuth_deg, moonAltDeg: moonHz.altitude_deg, moonIllum: moon.illumination,
      nelmLimit: state.nelmLimit, clarity, showGrid: state.showGrid, showEqGrid: state.showEqGrid,
      showHorizonLine: state.showHorizonLine, showTerrain: state.showTerrain,
      terrainShadeMode: state.terrainShadeMode, terrainWireframe: state.terrainWireframe,
      seaLevelMode: state.seaLevelMode, pureSkyMode: state.pureSkyMode, showContours: state.showContours,
      enableFog: state.enableFog, showStars: state.showStars, showMilkyWay: state.showMilkyWay,
      autoTwilight: state.autoTwilight, showConstellations: state.showConstellations, showDso: state.showDso,
      showPlanets: state.showPlanets, showSatellites: state.showSatellites, showClouds: state.showClouds,
      showCustomPlate: state.showCustomPlate, customPlateAlpha: state.customPlateAlpha,
      customPlateAdditive: state.customPlateAdditive, cloudLow: activeWf.cloud_low_pct / 100,
      cloudMid: activeWf.cloud_mid_pct / 100, cloudHigh: activeWf.cloud_high_pct / 100,
      timeSec: now / 1000, selectedStarAzAlt: selectedAzAlt,
    });

    const aspect = window.innerWidth / Math.max(1, window.innerHeight);
    const activeProj = state.projMode === 2 ? (state.fovDeg >= 80 ? 0 : 1) : state.projMode;
    const stereoScale = 1.0 / Math.max(0.15, Math.tan((state.fovDeg * Math.PI) / 180 * 0.25));
    const lookDir = horizontalToCartesian(state.yawDeg, state.pitchDeg, 1);
    const view = makeLookAt({ x: 0, y: 0, z: 0 }, lookDir, { x: 0, y: 1, z: 0 });
    const proj = makePerspective(state.fovDeg, aspect, 1.0, 200000.0);

    for (const c of cardinalEls) {
      const pos = projectAzAlt(c.az, 1.5, view, proj, activeProj, stereoScale, aspect);
      c.el.style.display = pos ? 'block' : 'none';
      if (pos) { c.el.style.left = `${pos.x}px`; c.el.style.top = `${pos.y}px`; }
    }
    for (const t of azTickEls) {
      const pos = state.showAzTicks ? projectAzAlt(t.az, 0.5, view, proj, activeProj, stereoScale, aspect) : null;
      t.el.style.display = pos ? 'block' : 'none';
      if (pos) { t.el.style.left = `${pos.x}px`; t.el.style.top = `${pos.y}px`; }
    }

    // Per-frame sky labels
    let lblIdx = 0;
    const placed: Array<{ x: number; y: number }> = [];
    const tryPlaceLabel = (text: string, cls: string, az: number, alt: number) => {
      if (!state.showLabels || lblIdx >= MAX_SKY_LABELS || alt < 0) return;
      if (state.hideOccludedStars && !state.pureSkyMode && horizonProfile) {
        if (alt < core.query_horizon_altitude(horizonProfile, az)) return;
      }
      const pos = projectAzAlt(az, alt, view, proj, activeProj, stereoScale, aspect);
      if (!pos) return;
      for (const p of placed) if (Math.abs(p.x - pos.x) < 68 && Math.abs(p.y - pos.y) < 18) return;
      placed.push(pos);
      const el = skyLabelEls[lblIdx++];
      el.className = `sky-label ${cls}`;
      el.textContent = text;
      el.style.left = `${pos.x}px`;
      el.style.top = `${pos.y}px`;
      el.style.display = 'block';
    };

    const effSunAlt = state.autoTwilight ? sunHz.altitude_deg : -25;
    if (state.showLabels) {
      if (state.showPlanets && effSunAlt < 10) {
        for (const p of cachedPlanets) {
          if (p.type === 'Moon' && state.fovDeg > 10) continue;
          const hz = core.equatorial_to_horizontal({ ra_hours: p.ra_hours, dec_deg: p.dec_deg }, obs, utc);
          tryPlaceLabel(p.name, 'planet', hz.azimuth_deg, hz.altitude_deg);
        }
      }
      if (state.showSatellites && effSunAlt < -4) {
        for (const sat of cachedSats) if (sat.sunlit && sat.alt_deg > 5) tryPlaceLabel(sat.name, 'sat', sat.az_deg, sat.alt_deg);
      }
      if (hygData && effSunAlt < 2) {
        for (const s of hygData.namedStars) {
          if (s.mag > 2.2) break;
          const hz = core.equatorial_to_horizontal({ ra_hours: s.raHours, dec_deg: s.decDeg }, obs, utc);
          tryPlaceLabel(s.name, '', hz.azimuth_deg, hz.altitude_deg);
        }
      }
      if (state.showDsoLabels && state.showDso && dsoData && effSunAlt < 0 && state.fovDeg <= 45) {
        for (const d of dsoData.entries) {
          if (d.mag > 7.5 && d.sizeArcmin < 25) continue;
          const hz = core.equatorial_to_horizontal({ ra_hours: d.raHours, dec_deg: d.decDeg }, obs, utc);
          tryPlaceLabel(d.id, 'dso', hz.azimuth_deg, hz.altitude_deg);
        }
      }
    }
    for (let i = lblIdx; i < MAX_SKY_LABELS; i++) skyLabelEls[i].style.display = 'none';

    const camSetup = { sensor: SENSOR_PRESETS[state.sensorIdx], focal_length_mm: state.focalLengthMm, aperture_f_stop: state.apertureFStop, roll_deg: 0, portrait: state.cameraPortrait };
    const fovRes = core.compute_camera_fov(camSetup);
    const centerEq = state.selectedTarget
      ? { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }
      : core.horizontal_to_equatorial({ azimuth_deg: state.yawDeg, altitude_deg: state.pitchDeg }, obs, utc);
    const ha = core.compute_hour_angle_hours(centerEq, obs, utc);
    const paQ = core.compute_parallactic_angle_deg(centerEq, obs, utc);

    if (state.showCameraFrame) {
      const halfFovRad = (state.fovDeg * Math.PI) / 360;
      const halfCamVRad = (fovRes.vfov_deg * Math.PI) / 360;
      const halfCamHRad = (fovRes.hfov_deg * Math.PI) / 360;
      const frameH = activeProj === 0 ? (Math.tan(halfCamVRad * 0.5) / Math.max(0.05, Math.tan(halfFovRad * 0.5))) * window.innerHeight : (Math.tan(halfCamVRad) / Math.max(0.05, Math.tan(halfFovRad))) * window.innerHeight;
      const frameW = activeProj === 0 ? (Math.tan(halfCamHRad * 0.5) / Math.max(0.05, Math.tan(halfFovRad * 0.5))) * window.innerHeight : (Math.tan(halfCamHRad) / Math.max(0.05, Math.tan(halfFovRad))) * window.innerHeight;
      const rollDeg = state.mountMode === 2 ? paQ + state.eqPaDeg : state.cameraRollDeg;
      let frameX = window.innerWidth * 0.5, frameY = window.innerHeight * 0.5;
      if (state.frameTrackTarget && selectedAzAlt) {
        const p = projectAzAlt(selectedAzAlt.azDeg, selectedAzAlt.altDeg, view, proj, activeProj, stereoScale, aspect);
        if (p) { frameX = p.x; frameY = p.y; }
      }
      camFrameEl.style.display = 'block';
      camFrameEl.style.left = `${frameX}px`;
      camFrameEl.style.top = `${frameY}px`;
      camFrameEl.style.width = `${Math.max(12, frameW)}px`;
      camFrameEl.style.height = `${Math.max(8, frameH)}px`;
      camFrameEl.style.transform = `translate(-50%, -50%) rotate(${rollDeg.toFixed(1)}deg)`;
      thirdsEl.style.display = state.showThirdsGrid ? 'block' : 'none';
      const mountLbl = state.mountMode === 2 ? `赤道儀 PA ${state.eqPaDeg.toFixed(0)}°` : state.mountMode === 1 ? `經緯儀 q ${paQ.toFixed(1)}°` : '固定腳架';
      camFrameLabel.textContent = `${SENSOR_PRESETS[state.sensorIdx].name} ${state.focalLengthMm}mm f/${state.apertureFStop.toFixed(1)} · ${mountLbl}`;
    } else {
      camFrameEl.style.display = 'none';
    }

    if (now - lastHudUpdate > 200) {
      lastHudUpdate = now;
      if (state.timeSpeed !== 0) syncTimeInput();

      statusPill.innerHTML =
        `<strong>${state.location.label}</strong> · ${formatLocalDisplay(state.simUtcMs, state.location.tzOffsetHours)}<br>` +
        `視角 Az ${state.yawDeg.toFixed(1)}° / Alt ${state.pitchDeg.toFixed(1)}° · 太陽 ${sunHz.altitude_deg.toFixed(1)}° · 月相 ${(moon.illumination * 100).toFixed(0)}% · 星表 ${hygData?.count.toLocaleString() ?? 0} 顆`;

      const panelSummary = document.getElementById('panel-summary');
      if (panelSummary) {
        const twLbl = sunHz.altitude_deg >= 0 ? '日間' : sunHz.altitude_deg >= -6 ? '民用曙暮光' : sunHz.altitude_deg >= -12 ? '航海曙暮光' : sunHz.altitude_deg >= -18 ? '天文曙暮光' : '天文黑夜';
        panelSummary.innerHTML =
          `當地 ${formatLocalDisplay(state.simUtcMs, state.location.tzOffsetHours).slice(0, 16)} | ${twLbl} | 太陽 ${sunHz.altitude_deg >= 0 ? '+' : ''}${sunHz.altitude_deg.toFixed(1)}° | 月相 ${(moon.illumination * 100).toFixed(0)}%<br>` +
          `視線 Az ${state.yawDeg.toFixed(1)}° Alt ${state.pitchDeg >= 0 ? '+' : ''}${state.pitchDeg.toFixed(1)}° | RA ${centerEq.ra_hours.toFixed(2)}h Dec ${centerEq.dec_deg >= 0 ? '+' : ''}${centerEq.dec_deg.toFixed(1)}°`;
      }
      const utcLine = document.getElementById('utc-line');
      if (utcLine) {
        const pad = (n: number) => String(n).padStart(2, '0');
        const sign = state.location.tzOffsetHours >= 0 ? `+${state.location.tzOffsetHours.toFixed(1)}` : state.location.tzOffsetHours.toFixed(1);
        utcLine.textContent = `UTC: ${utc.year}-${pad(utc.month)}-${pad(utc.day)} ${pad(utc.hour)}:${pad(utc.minute)} (時區 UTC${sign})`;
      }

      const modeLabel = weatherMode === core.WeatherSourceMode.ShortTermForecast ? '短期預報' : weatherMode === core.WeatherSourceMode.LongTermClimatology ? '多年歷史氣候' : '手動/預設';
      const climateBars =
        monthlyStats.length === 12
          ? `<div style="margin-top:4px;display:flex;align-items:flex-end;gap:2px;height:18px;" title="點擊月份可切換至該月查看氣候">${monthlyStats
              .map((ms) => {
                const h = Math.max(2, Math.round((ms.clear_night_prob_pct / 100) * 18));
                const active = ms.month === utc.month ? '#ffd088' : '#56c2ff';
                return `<span data-clim-month="${ms.month}" title="${ms.month}月: 晴夜${ms.clear_night_prob_pct.toFixed(0)}%" style="flex:1;height:${h}px;background:${active};cursor:pointer;"></span>`;
              })
              .join('')}</div>`
          : '';
      const weatherHtml =
        `來源：<strong>${modeLabel}</strong> · 總雲量 ${activeWf.cloud_cover_pct.toFixed(0)}%（低 ${activeWf.cloud_low_pct.toFixed(0)}% / 中 ${activeWf.cloud_mid_pct.toFixed(0)}% / 高 ${activeWf.cloud_high_pct.toFixed(0)}%）<br>` +
        `綜合觀星評分：<strong>${sgEval.overall_score_100.toFixed(0)} / 100</strong>` +
        (sgEval.fog_dew_risk ? ` · <span class="badge-warn">起霧/結露風險</span>` : '') +
        climateBars;
      weatherBox.innerHTML = weatherHtml;
      const weatherWinBox = document.getElementById('weather-win-box');
      if (weatherWinBox) weatherWinBox.innerHTML = weatherHtml;
      weatherBox.querySelectorAll<HTMLSpanElement>('[data-clim-month]').forEach((el) => {
        el.addEventListener('click', () => {
          const m = Number(el.dataset.climMonth ?? 1);
          const d = new Date(state.simUtcMs);
          d.setUTCMonth(m - 1);
          state.simUtcMs = d.getTime();
          syncTimeInput();
        });
      });

      const expRes = core.compute_exposure_recommendation(camSetup, state.selectedTarget?.decDeg ?? 0);
      photoBox.innerHTML =
        `視場：${fovRes.hfov_deg.toFixed(1)}° × ${fovRes.vfov_deg.toFixed(1)}°（${fovRes.pixel_scale_arcsec_px.toFixed(1)}"/px）<br>` +
        `NPF 安全快門：<strong>${expRes.npf_pinpoint_sec.toFixed(1)}s</strong>（500法則 ${expRes.rule500_sec.toFixed(1)}s）<br>` +
        `時角 HA ${ha >= 0 ? '+' : ''}${ha.toFixed(2)}h · 視差傾角 q ${paQ.toFixed(1)}°`;

      if (state.selectedTarget && selectedAzAlt) {
        const horAlt = state.pureSkyMode || !horizonProfile ? -90 : core.query_horizon_altitude(horizonProfile, selectedAzAlt.azDeg);
        const occluded = !state.pureSkyMode && selectedAzAlt.altDeg < horAlt;
        let windowInfo = '';
        let plannerTabHtml = '';
        if (horizonProfile) {
          const win = core.scan_nightly_window({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, horizonProfile, state.pureSkyMode || state.seaLevelMode, utc, 12, state.plannerMinAltDeg);
          lastBestUtc = win.best_utc;
          const bars12 = win.slots.map((sl) => `<span style="display:inline-block;width:2px;height:${Math.max(2, Math.min(18, Math.round((Math.max(0, sl.target_alt_deg) / 90) * 18)))}px;background:${sl.ideal_dark ? '#6ce59c' : sl.shootable ? '#56c2ff' : '#33415c'};margin-right:1px;"></span>`).join('');
          const days30 = core.scan_multi_night_windows({ ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg }, obs, horizonProfile, state.pureSkyMode || state.seaLevelMode, utc, 30, 12, state.plannerMinAltDeg);
          let bestDay = days30[0];
          for (const d of days30) if (d.score_100 > (bestDay?.score_100 ?? -1)) bestDay = d;
          const bars30 = days30.map((d) => `<span title="${d.night_start_utc.month}/${d.night_start_utc.day}: ${d.score_100.toFixed(0)}分" style="display:inline-block;width:4px;height:${Math.max(2, Math.min(16, Math.round((d.score_100 / 100) * 16)))}px;background:${d.ideal_dark_minutes > 60 ? '#6ce59c' : d.shootable_minutes > 0 ? '#56c2ff' : '#33415c'};margin-right:2px;"></span>`).join('');
          windowInfo =
            `<br>12h 可拍：<strong>${win.total_shootable_minutes} 分</strong>（無月黑夜 ${win.total_ideal_minutes} 分 · 最高 ${win.best_alt_deg.toFixed(0)}°）` +
            `<div style="margin-top:3px;height:18px;display:flex;align-items:flex-end;">${bars12}</div>` +
            `30天最佳：<strong>${bestDay ? `${bestDay.night_start_utc.month}/${bestDay.night_start_utc.day} (${bestDay.score_100.toFixed(0)}分)` : '—'}</strong>` +
            `<div style="margin-top:3px;height:16px;display:flex;align-items:flex-end;">${bars30}</div>`;
          plannerTabHtml =
            state.plannerSubTab === 'tonight'
              ? `<strong>${state.selectedTarget.label}</strong> 今晚 12h 可拍：<strong>${win.total_shootable_minutes} 分</strong>（無月黑夜 ${win.total_ideal_minutes} 分 · 最高仰角 ${win.best_alt_deg.toFixed(1)}°）<div style="margin-top:6px;height:28px;display:flex;align-items:flex-end;">${bars12}</div>`
              : `<strong>${state.selectedTarget.label}</strong> 未來 30 天最佳：<strong>${bestDay ? `${bestDay.night_start_utc.month}/${bestDay.night_start_utc.day} (${bestDay.score_100.toFixed(0)}分)` : '—'}</strong><div style="margin-top:6px;height:24px;display:flex;align-items:flex-end;">${bars30}</div>`;
        }
        targetBox.innerHTML =
          `<strong>${state.selectedTarget.label}</strong> · ${state.selectedTarget.subtitle}<br>` +
          `Az ${selectedAzAlt.azDeg.toFixed(2)}° / Alt ${selectedAzAlt.altDeg.toFixed(2)}°` +
          (state.pureSkyMode ? ` · <span class="badge-ok">純天球無遮蔽</span>` : ` · 遮蔽 ${horAlt.toFixed(1)}° → ` + (occluded ? `<span class="badge-warn">已被地形遮蔽</span>` : `<span class="badge-ok">可見 (+${(selectedAzAlt.altDeg - horAlt).toFixed(1)}°)</span>`)) +
          windowInfo;
        const plannerWinBox = document.getElementById('planner-win-box');
        if (plannerWinBox && plannerTabHtml) plannerWinBox.innerHTML = plannerTabHtml;
      }
    }

    requestAnimationFrame(frame);
  };

  requestAnimationFrame(frame);
}

bootstrap().catch((err) => {
  const pill = document.getElementById('status-pill');
  const msg = err instanceof Error ? err.message : String(err);
  if (pill) pill.innerHTML = `<span class="badge-warn">載入失敗：</span>${msg}`;
  console.error('Astrographer-sim bootstrap failed:', err);
});
