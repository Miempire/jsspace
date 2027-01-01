(function (root) {
  'use strict';
  const C = root.RunSwCrypto;
  const UA_WEB = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36';
  const GEE_HOST = 'https://gcaptcha4.geetest.com';
  const STATIC_HOST = 'https://static.geetest.com/';
  const CAPTCHA_ID = C.GT4_CAPTCHA_ID;

  function responseText(res) {
    if (!res) throw new Error('empty_http_response');
    if (typeof res.body === 'string' && res.body.length) return res.body;
    if (typeof res.base64 === 'string' && res.base64.length) return C.b64ToUtf8(res.base64);
    return '';
  }

  function responseBytes(res) {
    if (!res) throw new Error('empty_http_response');
    if (typeof res.base64 === 'string' && res.base64.length) return C.b64d(res.base64);
    if (typeof res.body === 'string') return C.utf8(res.body);
    throw new Error('empty_http_response');
  }

  async function decodeImage(bytes) {
    if (typeof createImageBitmap !== 'function') throw new Error('image_decoder_unavailable');
    const blob = new Blob([bytes], { type: 'image/png' });
    const bmp = await createImageBitmap(blob);
    const canvas = typeof OffscreenCanvas !== 'undefined'
      ? new OffscreenCanvas(bmp.width, bmp.height)
      : Object.assign(document.createElement('canvas'), { width: bmp.width, height: bmp.height });
    const ctx = canvas.getContext('2d');
    ctx.drawImage(bmp, 0, 0);
    const data = ctx.getImageData(0, 0, bmp.width, bmp.height).data;
    return { width: bmp.width, height: bmp.height, data };
  }

  function loadGray(img) {
    const { width: w, height: h, data } = img;
    const out = new Float32Array(w * h);
    for (let i = 0; i < w * h; i += 1) {
      const r = data[i * 4], g = data[i * 4 + 1], b = data[i * 4 + 2], a = data[i * 4 + 3] / 255;
      out[i] = (r * a * 299 + g * a * 587 + b * a * 114) / 1000;
    }
    return { width: w, height: h, data: out };
  }

  function gaussBlur(img) {
    const { width: w, height: h, data: src } = img;
    const sigma = 1.1;
    const kernel = [];
    let sum = 0;
    for (let i = -2; i <= 2; i += 1) {
      const v = Math.exp(-(i * i) / (2 * sigma * sigma));
      kernel.push(v); sum += v;
    }
    for (let i = 0; i < kernel.length; i += 1) kernel[i] /= sum;
    const tmp = new Float32Array(w * h);
    for (let y = 0; y < h; y += 1) {
      for (let x = 0; x < w; x += 1) {
        let acc = 0;
        for (let k = -2; k <= 2; k += 1) {
          const xx = Math.max(0, Math.min(w - 1, x + k));
          acc += src[y * w + xx] * kernel[k + 2];
        }
        tmp[y * w + x] = acc;
      }
    }
    const out = new Float32Array(w * h);
    for (let y = 0; y < h; y += 1) {
      for (let x = 0; x < w; x += 1) {
        let acc = 0;
        for (let k = -2; k <= 2; k += 1) {
          const yy = Math.max(0, Math.min(h - 1, y + k));
          acc += tmp[yy * w + x] * kernel[k + 2];
        }
        out[y * w + x] = acc;
      }
    }
    return { width: w, height: h, data: out };
  }

  function canny(img, low = 100, high = 200) {
    const { width: w, height: h, data: imgData } = img;
    const at = (x, y) => imgData[Math.max(0, Math.min(h - 1, y)) * w + Math.max(0, Math.min(w - 1, x))];
    const mag = new Float32Array(w * h);
    const ang = new Uint8Array(w * h);
    for (let y = 0; y < h; y += 1) {
      for (let x = 0; x < w; x += 1) {
        const p00 = at(x - 1, y - 1), p01 = at(x, y - 1), p02 = at(x + 1, y - 1);
        const p10 = at(x - 1, y), p12 = at(x + 1, y);
        const p20 = at(x - 1, y + 1), p21 = at(x, y + 1), p22 = at(x + 1, y + 1);
        const gy = -p00 - 2 * p01 - p02 + p20 + 2 * p21 + p22;
        const gx = -p00 - 2 * p10 - p20 + p02 + 2 * p12 + p22;
        const m = Math.hypot(gx, gy);
        mag[y * w + x] = m;
        let deg = Math.atan2(gy, gx) * 180 / Math.PI;
        deg = ((deg % 180) + 180) % 180;
        ang[y * w + x] = Math.min(3, Math.floor(deg / 45));
      }
    }
    const dirs = [[0, -1], [-1, 1], [-1, 0], [-1, -1]];
    const nms = new Float32Array(w * h);
    for (let y = 1; y < h - 1; y += 1) {
      for (let x = 1; x < w - 1; x += 1) {
        const m0 = mag[y * w + x];
        if (m0 <= 0) continue;
        const d = ang[y * w + x];
        const [dy, dx] = dirs[d];
        const m1 = mag[(y + dy) * w + (x + dx)] || 0;
        const m2 = mag[(y - dy) * w + (x - dx)] || 0;
        if (m0 >= m1 && m0 >= m2) nms[y * w + x] = m0;
      }
    }
    const out = new Uint8Array(w * h);
    const queue = new Int32Array(w * h);
    let head = 0, tail = 0;
    for (let i = 0; i < w * h; i += 1) {
      if (nms[i] >= high) { out[i] = 1; queue[tail++] = i; }
    }
    while (head < tail) {
      const idx = queue[head++];
      const y = Math.floor(idx / w), x = idx - y * w;
      for (let dy = -1; dy <= 1; dy += 1) {
        for (let dx = -1; dx <= 1; dx += 1) {
          const nx = x + dx, ny = y + dy;
          if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
          const j = ny * w + nx;
          if (out[j]) continue;
          if (nms[j] >= low && nms[j] < high) { out[j] = 1; queue[tail++] = j; }
        }
      }
    }
    const edge = new Float32Array(w * h);
    for (let i = 0; i < w * h; i += 1) edge[i] = out[i] ? 255 : 0;
    return { width: w, height: h, data: edge };
  }

  function edgeCorrelation(bgEdge, sliceEdge, ypos) {
    const bw = bgEdge.width, bh = bgEdge.height, b = bgEdge.data;
    const sw = sliceEdge.width, sh = sliceEdge.height, s = sliceEdge.data;
    const maxY = bh - sh, maxX = bw - sw;
    if (maxX < 0 || maxY < 0) return 0;
    const integral = new Float64Array((bw + 1) * (bh + 1));
    const integral2 = new Float64Array((bw + 1) * (bh + 1));
    for (let y = 0; y < bh; y += 1) {
      let row = 0, row2 = 0;
      for (let x = 0; x < bw; x += 1) {
        const v = b[y * bw + x];
        row += v; row2 += v * v;
        const i = (y + 1) * (bw + 1) + (x + 1);
        integral[i] = integral[y * (bw + 1) + (x + 1)] + row;
        integral2[i] = integral2[y * (bw + 1) + (x + 1)] + row2;
      }
    }
    const n = sw * sh;
    let tMean = 0;
    for (let i = 0; i < n; i += 1) tMean += s[i];
    tMean /= n;
    let tVar = 0;
    const points = [];
    for (let y = 0; y < sh; y += 1) {
      for (let x = 0; x < sw; x += 1) {
        const v = s[y * sw + x];
        const d = v - tMean;
        tVar += d * d;
        if (v > 0) points.push([x, y, v]);
      }
    }
    if (tVar <= 1e-6 || !points.length) return 0;
    let bandStart = 0, bandEnd = maxY;
    const yp = Number(ypos);
    if (Number.isInteger(yp) && yp >= 0 && yp < maxY + 1) {
      bandStart = Math.max(0, yp - 2);
      bandEnd = Math.min(maxY, yp + 2);
    }
    const sumRect = (arr, x, y) => {
      const x2 = x + sw, y2 = y + sh;
      return arr[y2 * (bw + 1) + x2] - arr[y * (bw + 1) + x2] - arr[y2 * (bw + 1) + x] + arr[y * (bw + 1) + x];
    };
    let best = { score: -Infinity, x: 0, y: 0 };
    for (let y = bandStart; y <= bandEnd; y += 1) {
      for (let x = 0; x <= maxX; x += 1) {
        let corr = 0;
        for (let i = 0; i < points.length; i += 1) {
          const [dx, dy, v] = points[i];
          corr += v * b[(y + dy) * bw + (x + dx)];
        }
        const s1 = sumRect(integral, x, y);
        const s2 = sumRect(integral2, x, y);
        const varI = s2 - (s1 * s1) / n;
        const denom = Math.sqrt(Math.max(varI, 1e-6) * tVar);
        let score = (corr - tMean * s1) / denom;
        if (!Number.isFinite(score)) score = 0;
        if (score > best.score) best = { score, x, y };
      }
    }
    return best.x;
  }

  async function solveDistance(bgBytes, sliceBytes, ypos) {
    const bgImg = await decodeImage(bgBytes);
    const slImg = await decodeImage(sliceBytes);
    const bgGray = loadGray(bgImg);
    const slGray = loadGray(slImg);
    const bgEdge = canny(gaussBlur(bgGray));
    const slEdge = canny(gaussBlur(slGray));
    let nonZero = 0;
    for (let i = 0; i < slEdge.data.length; i += 1) if (slEdge.data[i] > 0) nonZero += 1;
    if (nonZero < 10) return 0;
    return edgeCorrelation(bgEdge, slEdge, ypos);
  }

  async function solve(http, options = {}) {
    let lastErr = null;
    for (let attempt = 1; attempt <= 3; attempt += 1) {
      try {
        return await solveOnce(http, options);
      } catch (err) {
        if (err && (err.code === 'captcha_cancelled' || err.message === 'captcha_cancelled')) throw err;
        lastErr = err;
        if (attempt < 3) await new Promise((r) => setTimeout(r, 1500 + Math.random() * 1500));
      }
    }
    throw new Error('GT4 连续 3 次失败: ' + (lastErr && lastErr.message || lastErr));
  }

  async function solveOnce(http, options = {}) {
    const challenge = C.uuidV4().replace(/-/g, '');
    const callback = 'geetest_' + Date.now();
    const loadUrl = `${GEE_HOST}/load?callback=${callback}&captcha_id=${CAPTCHA_ID}&challenge=${challenge}&client_type=web&risk_type=slide&lang=zh`;
    const loadRes = await http({ method: 'GET', url: loadUrl, headers: { 'User-Agent': UA_WEB } });
    const rootJson = C.jsonpParse(responseText(loadRes));
    if (!rootJson || rootJson.status !== 'success' || !rootJson.data) throw new Error('GT4 load 失败');
    const data = rootJson.data;
    const bgRes = await http({ method: 'GET', url: STATIC_HOST + data.bg, headers: { 'User-Agent': UA_WEB } });
    const slRes = await http({ method: 'GET', url: STATIC_HOST + data.slice, headers: { 'User-Agent': UA_WEB } });
    const bgBytes = responseBytes(bgRes);
    const slBytes = responseBytes(slRes);
    let autoDistance = 0;
    try { autoDistance = await solveDistance(bgBytes, slBytes, data.ypos); } catch (err) { autoDistance = 0; }
    let dist = autoDistance;
    if (typeof options.distancePicker === 'function') {
      const picked = await options.distancePicker({
        bgBase64: C.b64e(bgBytes),
        sliceBase64: C.b64e(slBytes),
        bgWidth: 300, bgHeight: 200, ypos: data.ypos,
        autoDistance,
      });
      dist = Math.round(Number(picked) || 0);
      if (dist <= 0) throw new Error('captcha_cancelled');
    }
    if (!Number.isFinite(dist) || dist <= 0) dist = autoDistance;
    if (!Number.isFinite(dist) || dist <= 0) throw new Error('GT4 缺口识别失败');
    const powDetail = data.pow_detail || {};
    const powBase = `${powDetail.version || ''}|${powDetail.bits || ''}|${powDetail.hashfunc || ''}|${powDetail.datetime || ''}|${CAPTCHA_ID}|${data.lot_number}||`;
    const powNonce = await C.getPowNonce(powBase);
    const powMsg = powBase + powNonce;
    const powSign = await C.sha256Hex(powMsg);
    const str16 = C.getStr16();
    const lot = String(data.lot_number || '');
    const dynamicKey = lot.slice(26, 30) + lot.slice(7, 11);
    const lf = (a, b) => lot.slice(a, b);
    const plainObj = {
      setLeft: dist,
      passtime: 1887,
      userresponse: dist / 1.0059466666666665 + 2.0,
      device_id: '',
      lot_number: lot,
      pow_msg: powMsg,
      pow_sign: powSign,
      geetest: 'captcha',
      lang: 'zh',
      ep: '123',
      biht: '1426265548',
      gee_guard: { roe: { aup: '3', sep: '3', egp: '3', auh: '3', rew: '3', snh: '3', res: '3', cdc: '3' } },
      YciC: 'P3Vn',
      [dynamicKey]: lf(6, 14),
      em: { ph: 0, cp: 0, ek: '11', wd: 1, nt: 0, si: 0, sc: 0 },
    };
    const plaintext = JSON.stringify(plainObj);
    const rHex = C.gt4RsaEncrypt(str16);
    const iHex = await C.aesO(plaintext, str16);
    const w = iHex + rHex;
    const cb = 'geetest_' + Date.now();
    const verifyUrl = `${GEE_HOST}/verify?callback=${cb}&captcha_id=${CAPTCHA_ID}&client_type=web&lot_number=${encodeURIComponent(lot)}&risk_type=slide&payload=${encodeURIComponent(data.payload)}&process_token=${encodeURIComponent(data.process_token)}&payload_protocol=1&pt=1&w=${encodeURIComponent(w)}`;
    const verifyRes = await http({ method: 'GET', url: verifyUrl, headers: { 'User-Agent': UA_WEB } });
    const verifyRoot = C.jsonpParse(responseText(verifyRes));
    if (!verifyRoot || verifyRoot.status !== 'success') throw new Error('GT4 verify 失败: ' + JSON.stringify(verifyRoot).slice(0, 300) + ' dist=' + dist + ' auto=' + autoDistance);
    const seccode = verifyRoot.data && verifyRoot.data.seccode;
    if (!seccode) throw new Error('GT4 verify 无 seccode');
    return {
      lotNumber: seccode.lot_number,
      captchaOutput: seccode.captcha_output,
      passToken: seccode.pass_token,
      genTime: seccode.gen_time,
      distance: dist,
      autoDistance,
    };
  }

  root.RunSwGt4 = Object.freeze({ solve, solveDistance, edgeCorrelation, UA_WEB, GEE_HOST, STATIC_HOST });
  if (typeof module !== 'undefined' && module.exports) module.exports = root.RunSwGt4;
})(typeof window !== 'undefined' ? window : globalThis);
