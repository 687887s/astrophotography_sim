export interface UtcDateTime {
  year: number;
  month: number;
  day: number;
  hour: number;
  minute: number;
  second: number;
}

export interface GeoLocation {
  latitude_deg: number;
  longitude_deg: number;
  elevation_m: number;
}

export interface EquatorialCoord {
  ra_hours: number;
  dec_deg: number;
}

export interface HorizontalCoord {
  azimuth_deg: number;
  altitude_deg: number;
}

export interface MoonState {
  eq: EquatorialCoord;
  illumination: number;
  phase_angle_deg: number;
}

export interface HorizonConfig {
  azimuth_step_deg: number;
  max_distance_m: number;
  ray_step_m: number;
  observer_height_m: number;
  enable_earth_curvature: boolean;
  enable_refraction: boolean;
  sea_level_mode: boolean;
}

export interface WeatherForecast {
  location_name: string;
  timestamp_iso8601: string;
  year: number;
  month: number;
  day: number;
  hour: number;
  cloud_cover_pct: number;
  cloud_low_pct: number;
  cloud_mid_pct: number;
  cloud_high_pct: number;
  visibility_km: number;
  humidity_pct: number;
  temperature_c: number;
  dew_point_c: number;
}

export interface StargazingEvaluation {
  overall_score_100: number;
  weather_score_100: number;
  dark_sky_score_100: number;
  fog_dew_risk: boolean;
  mode: unknown;
}

export interface SensorSpec {
  name: string;
  width_mm: number;
  height_mm: number;
  pixel_pitch_um: number;
}

export interface CameraSetup {
  sensor: SensorSpec;
  focal_length_mm: number;
  aperture_f_stop: number;
  roll_deg: number;
  portrait: boolean;
}

export interface CameraFovResult {
  hfov_deg: number;
  vfov_deg: number;
  dfov_deg: number;
  pixel_scale_arcsec_px: number;
  crop_factor: number;
}

export interface ExposureRecommendation {
  npf_pinpoint_sec: number;
  npf_relaxed_sec: number;
  rule500_sec: number;
}

export interface NightlyWindowSlot {
  target_alt_deg: number;
  horizon_alt_deg: number;
  shootable: boolean;
  ideal_dark: boolean;
}

export interface NightlyWindowSummary {
  has_shootable_window: boolean;
  best_alt_deg: number;
  best_utc: UtcDateTime;
  window_start_utc: UtcDateTime;
  window_end_utc: UtcDateTime;
  total_shootable_minutes: number;
  total_ideal_minutes: number;
  slots: NightlyWindowSlot[];
}

export interface MultiNightDaySummary {
  night_start_utc: UtcDateTime;
  best_utc: UtcDateTime;
  best_alt_deg: number;
  moon_illum_pct: number;
  shootable_minutes: number;
  ideal_dark_minutes: number;
  score_100: number;
}

export interface MonthlyClimateStats {
  month: number;
  avg_night_cloud_pct: number;
  clear_night_prob_pct: number;
  avg_humidity_pct: number;
  avg_temp_c: number;
}

export interface SolarSystemBody {
  id: string;
  name: string;
  type: string;
  ra_hours: number;
  dec_deg: number;
  dist_au: number;
  mag: number;
  r: number;
  g: number;
  b: number;
  radius_km: number;
  has_rings: boolean;
}

export interface SatellitePoint {
  name: string;
  norad_id: number;
  ra_hours: number;
  dec_deg: number;
  az_deg: number;
  alt_deg: number;
  range_km: number;
  alt_km: number;
  sunlit: boolean;
}

export interface BrightStar {
  name: string;
  ra_hours: number;
  dec_deg: number;
  mag: number;
  bv: number;
}

export interface DemMeshData {
  vertexCount: number;
  groundElevM: number;
  minElev: number;
  maxElev: number;
  posElev: Float32Array;
  normals: Float32Array;
  indices: Uint32Array;
}

export interface DemGridHandle {
  readonly width: number;
  readonly height: number;
  readonly origin_lat_deg: number;
  readonly origin_lon_deg: number;
  readonly cell_size_lat_deg: number;
  readonly cell_size_lon_deg: number;
  delete(): void;
}

export interface HorizonProfileHandle {
  readonly azimuth_step_deg: number;
  delete(): void;
}

