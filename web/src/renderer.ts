import {
  BASIC_FRAG,
  BASIC_VERT,
  CLOUD_FRAG,
  CUSTOM_PLATE_FRAG,
  CUSTOM_PLATE_VERT,
  DSO_FRAG,
  EQ_LINE_FRAG,
  EQ_LINE_VERT,
  MOON_DISC_FRAG,
  QUAD_VERT,
  SKY_SCATTER_FRAG,
  STAR_FRAG,
  STAR_VERT,
  TERRAIN_CUBEMAP_BLIT_FRAG,
  TERRAIN_FRAG,
  TERRAIN_VERT,
} from './shaders';
import {
  buildEquatorialToHorizontalMat3,
  horizontalToCartesian,
  makeLookAt,
  makePerspective,
  normalizeVec3,
  type Vec3,
} from './math3d';
import type { DemMeshData } from './starCore';

export interface RenderFrameParams {
  yawDeg: number;
  pitchDeg: number;
  fovDeg: number;
  projMode: number; // 0: Stereographic, 1: Perspective, 2: Auto
  lstDeg: number;
  latDeg: number;
  sunAzDeg: number;
  sunAltDeg: number;
  moonAzDeg: number;
  moonAltDeg: number;
  moonIllum: number;
  nelmLimit: number;
  clarity: number;
  showGrid: boolean;
  showEqGrid: boolean;
  showHorizonLine: boolean;
  showTerrain: boolean;
  terrainShadeMode: number;
  terrainWireframe: boolean;
  seaLevelMode: boolean;
  pureSkyMode: boolean;
  showContours: boolean;
  enableFog: boolean;
  showStars: boolean;
  showMilkyWay: boolean;
  autoTwilight: boolean;
  showConstellations: boolean;
  showDso: boolean;
  showPlanets: boolean;
  showSatellites: boolean;
  showClouds: boolean;
  showCustomPlate: boolean;
  customPlateAlpha: number;
  customPlateAdditive: boolean;
  cloudLow: number;
  cloudMid: number;
  cloudHigh: number;
  timeSec: number;
  selectedStarAzAlt?: { azDeg: number; altDeg: number } | null;
}

function compileShader(gl: WebGL2RenderingContext, type: number, src: string): WebGLShader {
  const sh = gl.createShader(type);
  if (!sh) throw new Error('Failed to create WebGLShader');
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(sh) ?? 'Unknown shader error';
    gl.deleteShader(sh);
    throw new Error(`Shader compile error: ${info}`);
  }
  return sh;
}

function createProgram(gl: WebGL2RenderingContext, vertSrc: string, fragSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vertSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fragSrc);
  const prog = gl.createProgram();
  if (!prog) throw new Error('Failed to create WebGLProgram');
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(prog) ?? 'Unknown link error';
    gl.deleteProgram(prog);
    throw new Error(`Program link error: ${info}`);
  }
  return prog;
}

export class WebGLSkyRenderer {
  private readonly gl: WebGL2RenderingContext;
  private readonly skyProg: WebGLProgram;
  private readonly moonProg: WebGLProgram;
  private readonly cloudProg: WebGLProgram;
  private readonly starProg: WebGLProgram;
  private readonly dsoProg: WebGLProgram;
  private readonly eqLineProg: WebGLProgram;
  private readonly basicProg: WebGLProgram;
  private readonly terrainProg: WebGLProgram;
  private readonly terrainBlitProg: WebGLProgram;
  private readonly plateProg: WebGLProgram;

  private readonly plateVao: WebGLVertexArrayObject;
  private readonly plateVbo: WebGLBuffer;
  private readonly plateEbo: WebGLBuffer;
  private plateTex: WebGLTexture | null = null;
  private plateIndexCount = 0;

  private readonly terrainWireEbo: WebGLBuffer;
  private terrainWireIndexCount = 0;

  private readonly terrainCubeFbo: WebGLFramebuffer;
  private readonly terrainCubeTex: WebGLTexture;
  private readonly terrainCubeViews: Float32Array[];
  private readonly terrainCubeProj: Float32Array;
  private static readonly kCubeSize = 1024;

  private readonly quadVao: WebGLVertexArrayObject;
  private readonly starVao: WebGLVertexArrayObject;
  private readonly starVbo: WebGLBuffer;
  private starCount = 0;

  private readonly dsoVao: WebGLVertexArrayObject;
  private readonly dsoVbo: WebGLBuffer;
  private dsoCount = 0;

  private readonly constVao: WebGLVertexArrayObject;
  private readonly constVbo: WebGLBuffer;
  private constVertexCount = 0;

  private readonly eqGridVao: WebGLVertexArrayObject;
  private eqGridVertexCount = 0;

  private readonly planetVao: WebGLVertexArrayObject;
  private readonly planetVbo: WebGLBuffer;
  private planetCount = 0;

  private readonly satVao: WebGLVertexArrayObject;
  private readonly satVbo: WebGLBuffer;
  private satCount = 0;

  private readonly trailVao: WebGLVertexArrayObject;
  private readonly trailVbo: WebGLBuffer;
  private trailVertexCount = 0;

