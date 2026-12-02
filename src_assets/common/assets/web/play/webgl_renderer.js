/**
 * High-clarity WebGL2 video presenter for Lumen (/play).
 *
 * Bypasses Windows DWM DirectComposition / VideoProcessorBlt soft video overlays
 * by rendering hardware-decoded <video> frames into an exact physical-pixel
 * (devicePixelRatio-matched) WebGL2 canvas using Catmull-Rom bicubic resampling
 * and optional AMD FidelityFX Contrast Adaptive Sharpening (CAS).
 */

const VERT_SRC = `#version 300 es
precision highp float;
out vec2 vUv;
void main() {
  // Fullscreen triangle covering clip space [-1, 1] without vertex buffers
  vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
  gl_Position = vec4(pos, 0.0, 1.0);
  // Flip Y because video frames upload top-to-bottom into OpenGL texture coordinates
  vUv = vec2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);
}
`;

const FRAG_SRC = `#version 300 es
precision highp float;

uniform sampler2D uTex;
uniform vec2 uTexSize;
uniform vec2 uOutSize;
uniform float uSharpness;

in vec2 vUv;
out vec4 outColor;

vec3 sampleCatmullRom(sampler2D tex, vec2 uv, vec2 texSize) {
  vec2 samplePos = uv * texSize;
  vec2 texPos1 = floor(samplePos - 0.5) + 0.5;
  vec2 f = samplePos - texPos1;

  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
  vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
  vec2 w3 = f * f * (-0.5 + 0.5 * f);

  vec2 w12 = w1 + w2;
  vec2 offset12 = w2 / max(w12, vec2(1e-5));

  vec2 texPos0 = (texPos1 - 1.0) / texSize;
  vec2 texPos3 = (texPos1 + 2.0) / texSize;
  vec2 texPos12 = (texPos1 + offset12) / texSize;

  vec3 result = vec3(0.0);
  result += texture(tex, vec2(texPos12.x, texPos0.y)).rgb * (w12.x * w0.y);
  result += texture(tex, vec2(texPos0.x, texPos12.y)).rgb * (w0.x * w12.y);
  result += texture(tex, vec2(texPos12.x, texPos12.y)).rgb * (w12.x * w12.y);
  result += texture(tex, vec2(texPos3.x, texPos12.y)).rgb * (w3.x * w12.y);
  result += texture(tex, vec2(texPos12.x, texPos3.y)).rgb * (w12.x * w3.y);

  float weightSum =
    (w12.x * w0.y) +
    (w0.x * w12.y) +
    (w12.x * w12.y) +
    (w3.x * w12.y) +
    (w12.x * w3.y);
  return clamp(result / max(weightSum, 1e-5), 0.0, 1.0);
}

void main() {
  vec2 diff = abs(uOutSize - uTexSize);
  if (diff.x <= 1.0 && diff.y <= 1.0) {
    // Strict 1:1 physical pixel match: bypass resampling and CAS to keep 1px text untouched
    outColor = vec4(texture(uTex, vUv).rgb, 1.0);
    return;
  }

  vec3 e;
  if (uSharpness > 0.001) {
    // Use bilinear base + CAS (never stack Catmull-Rom negative lobes with CAS)
    e = texture(uTex, vUv).rgb;
    vec2 stepUv = 1.0 / max(uTexSize, vec2(1.0));
    vec3 b = texture(uTex, vUv + vec2(0.0, -stepUv.y)).rgb;
    vec3 d = texture(uTex, vUv + vec2(-stepUv.x, 0.0)).rgb;
    vec3 f = texture(uTex, vUv + vec2(stepUv.x, 0.0)).rgb;
    vec3 h = texture(uTex, vUv + vec2(0.0, stepUv.y)).rgb;

    vec3 mn = min(min(min(b, d), min(f, h)), e);
    vec3 mx = max(max(max(b, d), max(f, h)), e);

    vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0);
    amp = sqrt(amp);

    float peak = -1.0 / mix(8.0, 5.0, clamp(uSharpness, 0.0, 1.0));
    vec3 w = amp * peak;
    e = clamp((e + (b + d + f + h) * w) / (1.0 + 4.0 * w), 0.0, 1.0);
  } else {
    e = sampleCatmullRom(uTex, vUv, uTexSize);
  }

  outColor = vec4(e, 1.0);
}
`;

