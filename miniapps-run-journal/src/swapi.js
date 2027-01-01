(function (root) {
  'use strict';
  const C = root.RunSwCrypto;
  const Gt4 = root.RunSwGt4;
  const Run = root.RunSwRun;

  const HOST_RUN = 'https://run.gxapp.iydsj.com';
  const HOST_DISCOVERY = 'https://discovery.gxapp.iydsj.com';
  const POLICY_PATH = '/api/v70103/runModePolicy';
  const RECORD_PATH = '/api/v70260/runnings/save/record';
  const POLICY_OPERATE_TYPE = 1;

  function defaultIdentity() {
    return {
      device_id: C.randomHex(32),
      app_install_time: Date.now() - 90 * 86400000,
      os_version: '14',
      device_name: '22081212C',
      city: '',
      platform: 'android',
      cpu_model: 'arm64-v8a',
      logic_pixel: '360x800',
      physic_pixel: '1080x2400',
      ua: 'okhttp/4.12.0',
      app_version: '7.3.92',
    };
  }

  function makeHttp() {
    const sport = root.jsspaceMini && root.jsspaceMini.sport;
    if (sport && typeof sport.http === 'function') {
      return (params) => sport.http(params);
    }
    throw new Error('当前宿主未提供运动网络桥，请在静水客户端小程序中打开');
  }

  function normalizeIdentity(raw) {
    const base = defaultIdentity();
    const src = raw && typeof raw === 'object' ? raw : {};
    const out = Object.assign(base, src);
    out.device_id = typeof out.device_id === 'string' && /^[a-f0-9]{32}$/i.test(out.device_id) ? out.device_id.toLowerCase() : C.randomHex(32);
    out.app_install_time = Number.isFinite(Number(out.app_install_time)) ? Number(out.app_install_time) : base.app_install_time;
    out.os_version = String(out.os_version || '14');
    out.device_name = String(out.device_name || '22081212C');
    out.platform = 'android';
    out.app_version = '7.3.92';
    out.ua = out.ua || 'okhttp/4.12.0';
    return out;
  }

  function paceBounds(lo, hi) {
    const a = Number(lo), b = Number(hi);
    if (!(a > 0) || !(b > 0)) return { fast: null, slow: null, note: '' };
    let f, sl;
    if (a > 30 && b > 30) { f = Math.min(a, b); sl = Math.max(a, b); }
    else { f = Math.min(a, b) * 60; sl = Math.max(a, b) * 60; }
    if (f < 180) {
      // Some schools report speed in m/s; bounds() would treat huge min/km as seconds.
      const f2 = 1000 / Math.max(a, b);
      const s2 = 1000 / Math.min(a, b);
      return { fast: f2, slow: s2, note: '按 m/s 解读' };
    }
    return { fast: f, slow: sl, note: '' };
  }

  function faceEnabled(policyRaw) {
    const pd = policyRaw || {};
    const rule = pd.runRuleModel || {};
    const face = pd.runFaceCheckConfigDTO || rule.runFaceCheckConfigDTO || rule.runFaceCheckConfig || rule.faceCheckConfig || {};
    return Boolean(face.enable || face.isRunFaceCheck || face.isFaceCheck || face.open || rule.faceVerify || rule.isRunFaceCheck);
  }

  class SwApi {
    constructor(options = {}) {
      this.http = options.http || makeHttp();
      this.identity = normalizeIdentity(options.identity);
      this.session = options.session || { uid: 0, token: '', unid: 0, name: '', username: '' };
      this.manualCaptcha = Boolean(options.manualCaptcha);
      this.onCaptcha = options.onCaptcha || null;
      this.log = typeof options.log === 'function' ? options.log : () => {};
      this.env = null;
    }

    async call(method, path, bodyText = '{}', host = HOST_RUN, extraHeaders = null) {
      if (!this.env) this.env = new C.EnvelopeSession();
      const uid = Number(this.session.uid || 0);
      const token = String(this.session.token || '');
      const stamp = Date.now();
      const { plain, extra } = C.buildAndroidHeader(this.identity, uid, token, stamp);
      const headerEnv = await this.env.buildEnvelope(plain, 'observed', stamp);
      const bodyEnv = await this.env.buildEnvelope(bodyText, 'insert', headerEnv.meta.ts + 1);
      const headers = C.flattenHeaders(plain, extra['User-Agent']);
      if (!headers['Content-Type']) headers['Content-Type'] = 'application/json';
      if (!headers.Accept) headers.Accept = 'application/json';
      headers.headerSign = headerEnv.envelope;
      for (const [key, value] of Object.entries(extra)) {
        if (!(key in headers)) headers[key] = value;
      }
      if (extraHeaders) Object.assign(headers, extraHeaders);
      const methodUpper = String(method || 'POST').toUpperCase();
      const res = await this.http({
        method: methodUpper,
        url: host + path,
        headers,
        body: methodUpper === 'GET' ? undefined : bodyEnv.envelope,
      });
      if (!res) return { status: 0, biz: null, err: '空响应', raw: '' };
      let raw = '';
      if (typeof res.body === 'string' && res.body.length) raw = res.body;
      else if (typeof res.base64 === 'string' && res.base64.length) raw = C.b64ToUtf8(res.base64);
      const dec = await C.decryptResponse(raw, this.env.paesKey);
      let biz = dec.biz;
      if (biz === null && dec.err && raw) {
        try { biz = JSON.parse(raw); } catch (_) { /* keep error */ }
      }
      return { status: res.status, biz, err: dec.err, raw };
    }

    async login(username, password, options = {}) {
      const manual = Boolean(options.manualCaptcha);
      this.env = new C.EnvelopeSession();
      this.identity = normalizeIdentity(this.identity);
      const checkUuid = C.uuidV4();
      const checkBody = JSON.stringify({ username, uuid: checkUuid, unid: 0, type: 2 });
      const check = await this.call('POST', '/api/v65/security/checkGeeUse', checkBody, HOST_RUN);
      if (!check.biz) throw new Error('免验证码探测失败: ' + (check.err || 'network'));
      const skip = Boolean(check.biz.data);
      const uuidValue = C.uuidV4();
      if (!skip) {
        if (manual && !this.onCaptcha) throw new Error('手动验证码界面未就绪');
        const creds = await Gt4.solve(this.http, manual ? { distancePicker: this.onCaptcha } : {});
        const gvBody = JSON.stringify({
          lotNumber: creds.lotNumber,
          captchaOutput: creds.captchaOutput,
          passToken: creds.passToken,
          genTime: creds.genTime,
          isOffline: false,
          osType: 1,
          businessType: 0,
          uuid: uuidValue,
          username,
        });
        const gv = await this.call('POST', '/api/v70270/security/geevalidate', gvBody, HOST_RUN);
        if (!gv.biz) throw new Error('滑块凭证提交失败: ' + (gv.err || 'network'));
        if (Number(gv.biz.error) === 10003) throw new Error('滑块验证未通过 (10003)');
        await new Promise((r) => setTimeout(r, 800));
      }
      const loginBody = JSON.stringify({
        device_model: this.identity.device_name,
        os_version: this.identity.os_version,
        mac_address: '',
        imei: '',
        loginType: 0,
        username,
        password,
        uuid: uuidValue,
        osType: '0',
      });
      const credential = C.utf8ToB64(`${username}:${password}`);
      const login = await this.call('POST', '/api/v70100/login', loginBody, HOST_RUN, {
        Authorization: `Basic ${credential}`,
      });
      if (!login.biz) throw new Error('登录请求失败: ' + (login.err || 'network'));
      if (Number(login.biz.error) !== 10000) {
        const msg = login.biz.message || login.biz.msg || ('error ' + login.biz.error);
        throw new Error('登录失败: ' + msg);
      }
      const data = login.biz.data || {};
      this.session = {
        uid: Number(data.uid || 0),
        token: String(data.token || ''),
        unid: Number(data.unid || 0) || String(data.unid || '0'),
        name: String(data.name || ''),
        username,
      };
      this.env = null;
      return this.session;
    }

    async fetchPolicy() {
      const unid = Number(this.session.unid || 0) || 0;
      const body = JSON.stringify({
        runMode: 1,
        ruleUpdateTime: 0,
        geoFenceUpdateTime: 0,
        selectUnid: unid,
        operateType: POLICY_OPERATE_TYPE,
      });
      const res = await this.call('POST', POLICY_PATH, body, HOST_RUN);
      if (!res.biz) throw new Error('策略获取失败: ' + (res.err || 'network'));
      if (Number(res.biz.error) !== 10000 && res.biz.data === undefined) {
        throw new Error('策略获取失败: ' + (res.biz.message || res.biz.msg || ('error ' + res.biz.error)));
      }
      const pd = res.biz.data || {};
      const rule = pd.runRuleModel || {};
      const bounds = paceBounds(rule.speedTop, rule.speedBottom);
      return {
        policy: Number(pd.policy || 0),
        policyTs: Number(pd.timestamp || 0),
        minDistance: Number(rule.minDistance || 0),
        minRunTime: Number(rule.minRunTime || 0),
        minSteps: Number(rule.minSteps || 0),
        stepTop: Number(rule.stepTop || 0),
        stepBottom: Number(rule.stepBottom || 0),
        speedTop: rule.speedTop,
        speedBottom: rule.speedBottom,
        paceFast: bounds.fast,
        paceSlow: bounds.slow,
        paceNote: bounds.note,
        faceVerify: faceEnabled(pd),
        raw: pd,
      };
    }

    async submitTrack(track, options = {}) {
      const policy = options.policy || {};
      const unid = Number(this.session.unid || 0) || 0;
      const built = Run.buildRecordBody(track, {
        uid: Number(this.session.uid || 0),
        unid,
        policy: options.policyValue !== undefined ? options.policyValue : Number(policy.policy || 0),
        policyTs: Number(policy.policyTs || 0),
        minDistance: options.minDistance !== undefined ? options.minDistance : (Number(policy.minDistance || 0) || 2000),
        weight: options.weight === undefined ? 62 : Number(options.weight),
        faceCheck: policy.faceVerify ? 1 : 0,
        address: options.address || '',
        sportType: options.sportType === undefined ? 4 : options.sportType,
        withSteps: true,
        rrid: 0,
        geeToken: '',
      });
      const res = await this.call('POST', RECORD_PATH, JSON.stringify(built.body), HOST_RUN);
      if (!res.biz) throw new Error('提交失败: ' + (res.err || 'network'));
      const rrid = res.biz && res.biz.data && res.biz.data.rrid;
      return { response: res.biz, rrid, body: built.body, meta: built.meta };
    }
  }

  root.RunSwApi = Object.freeze({
    HOST_RUN, HOST_DISCOVERY, POLICY_PATH, RECORD_PATH,
    defaultIdentity, normalizeIdentity, makeHttp, paceBounds, SwApi,
  });
  if (typeof module !== 'undefined' && module.exports) module.exports = root.RunSwApi;
})(typeof window !== 'undefined' ? window : globalThis);
