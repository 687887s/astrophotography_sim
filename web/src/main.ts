import './style.css';
import {
  fetchStaticBytes,
  fetchWeatherOpenMeteo,
  parseHygBinary,
  PRESET_LOCATIONS,
  type HygCatalogGpuData,
  type NamedStarEntry,
  type PresetLocation,
} from './dataLoader';
import { horizontalToCartesian, makeLookAt, makePerspective } from './math3d';
import { WebGLSkyRenderer } from './renderer';
import {
  loadStarCore,
  type DemGridHandle,
  type HorizonProfileHandle,
  type StarCoreModule,
  type UtcDateTime,
  type WeatherForecast,
} from './starCore';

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
  focalLengthMm: number;
  apertureFStop: number;
  selectedStar: NamedStarEntry | null;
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

  // Default: 2026-07-15 22:30 UTC+8 (14:30 UTC) — summer Milky Way night
  const initialLoc = PRESET_LOCATIONS[0];
  const state: AppState = {
    location: initialLoc,
    elevM: initialLoc.defaultElevM,
    yawDeg: 165,
    pitchDeg: 22,
    fovDeg: 75,
    projMode: 2,
    simUtcMs: Date.UTC(2026, 6, 15, 14, 30, 0),
    timeSpeed: 0,
    nelmLimit: 6.2,
    showGrid: true,
    showHorizonLine: true,
    showTerrain: true,
    showContours: false,
    enableFog: true,
    focalLengthMm: 24,
    apertureFStop: 2.8,
    selectedStar: null,
  };

  // Build UI DOM
  uiRoot.innerHTML = `
    <div class="top-bar">
      <div class="status-pill" id="status-pill">正在載入 <strong>star_core.wasm</strong> 與星表...</div>
      <button class="toggle-btn" id="toggle-panel-btn">隱藏面板</button>
    </div>
    <div class="control-panel" id="control-panel">
      <div>
        <div class="section-title">觀測地點與 DEM 地形</div>
        <div class="field">
          <label>預設暗空站點</label>
          <select id="loc-select">
            ${PRESET_LOCATIONS.map((l) => `<option value="${l.id}">${l.label}</option>`).join('')}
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
          <label><span>FOV 視場角</span><span id="fov-val">75°</span></label>
          <input type="range" id="fov-slider" min="12" max="130" step="1" value="75" />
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
        <div class="info-box" id="photo-box">—</div>
      </div>

      <div>
        <div class="section-title">選定天體（點擊星空）</div>
        <div class="info-box" id="target-box">點擊畫面上的亮星可查詢方位、仰角與是否被山脈遮蔽。</div>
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

  // Load Wasm + HYG stars + initial DEM
  const core: StarCoreModule = await loadStarCore();
  let demGrid: DemGridHandle | null = null;
  let horizonProfile: HorizonProfileHandle | null = null;
  let hygData: HygCatalogGpuData | null = null;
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

  async function loadLocationDem(loc: PresetLocation): Promise<void> {
    locInfo.textContent = `正在載入 ${loc.demFile}...`;
    const bytes = await fetchStaticBytes(`./data/${loc.demFile}`);
    if (demGrid) demGrid.delete();
    if (horizonProfile) horizonProfile.delete();

    demGrid = new core.DemGrid();
    const ok = core.load_dem_from_uint8_array(bytes, demGrid);
    if (!ok) {
      locInfo.textContent = `DEM 載入失敗: ${loc.demFile}`;
      return;
    }

    const sample = core.sample_dem_elevation(demGrid, loc.latDeg, loc.lonDeg);
    state.elevM = sample.ok ? sample.elevation_m : loc.defaultElevM;

    const obs = { latitude_deg: loc.latDeg, longitude_deg: loc.lonDeg, elevation_m: state.elevM };
    horizonProfile = core.compute_horizon_profile(demGrid, obs, {
      azimuth_step_deg: 1.0,
      max_distance_m: 50000.0,
      ray_step_m: 50.0,
      observer_height_m: 1.7,
      enable_earth_curvature: true,
      enable_refraction: true,
      sea_level_mode: false,
    });

    const alts = core.horizon_profile_altitudes(horizonProfile);
    renderer.uploadHorizonProfile(alts, 1.0);

    const mesh = core.build_dem_mesh(demGrid, obs, 1.7, 1);
    renderer.uploadTerrainMesh(mesh);

    locInfo.innerHTML =
      `座標：${loc.latDeg.toFixed(4)}°, ${loc.lonDeg.toFixed(4)}°<br>` +
      `地面高程：<strong>${state.elevM.toFixed(0)} m</strong>（網格 ${demGrid.width}×${demGrid.height}）`;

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

  // Load HYG stars & default DEM in parallel
  const [hygBytes] = await Promise.all([
    fetchStaticBytes('./data/stars_hyg.bin'),
    loadLocationDem(state.location),
  ]);
  hygData = parseHygBinary(hygBytes.buffer as ArrayBuffer);
  renderer.uploadStars(hygData.buffer, hygData.count);

  // Wire UI events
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

  const bindChk = (id: string, key: 'showTerrain' | 'showHorizonLine' | 'showGrid' | 'showContours' | 'enableFog') => {
    const el = document.getElementById(id) as HTMLInputElement;
    el.addEventListener('change', () => {
      state[key] = el.checked;
    });
  };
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

  // Pointer drag + wheel + star picking
  let dragging = false;
  let movedDist = 0;
  let lastX = 0;
  let lastY = 0;

  canvas.addEventListener('pointerdown', (e) => {
    dragging = true;
    movedDist = 0;
    lastX = e.clientX;
    lastY = e.clientY;
    canvas.setPointerCapture(e.pointerId);
  });

  canvas.addEventListener('pointermove', (e) => {
    if (!dragging) return;
    const dx = e.clientX - lastX;
    const dy = e.clientY - lastY;
    movedDist += Math.hypot(dx, dy);
    lastX = e.clientX;
    lastY = e.clientY;

    const sens = (state.fovDeg / 75) * 0.16;
    state.yawDeg = (state.yawDeg - dx * sens + 360) % 360;
    state.pitchDeg = Math.max(-35, Math.min(89, state.pitchDeg + dy * sens));
  });

  canvas.addEventListener('pointerup', (e) => {
    if (!dragging) return;
    dragging = false;
    canvas.releasePointerCapture(e.pointerId);

    if (movedDist < 5 && hygData) {
      // Pick closest bright named star in screen space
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

      let bestStar: NamedStarEntry | null = null;
      let bestDist = 28; // px threshold

      for (const s of hygData.namedStars) {
        const hz = core.equatorial_to_horizontal({ ra_hours: s.raHours, dec_deg: s.decDeg }, obs, utc);
        if (hz.altitude_deg < -5) continue;
        const w = horizontalToCartesian(hz.azimuth_deg, hz.altitude_deg, 80000);
        const vx = view[0] * w.x + view[4] * w.y + view[8] * w.z;
        const vy = view[1] * w.x + view[5] * w.y + view[9] * w.z;
        const vz = view[2] * w.x + view[6] * w.y + view[10] * w.z;

        let ndcX = 0;
        let ndcY = 0;
        if (activeProj === 0) {
          const d = Math.hypot(vx, vy, vz);
          const ux = vx / d;
          const uy = vy / d;
          const uz = vz / d;
          if (uz > 0.95) continue;
          const denom = Math.max(0.05, 1 - uz);
          ndcX = ((ux / denom) * stereoScale) / aspect;
          ndcY = (uy / denom) * stereoScale;
        } else {
          if (vz >= -1) continue;
          const cx = proj[0] * vx;
          const cy = proj[5] * vy;
          const cw = -vz;
          ndcX = cx / cw;
          ndcY = cy / cw;
        }
        const sx = (ndcX * 0.5 + 0.5) * window.innerWidth;
        const sy = (0.5 - ndcY * 0.5) * window.innerHeight;
        const dist = Math.hypot(sx - e.clientX, sy - e.clientY);
        if (dist < bestDist) {
          bestDist = dist;
          bestStar = s;
        }
      }
      state.selectedStar = bestStar;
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
    if (state.selectedStar) {
      const hz = core.equatorial_to_horizontal(
        { ra_hours: state.selectedStar.raHours, dec_deg: state.selectedStar.decDeg },
        obs,
        utc,
      );
      selectedAzAlt = { azDeg: hz.azimuth_deg, altDeg: hz.altitude_deg };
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
      const expRes = core.compute_exposure_recommendation(camSetup, state.selectedStar?.decDeg ?? 0);
      photoBox.innerHTML =
        `視場：${fovRes.hfov_deg.toFixed(1)}° × ${fovRes.vfov_deg.toFixed(1)}°（${fovRes.pixel_scale_arcsec_px.toFixed(1)}"/px）<br>` +
        `NPF 安全快門：<strong>${expRes.npf_pinpoint_sec.toFixed(1)}s</strong>（500法則 ${expRes.rule500_sec.toFixed(1)}s）`;

      if (state.selectedStar && selectedAzAlt) {
        const horAlt = horizonProfile ? core.query_horizon_altitude(horizonProfile, selectedAzAlt.azDeg) : 0;
        const occluded = selectedAzAlt.altDeg < horAlt;
        targetBox.innerHTML =
          `<strong>${state.selectedStar.name}</strong> (mag ${state.selectedStar.mag.toFixed(2)})<br>` +
          `Az ${selectedAzAlt.azDeg.toFixed(2)}° / Alt ${selectedAzAlt.altDeg.toFixed(2)}°<br>` +
          `山脈遮蔽仰角：${horAlt.toFixed(2)}° → ` +
          (occluded ? `<span class="badge-warn">已被地形遮蔽</span>` : `<span class="badge-ok">可見（高於山脊 ${(selectedAzAlt.altDeg - horAlt).toFixed(1)}°）</span>`);
      }
    }

    requestAnimationFrame(frame);
  };

  requestAnimationFrame(frame);
}

void bootstrap();
