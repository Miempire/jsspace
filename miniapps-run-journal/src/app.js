(() => {
  'use strict';
  const $ = (id) => document.getElementById(id);
  const sportApi = window.jsspaceMini && window.jsspaceMini.sport;
  const C = window.RunSwCrypto;
  const Gt4 = window.RunSwGt4;
  const Run = window.RunSwRun;
  const SwApi = window.RunSwApi;
  const MapTools = window.RunSwMap;

  const LS_IDENTITY = 'run-journal.sw.identity.v1';
  const LS_SESSION = 'run-journal.sw.session.v1';
  const LS_PARAMS = 'run-journal.sw.params.v1';
  const LS_LEDGER = 'run-journal.sw.ledger.v1';
  const LS_AMAP_KEY = 'run-journal.amap.key.v1';
  const storeCache = Object.create(null);
  let identity = null;
  let session = { uid: 0, token: '', unid: 0, name: '', username: '' };
  let policy = null;
  let currentTrack = null;
  let captchaResolve = null;
  let captchaReject = null;
  let nativePick = false;
  let amapKey = '';
  let map = null;
  let tileLayer = null;
  let startMarker = null;
  let routeLine = null;

  function readJson(key, fallback) {
    try {
      if (Object.prototype.hasOwnProperty.call(storeCache, key)) {
        const cached = storeCache[key];
        return typeof cached === 'string' ? JSON.parse(cached) : cached;
      }
      const raw = localStorage.getItem(key);
      return raw ? JSON.parse(raw) : fallback;
    } catch (_) { return fallback; }
  }
  function writeJson(key, value) {
    storeCache[key] = value;
    try { localStorage.setItem(key, JSON.stringify(value)); } catch (_) { /* sandbox has no localStorage */ }
    const host = window.jsspaceMini;
    if (host && typeof host.setStorage === 'function') {
      try { Promise.resolve(host.setStorage(key, value)).catch(() => {}); } catch (_) { /* ignore */ }
    }
  }
  async function loadHostStorage() {
    const host = window.jsspaceMini;
    if (!host || typeof host.getStorage !== 'function') return;
    for (const key of [LS_IDENTITY, LS_SESSION, LS_PARAMS, LS_LEDGER, LS_AMAP_KEY]) {
      try {
        const value = await host.getStorage(key);
        if (value !== null && value !== undefined) storeCache[key] = value;
      } catch (_) { /* ignore missing key */ }
    }
  }
  function logLine(text) {
    const el = $('log');
    if (!el) return;
    const stamp = new Date().toLocaleTimeString('zh-CN', { hour12: false });
    el.textContent += `[${stamp}] ${text}\n`;
    el.scrollTop = el.scrollHeight;
  }
  function setStatus(el, text, kind) {
    el.textContent = text;
    el.classList.remove('ok', 'err');
    if (kind) el.classList.add(kind);
  }
  function timeText(seconds) {
    if (!Number.isFinite(seconds) || seconds < 0) return '—';
    const s = Math.round(seconds), m = Math.floor(s / 60);
    return [Math.floor(m / 60), m % 60, s % 60].slice(m >= 60 ? 0 : 1)
      .map((n) => String(n).padStart(2, '0')).join(':');
  }
  function paceText(seconds) {
    if (!Number.isFinite(seconds) || seconds <= 0) return '—';
    const s = Math.round(seconds), m = Math.floor(s / 60);
    return `${m}:${String(s % 60).padStart(2, '0')} /km`;
  }
  function parsePaceInput(text) {
    const raw = String(text || '').trim();
    if (/^\d+:\d{1,2}$/.test(raw)) {
      const [m, s] = raw.split(':').map(Number);
      if (s >= 60) throw new Error('配速秒数需小于 60');
      return m * 60 + s;
    }
    const n = Number(raw);
    if (!Number.isFinite(n) || n <= 0) throw new Error('配速格式示例：5:40 或 340');
    return n > 30 ? n : n * 60;
  }
  function bridgeReady() {
    if (!sportApi || typeof sportApi.http !== 'function') {
      throw new Error('当前宿主未提供运动网络桥，请更新静水客户端后在小程序中打开');
    }
  }
  function makeApi(options = {}) {
    bridgeReady();
    return new SwApi.SwApi({
      http: (params) => sportApi.http(params),
      identity,
      session,
      manualCaptcha: $('manual-captcha') && $('manual-captcha').checked,
      onCaptcha: options.onCaptcha || showCaptcha,
      log: logLine,
    });
  }
  function saveIdentity() { identity = SwApi.normalizeIdentity(identity); writeJson(LS_IDENTITY, identity); }
  function refreshAccount() {
    const logged = Boolean(session && session.token && Number(session.uid) > 0);
    $('logout').disabled = !logged;
    $('load-policy').disabled = !logged;
    $('generate').disabled = !logged;
    const info = $('account-info');
    if (logged) {
      info.hidden = false;
      info.innerHTML = `<span>UID <b>${session.uid}</b></span><span>校区 unid <b>${session.unid}</b></span><span>账号 <b>${session.username || ''}</b></span><span>昵称 <b>${session.name || '—'}</b></span>`;
      setStatus($('login-status'), '已登录，可读取策略并生成记录', 'ok');
    } else {
      info.hidden = true;
      $('submit').disabled = true;
      setStatus($('login-status'), '尚未登录');
    }
  }

  function showCaptcha(challenge) {
    return new Promise((resolve, reject) => {
      captchaResolve = resolve;
      captchaReject = reject;
      const bg = $('captcha-bg'), slice = $('captcha-slice'), range = $('captcha-range');
      bg.src = 'data:image/png;base64,' + challenge.bgBase64;
      slice.src = 'data:image/png;base64,' + challenge.sliceBase64;
      const max = Math.max(0, 220);
      range.max = String(max);
      const initial = Math.max(0, Math.min(max, Math.round(challenge.autoDistance || 0)));
      range.value = String(initial);
      const ypos = Number(challenge.ypos || 0);
      const apply = () => {
        const value = Number(range.value);
        $('captcha-distance').textContent = String(value);
        slice.style.left = ((value / 300) * 100) + '%';
        slice.style.top = ((Math.max(0, Math.min(120, ypos)) / 200) * 100) + '%';
      };
      range.oninput = apply;
      apply();
      $('captcha-info').textContent = `自动识别参考缺口：${challenge.autoDistance || 0} px。可拖动滑块调整后确认。`;
      $('captcha-modal').hidden = false;
    });
  }
  function closeCaptcha(ok) {
    $('captcha-modal').hidden = true;
    const resolve = captchaResolve, reject = captchaReject;
    captchaResolve = null; captchaReject = null;
    if (!resolve) return;
    if (ok) resolve(Number($('captcha-range').value));
    else reject(new Error('captcha_cancelled'));
  }

  async function doLogin() {
    const username = $('username').value.trim();
    const password = $('password').value;
    if (!username || !password) { setStatus($('login-status'), '请输入账号和密码', 'err'); return; }
    $('login').disabled = true;
    setStatus($('login-status'), '正在登录并处理验证码…');
    try {
      const api = makeApi();
      const sess = await api.login(username, password, { manualCaptcha: $('manual-captcha').checked });
      session = sess;
      writeJson(LS_SESSION, session);
      saveIdentity();
      $('password').value = '';
      logLine(`登录成功：uid=${session.uid} unid=${session.unid}`);
      refreshAccount();
      await doLoadPolicy(true);
    } catch (err) {
      const msg = err && err.message ? err.message : String(err);
      setStatus($('login-status'), '登录失败：' + msg, 'err');
      logLine('登录失败：' + msg);
    } finally {
      $('login').disabled = false;
    }
  }

  async function doLogout() {
    session = { uid: 0, token: '', unid: 0, name: '', username: '' };
    writeJson(LS_SESSION, session);
    policy = null;
    currentTrack = null;
    $('preview').hidden = true;
    $('submit').disabled = true;
    refreshAccount();
    setStatus($('policy-status'), '已退出登录');
    logLine('已退出登录');
  }

  async function doLoadPolicy(silent) {
    if (!session || !session.token) { if (!silent) setStatus($('policy-status'), '请先登录', 'err'); return null; }
    try {
      const api = makeApi();
      const p = await api.fetchPolicy();
      policy = p;
      const parts = [];
      if (p.minDistance) parts.push(`最低距离 ${(p.minDistance / 1000).toFixed(2)} km`);
      if (p.paceFast && p.paceSlow) parts.push(`配速 ${paceText(p.paceFast)} ~ ${paceText(p.paceSlow)}`);
      if (p.stepBottom || p.stepTop) parts.push(`步频 ${p.stepBottom || '-'} ~ ${p.stepTop || '-'} 步/分`);
      if (p.faceVerify) parts.push('需要人脸抽查');
      setStatus($('policy-status'), '学校策略：' + (parts.join(' ｜ ') || '接口未下发额外限制'), 'ok');
      logLine('策略读取成功：' + (parts.join('；') || '无额外限制'));
      return p;
    } catch (err) {
      const msg = err && err.message ? err.message : String(err);
      setStatus($('policy-status'), '策略读取失败：' + msg, 'err');
      logLine('策略读取失败：' + msg);
      return null;
    }
  }

  function loadParams() {
    const p = readJson(LS_PARAMS, {});
    for (const [id, key] of [['start-lat', 'startLat'], ['start-lon', 'startLon'], ['distance', 'distance'], ['pace', 'pace'], ['cadence', 'cadence'], ['weight', 'weight'], ['address', 'address'], ['start-time', 'startTime']]) {
      if (p[key] !== undefined && p[key] !== null && $(id)) $(id).value = p[key];
    }
  }
  function saveParams() {
    writeJson(LS_PARAMS, {
      startLat: $('start-lat').value, startLon: $('start-lon').value,
      distance: $('distance').value, pace: $('pace').value,
      cadence: $('cadence').value, weight: $('weight').value, address: $('address').value, startTime: $('start-time').value,
    });
  }

  async function doGenerate() {
    if (!session || !session.token) { setStatus($('policy-status'), '请先登录', 'err'); return; }
    try {
      if (!policy) await doLoadPolicy(true);
      const lat = Number($('start-lat').value);
      const lon = Number($('start-lon').value);
      if (!Number.isFinite(lat) || !Number.isFinite(lon)) throw new Error('请先填写起点纬度和经度');
      const distanceKm = Number($('distance').value);
      const paceSec = parsePaceInput($('pace').value);
      const weight = Number($('weight').value) || 62;
      const cadence = Number($('cadence').value) || 0;
      if (policy) {
        if (policy.minDistance && distanceKm * 1000 < policy.minDistance) {
          throw new Error(`学校最低距离 ${(policy.minDistance / 1000).toFixed(2)} km，请调高距离`);
        }
        if (policy.paceFast && policy.paceSlow && (paceSec < policy.paceFast || paceSec > policy.paceSlow)) {
          throw new Error(`配速需在 ${paceText(policy.paceFast)} ~ ${paceText(policy.paceSlow)} 之间`);
        }
        if (policy.stepBottom && cadence && cadence < policy.stepBottom) throw new Error(`步频不能低于 ${policy.stepBottom}`);
        if (policy.stepTop && cadence && cadence > policy.stepTop) throw new Error(`步频不能高于 ${policy.stepTop}`);
      }
      const duration = Math.max(30, Math.round(distanceKm * paceSec));
      let startMs = Date.now() - duration * 1000 - 120000;
      if ($('start-time').value) {
        const picked = new Date($('start-time').value).getTime();
        if (!Number.isFinite(picked)) throw new Error('开始时间格式无效');
        if (picked > Date.now() - 60000) throw new Error('开始时间需早于当前至少 1 分钟');
        startMs = picked;
      }
      const track = Run.generateTrack({
        startLat: lat, startLon: lon, distanceKm, paceSecPerKm: paceSec,
        cadence, weight, startMs, elevationBase: 35, seed: (Date.now() & 0xffffff) ^ Math.round(distanceKm * 1000),
      });
      const built = Run.buildRecordBody(track, {
        uid: session.uid, unid: session.unid,
        policy: policy ? policy.policy : 0,
        policyTs: policy ? policy.policyTs : 0,
        minDistance: policy && policy.minDistance ? policy.minDistance : 2000,
        weight, faceCheck: policy && policy.faceVerify ? 1 : 0,
        address: $('address').value.trim(), sportType: 4,
      });
      const m = built.meta;
      if (policy && policy.minRunTime && m.total_time < policy.minRunTime) throw new Error(`学校最低运动时长 ${policy.minRunTime} 秒，请增加距离或放慢配速`);
      if (policy && policy.minSteps && m.total_steps < policy.minSteps) throw new Error(`学校最低步数 ${policy.minSteps} 步，请提高步频或距离`);
      currentTrack = track;
      if (window.RunJournalMap) window.RunJournalMap.drawTrack(track.points);
      saveParams();
      $('preview').hidden = false;
      $('preview').innerHTML = `
        <div class="metrics">
          <div>距离<b>${(m.total_dis / 1000).toFixed(2)} km</b></div>
          <div>用时<b>${timeText(m.total_time)}</b></div>
          <div>配速<b>${paceText(m.total_time * 1000 / m.total_dis)}</b></div>
          <div>步数<b>${m.total_steps}</b></div>
          <div>平均步频<b>${m.avg_step_freq} 步/分</b></div>
          <div>热量<b>${m.calorie} kcal</b></div>
          <div>爬升<b>${Math.round(m.ascent)} m</b></div>
          <div>轨迹点<b>${m.points.length}</b></div>
        </div>
        <div>运动类型：自由跑 ｜ 签名：<code>${built.body.signature}</code></div>
        <div class="hint">开始时间：${new Date(m.start_ms).toLocaleString('zh-CN', { hour12: false })}（已自动放在两分钟前）</div>`;
      $('submit').disabled = false;
      logLine(`已生成记录轨迹：${m.points.length} 点，${(m.total_dis / 1000).toFixed(2)} km，${timeText(m.total_time)}，签名 ${built.body.signature}`);
      setStatus($('policy-status'), '记录预览已生成，确认后可提交', 'ok');
    } catch (err) {
      const msg = err && err.message ? err.message : String(err);
      setStatus($('policy-status'), '生成失败：' + msg, 'err');
      logLine('生成失败：' + msg);
    }
  }

  async function doSubmit() {
    if (!session || !session.token) { setStatus($('policy-status'), '请先登录', 'err'); return; }
    if (!currentTrack) { setStatus($('policy-status'), '请先生成运动记录', 'err'); return; }
    $('submit').disabled = true;
    setStatus($('policy-status'), '正在提交记录…');
    try {
      if (!policy) await doLoadPolicy(true);
      const api = makeApi();
      const result = await api.submitTrack(currentTrack, {
        policy: policy || {}, weight: Number($('weight').value) || 62,
        address: $('address').value.trim(), sportType: 4,
      });
      if (!result.rrid) {
        const err = result.response && (result.response.message || result.response.msg || ('error ' + result.response.error));
        throw new Error('服务端未返回记录编号：' + (err || '未知响应'));
      }
      logLine(`提交成功：rrid=${result.rrid}`);
      const ledger = readJson(LS_LEDGER, []);
      ledger.unshift({ rrid: result.rrid, time: new Date().toISOString(), distance: result.meta.total_dis, duration: result.meta.total_time, steps: result.meta.total_steps });
      if (ledger.length > 50) ledger.length = 50;
      writeJson(LS_LEDGER, ledger);
      setStatus($('policy-status'), `提交成功，记录编号 rrid=${result.rrid}`, 'ok');
      $('preview').insertAdjacentHTML('beforeend', `<div class="status ok">提交成功：rrid=${result.rrid}</div>`);
    } catch (err) {
      const msg = err && err.message ? err.message : String(err);
      setStatus($('policy-status'), '提交失败：' + msg, 'err');
      logLine('提交失败：' + msg);
      $('submit').disabled = false;
    }
  }

  // ---- tabs ----
  function bindTabs() {
    document.querySelectorAll('.tabs button').forEach((btn) => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('.tabs button').forEach((b) => b.classList.toggle('active', b === btn));
        document.querySelectorAll('.tab-panel').forEach((p) => { p.hidden = p.id !== 'tab-' + btn.dataset.tab; });
      });
    });
  }

  // ---- GPX ----
  function bindGpx() {
    const trace = $('trace'), notice = $('notice');
    function plot(segments) {
      if (!segments.length || !segments[0].length) return;
      const first = segments[0][0];
      const factor = Math.cos(first.lat * Math.PI / 180);
      let left = Infinity, right = -Infinity, top = Infinity, bottom = -Infinity;
      const paths = segments.map((points) => points.map((p) => {
        const x = ((p.lon - first.lon + 540) % 360 - 180) * factor, y = first.lat - p.lat;
        left = Math.min(left, x); right = Math.max(right, x);
        top = Math.min(top, y); bottom = Math.max(bottom, y);
        return [x, y];
      }));
      const scale = Math.min(436 / Math.max(1e-9, right - left), 192 / Math.max(1e-9, bottom - top));
      trace.setAttribute('d', paths.map((points) => points.map(([x, y], i) =>
        (i ? 'L' : 'M') + (240 + (x - (left + right) / 2) * scale).toFixed(1) + ' ' + (115 + (y - (top + bottom) / 2) * scale).toFixed(1)
      ).join('')).join(''));
    }
    async function load(read) {
      $('choose').disabled = true;
      try {
        const { text, name } = await read();
        const track = RunSport.parse(text);
        plot(track.segments);
        $('km').textContent = track.km.toFixed(2);
        $('pace-out').textContent = timeText(track.pace);
        $('duration').textContent = timeText(track.seconds);
        $('climb').textContent = Number.isFinite(track.climb) ? Math.round(track.climb) : '—';
        $('label').textContent = name;
        const first = track.segments[0][0];
        $('start-lat').value = Number(first.lat).toFixed(6);
        $('start-lon').value = Number(first.lon).toFixed(6);
        saveParams();
        notice.textContent = `${track.segments.length} 段轨迹 · 不跨段累加；已把起点填入运动世界页。`;
        logLine(`导入 GPX：${name}，${track.km.toFixed(2)} km`);
      } catch (e) {
        notice.textContent = ({ cancelled: '已取消选择', invalid_file: '请选择 4 MB 内的 GPX 文件' })[e.message] || e.message;
      } finally { $('choose').disabled = false; }
    }
    $('choose').onclick = () => nativePick ? load(() => sportApi.pickGpx()) : $('file').click();
    $('file').onchange = () => {
      const file = $('file').files[0];
      $('file').value = '';
      if (file) load(async () => {
        if (!/\.gpx$/i.test(file.name) || file.size > 4194304) throw Error('invalid_file');
        return { name: file.name, text: await file.text() };
      });
    };
  }

  // ---- tools ----
  function bindTools() {
    const calcPlan = () => {
      try {
        const result = RunSport.plan(Number($('plan-distance').value), Number($('speed').value), $('unit').value);
        $('finish').textContent = timeText(result.seconds);
        $('detail').textContent = `${paceText(result.pace)} ｜ ${result.speed.toFixed(2)} km/h`;
      } catch (e) {
        $('finish').textContent = '—';
        $('detail').textContent = e.message;
      }
    };
    $('plan-distance').oninput = $('speed').oninput = calcPlan;
    $('unit').onchange = () => {
      const value = Number($('speed').value);
      if (value > 0) $('speed').value = +(1000 / (60 * value)).toFixed(5);
      calcPlan();
    };
    document.querySelectorAll('.chips button').forEach((btn) => {
      btn.onclick = () => { $('plan-distance').value = parseFloat(btn.textContent); calcPlan(); };
    });
    calcPlan();
    $('weather').onclick = async () => {
      $('weather').disabled = $('city').disabled = true;
      $('forecast').textContent = '正在获取天气…';
      try {
        const { temperature, rain, wind } = await sportApi.weather($('city').value);
        $('forecast').textContent = `${temperature} ℃ · 降水 ${rain} mm · 风 ${wind} km/h · Open-Meteo`;
      } catch (e) {
        $('forecast').textContent = e.message === 'busy' ? '请稍后再查询' : '天气暂不可用，不影响本地记录。';
      } finally { $('weather').disabled = $('city').disabled = false; }
    };
  }
  async function connectCapabilities() {
    try {
      if (!sportApi) throw new Error('no_sport');
      const caps = await sportApi.capabilities();
      nativePick = caps.pickGpx === true;
      for (const city of caps.cities || []) $('city').add(new Option(city, city));
      $('weather').disabled = false;
      if (!caps.http) logLine('提示：当前客户端运动桥未开启第三方请求能力，请更新客户端。');
    } catch (_) {
      $('forecast').textContent = '宿主未授权天气服务；配速计算和本地 GPX 导入仍可使用。';
    }
  }

  // ---- bootstrap ----
  function bindSport() {
    $('login').onclick = doLogin;
    $('logout').onclick = doLogout;
    $('load-policy').onclick = () => doLoadPolicy(false);
    $('generate').onclick = doGenerate;
    $('submit').onclick = doSubmit;
    $('captcha-confirm').onclick = () => closeCaptcha(true);
    $('captcha-cancel').onclick = () => closeCaptcha(false);
    $('captcha-modal').addEventListener('click', (e) => { if (e.target === $('captcha-modal')) closeCaptcha(false); });
    for (const id of ['start-lat', 'start-lon', 'distance', 'pace', 'cadence', 'weight', 'address', 'start-time']) {
      $(id).addEventListener('change', saveParams);
    }
  }
  async function boot() {
    bindTabs(); bindGpx(); bindTools(); bindSport();
    await loadHostStorage();
    identity = SwApi.normalizeIdentity(readJson(LS_IDENTITY, null));
    session = readJson(LS_SESSION, null) || { uid: 0, token: '', unid: 0, name: '', username: '' };
    loadParams();
    if (session && !session.uid) session = { uid: 0, token: '', unid: 0, name: '', username: '' };
    refreshAccount();
    if (window.RunJournalMap) await window.RunJournalMap.init();
    await connectCapabilities();
    if (session && session.token) {
      logLine('检测到已保存登录会话');
      await doLoadPolicy(true);
    }
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
  else boot();
})();