export interface StarCoreModule {
  WeatherSourceMode: {
    ManualOrDefault: unknown;
    ShortTermForecast: unknown;
    LongTermClimatology: unknown;
  };
  DemGrid: new () => DemGridHandle;
  HorizonProfile: new () => HorizonProfileHandle;

  compute_julian_date(utc: UtcDateTime): number;
  compute_gmst_deg(jd: number): number;
  compute_lst_deg(jd: number, longitude_deg: number): number;
  equatorial_to_horizontal(eq: EquatorialCoord, observer: GeoLocation, utc: UtcDateTime): HorizontalCoord;
  horizontal_to_equatorial(hz: HorizontalCoord, observer: GeoLocation, utc: UtcDateTime): EquatorialCoord;
  compute_sun_equatorial(jd: number): EquatorialCoord;
  compute_moon_state(jd: number): MoonState;
  compute_hour_angle_hours(eq: EquatorialCoord, observer: GeoLocation, utc: UtcDateTime): number;
  compute_parallactic_angle_deg(eq: EquatorialCoord, observer: GeoLocation, utc: UtcDateTime): number;

  load_dem_from_uint8_array(bytes: Uint8Array, outGrid: DemGridHandle): boolean;
  load_dem_from_float32_array(
    width: number,
    height: number,
    originLatDeg: number,
    originLonDeg: number,
    cellSizeLatDeg: number,
    cellSizeLonDeg: number,
    elevations: Float32Array,
    outGrid: DemGridHandle,
  ): boolean;
  create_demo_mountain_dem(centerLat: number, centerLon: number, centerElevM: number, outGrid: DemGridHandle): void;
  sample_dem_elevation(grid: DemGridHandle, latDeg: number, lonDeg: number): { ok: boolean; elevation_m: number };
  compute_horizon_profile(grid: DemGridHandle, observer: GeoLocation, config: HorizonConfig): HorizonProfileHandle;
  query_horizon_altitude(profile: HorizonProfileHandle, azimuthDeg: number): number;
  horizon_profile_altitudes(profile: HorizonProfileHandle): Float64Array;
  set_horizon_profile_altitudes(profile: HorizonProfileHandle, stepDeg: number, altitudes: Float64Array): void;
  build_dem_mesh(
    grid: DemGridHandle,
    observer: GeoLocation,
    eyeHeightM: number,
    clampAboveDem: boolean,
    seaLevelMode: boolean,
    enableCurvature: boolean,
    enableRefraction: boolean,
  ): DemMeshData;

  compute_stargazing_clarity(forecast: WeatherForecast): number;
  evaluate_stargazing_condition(
    weather: WeatherForecast,
    mode: unknown,
    sunAltDeg: number,
    moonAltDeg: number,
    moonIllumination: number,
  ): StargazingEvaluation;

  compute_camera_fov(cam: CameraSetup): CameraFovResult;
  compute_exposure_recommendation(cam: CameraSetup, targetDecDeg: number): ExposureRecommendation;
  scan_nightly_window(
    targetEq: EquatorialCoord,
    obs: GeoLocation,
    horizon: HorizonProfileHandle,
    seaLevelMode: boolean,
    startUtc: UtcDateTime,
    durationHours: number,
    minAltDeg: number,
  ): NightlyWindowSummary;
  scan_multi_night_windows(
    targetEq: EquatorialCoord,
    obs: GeoLocation,
    horizon: HorizonProfileHandle,
    seaLevelMode: boolean,
    firstNightStartUtc: UtcDateTime,
    numDays: number,
    nightDurationHours: number,
    minAltDeg: number,
  ): MultiNightDaySummary[];
  get_bright_stars(): BrightStar[];
  get_constellation_segments(): Float32Array;
  compute_solar_system_bodies(jd: number, includeMoons: boolean): SolarSystemBody[];
  propagate_satellites(
    satBytes: Uint8Array,
    jd: number,
    obs: GeoLocation,
    utc: UtcDateTime,
    sunEq: EquatorialCoord,
  ): SatellitePoint[];
}

export async function loadStarCore(): Promise<StarCoreModule> {
  const wasmUrl = new URL('./wasm/star_core.mjs', document.baseURI).href;
  const mod = (await import(/* @vite-ignore */ wasmUrl)) as {
    default: (opts?: { locateFile?: (path: string) => string }) => Promise<StarCoreModule>;
  };
  return mod.default({
    locateFile: (path: string) => new URL(`./wasm/${path}`, document.baseURI).href,
  });
}
