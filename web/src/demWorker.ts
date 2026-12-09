import type { StarCoreModule } from './starCore';

export interface DemWorkerRequest {
  requestId: number;
  baseUrl: string;
  bytes: Uint8Array;
  customGrid?: {
    width: number;
    height: number;
    originLatDeg: number;
    originLonDeg: number;
    cellSizeLatDeg: number;
    cellSizeLonDeg: number;
    elevations: Float32Array;
  };
  demoMountain?: boolean;
  latDeg: number;
  lonDeg: number;
  defaultElevM: number;
  eyeHeightM: number;
  seaLevelMode: boolean;
  clampAboveDem: boolean;
  enableCurvature: boolean;
  enableRefraction: boolean;
}

export interface DemWorkerResponse {
  requestId: number;
  ok: boolean;
  elevM: number;
  width: number;
  height: number;
  horizonAltitudes: Float64Array;
  mesh: {
    vertexCount: number;
    groundElevM: number;
    minElev: number;
    maxElev: number;
    posElev: Float32Array;
    normals: Float32Array;
    indices: Uint32Array;
  };
  error?: string;
}

let corePromise: Promise<StarCoreModule> | null = null;

function getCore(baseUrl: string): Promise<StarCoreModule> {
  if (!corePromise) {
    const wasmUrl = new URL('./wasm/star_core.mjs', baseUrl).href;
    corePromise = (
      import(/* @vite-ignore */ wasmUrl) as Promise<{
        default: (opts?: { locateFile?: (path: string) => string }) => Promise<StarCoreModule>;
      }>
    ).then((mod) =>
      mod.default({
        locateFile: (path: string) => new URL(`./wasm/${path}`, baseUrl).href,
      }),
    );
  }
  return corePromise;
}

self.onmessage = async (e: MessageEvent<DemWorkerRequest>) => {
  const {
    requestId,
    baseUrl,
    bytes,
    customGrid,
    demoMountain,
    latDeg,
    lonDeg,
    defaultElevM,
    eyeHeightM,
    seaLevelMode,
    clampAboveDem,
    enableCurvature,
    enableRefraction,
  } = e.data;
  try {
    const core = await getCore(baseUrl);
    const grid = new core.DemGrid();
    let ok = false;
    if (!seaLevelMode) {
      if (demoMountain) {
        core.create_demo_mountain_dem(latDeg, lonDeg, defaultElevM, grid);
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
    if (!seaLevelMode && !ok) {
      grid.delete();
      const resp: DemWorkerResponse = {
        requestId,
        ok: false,
        elevM: defaultElevM,
        width: 0,
        height: 0,
        horizonAltitudes: new Float64Array(0),
        mesh: {
          vertexCount: 0,
          groundElevM: defaultElevM,
          minElev: 0,
          maxElev: 0,
          posElev: new Float32Array(0),
          normals: new Float32Array(0),
          indices: new Uint32Array(0),
        },
        error: 'Failed to decode SDEM binary',
      };
      self.postMessage(resp);
      return;
    }

    let elevM = seaLevelMode ? 0 : defaultElevM;
    if (!seaLevelMode) {
      const sample = core.sample_dem_elevation(grid, latDeg, lonDeg);
      if (sample.ok) elevM = clampAboveDem ? Math.max(defaultElevM, sample.elevation_m) : sample.elevation_m;
    }
    const obs = { latitude_deg: latDeg, longitude_deg: lonDeg, elevation_m: elevM };
    const profile = core.compute_horizon_profile(grid, obs, {
      azimuth_step_deg: 1.0,
      max_distance_m: 50000.0,
      ray_step_m: 50.0,
      observer_height_m: eyeHeightM,
      enable_earth_curvature: enableCurvature,
      enable_refraction: enableRefraction,
      sea_level_mode: seaLevelMode,
    });
    const horizonAltitudes = core.horizon_profile_altitudes(profile);
    const mesh = core.build_dem_mesh(
      grid,
      obs,
      eyeHeightM,
      clampAboveDem,
      seaLevelMode,
      enableCurvature,
      enableRefraction,
    );
    const width = grid.width;
    const height = grid.height;

    profile.delete();
    grid.delete();

    const resp: DemWorkerResponse = {
      requestId,
      ok: true,
      elevM,
      width,
      height,
      horizonAltitudes,
      mesh,
    };
    self.postMessage(resp, {
      transfer: [
        horizonAltitudes.buffer,
        mesh.posElev.buffer,
        mesh.normals.buffer,
        mesh.indices.buffer,
      ],
    });
  } catch (err) {
    const resp: DemWorkerResponse = {
      requestId,
      ok: false,
      elevM: defaultElevM,
      width: 0,
      height: 0,
      horizonAltitudes: new Float64Array(0),
      mesh: {
        vertexCount: 0,
        groundElevM: defaultElevM,
        minElev: 0,
        maxElev: 0,
        posElev: new Float32Array(0),
        normals: new Float32Array(0),
        indices: new Uint32Array(0),
      },
      error: err instanceof Error ? err.message : String(err),
    };
    self.postMessage(resp);
  }
};