  private readonly overlayVao: WebGLVertexArrayObject;
  private readonly overlayVbo: WebGLBuffer;
  private overlayVertexCount = 0;

  private readonly gridVao: WebGLVertexArrayObject;
  private gridVertexCount = 0;

  private readonly horizonVao: WebGLVertexArrayObject;
  private readonly horizonVbo: WebGLBuffer;
  private horizonVertexCount = 0;

  private readonly markerVao: WebGLVertexArrayObject;
  private readonly markerVbo: WebGLBuffer;

  private readonly terrainVao: WebGLVertexArrayObject;
  private readonly terrainPosVbo: WebGLBuffer;
  private readonly terrainNormVbo: WebGLBuffer;
  private readonly terrainEbo: WebGLBuffer;
  private terrainIndexCount = 0;
  private terrainMinElev = 0;
  private terrainMaxElev = 4000;

  private width = 1280;
  private height = 720;
  private dpr = 1;

  constructor(canvas: HTMLCanvasElement) {
    const gl = canvas.getContext('webgl2', { antialias: true, alpha: false, depth: true });
    if (!gl) {
      throw new Error('您的瀏覽器不支援 WebGL2');
    }
    this.gl = gl;

    this.skyProg = createProgram(gl, QUAD_VERT, SKY_SCATTER_FRAG);
    this.moonProg = createProgram(gl, QUAD_VERT, MOON_DISC_FRAG);
    this.cloudProg = createProgram(gl, QUAD_VERT, CLOUD_FRAG);
    this.starProg = createProgram(gl, STAR_VERT, STAR_FRAG);
    this.dsoProg = createProgram(gl, STAR_VERT, DSO_FRAG);
    this.eqLineProg = createProgram(gl, EQ_LINE_VERT, EQ_LINE_FRAG);
    this.basicProg = createProgram(gl, BASIC_VERT, BASIC_FRAG);
    this.terrainProg = createProgram(gl, TERRAIN_VERT, TERRAIN_FRAG);
    this.terrainBlitProg = createProgram(gl, QUAD_VERT, TERRAIN_CUBEMAP_BLIT_FRAG);
    this.plateProg = createProgram(gl, CUSTOM_PLATE_VERT, CUSTOM_PLATE_FRAG);

    this.plateVao = gl.createVertexArray()!;
    this.plateVbo = gl.createBuffer()!;
    this.plateEbo = gl.createBuffer()!;
    gl.bindVertexArray(this.plateVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.plateVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 5 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 5 * 4, 3 * 4);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.plateEbo);

    this.terrainWireEbo = gl.createBuffer()!;