function compileShader(gl, type, source) {
  const shader = gl.createShader(type);
  if (!shader) return null;
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
    console.warn('[play] WebGL shader compile failed:', gl.getShaderInfoLog(shader));
    gl.deleteShader(shader);
    return null;
  }
  return shader;
}

export class WebGlVideoRenderer {
  constructor({ videoEl, canvasEl, sharpness = 0.35, onFallback }) {
    this.videoEl = videoEl;
    this.canvasEl = canvasEl;
    this.sharpness = Number(sharpness) || 0;
    this.onFallback = onFallback || (() => {});

    this.gl = null;
    this.program = null;
    this.texture = null;
    this.uniforms = {};
    this.running = false;
    this.vfcHandle = null;
    this.rafHandle = null;
    this.resizeObserver = null;
    this.contextLostHandler = null;
    this.lastRenderWidth = 0;
    this.lastRenderHeight = 0;
  }

  start() {
    if (this.running || !this.videoEl || !this.canvasEl) return false;

    const gl = this.canvasEl.getContext('webgl2', {
      alpha: false,
      antialias: false,
      depth: false,
      stencil: false,
      desynchronized: true,
      powerPreference: 'high-performance',
      preserveDrawingBuffer: false,
    });
    if (!gl) {
      console.warn('[play] WebGL2 unavailable, falling back to native <video>');
      this.onFallback('WebGL2 unavailable');
      return false;
    }

    const vs = compileShader(gl, gl.VERTEX_SHADER, VERT_SRC);
    const fs = compileShader(gl, gl.FRAGMENT_SHADER, FRAG_SRC);
    if (!vs || !fs) {
      if (vs) gl.deleteShader(vs);
      if (fs) gl.deleteShader(fs);
      this.onFallback('WebGL2 shader error');
      return false;
    }

    const program = gl.createProgram();
    gl.attachShader(program, vs);
    gl.attachShader(program, fs);
    gl.linkProgram(program);
    gl.deleteShader(vs);
    gl.deleteShader(fs);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
      console.warn('[play] WebGL program link failed:', gl.getProgramInfoLog(program));
      gl.deleteProgram(program);
      this.onFallback('WebGL2 link error');
      return false;
    }

