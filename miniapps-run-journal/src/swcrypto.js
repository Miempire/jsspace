(function (root) {
  'use strict';

  const SALT = '2slhe02lsfiwowlcixisla_sls-_slaor';
  const SALT_ALPHABET = '+kot8A*B45jF6CD@a!UVWubcdKLZ{efgMpNOxyz01PQ}Rn)Tvw23XYh(iG7rsEqJHI9+Slm/';
  const KEYDATA_ONE = 'nhang.school';
  const KEYDATA_TWO = '5K0E8400-E29';
  const KEYDATA_THREE = '597DEA1AFB49';
  const RSA_PUB_PEM = '-----BEGIN PUBLIC KEY-----\n' +
    'MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQC5pqlTzsGNZk1RxhH4O4x3JNTD\n' +
    'V7FbVH66mPfW5v1tnIy4ty7xv8DGMG4Zn/TvstwlJWeYOADHdi8uF21lJaBvzvPt\n' +
    'VEhifHXZq825fI9hGYtDoaVQmCN/Nfs2dKmt89XDrhtl3SZxO6TumOCTQt+5oqjF\n' +
    '2Jo3o1YtkAyGzjaJnwIDAQAB\n' +
    '-----END PUBLIC KEY-----';
  const GT4_LIMBS = [
    134982529, 254232810, 164556709, 234907349, 134685994, 35463984, 258277946, 12518857,
    44638621, 93783641, 212253739, 62792472, 186688352, 109500232, 182488077, 261196188,
    26354094, 103248217, 106891695, 165771045, 41530993, 263704736, 111785174, 12753611,
    232116673, 155524985, 218291229, 122452343, 248250238, 118739550, 251169095, 129059733,
    149835464, 5498868, 71719731, 154456417, 49635,
  ];
  const GT4_CAPTCHA_ID = '8c065103d81f5fd3efec8ad3e3a84c30';

  const encoder = new TextEncoder();
  const decoder = new TextDecoder();

  function utf8(value) {
    return encoder.encode(String(value));
  }

  function bytesToBinary(bytes) {
    let out = '';
    for (let i = 0; i < bytes.length; i += 1) out += String.fromCharCode(bytes[i]);
    return out;
  }

  function binaryToBytes(binary) {
    const out = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i += 1) out[i] = binary.charCodeAt(i);
    return out;
  }

  function b64e(bytes) {
    return btoa(bytesToBinary(bytes));
  }

  function b64d(text) {
    return binaryToBytes(atob(String(text)));
  }

  function utf8ToB64(text) {
    return b64e(utf8(text));
  }

  function b64ToUtf8(text) {
    return decoder.decode(b64d(text));
  }

  function randomBytes(length) {
    const bytes = new Uint8Array(length);
    crypto.getRandomValues(bytes);
    return bytes;
  }

  function randomHex(length) {
    return Array.from(randomBytes(Math.ceil(length / 2)), (b) => b.toString(16).padStart(2, '0')).join('').slice(0, length);
  }

  function uuidV4() {
    const bytes = randomBytes(16);
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    const hex = Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
    return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
  }

  // ---- MD5 (small, sync, UTF-8 aware) ----
  function md5Bytes(input) {
    const data = typeof input === 'string' ? utf8(input) : input;
    const len = data.length;
    const bitLen = len * 8;
    const withPad = new Uint8Array((((len + 8) >> 6) + 1) << 6);
    withPad.set(data);
    withPad[len] = 0x80;
    const view = new DataView(withPad.buffer);
    view.setUint32(withPad.length - 8, bitLen >>> 0, true);
    view.setUint32(withPad.length - 4, Math.floor(bitLen / 0x100000000), true);
    let a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    const S = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
    const K = new Uint32Array(64);
    for (let i = 0; i < 64; i += 1) K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 4294967296) >>> 0;
    for (let offset = 0; offset < withPad.length; offset += 64) {
      const M = new Uint32Array(16);
      for (let i = 0; i < 16; i += 1) M[i] = view.getUint32(offset + i * 4, true);
      let A = a0, B = b0, C = c0, D = d0;
      for (let i = 0; i < 64; i += 1) {
        let F, g;
        if (i < 16) { F = (B & C) | (~B & D); g = i; }
        else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) % 16; }
        else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
        else { F = C ^ (B | ~D); g = (7 * i) % 16; }
        F = (F + A + K[i] + M[g]) >>> 0;
        A = D; D = C; C = B;
        const shift = S[(i >> 4) * 4 + (i % 4)];
        B = (B + ((F << shift) | (F >>> (32 - shift)))) >>> 0;
      }
      a0 = (a0 + A) >>> 0; b0 = (b0 + B) >>> 0; c0 = (c0 + C) >>> 0; d0 = (d0 + D) >>> 0;
    }
    const out = new Uint8Array(16);
    const ov = new DataView(out.buffer);
    ov.setUint32(0, a0, true); ov.setUint32(4, b0, true); ov.setUint32(8, c0, true); ov.setUint32(12, d0, true);
    return out;
  }

  function md5Hex(input) {
    return Array.from(md5Bytes(input), (b) => b.toString(16).padStart(2, '0')).join('');
  }

  async function sha256Hex(input) {
    const data = typeof input === 'string' ? utf8(input) : input;
    if (root.crypto && root.crypto.subtle) {
      const digest = await root.crypto.subtle.digest('SHA-256', data);
      return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, '0')).join('');
    }
    throw new Error('sha256_unavailable');
  }

  async function aesCbcEncrypt(keyBytes, plaintextBytes, ivBytes) {
    const iv = ivBytes || new Uint8Array(16);
    if (root.crypto && root.crypto.subtle) {
      const key = await root.crypto.subtle.importKey('raw', keyBytes, { name: 'AES-CBC' }, false, ['encrypt']);
      // WebCrypto AES-CBC adds PKCS#7 padding itself.
      const result = await root.crypto.subtle.encrypt({ name: 'AES-CBC', iv }, key, plaintextBytes);
      return new Uint8Array(result);
    }
    throw new Error('aes_unavailable');
  }

  async function aesCbcDecrypt(keyBytes, ciphertextBytes, ivBytes) {
    const iv = ivBytes || new Uint8Array(16);
    if (root.crypto && root.crypto.subtle) {
      const key = await root.crypto.subtle.importKey('raw', keyBytes, { name: 'AES-CBC' }, false, ['decrypt']);
      const result = await root.crypto.subtle.decrypt({ name: 'AES-CBC', iv }, key, ciphertextBytes);
      return new Uint8Array(result);
    }
    throw new Error('aes_unavailable');
  }

  function padPkcs7(bytes) {
    const pad = 16 - (bytes.length % 16);
    const out = new Uint8Array(bytes.length + pad);
    out.set(bytes);
    out.fill(pad, bytes.length);
    return out;
  }

  function unpadPkcs7(bytes) {
    const pad = bytes[bytes.length - 1];
    if (pad < 1 || pad > 16 || pad > bytes.length) throw new Error('bad_padding');
    for (let i = bytes.length - pad; i < bytes.length; i += 1) {
      if (bytes[i] !== pad) throw new Error('bad_padding');
    }
    return bytes.slice(0, bytes.length - pad);
  }

  // ---- 32-bit key derivation used by the campus app envelope ----
  function fold32(value) {
    let h = 0;
    for (const c of utf8(value)) {
      h = (((((h & 0x00ffffff) << 8) | c) ^ (h >>> 24)) >>> 0);
    }
    return h >>> 0;
  }

  function ror32(v, n) {
    return ((v >>> n) | (v << (32 - n))) >>> 0;
  }

  function derivePaesKey(one, two, three, four) {
    let a = fold32(one), b = fold32(two), c = fold32(three), d = fold32(four);
    let w9 = (c ^ a) >>> 0;
    let w10 = (w9 ^ ror32(w9, 24)) >>> 0;
    w9 = (w10 ^ ror32(w9, 8)) >>> 0;
    w10 = (w9 ^ b) >>> 0;
    w9 = (w9 ^ d) >>> 0;
    let w8 = (d ^ b) >>> 0;
    let w11 = (w8 ^ ror32(w8, 24)) >>> 0;
    w8 = (w11 ^ ror32(w8, 8)) >>> 0;
    w11 = (w8 ^ a) >>> 0;
    w8 = (w8 ^ c) >>> 0;
    let w12 = (w8 & w10) >>> 0;
    w11 = (w11 ^ w12) >>> 0;
    w12 = (w8 | w9) >>> 0;
    w8 = (w8 ^ w9) >>> 0;
    w10 = (w10 ^ w12) >>> 0;
    w8 = (w10 ^ ((~w8) & 0xffffffff)) >>> 0;
    w12 = (w8 ^ w11) >>> 0;
    w8 = (w8 | w11) >>> 0;
    w8 = (w8 ^ w10) >>> 0;
    w10 = (w12 & ((~w10) & 0xffffffff)) >>> 0;
    w9 = (w9 ^ w10) >>> 0;
    const out = new Uint8Array(16);
    const view = new DataView(out.buffer);
    view.setUint32(0, w9, true); view.setUint32(4, w8, true); view.setUint32(8, w12, true); view.setUint32(12, w11, true);
    return out;
  }

  function normalizeKeyData(value) {
    const str = String(value);
    const byteLen = utf8(str).length;
    if (byteLen <= 7) {
      const chars = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz9876543210';
      let out = str;
      while (utf8(out).length < 12) out += chars[Math.floor(Math.random() * chars.length)];
      return out;
    }
    if (byteLen >= 13) return Array.from(utf8(str)).slice(-12).map((b) => String.fromCharCode(b)).join('');
    return str;
  }

  function randomReqKey() {
    let out = '';
    const bytes = randomBytes(16);
    for (let i = 0; i < 16; i += 1) out += SALT_ALPHABET[bytes[i] % SALT_ALPHABET.length];
    return out;
  }

  function tokenSign(uid, token, ts) {
    return md5Hex(`timeStamp=${ts}&token=${token}&uid=${uid}` + SALT);
  }

  // ---- RSA helpers (BigInt; PKCS#1 v1.5 type 2 for encryption, type 1 recovery for verify) ----
  function bytesToBigInt(bytes) {
    let hex = '';
    for (const b of bytes) hex += b.toString(16).padStart(2, '0');
    return hex ? BigInt('0x' + hex) : 0n;
  }

  function bigIntToBytes(value, length) {
    let hex = value.toString(16);
    if (hex.length % 2) hex = '0' + hex;
    const out = new Uint8Array(length);
    const raw = binaryToBytes(hex.length / 2 > length ? '' : '');
    const hexBytes = new Uint8Array(hex.length / 2);
    for (let i = 0; i < hexBytes.length; i += 1) hexBytes[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    out.set(hexBytes.slice(Math.max(0, hexBytes.length - length)), Math.max(0, length - hexBytes.length));
    return out;
  }

  function modPow(base, exponent, mod) {
    let result = 1n;
    let b = base % mod;
    let e = exponent;
    while (e > 0n) {
      if (e & 1n) result = (result * b) % mod;
      e >>= 1n;
      b = (b * b) % mod;
    }
    return result;
  }

  function parseDerRsaPublicKey(pem) {
    const b64 = pem.replace(/-----[^-]+-----/g, '').replace(/\s+/g, '');
    const der = b64d(b64);
    let pos = 0;
    function readLength() {
      let len = der[pos++];
      if (len & 0x80) {
        const n = len & 0x7f;
        len = 0;
        for (let i = 0; i < n; i += 1) len = (len << 8) | der[pos++];
      }
      return len;
    }
    function readTag(expected) {
      const tag = der[pos++];
      if (tag !== expected) throw new Error('bad_der');
      return readLength();
    }
    readTag(0x30);
    const algLen = readTag(0x30);
    pos += algLen;
    const bitLen = readTag(0x03);
    pos += 1; // unused bits
    const keyLen = readTag(0x30);
    const nLen = readTag(0x02);
    const nBytes = der.slice(pos, pos + nLen); pos += nLen;
    const eLen = readTag(0x02);
    const eBytes = der.slice(pos, pos + eLen);
    const n = bytesToBigInt(nBytes);
    const e = bytesToBigInt(eBytes);
    return { n, e, byteLength: Math.ceil(n.toString(2).length / 8) };
  }

  const _rsaKey = parseDerRsaPublicKey(RSA_PUB_PEM);

  function rsaEncryptPkcs1(key, message) {
    const msg = typeof message === 'string' ? utf8(message) : message;
    const k = key.byteLength;
    if (msg.length > k - 11) throw new Error('rsa_message_too_long');
    const em = new Uint8Array(k);
    em[0] = 0x00; em[1] = 0x02;
    const padLen = k - msg.length - 3;
    const rand = randomBytes(padLen);
    for (let i = 0; i < padLen; i += 1) {
      let b = rand[i];
      if (b === 0) b = 1;
      em[2 + i] = b;
    }
    em[2 + padLen] = 0x00;
    em.set(msg, 3 + padLen);
    const m = bytesToBigInt(em);
    const c = modPow(m, key.e, key.n);
    return bigIntToBytes(c, k);
  }

  function rsaRecoverType1(key, signatureBytes) {
    if (signatureBytes.length !== key.byteLength) throw new Error('rsa_bad_signature_length');
    const s = bytesToBigInt(signatureBytes);
    const em = bigIntToBytes(modPow(s, key.e, key.n), key.byteLength);
    if (em[0] !== 0x00 || em[1] !== 0x01) throw new Error('rsa_bad_padding');
    let i = 2;
    while (i < em.length && em[i] === 0xff) i += 1;
    if (i >= em.length || em[i] !== 0x00) throw new Error('rsa_bad_padding');
    return em.slice(i + 1);
  }

  function buildAndroidHeader(identity, uid, token, ts) {
    const nowTs = ts || Date.now();
    const nonce = uuidV4().toUpperCase();
    const deviceId = identity.device_id;
    const m = {
      Accept: 'application/json',
      'Content-Type': 'application/json',
      appVersion: identity.app_version || '7.3.92',
      osType: '0',
      DeviceId: deviceId,
      osVersion: identity.os_version || '14',
      deviceName: identity.device_name || '22081212C',
      IMEI: '',
      logicPixel: identity.logic_pixel || '360x800',
      physicPixel: identity.physic_pixel || '1080x2400',
      androidId: md5Hex('androidId:' + String(deviceId).toLowerCase()).slice(0, 16),
      blMac: '',
      wifiMac: '',
      cpuModel: identity.cpu_model || 'arm64-v8a',
      isRoot: '0',
      appUpdateTime: identity.app_install_time,
      appInstallTime: identity.app_install_time,
      nonce,
      timeStamp: nowTs,
      CustomDeviceId: `${deviceId}_android_sportsWorld_campus`,
      studentId: uid >= 1 ? uid : 0,
    };
    if (uid >= 1 && token) {
      m.uid = uid;
      m.token = token;
      m.tokenSign = tokenSign(uid, token, nowTs);
    }
    const plain = JSON.stringify(m);
    const extra = {
      nonce,
      timeStamp: String(nowTs),
      tokenSign: uid >= 1 && token ? tokenSign(uid, token, nowTs) : '',
      'User-Agent': identity.ua || 'okhttp/4.12.0',
      appVersion: identity.app_version || '7.3.92',
    };
    return { plain, extra };
  }

  function flattenHeaders(plain, ua) {
    const m = JSON.parse(plain);
    const out = {};
    for (const [key, raw] of Object.entries(m)) {
      let value = raw;
      if (typeof value === 'boolean') value = value ? '1' : '0';
      else if (value === null || value === undefined) value = '';
      const text = String(value);
      let latin = true;
      for (let i = 0; i < text.length; i += 1) if (text.charCodeAt(i) > 255) { latin = false; break; }
      if (!latin) continue;
      out[key] = text;
    }
    if (ua) out['User-Agent'] = ua;
    return out;
  }

  class EnvelopeSession {
    constructor(firstMs) {
      this.firstMs = firstMs || Date.now();
      this.keyDataFour = normalizeKeyData(Number(this.firstMs).toFixed(6));
      this.keyData = [KEYDATA_ONE, KEYDATA_TWO, KEYDATA_THREE, this.keyDataFour];
      this.paesKey = derivePaesKey(...this.keyData);
    }

    async buildEnvelope(plaintext, order, tsMs) {
      const ts = tsMs === undefined ? Date.now() : tsMs;
      const containerData = utf8ToB64(plaintext);
      const container = JSON.stringify({
        data: containerData,
        timeStamp: ts,
        platform: 1,
        keyDataOne: this.keyData[0],
        keyDataTwo: this.keyData[1],
        keyDataThree: this.keyData[2],
        keyDataFour: this.keyData[3],
      });
      const reqKey = randomReqKey();
      const d = b64e(await aesCbcEncrypt(utf8(reqKey), utf8(container)));
      const h = md5Hex(container);
      const k = b64e(rsaEncryptPkcs1(_rsaKey, reqKey));
      const js = order === 'observed'
        ? `{"k":"${k}","p":101,"d":"${d}","h":"${h}","t":0}`
        : `{"d":"${d}","h":"${h}","k":"${k}","p":101,"t":0}`;
      return { envelope: js, meta: { container, reqKey, ts, keyData: [...this.keyData] } };
    }
  }

  async function decryptResponse(rawText, paesKey) {
    let obj;
    try { obj = JSON.parse(rawText); } catch (e) { return { biz: null, err: '响应不是合法 JSON: ' + e.message }; }
    if (obj && typeof obj === 'object' && Object.prototype.hasOwnProperty.call(obj, 'resp')) {
      const r0 = obj.resp;
      obj = typeof r0 === 'string' ? JSON.parse(r0) : r0;
    }
    if (!(obj && typeof obj === 'object' && 'r' in obj && 's' in obj && 'v' in obj)) {
      return { biz: obj, err: '明文响应（非加密）' };
    }
    const version = Number(obj.v);
    if (version !== 101) return { biz: null, err: '响应版本错误: ' + version + ' != 101' };
    let expected;
    try {
      expected = decoder.decode(rsaRecoverType1(_rsaKey, b64d(obj.s)));
    } catch (e) { return { biz: null, err: '响应验签失败: ' + e.message }; }
    let layer1;
    try {
      layer1 = await aesCbcDecrypt(paesKey, b64d(obj.r));
    } catch (e) { return { biz: null, err: '响应解密失败: ' + e.message }; }
    const actual = md5Hex(layer1);
    if (actual !== expected) return { biz: null, err: '响应验签失败: 摘要不一致' };
    let env;
    try { env = JSON.parse(decoder.decode(layer1)); } catch (e) { return { biz: null, err: '响应内层不是 JSON' }; }
    let outer = env;
    if (env && typeof env === 'object' && typeof env.d === 'string') {
      try {
        outer = JSON.parse(decoder.decode(await aesCbcDecrypt(paesKey, b64d(env.d))));
      } catch (e) { return { biz: null, err: '响应二层解密失败: ' + e.message }; }
    }
    let business = outer;
    if (outer && typeof outer === 'object' && typeof outer.data === 'string') {
      try { business = JSON.parse(b64ToUtf8(outer.data)); } catch (e) { return { biz: null, err: '业务体解析失败' }; }
    }
    return { biz: business, err: null };
  }

  // ---- GeeTest v4 (GT4) helpers ----
  function gt4PublicKey() {
    let n = 0n;
    for (let i = GT4_LIMBS.length - 1; i >= 0; i -= 1) n = n * (1n << 28n) + BigInt(GT4_LIMBS[i]);
    return { n, e: 65537n, byteLength: Math.ceil(n.toString(2).length / 8) };
  }

  const _gt4Key = gt4PublicKey();

  function gt4RsaEncrypt(text) {
    const msg = utf8(text);
    const k = _gt4Key.byteLength;
    if (msg.length > k - 11) throw new Error('gt4_message_too_long');
    const em = new Uint8Array(k);
    em[0] = 0x00; em[1] = 0x02;
    const padLen = k - msg.length - 3;
    const rand = randomBytes(padLen);
    for (let i = 0; i < padLen; i += 1) em[2 + i] = rand[i] === 0 ? 1 : rand[i];
    em[2 + padLen] = 0x00;
    em.set(msg, 3 + padLen);
    const c = modPow(bytesToBigInt(em), _gt4Key.e, _gt4Key.n);
    return Array.from(bigIntToBytes(c, k), (b) => b.toString(16).padStart(2, '0')).join('');
  }

  function getStr16() {
    let out = '';
    for (let i = 0; i < 4; i += 1) {
      const v = Math.floor(65536 * (1 + Math.random()));
      const s = v.toString(16);
      out += s.slice(1, 5);
    }
    return out;
  }

  async function getPowNonce(powBase) {
    const alphabet = '9876543210abcdef';
    for (let attempts = 0; attempts < 20000; attempts += 1) {
      let nonce = '';
      const bytes = randomBytes(16);
      for (let i = 0; i < 16; i += 1) nonce += alphabet[bytes[i] % alphabet.length];
      const h = await sha256Hex(powBase + nonce);
      if (h.startsWith('00')) return nonce;
    }
    throw new Error('pow_failed');
  }

  async function aesO(plaintext, str16) {
    const iv = new Uint8Array(16).fill(0x30);
    return Array.from(await aesCbcEncrypt(utf8(str16), utf8(plaintext), iv), (b) => b.toString(16).padStart(2, '0')).join('');
  }

  function jsonpParse(text) {
    const start = text.indexOf('(');
    const end = text.lastIndexOf(')');
    if (start < 0 || end <= start) throw new Error('invalid_jsonp');
    return JSON.parse(text.slice(start + 1, end));
  }

  root.RunSwCrypto = Object.freeze({
    SALT, SALT_ALPHABET, KEYDATA_ONE, KEYDATA_TWO, KEYDATA_THREE, RSA_PUB_PEM, GT4_CAPTCHA_ID,
    utf8, utf8ToB64, b64ToUtf8, b64e, b64d, randomBytes, randomHex, uuidV4,
    md5Hex, sha256Hex, aesCbcEncrypt, aesCbcDecrypt, padPkcs7, unpadPkcs7,
    fold32, ror32, derivePaesKey, normalizeKeyData, randomReqKey, tokenSign,
    bytesToBigInt, bigIntToBytes, modPow, rsaEncryptPkcs1, rsaRecoverType1,
    buildAndroidHeader, flattenHeaders, EnvelopeSession, decryptResponse,
    gt4RsaEncrypt, getStr16, getPowNonce, aesO, jsonpParse, _rsaKey,
  });
  if (typeof module !== 'undefined' && module.exports) module.exports = root.RunSwCrypto;
})(typeof window !== 'undefined' ? window : globalThis);