    // Cubemap FBO for artifact-free Stereographic terrain reprojection
    const C = WebGLSkyRenderer.kCubeSize;
    this.terrainCubeTex = gl.createTexture()!;
    gl.bindTexture(gl.TEXTURE_CUBE_MAP, this.terrainCubeTex);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    for (let f = 0; f < 6; f++) {
      gl.texImage2D(
        gl.TEXTURE_CUBE_MAP_POSITIVE_X + f,
        0,
        gl.RGBA8,
        C,
        C,
        0,
        gl.RGBA,
        gl.UNSIGNED_BYTE,
        null,
      );
    }
    const depthRb = gl.createRenderbuffer()!;
    gl.bindRenderbuffer(gl.RENDERBUFFER, depthRb);
    gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH_COMPONENT24, C, C);

    this.terrainCubeFbo = gl.createFramebuffer()!;
    gl.bindFramebuffer(gl.FRAMEBUFFER, this.terrainCubeFbo);
    gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.RENDERBUFFER, depthRb);
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);

    const origin = { x: 0, y: 0, z: 0 };
    this.terrainCubeViews = [
      makeLookAt(origin, { x: 1, y: 0, z: 0 }, { x: 0, y: -1, z: 0 }),  // +X
      makeLookAt(origin, { x: -1, y: 0, z: 0 }, { x: 0, y: -1, z: 0 }), // -X
      makeLookAt(origin, { x: 0, y: 1, z: 0 }, { x: 0, y: 0, z: 1 }),   // +Y
      makeLookAt(origin, { x: 0, y: -1, z: 0 }, { x: 0, y: 0, z: -1 }), // -Y
      makeLookAt(origin, { x: 0, y: 0, z: 1 }, { x: 0, y: -1, z: 0 }),  // +Z
      makeLookAt(origin, { x: 0, y: 0, z: -1 }, { x: 0, y: -1, z: 0 }), // -Z
    ];
    this.terrainCubeProj = makePerspective(90, 1, 1.0, 200000.0);

    // Fullscreen quad
    this.quadVao = gl.createVertexArray()!;
    const quadVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.quadVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, quadVbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);

    // Starfield VAO
    this.starVao = gl.createVertexArray()!;
    this.starVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.starVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.starVbo);
    const STRIDE = 8 * 4;
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, STRIDE, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, STRIDE, 3 * 4);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 1, gl.FLOAT, false, STRIDE, 6 * 4);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 1, gl.FLOAT, false, STRIDE, 7 * 4);

    // DSO VAO
    this.dsoVao = gl.createVertexArray()!;
    this.dsoVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.dsoVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.dsoVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, STRIDE, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, STRIDE, 3 * 4);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 1, gl.FLOAT, false, STRIDE, 6 * 4);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 1, gl.FLOAT, false, STRIDE, 7 * 4);

    // Constellation lines VAO
    this.constVao = gl.createVertexArray()!;
    this.constVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.constVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.constVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 0, 0);

    // Equatorial RA/Dec Grid VAO
    this.eqGridVao = gl.createVertexArray()!;
    this.buildEqGrid();

    // Planets VAO
    this.planetVao = gl.createVertexArray()!;
    this.planetVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.planetVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.planetVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, STRIDE, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, STRIDE, 3 * 4);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 1, gl.FLOAT, false, STRIDE, 6 * 4);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 1, gl.FLOAT, false, STRIDE, 7 * 4);

    // Satellites VAO
    this.satVao = gl.createVertexArray()!;
    this.satVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.satVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.satVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, STRIDE, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, STRIDE, 3 * 4);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 1, gl.FLOAT, false, STRIDE, 6 * 4);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 1, gl.FLOAT, false, STRIDE, 7 * 4);

    // Star trail preview VAO
    this.trailVao = gl.createVertexArray()!;
    this.trailVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.trailVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.trailVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 7 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 7 * 4, 3 * 4);

    // Dynamic overlay lines VAO (DSO ellipses, moon orbit, planet disks/rings)
    this.overlayVao = gl.createVertexArray()!;
    this.overlayVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.overlayVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.overlayVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 7 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 7 * 4, 3 * 4);

    // Az/Alt Grid VAO
    this.gridVao = gl.createVertexArray()!;
    this.buildAzAltGrid();

    // Horizon curve VAO
    this.horizonVao = gl.createVertexArray()!;
    this.horizonVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.horizonVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.horizonVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 7 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 7 * 4, 3 * 4);

    // Selected marker VAO
    this.markerVao = gl.createVertexArray()!;
    this.markerVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.markerVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.markerVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 7 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 7 * 4, 3 * 4);

    // Terrain VAO
    this.terrainVao = gl.createVertexArray()!;
    this.terrainPosVbo = gl.createBuffer()!;
    this.terrainNormVbo = gl.createBuffer()!;
    this.terrainEbo = gl.createBuffer()!;
    gl.bindVertexArray(this.terrainVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.terrainPosVbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 4, gl.FLOAT, false, 0, 0);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.terrainNormVbo);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 0, 0);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainEbo);

    gl.bindVertexArray(null);
  }

  private buildAzAltGrid(): void {
    const gl = this.gl;
    const verts: number[] = [];
    const R = 75000;
    const pushPt = (p: Vec3, r: number, g: number, b: number, a: number) => {
      verts.push(p.x, p.y, p.z, r, g, b, a);
    };

    // Altitude circles every 15 deg (0..75)
    for (let alt = 0; alt <= 75; alt += 15) {
      const a = alt === 0 ? 0.35 : 0.16;
      const r = alt === 0 ? 0.35 : 0.28;
      const g = alt === 0 ? 0.65 : 0.48;
      const b = alt === 0 ? 0.85 : 0.72;
      for (let az = 0; az < 360; az += 5) {
        pushPt(horizontalToCartesian(az, alt, R), r, g, b, a);
        pushPt(horizontalToCartesian(az + 5, alt, R), r, g, b, a);
      }
    }

    // Azimuth spokes every 30 deg
    for (let az = 0; az < 360; az += 30) {
      const isCardinal = az % 90 === 0;
      const a = isCardinal ? 0.28 : 0.14;
      for (let alt = 0; alt < 85; alt += 5) {
        pushPt(horizontalToCartesian(az, alt, R), 0.3, 0.55, 0.8, a);
        pushPt(horizontalToCartesian(az, alt + 5, R), 0.3, 0.55, 0.8, a);
      }
    }

    this.gridVertexCount = verts.length / 7;
    const gridVbo = gl.createBuffer()!;
    gl.bindVertexArray(this.gridVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, gridVbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 7 * 4, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 7 * 4, 3 * 4);
  }

  private buildEqGrid(): void {
    const gl = this.gl;
    const verts: number[] = [];
    const pushEq = (raH: number, decD: number) => {
      const ra = (raH * 15 * Math.PI) / 180;
      const dec = (decD * Math.PI) / 180;
      const c = Math.cos(dec);
      verts.push(c * Math.cos(ra), c * Math.sin(ra), Math.sin(dec));
    };
    for (let dec = -75; dec <= 75; dec += 15) {
      for (let ra = 0; ra < 24; ra += 0.5) {
        pushEq(ra, dec);
        pushEq(ra + 0.5, dec);
      }
    }
    for (let ra = 0; ra < 24; ra += 2) {
      for (let dec = -85; dec < 85; dec += 5) {
        pushEq(ra, dec);
        pushEq(ra, dec + 5);
      }
    }
    this.eqGridVertexCount = verts.length / 3;
    const vbo = gl.createBuffer()!;
    gl.bindVertexArray(this.eqGridVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 0, 0);
  }

  uploadPlanets(buffer: Float32Array, count: number): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.planetVbo);
    gl.bufferData(gl.ARRAY_BUFFER, buffer, gl.DYNAMIC_DRAW);
    this.planetCount = count;
  }

  uploadSatellites(buffer: Float32Array, count: number): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.satVbo);
    gl.bufferData(gl.ARRAY_BUFFER, buffer, gl.DYNAMIC_DRAW);
    this.satCount = count;
  }

  uploadStarTrail(verts: Float32Array): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.trailVbo);
    gl.bufferData(gl.ARRAY_BUFFER, verts, gl.DYNAMIC_DRAW);
    this.trailVertexCount = verts.length / 7;
  }

  uploadOverlayLines(verts: Float32Array): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.overlayVbo);
    gl.bufferData(gl.ARRAY_BUFFER, verts, gl.DYNAMIC_DRAW);
    this.overlayVertexCount = verts.length / 7;
  }

  uploadStars(buffer: Float32Array, count: number): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.starVbo);
    gl.bufferData(gl.ARRAY_BUFFER, buffer, gl.STATIC_DRAW);
    this.starCount = count;
  }

  uploadDsos(buffer: Float32Array, count: number): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.dsoVbo);
    gl.bufferData(gl.ARRAY_BUFFER, buffer, gl.STATIC_DRAW);
    this.dsoCount = count;
  }

  uploadConstellationLines(segments: Float32Array): void {
    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.constVbo);
    gl.bufferData(gl.ARRAY_BUFFER, segments, gl.STATIC_DRAW);
    this.constVertexCount = segments.length / 3;
  }

  uploadHorizonProfile(altitudesDeg: Float64Array, stepDeg: number): void {
    const gl = this.gl;
    const n = altitudesDeg.length;
    if (n === 0) return;
    const verts: number[] = [];
    const R = 74000;
    for (let i = 0; i < n; i++) {
      const az0 = i * stepDeg;
      const alt0 = altitudesDeg[i];
      const az1 = ((i + 1) % n) * stepDeg;
      const alt1 = altitudesDeg[(i + 1) % n];
      const p0 = horizontalToCartesian(az0, alt0, R);
      const p1 = horizontalToCartesian(az1, alt1, R);
      verts.push(p0.x, p0.y, p0.z, 0.95, 0.55, 0.25, 0.72);
      verts.push(p1.x, p1.y, p1.z, 0.95, 0.55, 0.25, 0.72);
    }
    this.horizonVertexCount = verts.length / 7;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.horizonVbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.STATIC_DRAW);
  }

  uploadTerrainMesh(mesh: DemMeshData): void {
    const gl = this.gl;
    if (mesh.vertexCount === 0) {
      this.terrainIndexCount = 0;
      return;
    }
    gl.bindBuffer(gl.ARRAY_BUFFER, this.terrainPosVbo);
    gl.bufferData(gl.ARRAY_BUFFER, mesh.posElev, gl.STATIC_DRAW);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.terrainNormVbo);
    gl.bufferData(gl.ARRAY_BUFFER, mesh.normals, gl.STATIC_DRAW);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainEbo);
    gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, mesh.indices, gl.STATIC_DRAW);
    this.terrainIndexCount = mesh.indices.length;

    // Build wireframe line indices from triangle indices
    const triCnt = Math.floor(mesh.indices.length / 3);
    const wire = new Uint32Array(triCnt * 6);
    for (let i = 0; i < triCnt; i++) {
      const a = mesh.indices[i * 3 + 0];
      const b = mesh.indices[i * 3 + 1];
      const c = mesh.indices[i * 3 + 2];
      const o = i * 6;
      wire[o + 0] = a; wire[o + 1] = b;
      wire[o + 2] = b; wire[o + 3] = c;
      wire[o + 4] = c; wire[o + 5] = a;
    }
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainWireEbo);
    gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, wire, gl.STATIC_DRAW);
    this.terrainWireIndexCount = wire.length;
    gl.bindVertexArray(this.terrainVao);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainEbo);
    gl.bindVertexArray(null);

    this.terrainMinElev = mesh.minElev;
    this.terrainMaxElev = mesh.maxElev;
  }

  uploadCustomPlateImage(img: ImageBitmap): void {
    const gl = this.gl;
    if (!this.plateTex) this.plateTex = gl.createTexture()!;
    gl.bindTexture(gl.TEXTURE_2D, this.plateTex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
  }

  updateCustomPlateGeometry(raHours: number, decDeg: number, wArcmin: number, hArcmin: number, paDeg: number): void {
    const gl = this.gl;
    const raR = (raHours * 15 * Math.PI) / 180;
    const decR = (decDeg * Math.PI) / 180;
    const c = {
      x: Math.cos(decR) * Math.cos(raR),
      y: Math.cos(decR) * Math.sin(raR),
      z: Math.sin(decR),
    };
    const north = {
      x: -Math.sin(decR) * Math.cos(raR),
      y: -Math.sin(decR) * Math.sin(raR),
      z: Math.cos(decR),
    };
    const east = { x: -Math.sin(raR), y: Math.cos(raR), z: 0 };
    const pa = (paDeg * Math.PI) / 180;
    const cosP = Math.cos(pa);
    const sinP = Math.sin(pa);
    const uAxis = {
      x: east.x * cosP + north.x * sinP,
      y: east.y * cosP + north.y * sinP,
      z: east.z * cosP + north.z * sinP,
    };
    const vAxis = {
      x: -east.x * sinP + north.x * cosP,
      y: -east.y * sinP + north.y * cosP,
      z: -east.z * sinP + north.z * cosP,
    };
    const hw = ((wArcmin / 60) * 0.5 * Math.PI) / 180;
    const hh = ((hArcmin / 60) * 0.5 * Math.PI) / 180;
    const N = 8;
    const verts: number[] = [];
    const idx: number[] = [];
    for (let r = 0; r <= N; r++) {
      const vt = r / N;
      const dy = (0.5 - vt) * 2 * hh;
      for (let col = 0; col <= N; col++) {
        const ut = col / N;
        const dx = (ut - 0.5) * 2 * hw;
        const vx = c.x + uAxis.x * dx + vAxis.x * dy;
        const vy = c.y + uAxis.y * dx + vAxis.y * dy;
        const vz = c.z + uAxis.z * dx + vAxis.z * dy;
        const len = Math.hypot(vx, vy, vz);
        verts.push(vx / len, vy / len, vz / len, ut, vt);
      }
    }
    for (let r = 0; r < N; r++) {
      for (let col = 0; col < N; col++) {
        const i00 = r * (N + 1) + col;
        const i10 = i00 + 1;
        const i01 = i00 + (N + 1);
        const i11 = i01 + 1;
        idx.push(i00, i10, i01, i10, i11, i01);
      }
    }
    gl.bindBuffer(gl.ARRAY_BUFFER, this.plateVbo);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(verts), gl.DYNAMIC_DRAW);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.plateEbo);
    gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, new Uint16Array(idx), gl.DYNAMIC_DRAW);
    gl.bindVertexArray(this.plateVao);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.plateEbo);
    gl.bindVertexArray(null);
    this.plateIndexCount = idx.length;
  }

  resize(cssWidth: number, cssHeight: number, dpr: number): void {
    this.dpr = Math.min(2, Math.max(1, dpr));
    this.width = Math.max(1, Math.floor(cssWidth * this.dpr));
    this.height = Math.max(1, Math.floor(cssHeight * this.dpr));
    const canvas = this.gl.canvas as HTMLCanvasElement;
    if (canvas.width !== this.width || canvas.height !== this.height) {
      canvas.width = this.width;
      canvas.height = this.height;
    }
    this.gl.viewport(0, 0, this.width, this.height);
  }

  render(p: RenderFrameParams): void {
    const gl = this.gl;
    const aspect = this.width / Math.max(1, this.height);
    const activeProj = p.projMode === 2 ? (p.fovDeg >= 80 ? 0 : 1) : p.projMode;
    const stereoScale = 1.0 / Math.max(0.15, Math.tan((p.fovDeg * Math.PI) / 180 * 0.25));
    const tanHalfFov = Math.tan(((p.fovDeg * Math.PI) / 180) * 0.5);

    const lookDir = horizontalToCartesian(p.yawDeg, p.pitchDeg, 1);
    const view = makeLookAt({ x: 0, y: 0, z: 0 }, lookDir, { x: 0, y: 1, z: 0 });
    const proj = makePerspective(p.fovDeg, aspect, 1.0, 200000.0);

    // InvRot columns = world basis in camera space transposed (c0=right, c1=up, c2=back)
    const invRot = new Float32Array([
      view[0], view[4], view[8],
      view[1], view[5], view[9],
      view[2], view[6], view[10],
    ]);

    const sunDir = normalizeVec3(horizontalToCartesian(p.sunAzDeg, p.sunAltDeg, 1));
    const moonDir = normalizeVec3(horizontalToCartesian(p.moonAzDeg, p.moonAltDeg, 1));

    // Base sky zenith color (respect autoTwilight)
    const effSunAlt = p.autoTwilight ? p.sunAltDeg : -25.0;
    const dayK = Math.max(0, Math.min(1, (effSunAlt + 2) / 18));
    const twiK = Math.max(0, Math.min(1, (effSunAlt + 18) / 16)) * (1 - dayK);
    const baseSkyR = 0.008 + 0.06 * twiK + 0.16 * dayK;
    const baseSkyG = 0.013 + 0.11 * twiK + 0.38 * dayK;
    const baseSkyB = 0.028 + 0.24 * twiK + 0.78 * dayK;

    gl.clearColor(baseSkyR, baseSkyG, baseSkyB, 1.0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    const eqToHor = buildEquatorialToHorizontalMat3(p.lstDeg, p.latDeg);
    const horToEq = new Float32Array([
      eqToHor[0], eqToHor[3], eqToHor[6],
      eqToHor[1], eqToHor[4], eqToHor[7],
      eqToHor[2], eqToHor[5], eqToHor[8],
    ]);

    // 1. Sky Scatter Pass (no depth write)
    gl.disable(gl.DEPTH_TEST);
    gl.disable(gl.BLEND);
    gl.useProgram(this.skyProg);
    gl.uniformMatrix3fv(gl.getUniformLocation(this.skyProg, 'uInvRot'), false, invRot);
    gl.uniformMatrix3fv(gl.getUniformLocation(this.skyProg, 'uHorToEq'), false, horToEq);
    gl.uniform4f(gl.getUniformLocation(this.skyProg, 'uSunDirAlt'), sunDir.x, sunDir.y, sunDir.z, effSunAlt);
    gl.uniform4f(gl.getUniformLocation(this.skyProg, 'uMoonDirAlt'), moonDir.x, moonDir.y, moonDir.z, p.moonAltDeg);
    gl.uniform4f(gl.getUniformLocation(this.skyProg, 'uBaseSkyMoonIllum'), baseSkyR, baseSkyG, baseSkyB, p.moonIllum);
    gl.uniform1i(gl.getUniformLocation(this.skyProg, 'uProjMode'), activeProj);
    gl.uniform1f(gl.getUniformLocation(this.skyProg, 'uStereoScale'), stereoScale);
    gl.uniform1f(gl.getUniformLocation(this.skyProg, 'uTanHalfFov'), tanHalfFov);
    gl.uniform1f(gl.getUniformLocation(this.skyProg, 'uAspect'), aspect);
    gl.uniform1f(gl.getUniformLocation(this.skyProg, 'uClarity'), p.clarity);
    gl.uniform1i(gl.getUniformLocation(this.skyProg, 'uShowMilkyWay'), p.showMilkyWay ? 1 : 0);
    gl.bindVertexArray(this.quadVao);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

    // 1b. Custom Plate Overlay Pass
    if (p.showCustomPlate && this.plateTex && this.plateIndexCount > 0) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, p.customPlateAdditive ? gl.ONE : gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.plateProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.plateProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.plateProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.plateProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.plateProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.plateProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.plateProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.plateProg, 'uSkyRadius'), 79800);
      gl.uniform1f(gl.getUniformLocation(this.plateProg, 'uAlpha'), p.customPlateAlpha);
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, this.plateTex);
      gl.uniform1i(gl.getUniformLocation(this.plateProg, 'uPlateTex'), 0);
      gl.bindVertexArray(this.plateVao);
      gl.drawElements(gl.TRIANGLES, this.plateIndexCount, gl.UNSIGNED_SHORT, 0);
    }

    // 2. Stars Pass (additive blending, no depth write)
    if (p.showStars && this.starCount > 0 && dayK < 0.85) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE);
      gl.useProgram(this.starProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.starProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.starProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uAspect'), aspect);
      const effectiveNelm = p.nelmLimit - dayK * 5.0 - twiK * 2.2;
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uNelmLimit'), effectiveNelm);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uClarity'), p.clarity * (1 - dayK));
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uSkyRadius'), 80000);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uDpr'), this.dpr);
      gl.bindVertexArray(this.starVao);
      gl.drawArrays(gl.POINTS, 0, this.starCount);
    }

    // 2b. DSO Markers Pass
    if (p.showDso && this.dsoCount > 0 && dayK < 0.7) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE);
      gl.useProgram(this.dsoProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.dsoProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.dsoProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.dsoProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.dsoProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uNelmLimit'), p.nelmLimit + 4.8 - dayK * 5.0);
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uClarity'), p.clarity * (1 - dayK));
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uSkyRadius'), 79000);
      gl.uniform1f(gl.getUniformLocation(this.dsoProg, 'uDpr'), this.dpr);
      gl.bindVertexArray(this.dsoVao);
      gl.drawArrays(gl.POINTS, 0, this.dsoCount);
    }

    // 2c. Constellation Lines & Equatorial Grid Pass
    if (p.showConstellations && this.constVertexCount > 0 && dayK < 0.85) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.eqLineProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.eqLineProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.eqLineProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.eqLineProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.eqLineProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uSkyRadius'), 78000);
      gl.uniform4f(gl.getUniformLocation(this.eqLineProg, 'uColor'), 0.36, 0.62, 0.92, 0.34 * (1 - dayK));
      gl.bindVertexArray(this.constVao);
      gl.drawArrays(gl.LINES, 0, this.constVertexCount);
    }

    if (p.showEqGrid && this.eqGridVertexCount > 0) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.eqLineProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.eqLineProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.eqLineProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.eqLineProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.eqLineProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.eqLineProg, 'uSkyRadius'), 76000);
      gl.uniform4f(gl.getUniformLocation(this.eqLineProg, 'uColor'), 0.65, 0.42, 0.88, 0.22);
      gl.bindVertexArray(this.eqGridVao);
      gl.drawArrays(gl.LINES, 0, this.eqGridVertexCount);
    }

    // 2d. Planets & Satellites Pass
    if (p.showPlanets && this.planetCount > 0 && dayK < 0.92) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE);
      gl.useProgram(this.starProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.starProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.starProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uNelmLimit'), 12.0);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uClarity'), p.clarity);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uSkyRadius'), 79500);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uDpr'), this.dpr);
      gl.bindVertexArray(this.planetVao);
      gl.drawArrays(gl.POINTS, 0, this.planetCount);
    }

    if (p.showSatellites && this.satCount > 0 && dayK < 0.75) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE);
      gl.useProgram(this.starProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.starProg, 'uEqToHor'), false, eqToHor);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uView'), false, view);
      gl.uniformMatrix4fv(gl.getUniformLocation(this.starProg, 'uProj'), false, proj);
      gl.uniform1i(gl.getUniformLocation(this.starProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uNelmLimit'), 12.0);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uClarity'), p.clarity * (1 - dayK));
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uSkyRadius'), 78500);
      gl.uniform1f(gl.getUniformLocation(this.starProg, 'uDpr'), this.dpr);
      gl.bindVertexArray(this.satVao);
      gl.drawArrays(gl.POINTS, 0, this.satCount);
    }

    // 3. Moon Disc Pass (alpha blend)
    if (p.moonAltDeg > -5) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.moonProg);
      gl.uniformMatrix3fv(gl.getUniformLocation(this.moonProg, 'uInvRot'), false, invRot);
      gl.uniform4f(gl.getUniformLocation(this.moonProg, 'uMoonDirRad'), moonDir.x, moonDir.y, moonDir.z, 0.0046);
      gl.uniform4f(gl.getUniformLocation(this.moonProg, 'uSunDirIllum'), sunDir.x, sunDir.y, sunDir.z, p.moonIllum);
      gl.uniform1i(gl.getUniformLocation(this.moonProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.moonProg, 'uStereoScale'), stereoScale);
      gl.uniform1f(gl.getUniformLocation(this.moonProg, 'uTanHalfFov'), tanHalfFov);
      gl.uniform1f(gl.getUniformLocation(this.moonProg, 'uAspect'), aspect);
      gl.uniform1f(gl.getUniformLocation(this.moonProg, 'uAlphaScale'), 1.0 - 0.35 * dayK);
      gl.bindVertexArray(this.quadVao);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    }

    // 3b. Dynamic Cloud Layer Pass
    if (p.showClouds && p.cloudLow + p.cloudMid + p.cloudHigh > 0.01) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.cloudProg);
      const lightDir = p.sunAltDeg > -6 ? sunDir : moonDir;
      gl.uniformMatrix3fv(gl.getUniformLocation(this.cloudProg, 'uInvRot'), false, invRot);
      gl.uniform4f(gl.getUniformLocation(this.cloudProg, 'uLightDirTime'), lightDir.x, lightDir.y, lightDir.z, p.timeSec);
      gl.uniform4f(gl.getUniformLocation(this.cloudProg, 'uCloudParams'), p.cloudLow, p.cloudMid, p.cloudHigh, p.sunAltDeg);
      gl.uniform4f(gl.getUniformLocation(this.cloudProg, 'uMoonParams'), p.moonAltDeg, p.moonIllum, stereoScale, tanHalfFov);
      gl.uniform1i(gl.getUniformLocation(this.cloudProg, 'uProjMode'), activeProj);
      gl.uniform1f(gl.getUniformLocation(this.cloudProg, 'uAspect'), aspect);
      gl.bindVertexArray(this.quadVao);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
    }

    // 4. Grid & Horizon Overlay Lines
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    gl.useProgram(this.basicProg);
    gl.uniformMatrix4fv(gl.getUniformLocation(this.basicProg, 'uView'), false, view);
    gl.uniformMatrix4fv(gl.getUniformLocation(this.basicProg, 'uProj'), false, proj);
    gl.uniform1i(gl.getUniformLocation(this.basicProg, 'uProjMode'), activeProj);
    gl.uniform1f(gl.getUniformLocation(this.basicProg, 'uStereoScale'), stereoScale);
    gl.uniform1f(gl.getUniformLocation(this.basicProg, 'uAspect'), aspect);

    if (p.showGrid && this.gridVertexCount > 0) {
      gl.bindVertexArray(this.gridVao);
      gl.drawArrays(gl.LINES, 0, this.gridVertexCount);
    }

    // 5. 3D DEM Terrain Pass (skip in pureSkyMode)
    if (!p.pureSkyMode && p.showTerrain && this.terrainIndexCount > 0) {
      gl.useProgram(this.terrainProg);
      gl.uniform4f(
        gl.getUniformLocation(this.terrainProg, 'uSkyColorMinElev'),
        baseSkyR,
        baseSkyG,
        baseSkyB,
        this.terrainMinElev,
      );
      gl.uniform4f(gl.getUniformLocation(this.terrainProg, 'uSunDirAlt'), sunDir.x, sunDir.y, sunDir.z, p.sunAltDeg);
      gl.uniform4f(gl.getUniformLocation(this.terrainProg, 'uMoonDirAlt'), moonDir.x, moonDir.y, moonDir.z, p.moonAltDeg);
      gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uMaxElev'), this.terrainMaxElev);
      gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uMoonIllum'), p.moonIllum);
      gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uShowContours'), p.showContours ? 1 : 0);
      gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uEnableFog'), p.enableFog ? 1 : 0);
      gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uSeaLevelMode'), p.seaLevelMode ? 1 : 0);
      gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uShadeMode'), p.terrainShadeMode);
      gl.bindVertexArray(this.terrainVao);
      const useWire = p.terrainWireframe && this.terrainWireIndexCount > 0;
      if (useWire) {
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainWireEbo);
      } else {
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.terrainEbo);
      }
      const drawTerrainGeom = () => {
        gl.drawElements(
          useWire ? gl.LINES : gl.TRIANGLES,
          useWire ? this.terrainWireIndexCount : this.terrainIndexCount,
          gl.UNSIGNED_INT,
          0,
        );
      };

      if (activeProj === 1) {
        gl.disable(gl.BLEND);
        gl.enable(gl.DEPTH_TEST);
        gl.depthFunc(gl.LESS);
        gl.uniformMatrix4fv(gl.getUniformLocation(this.terrainProg, 'uView'), false, view);
        gl.uniformMatrix4fv(gl.getUniformLocation(this.terrainProg, 'uProj'), false, proj);
        gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uProjMode'), 1);
        gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uStereoScale'), stereoScale);
        gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uAspect'), aspect);
        drawTerrainGeom();
        gl.disable(gl.DEPTH_TEST);
      } else {
        const C = WebGLSkyRenderer.kCubeSize;
        gl.bindFramebuffer(gl.FRAMEBUFFER, this.terrainCubeFbo);
        gl.viewport(0, 0, C, C);
        gl.disable(gl.BLEND);
        gl.enable(gl.DEPTH_TEST);
        gl.depthFunc(gl.LESS);
        gl.uniformMatrix4fv(gl.getUniformLocation(this.terrainProg, 'uProj'), false, this.terrainCubeProj);
        gl.uniform1i(gl.getUniformLocation(this.terrainProg, 'uProjMode'), 1);
        gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uStereoScale'), 1.0);
        gl.uniform1f(gl.getUniformLocation(this.terrainProg, 'uAspect'), 1.0);

        const viewLoc = gl.getUniformLocation(this.terrainProg, 'uView');
        for (let f = 0; f < 6; f++) {
          gl.framebufferTexture2D(
            gl.FRAMEBUFFER,
            gl.COLOR_ATTACHMENT0,
            gl.TEXTURE_CUBE_MAP_POSITIVE_X + f,
            this.terrainCubeTex,
            0,
          );
          gl.clearColor(0, 0, 0, 0);
          gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
          gl.uniformMatrix4fv(viewLoc, false, this.terrainCubeViews[f]);
          drawTerrainGeom();
        }

        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        gl.viewport(0, 0, this.width, this.height);
        gl.disable(gl.DEPTH_TEST);
        gl.enable(gl.BLEND);
        gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);

        gl.useProgram(this.terrainBlitProg);
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_CUBE_MAP, this.terrainCubeTex);
        gl.uniform1i(gl.getUniformLocation(this.terrainBlitProg, 'uTerrainCube'), 0);
        gl.uniformMatrix3fv(gl.getUniformLocation(this.terrainBlitProg, 'uInvRot'), false, invRot);
        gl.uniform1f(gl.getUniformLocation(this.terrainBlitProg, 'uStereoScale'), stereoScale);
        gl.uniform1f(gl.getUniformLocation(this.terrainBlitProg, 'uAspect'), aspect);
        gl.bindVertexArray(this.quadVao);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      }
    }

    // 6. Horizon Line & Selected Star Crosshair (drawn after terrain so silhouette/target is crisp)
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    gl.useProgram(this.basicProg);
    if (!p.pureSkyMode && p.showHorizonLine && this.horizonVertexCount > 0) {
      gl.bindVertexArray(this.horizonVao);
      gl.drawArrays(gl.LINES, 0, this.horizonVertexCount);
    }

    if (this.trailVertexCount > 0) {
      gl.bindVertexArray(this.trailVao);
      gl.drawArrays(gl.LINES, 0, this.trailVertexCount);
    }

    if (this.overlayVertexCount > 0) {
      gl.bindVertexArray(this.overlayVao);
      gl.drawArrays(gl.LINES, 0, this.overlayVertexCount);
    }

    if (p.selectedStarAzAlt) {
      const { azDeg, altDeg } = p.selectedStarAzAlt;
      const R = 72000;
      const d = 1.6;
      const pL = horizontalToCartesian(azDeg - d, altDeg, R);
      const pR = horizontalToCartesian(azDeg + d, altDeg, R);
      const pD = horizontalToCartesian(azDeg, altDeg - d, R);
      const pU = horizontalToCartesian(azDeg, altDeg + d, R);
      const cross = new Float32Array([
        pL.x, pL.y, pL.z, 0.25, 0.95, 0.85, 0.95,
        pR.x, pR.y, pR.z, 0.25, 0.95, 0.85, 0.95,
        pD.x, pD.y, pD.z, 0.25, 0.95, 0.85, 0.95,
        pU.x, pU.y, pU.z, 0.25, 0.95, 0.85, 0.95,
      ]);
      gl.bindVertexArray(this.markerVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.markerVbo);
      gl.bufferData(gl.ARRAY_BUFFER, cross, gl.DYNAMIC_DRAW);
      gl.drawArrays(gl.LINES, 0, 4);
    }

    gl.bindVertexArray(null);
  }
}
