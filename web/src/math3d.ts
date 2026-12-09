export interface Vec3 {
  x: number;
  y: number;
  z: number;
}

const DEG_TO_RAD = Math.PI / 180;

export function normalizeVec3(v: Vec3): Vec3 {
  const len = Math.hypot(v.x, v.y, v.z);
  if (len < 1e-6) return { x: 0, y: 0, z: 0 };
  return { x: v.x / len, y: v.y / len, z: v.z / len };
}

export function crossVec3(a: Vec3, b: Vec3): Vec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

export function dotVec3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

export function horizontalToCartesian(azDeg: number, altDeg: number, radius = 1): Vec3 {
  const az = azDeg * DEG_TO_RAD;
  const alt = altDeg * DEG_TO_RAD;
  const cosAlt = Math.cos(alt);
  return {
    x: radius * cosAlt * Math.sin(az),
    y: radius * Math.sin(alt),
    z: -radius * cosAlt * Math.cos(az),
  };
}

export function makePerspective(fovYDeg: number, aspect: number, zNear: number, zFar: number): Float32Array {
  const tanHalf = Math.tan((fovYDeg * DEG_TO_RAD) * 0.5);
  const res = new Float32Array(16);
  res[0] = 1 / (aspect * tanHalf);
  res[5] = 1 / tanHalf;
  res[10] = -(zFar + zNear) / (zFar - zNear);
  res[11] = -1;
  res[14] = -(2 * zFar * zNear) / (zFar - zNear);
  return res;
}

export function makeLookAt(eye: Vec3, center: Vec3, up: Vec3): Float32Array {
  const f = normalizeVec3({ x: center.x - eye.x, y: center.y - eye.y, z: center.z - eye.z });
  const s = normalizeVec3(crossVec3(f, up));
  const u = crossVec3(s, f);

  const res = new Float32Array(16);
  res[0] = s.x;
  res[4] = s.y;
  res[8] = s.z;
  res[12] = -dotVec3(s, eye);

  res[1] = u.x;
  res[5] = u.y;
  res[9] = u.z;
  res[13] = -dotVec3(u, eye);

  res[2] = -f.x;
  res[6] = -f.y;
  res[10] = -f.z;
  res[14] = dotVec3(f, eye);

  res[15] = 1;
  return res;
}

/**
 * 建置從 J2000 赤道直角座標 (cosDec*cosRA, cosDec*sinRA, sinDec)
 * 轉換至地平右手座標 (+X=East, +Y=Up, -Z=North) 的 3x3 Column-major 矩陣
 */
export function buildEquatorialToHorizontalMat3(lstDeg: number, latDeg: number): Float32Array {
  const lst = lstDeg * DEG_TO_RAD;
  const lat = latDeg * DEG_TO_RAD;
  const sinL = Math.sin(lst);
  const cosL = Math.cos(lst);
  const sinP = Math.sin(lat);
  const cosP = Math.cos(lat);

  // Column 0 (x_eq = cosDec*cosRA)
  const m00 = -sinL;
  const m10 = cosP * cosL;
  const m20 = sinP * cosL;

  // Column 1 (y_eq = cosDec*sinRA)
  const m01 = cosL;
  const m11 = cosP * sinL;
  const m21 = sinP * sinL;

  // Column 2 (z_eq = sinDec)
  const m02 = 0;
  const m12 = sinP;
  const m22 = -cosP;

  return new Float32Array([m00, m10, m20, m01, m11, m21, m02, m12, m22]);
}

export function bvToRgb(bv: number): [number, number, number] {
  const t = Math.max(-0.4, Math.min(2.0, bv));
  if (t < 0.0) {
    const k = (t + 0.4) / 0.4;
    return [0.62 + 0.35 * k, 0.76 + 0.22 * k, 1.0];
  }
  if (t < 0.4) {
    const k = t / 0.4;
    return [0.97 + 0.03 * k, 0.98 - 0.02 * k, 1.0 - 0.06 * k];
  }
  if (t < 1.1) {
    const k = (t - 0.4) / 0.7;
    return [1.0, 0.96 - 0.18 * k, 0.94 - 0.36 * k];
  }
  const k = (t - 1.1) / 0.9;
  return [1.0, 0.78 - 0.24 * k, 0.58 - 0.28 * k];
}
