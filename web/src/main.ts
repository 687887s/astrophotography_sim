import './style.css';
import {
  fetchStaticBytes,
  fetchWeatherOpenMeteo,
  parseDsoBinary,
  parseHygBinary,
  PRESET_LOCATIONS,
  type DsoCatalogGpuData,
  type HygCatalogGpuData,
  type PresetLocation,
} from './dataLoader';
import { horizontalToCartesian, makeLookAt, makePerspective } from './math3d';
import { WebGLSkyRenderer } from './renderer';
import {
  loadStarCore,
  type HorizonProfileHandle,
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

interface AppState {
  location: PresetLocation;
  elevM: number;
  yawDeg: number;
  pitchDeg: number;
  fovDeg: number;
  projMode: number; // 0: Stereo, 1: Perspective, 2: Auto
  simUtcMs: number;
  timeSpeed: number; // 0, 1, 60, 600, -60
  nelmLimit: number;
  showGrid: boolean;
  showHorizonLine: boolean;
  showTerrain: boolean;
  showContours: boolean;
  enableFog: boolean;
  showConstellations: boolean;
  showDso: boolean;
  showClouds: boolean;
  focalLengthMm: number;
  apertureFStop: number;
  showCameraFrame: boolean;
  lockTarget: boolean;
  selectedTarget: SelectedTarget | null;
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

  // Default: 2026-07-15 22:30 UTC+8 (14:30 UTC) — summer Milky Way night (overrideable via URL)
  const params = new URLSearchParams(window.location.search);
  const urlLoc = PRESET_LOCATIONS.find((l) => l.id === params.get('loc')) ?? PRESET_LOCATIONS[0];
  const parseNum = (k: string, fallback: number) => {
    const v = params.get(k);
    if (v === null) return fallback;
    const n = Number(v);
    return Number.isFinite(n) ? n : fallback;
  };
  const state: AppState = {
    location: urlLoc,
    elevM: urlLoc.defaultElevM,
    yawDeg: parseNum('yaw', 165),
    pitchDeg: parseNum('pitch', 22),
    fovDeg: Math.max(12, Math.min(130, parseNum('fov', 75))),
    projMode: 2,
    simUtcMs: parseNum('t', Date.UTC(2026, 6, 15, 14, 30, 0)),
    timeSpeed: 0,
    nelmLimit: 6.2,
    showGrid: true,
    showHorizonLine: true,
    showTerrain: true,
    showContours: false,
    enableFog: true,
    showConstellations: true,
    showDso: true,
    showClouds: true,
    focalLengthMm: 24,
    apertureFStop: 2.8,
    showCameraFrame: false,
    lockTarget: false,
    selectedTarget: null,
  };

  // Build UI DOM
  uiRoot.innerHTML = `
    <div class="top-bar">
      <div class="status-pill" id="status-pill">正在載入 <strong>star_core.wasm</strong> 與星表...</div>
      <div style="display:flex;gap:8px;">
        <button class="toggle-btn" id="share-btn">複製分享連結</button>
        <button class="toggle-btn" id="toggle-panel-btn">隱藏面板</button>
      </div>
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
        <label class="check-row"><input type="checkbox" id="chk-const" checked /> 星座連線</label>
        <label class="check-row"><input type="checkbox" id="chk-dso" checked /> 深空天體標記 (DSO)</label>
        <label class="check-row"><input type="checkbox" id="chk-clouds" checked /> 即時雲層模擬</label>
        <label class="check-row"><input type="checkbox" id="chk-terrain" checked /> 3D DEM 地形</label>
        <label class="check-row"><input type="checkbox" id="chk-horizon" checked /> 360° 遮蔽地平線</label>
        <label class="check-row"><input type="checkbox" id="chk-grid" checked /> 方位/仰角網格</label>
        <label class="check-row"><input type="checkbox" id="chk-contours" /> 100m 等高線</label>
        <label class="check-row"><input type="checkbox" id="chk-fog" checked /> 大氣距離霧效</label>
      </div>

      <div>
        <div class="section-title">氣象與觀星評估 (Open-Meteo)</div>
        <div class="info-box" id="weather-box">正在查詢即時預報...</div>
      </div>

      <div>
        <div class="section-title">攝影曝光建議 (Full-Frame)</div>
        <div class="field">
          <label><span>焦距 (mm)</span><span id="focal-val">24 mm</span></label>
          <input type="range" id="focal-slider" min="14" max="200" step="1" value="24" />
        </div>
        <label class="check-row"><input type="checkbox" id="chk-cam-frame" /> 顯示相機取景框</label>
        <div class="info-box" id="photo-box">—</div>
      </div>

      <div>
        <div class="section-title">天體搜尋與目標鎖定</div>
        <div class="field">
          <input type="text" id="target-search" placeholder="搜尋亮星或 DSO（如 Sirius, M31, M42）" />
          <div class="search-results" id="search-results" style="display:none;"></div>
        </div>
        <label class="check-row"><input type="checkbox" id="chk-lock-target" /> 鎖定追蹤選定目標</label>
        <div class="info-box" id="target-box">點擊畫面上的亮星或 DSO 可查詢方位、仰角與山脈遮蔽。</div>
      </div>
    </div>
  `;

  // Camera framing overlay
  const camFrameEl = document.createElement('div');
  camFrameEl.className = 'camera-frame';
  const camFrameLabel = document.createElement('div');
  camFrameLabel.className = 'camera-frame-label';
  camFrameEl.appendChild(camFrameLabel);
  hudOverlay.appendChild(camFrameEl);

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

  // Load Wasm + DEM Web Worker + HYG stars
  const core: StarCoreModule = await loadStarCore();
  const demWorker = new Worker(new URL('./demWorker.ts', import.meta.url), { type: 'module' });
  let demReqSeq = 0;
  let horizonProfile: HorizonProfileHandle | null = null;
  let hygData: HygCatalogGpuData | null = null;
  let dsoData: DsoCatalogGpuData | null = null;
  let hourlyWeather: WeatherForecast[] = [];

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

  async function computeDemOnMainThread(loc: PresetLocation, bytes: Uint8Array): Promise<DemWorkerResponse> {
    const grid = new core.DemGrid();
    const ok = core.load_dem_from_uint8_array(bytes, grid);
    if (!ok) {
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
          minElev: 0,
          maxElev: 0,
          posElev: new Float32Array(0),
          normals: new Float32Array(0),
          indices: new Uint32Array(0),
        },
        error: 'Failed to decode SDEM binary',
      };
    }
    const sample = core.sample_dem_elevation(grid, loc.latDeg, loc.lonDeg);
    const elevM = sample.ok ? sample.elevation_m : loc.defaultElevM;
    const obs = { latitude_deg: loc.latDeg, longitude_deg: loc.lonDeg, elevation_m: elevM };
    const profile = core.compute_horizon_profile(grid, obs, {
      azimuth_step_deg: 1.0,
      max_distance_m: 50000.0,
      ray_step_m: 50.0,
      observer_height_m: 1.7,
      enable_earth_curvature: true,
      enable_refraction: true,
      sea_level_mode: false,
    });
    const horizonAltitudes = core.horizon_profile_altitudes(profile);
    const mesh = core.build_dem_mesh(grid, obs, 1.7, 1);
    const width = grid.width;
    const height = grid.height;
    profile.delete();
    grid.delete();
    return { requestId: 0, ok: true, elevM, width, height, horizonAltitudes, mesh };
  }

  async function loadLocationDem(loc: PresetLocation): Promise<void> {
    locInfo.textContent = `正在背景計算 ${loc.demFile}...`;
    const bytes = await fetchStaticBytes(`./data/${loc.demFile}`);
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
          latDeg: loc.latDeg,
          lonDeg: loc.lonDeg,
          defaultElevM: loc.defaultElevM,
        };
        demWorker.postMessage(req);
      });
    } catch {
      workerResult = await computeDemOnMainThread(loc, bytes);
    }

    if (reqId !== demReqSeq) return; // Superseded by newer selection
    if (!workerResult.ok) {
      locInfo.textContent = `DEM 載入失敗: ${workerResult.error ?? loc.demFile}`;
      return;
    }

    state.elevM = workerResult.elevM;
    if (!horizonProfile) {
      horizonProfile = new core.HorizonProfile();
    }
    core.set_horizon_profile_altitudes(horizonProfile, 1.0, workerResult.horizonAltitudes);
    renderer.uploadHorizonProfile(workerResult.horizonAltitudes, 1.0);
    renderer.uploadTerrainMesh(workerResult.mesh);

    locInfo.innerHTML =
      `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>` +
      `地面高程：<strong>${state.elevM.toFixed(0)} m</strong>（網格 ${workerResult.width}×${workerResult.height}）`;

    // Fetch live Open-Meteo weather (non-blocking)
    weatherBox.textContent = '查詢 Open-Meteo 即時雲量中...';
    fetchWeatherOpenMeteo(loc.latDeg, loc.lonDeg, loc.label)
      .then((res) => {
        hourlyWeather = res.hourly;
      })
      .catch(() => {
        hourlyWeather = [];
        weatherBox.textContent = '無法連線 Open-Meteo，使用晴空預設值。';
      });
  }

  // Load HYG stars & DSOs immediately; load DEM asynchronously without blocking starfield
  const [hygBytes, dsoBytes] = await Promise.all([
    fetchStaticBytes('./data/stars_hyg.bin'),
    fetchStaticBytes('./data/dso_openngc.bin'),
  ]);
  hygData = parseHygBinary(hygBytes.buffer as ArrayBuffer);
  renderer.uploadStars(hygData.buffer, hygData.count);
  dsoData = parseDsoBinary(dsoBytes.buffer as ArrayBuffer);
  renderer.uploadDsos(dsoData.buffer, dsoData.count);
  renderer.uploadConstellationLines(core.get_constellation_segments());
  void loadLocationDem(state.location);

  // Wire UI events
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

  const panelEl = document.getElementById('control-panel') as HTMLDivElement;
  const toggleBtn = document.getElementById('toggle-panel-btn') as HTMLButtonElement;
  toggleBtn.addEventListener('click', () => {
    const hidden = panelEl.classList.toggle('hidden');
    toggleBtn.textContent = hidden ? '顯示面板' : '隱藏面板';
  });

  (document.getElementById('loc-select') as HTMLSelectElement).addEventListener('change', (e) => {
    const id = (e.target as HTMLSelectElement).value;
    const found = PRESET_LOCATIONS.find((l) => l.id === id);
    if (found) {
      state.location = found;
      syncTimeInput();
      void loadLocationDem(found);
    }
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
      | 'showConstellations'
      | 'showDso'
      | 'showClouds'
      | 'showTerrain'
      | 'showHorizonLine'
      | 'showGrid'
      | 'showContours'
      | 'enableFog',
  ) => {
    const el = document.getElementById(id) as HTMLInputElement;
    el.addEventListener('change', () => {
      state[key] = el.checked;
    });
  };
  bindChk('chk-const', 'showConstellations');
  bindChk('chk-dso', 'showDso');
  bindChk('chk-clouds', 'showClouds');
  bindChk('chk-terrain', 'showTerrain');
  bindChk('chk-horizon', 'showHorizonLine');
  bindChk('chk-grid', 'showGrid');
  bindChk('chk-contours', 'showContours');
  bindChk('chk-fog', 'enableFog');

  const focalSlider = document.getElementById('focal-slider') as HTMLInputElement;
  const focalVal = document.getElementById('focal-val') as HTMLSpanElement;
  focalSlider.addEventListener('input', () => {
    state.focalLengthMm = Number(focalSlider.value);
    focalVal.textContent = `${state.focalLengthMm} mm`;
  });

  const chkCamFrame = document.getElementById('chk-cam-frame') as HTMLInputElement;
  chkCamFrame.addEventListener('change', () => {
    state.showCameraFrame = chkCamFrame.checked;
  });

  const chkLockTarget = document.getElementById('chk-lock-target') as HTMLInputElement;
  chkLockTarget.addEventListener('change', () => {
    state.lockTarget = chkLockTarget.checked;
  });

  const searchInput = document.getElementById('target-search') as HTMLInputElement;
  const searchResults = document.getElementById('search-results') as HTMLDivElement;
  const focusTarget = (target: SelectedTarget) => {
    state.selectedTarget = target;
    const utc = msToUtcDateTime(state.simUtcMs);
    const obs = {
      latitude_deg: state.location.latDeg,
      longitude_deg: state.location.lonDeg,
      elevation_m: state.elevM,
    };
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
          if (matches.length >= 6) break;
        }
      }
    }
    if (dsoData && matches.length < 10) {
      for (const d of dsoData.entries) {
        if (d.id.toLowerCase().includes(q) || d.name.toLowerCase().includes(q)) {
          matches.push({
            label: d.name !== d.id ? `${d.id} (${d.name})` : d.id,
            subtitle: `${d.type} · mag ${d.mag.toFixed(1)}`,
            raHours: d.raHours,
            decDeg: d.decDeg,
            mag: d.mag,
          });
          if (matches.length >= 10) break;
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
      // Ignore if already released
    }

    if (wasSingleTap && hygData) {
      // Pick closest bright named star or DSO in screen space
      const aspect = window.innerWidth / Math.max(1, window.innerHeight);
      const activeProj = state.projMode === 2 ? (state.fovDeg >= 80 ? 0 : 1) : state.projMode;
      const stereoScale = 1.0 / Math.max(0.15, Math.tan((state.fovDeg * Math.PI) / 180 * 0.25));
      const lookDir = horizontalToCartesian(state.yawDeg, state.pitchDeg, 1);
      const view = makeLookAt({ x: 0, y: 0, z: 0 }, lookDir, { x: 0, y: 1, z: 0 });
      const proj = makePerspective(state.fovDeg, aspect, 5.0, 200000.0);

      const utc = msToUtcDateTime(state.simUtcMs);
      const obs = {
        latitude_deg: state.location.latDeg,
        longitude_deg: state.location.lonDeg,
        elevation_m: state.elevM,
      };

      let bestTarget: SelectedTarget | null = null;
      let bestDist = 28; // px threshold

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
  });

  canvas.addEventListener(
    'wheel',
    (e) => {
      e.preventDefault();
      state.fovDeg = Math.max(12, Math.min(130, state.fovDeg + e.deltaY * 0.05));
      fovSlider.value = String(Math.round(state.fovDeg));
      fovVal.textContent = `${state.fovDeg.toFixed(0)}°`;
    },
    { passive: false },
  );

  // Main render loop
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
    const obs = {
      latitude_deg: state.location.latDeg,
      longitude_deg: state.location.lonDeg,
      elevation_m: state.elevM,
    };

    const sunEq = core.compute_sun_equatorial(jd);
    const sunHz = core.equatorial_to_horizontal(sunEq, obs, utc);
    const moon = core.compute_moon_state(jd);
    const moonHz = core.equatorial_to_horizontal(moon.eq, obs, utc);

    // Match closest Open-Meteo hour or fallback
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
      showHorizonLine: state.showHorizonLine,
      showTerrain: state.showTerrain,
      showContours: state.showContours,
      enableFog: state.enableFog,
      showConstellations: state.showConstellations,
      showDso: state.showDso,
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
    const proj = makePerspective(state.fovDeg, aspect, 5.0, 200000.0);

    for (const c of cardinalEls) {
      const w = horizontalToCartesian(c.az, 1.5, 70000);
      const vx = view[0] * w.x + view[4] * w.y + view[8] * w.z;
      const vy = view[1] * w.x + view[5] * w.y + view[9] * w.z;
      const vz = view[2] * w.x + view[6] * w.y + view[10] * w.z;
      let ndcX = 0;
      let ndcY = 0;
      let visible = true;
      if (activeProj === 0) {
        const d = Math.hypot(vx, vy, vz);
        const uz = vz / d;
        if (uz > 0.92) visible = false;
        const denom = Math.max(0.05, 1 - uz);
        ndcX = ((vx / d / denom) * stereoScale) / aspect;
        ndcY = (vy / d / denom) * stereoScale;
      } else {
        if (vz >= -1) visible = false;
        ndcX = (proj[0] * vx) / -vz;
        ndcY = (proj[5] * vy) / -vz;
      }
      if (!visible || Math.abs(ndcX) > 1.05 || Math.abs(ndcY) > 1.05) {
        c.el.style.display = 'none';
      } else {
        c.el.style.display = 'block';
        c.el.style.left = `${(ndcX * 0.5 + 0.5) * window.innerWidth}px`;
        c.el.style.top = `${(0.5 - ndcY * 0.5) * window.innerHeight}px`;
      }
    }

    // Throttle DOM HUD text updates (~5 Hz)
    if (now - lastHudUpdate > 200) {
      lastHudUpdate = now;
      if (state.timeSpeed !== 0) {
        syncTimeInput();
      }
      statusPill.innerHTML =
        `<strong>${state.location.label}</strong> · ${formatLocalDisplay(state.simUtcMs, state.location.tzOffsetHours)}<br>` +
        `視角 Az ${state.yawDeg.toFixed(1)}° / Alt ${state.pitchDeg.toFixed(1)}° · 太陽 ${sunHz.altitude_deg.toFixed(1)}° · 月相 ${(moon.illumination * 100).toFixed(0)}% · 星表 ${hygData?.count.toLocaleString() ?? 0} 顆`;

      weatherBox.innerHTML =
        `總雲量：<strong>${activeWf.cloud_cover_pct.toFixed(0)}%</strong>（低 ${activeWf.cloud_low_pct.toFixed(0)}% / 中 ${activeWf.cloud_mid_pct.toFixed(0)}% / 高 ${activeWf.cloud_high_pct.toFixed(0)}%）<br>` +
        `綜合觀星評分：<strong>${sgEval.overall_score_100.toFixed(0)} / 100</strong>` +
        (sgEval.fog_dew_risk ? ` · <span class="badge-warn">起霧/結露風險</span>` : '');

      const camSetup = {
        sensor: { name: 'Full-Frame 35mm', width_mm: 36, height_mm: 24, pixel_pitch_um: 5.9 },
        focal_length_mm: state.focalLengthMm,
        aperture_f_stop: state.apertureFStop,
        roll_deg: 0,
        portrait: false,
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
        camFrameEl.style.display = 'block';
        camFrameEl.style.width = `${Math.max(12, frameW)}px`;
        camFrameEl.style.height = `${Math.max(8, frameH)}px`;
        camFrameLabel.textContent = `Full-Frame ${state.focalLengthMm}mm (${fovRes.hfov_deg.toFixed(1)}°×${fovRes.vfov_deg.toFixed(1)}°)`;
      } else {
        camFrameEl.style.display = 'none';
      }

      if (state.selectedTarget && selectedAzAlt) {
        const horAlt = horizonProfile ? core.query_horizon_altitude(horizonProfile, selectedAzAlt.azDeg) : 0;
        const occluded = selectedAzAlt.altDeg < horAlt;
        let windowInfo = '';
        if (horizonProfile) {
          const win = core.scan_nightly_window(
            { ra_hours: state.selectedTarget.raHours, dec_deg: state.selectedTarget.decDeg },
            obs,
            horizonProfile,
            false,
            utc,
            12,
            5.0,
          );
          const bars = win.slots
            .map((sl) => {
              const col = sl.ideal_dark ? '#6ce59c' : sl.shootable ? '#56c2ff' : '#33415c';
              const h = Math.max(2, Math.min(18, Math.round((Math.max(0, sl.target_alt_deg) / 90) * 18)));
              return `<span style="display:inline-block;width:2px;height:${h}px;background:${col};margin-right:1px;vertical-align:bottom;"></span>`;
            })
            .join('');
          windowInfo =
            `<br>未來 12h 可拍：<strong>${win.total_shootable_minutes} 分鐘</strong>（無月黑夜 ${win.total_ideal_minutes} 分 · 最高 ${win.best_alt_deg.toFixed(0)}°）` +
            `<div style="margin-top:4px;height:20px;display:flex;align-items:flex-end;">${bars}</div>`;
        }
        targetBox.innerHTML =
          `<strong>${state.selectedTarget.label}</strong><br>` +
          `${state.selectedTarget.subtitle}<br>` +
          `Az ${selectedAzAlt.azDeg.toFixed(2)}° / Alt ${selectedAzAlt.altDeg.toFixed(2)}° · 遮蔽 ${horAlt.toFixed(1)}° → ` +
          (occluded
            ? `<span class="badge-warn">已被地形遮蔽</span>`
            : `<span class="badge-ok">可見 (+${(selectedAzAlt.altDeg - horAlt).toFixed(1)}°)</span>`) +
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