    const tex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, tex);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);

    this.gl = gl;
    this.program = program;
    this.texture = tex;
    this.uniforms = {
      uTex: gl.getUniformLocation(program, 'uTex'),
      uTexSize: gl.getUniformLocation(program, 'uTexSize'),
      uOutSize: gl.getUniformLocation(program, 'uOutSize'),
      uSharpness: gl.getUniformLocation(program, 'uSharpness'),
    };

    this.contextLostHandler = (e) => {
      e.preventDefault();
      this.stop();
      this.onFallback('WebGL2 context lost');
    };
    this.canvasEl.addEventListener('webglcontextlost', this.contextLostHandler);

    if (typeof ResizeObserver !== 'undefined') {
      this.resizeObserver = new ResizeObserver(() => {
        this.syncSize();
        this.renderOnce();
      });
      this.resizeObserver.observe(this.videoEl);
    }

    this.running = true;
    this.syncSize();
    this._scheduleNextFrame();
    return true;
  }

  setSharpness(sharpness) {
    this.sharpness = Math.max(0, Math.min(1, Number(sharpness) || 0));
    this.renderOnce();
  }

  syncSize() {
    if (!this.canvasEl || !this.videoEl) return;
    const rect = this.videoEl.getBoundingClientRect();
    const vw = this.videoEl.videoWidth;
    const vh = this.videoEl.videoHeight;
    if (!rect.width || !rect.height) return;

    let contentW = rect.width;
    let contentH = rect.height;
    let offsetX = 0;
    let offsetY = 0;

    if (vw > 0 && vh > 0) {
      const videoAspect = vw / vh;
      const elemAspect = rect.width / rect.height;
      if (elemAspect > videoAspect) {
        contentW = rect.height * videoAspect;
        offsetX = (rect.width - contentW) / 2;
      } else if (elemAspect < videoAspect) {
        contentH = rect.width / videoAspect;
        offsetY = (rect.height - contentH) / 2;
      }
    }

    const parentRect = this.canvasEl.offsetParent?.getBoundingClientRect() || { left: 0, top: 0 };
    const cssLeft = rect.left - parentRect.left + offsetX;
    const cssTop = rect.top - parentRect.top + offsetY;

    this.canvasEl.style.left = `${cssLeft}px`;
    this.canvasEl.style.top = `${cssTop}px`;
    this.canvasEl.style.width = `${contentW}px`;
    this.canvasEl.style.height = `${contentH}px`;

    const dpr = typeof window !== 'undefined' ? (window.devicePixelRatio || 1) : 1;
    const physW = Math.max(1, Math.round(contentW * dpr));
    const physH = Math.max(1, Math.round(contentH * dpr));
    if (this.canvasEl.width !== physW || this.canvasEl.height !== physH) {
      this.canvasEl.width = physW;
      this.canvasEl.height = physH;
    }
    this.lastRenderWidth = physW;
    this.lastRenderHeight = physH;
  }

  getRenderDimensions() {
    return {
      width: this.lastRenderWidth,
      height: this.lastRenderHeight,
    };
  }

  renderOnce() {
    if (!this.running || !this.gl || !this.videoEl || !this.canvasEl) return;
    const vw = this.videoEl.videoWidth;
    const vh = this.videoEl.videoHeight;
    if (!vw || !vh || this.videoEl.readyState < 2) return;

    this.syncSize();
    const gl = this.gl;
    const outW = this.canvasEl.width;
    const outH = this.canvasEl.height;
    if (!outW || !outH) return;

    gl.viewport(0, 0, outW, outH);
    gl.useProgram(this.program);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.texture);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, this.videoEl);

    gl.uniform1i(this.uniforms.uTex, 0);
    gl.uniform2f(this.uniforms.uTexSize, vw, vh);
    gl.uniform2f(this.uniforms.uOutSize, outW, outH);
    gl.uniform1f(this.uniforms.uSharpness, this.sharpness);

    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }

  _scheduleNextFrame() {
    if (!this.running || !this.videoEl) return;
    if (typeof this.videoEl.requestVideoFrameCallback === 'function') {
      this.vfcHandle = this.videoEl.requestVideoFrameCallback(() => {
        this.vfcHandle = null;
        this.renderOnce();
        this._scheduleNextFrame();
      });
    } else {
      this.rafHandle = requestAnimationFrame(() => {
        this.rafHandle = null;
        this.renderOnce();
        this._scheduleNextFrame();
      });
    }
  }

  stop() {
    this.running = false;
    if (this.vfcHandle !== null && this.videoEl && typeof this.videoEl.cancelVideoFrameCallback === 'function') {
      try {
        this.videoEl.cancelVideoFrameCallback(this.vfcHandle);
      } catch (_) {}
      this.vfcHandle = null;
    }
    if (this.rafHandle !== null) {
      cancelAnimationFrame(this.rafHandle);
      this.rafHandle = null;
    }
    if (this.resizeObserver) {
      this.resizeObserver.disconnect();
      this.resizeObserver = null;
    }
    if (this.canvasEl && this.contextLostHandler) {
      this.canvasEl.removeEventListener('webglcontextlost', this.contextLostHandler);
      this.contextLostHandler = null;
    }
    if (this.gl) {
      if (this.texture) {
        this.gl.deleteTexture(this.texture);
        this.texture = null;
      }
      if (this.program) {
        this.gl.deleteProgram(this.program);
        this.program = null;
      }
      this.gl = null;
    }
    this.lastRenderWidth = 0;
    this.lastRenderHeight = 0;
  }
}
