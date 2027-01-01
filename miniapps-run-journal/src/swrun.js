(function (root) {
  'use strict';
  const C = root.RunSwCrypto;
  const uploadOrder = [
    'sportType', 'totalTime', 'totalDis', 'speed', 'startTime', 'stopTime',
    'complete', 'selDistance', 'unCompleteReason', 'getPrize', 'status',
    'uuid', 'uid', 'avgStepFreq', 'totalSteps', 'selectedUnid', 'calorie',
    'policy', 'selRunTime', 'validDis', 'validTime', 'useMobilityTools',
    'errorCode', 'geeToken', 'unauthorized', 'themeId', 'faceCheck',
    'goalId', 'address', 'avgPower', 'totalAscent',
  ];

  function roundTo(v, nd) {
    const f = Math.pow(10, nd);
    return Math.floor(Math.abs(v) * f + 0.5) / f * (v >= 0 ? 1 : -1);
  }

  function androidValue(v) {
    if (v === null || v === undefined) return 'null';
    if (typeof v === 'boolean') return v ? 'true' : 'false';
    if (typeof v === 'string') return v;
    if (typeof v === 'number') {
      if (!Number.isInteger(v) && Math.abs(v) < 1e15) {
        if (v === Math.trunc(v)) return v.toFixed(1);
        return String(v);
      }
      return String(v);
    }
    return String(v);
  }

  function buildSignMap(values, hasRoomId) {
    const list = [];
    for (const key of uploadOrder) {
      if (Object.prototype.hasOwnProperty.call(values, key)) list.push([key, androidValue(values[key])]);
    }
    if (hasRoomId && Object.prototype.hasOwnProperty.call(values, 'roomId')) {
      list.push(['roomId', androidValue(values.roomId)]);
    }
    return list.filter(([key]) => key.toLowerCase() !== 'signature');
  }

  function originalSign(values, hasRoomId) {
    const list = buildSignMap(values, hasRoomId).slice().sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
    return list.map(([k, v]) => `${k}=${v}`).join('&');
  }

  function signature(values, hasRoomId) {
    const list = buildSignMap(values, hasRoomId).slice().sort((a, b) => {
      const al = a[0].toLowerCase(), bl = b[0].toLowerCase();
      return al < bl ? -1 : al > bl ? 1 : 0;
    });
    const query = list.map(([k, v]) => `${k}=${v}`).join('&');
    return C.md5Hex(query + C.SALT);
  }

  function prepPoints(track) {
    const raw = track && Array.isArray(track.points) ? track.points : [];
    if (!raw.length) throw new Error('轨迹无 points 数据');
    const startMs = Number(raw[0].ts);
    const norm = [];
    for (const p of raw) {
      const tRel = (Number(p.ts) - startMs) / 1000;
      const cadence = Number(p.cadence || 0);
      norm.push(Object.assign({}, p, {
        t_rel: tRel,
        lat: Number(p.lat || 0),
        lon: Number(p.lon || 0),
        dist: Number(p.dist || 0),
        ele: Number(p.ele || 0),
        _cadence: cadence,
      }));
    }
    let totalSteps = 0;
    for (let i = 0; i < norm.length; i += 1) {
      const q = norm[i];
      if (i === 0) { q.steps = 0; continue; }
      const dt = q.t_rel - norm[i - 1].t_rel;
      totalSteps += (norm[i - 1]._cadence + q._cadence) / 2 / 60 * dt;
      q.steps = totalSteps;
    }
    const last = norm[norm.length - 1];
    const totalDis = Number(last.dist);
    const totalTime = Math.round(last.t_rel);
    return { points: norm, totalDis, totalTime, totalStepsRaw: Math.round(totalSteps), startMs };
  }

  function trackStream(points) {
    const segs = [];
    for (let i = 1; i < points.length; i += 1) {
      const a = points[i - 1], b = points[i];
      const t0 = Number(a.t_rel !== undefined ? a.t_rel : (a.ts || 0) / 1000);
      const t1 = Number(b.t_rel !== undefined ? b.t_rel : (b.ts || 0) / 1000);
      if (t1 <= t0) continue;
      segs.push([t1 - t0, Number(b.dist || 0) - Number(a.dist || 0), Number(b.steps || 0) - Number(a.steps || 0)]);
    }
    return segs;
  }

  function streamReader(segs) {
    let index = 0;
    let rem = segs.length ? segs[0].slice() : [0, 0, 0];
    function take(sec) {
      let d = 0, s = 0;
      let left = sec;
      while (left > 1e-9) {
        if (index >= segs.length) break;
        let [rt, rd, rs] = rem;
        if (rt <= 1e-9) {
          index += 1;
          if (index < segs.length) rem = segs[index].slice();
          continue;
        }
        const k = left < rt ? left : rt;
        const f = k / rt;
        d += rd * f;
        s += rs * f;
        rem = [rt - k, rd - rd * f, rs - rs * f];
        left -= k;
        if (rem[0] <= 1e-9) {
          index += 1;
          if (index < segs.length) rem = segs[index].slice();
        }
      }
      return [d, s];
    }
    return take;
  }

  function winState(startMs, k) {
    let h = (Math.imul(startMs >>> 0, 1103515245) + Math.imul(k + 1, 12345) + 1013904223) >>> 0;
    h ^= h >>> 13;
    h = Math.imul(h, 1274126177) >>> 0;
    h ^= h >>> 16;
    return ((h >>> 0) % 100) < 5 ? 2 : 0;
  }

  function seededUnit(seed) {
    let s = (seed >>> 0) || 1;
    s ^= s << 13; s >>>= 0;
    s ^= s >>> 17;
    s ^= s << 5; s >>>= 0;
    return (s >>> 0) / 4294967296;
  }

  function androidTensec(points, startMs, totalTime, kind) {
    const take = streamReader(trackStream(points));
    const out = [];
    const nWin = Math.floor(totalTime / 10);
    const strideSamples = [];
    for (const p of points) {
      const st = Number(p.stride_cm || 0);
      if (st > 0) {
        const tv = p.t_rel !== undefined ? p.t_rel : Number(p.ts || 0) / 1000;
        strideSamples.push([Number(tv), st]);
      }
    }
    let strideBase = 0;
    if (points.length) {
      const td = Number(points[points.length - 1].dist || 0);
      const ts = Number(points[points.length - 1].steps || 0);
      if (td > 0 && ts > 0) strideBase = td / ts * 100;
    }
    if (strideBase <= 0 && strideSamples.length) {
      strideBase = strideSamples.reduce((acc, x) => acc + x[1], 0) / strideSamples.length;
    }
    let stepCarry = 0;
    for (let k = 0; k < nWin; k += 1) {
      const lo = k * 10;
      const hi = Math.min(lo + 10, totalTime);
      let [dist, stepsN] = take(hi - lo);
      dist = roundTo(Math.max(dist, 0), 4);
      if (kind === 'steps') {
        const exact = Math.max(stepsN, 0) + stepCarry;
        stepsN = Math.trunc(exact);
        stepCarry = exact - stepsN;
      } else {
        stepsN = Math.trunc(Math.max(stepsN, 0));
      }
      let avgDiff = 0, maxDiff = 0, minDiff = 1000;
      if (kind === 'steps') {
        const inWin = strideSamples.filter(([tv]) =>
          tv >= lo - 1e-9 && (k < nWin - 1 ? tv < hi - 1e-9 : tv <= hi + 1e-9));
        if (inWin.length) {
          avgDiff = roundTo(inWin.reduce((acc, x) => acc + x[1], 0) / inWin.length, 2);
        } else if (dist > 0 && stepsN > 0) {
          avgDiff = roundTo(dist / stepsN * 100, 2);
        }
        if (avgDiff > 0) {
          const seed = ((startMs >>> 0) ^ Math.imul(lo + 1, 1000003) ^ Math.imul(stepsN, 9176)) >>> 0;
          const r1 = seededUnit(seed) * 0.07 + 0.79;
          const r2 = seededUnit((seed ^ 0x9e3779b9) >>> 0) * 0.18 + 1.10;
          const base = strideBase > 0 ? strideBase : avgDiff;
          minDiff = roundTo(base * r1, 2);
          maxDiff = roundTo(base * r2, 2);
        }
      }
      const begin = startMs + lo * 1000;
      const end = startMs + hi * 1000;
      const qn = Math.floor(k / 3);
      const winId = k + 1;
      if (kind === 'speed') {
        out.push({ beginTime: begin, distance: dist, endTime: end, flag: startMs, id: winId, queueNum: qn, state: winState(startMs, k) });
      } else {
        out.push({ avgDiff, beginTime: begin, endTime: end, flag: startMs, id: winId, maxDiff, minDiff, queueNum: qn, state: 0, stepsNum: stepsN });
      }
    }
    return out;
  }

  function totalAscent(points) {
    if (!points.length) return 0;
    const tsec = (p) => p.t_rel !== undefined ? Number(p.t_rel || 0) : Number(p.ts || 0) / 1000;
    const pts = points.slice().sort((a, b) => tsec(a) - tsec(b));
    const eles = pts.map((p) => roundTo(Number(p.ele || 0), 2));
    const times = pts.map(tsec);
    const sm = [];
    let lo = 0, acc = 0;
    for (let i = 0; i < eles.length; i += 1) {
      acc += eles[i];
      while (times[i] - times[lo] > 30) { acc -= eles[lo]; lo += 1; }
      sm.push(acc / (i - lo + 1));
    }
    let gain = 0;
    for (let i = 1; i < sm.length; i += 1) if (sm[i] > sm[i - 1]) gain += sm[i] - sm[i - 1];
    return roundTo(0.40 * gain, 2);
  }

  function avgPower(weight, totalDis, totalTime) {
    if (totalTime <= 0) return 0;
    const speed = totalDis / totalTime;
    if (speed <= 0) return 0;
    return Math.round(roundTo(weight * speed * 0.98, 0));
  }

  function officialKcal(weight, totalTime, totalDis) {
    if (totalTime <= 0 || weight <= 0) return 0;
    const km = totalDis / 1000;
    return Math.round(roundTo(weight * km * 1.036, 0));
  }

  function buildRecordBody(track, opts = {}) {
    const prep = prepPoints(track);
    const { points, totalDis, totalTime, totalStepsRaw, startMs } = prep;
    const stopMs = startMs + totalTime * 1000;
    const ascent = totalAscent(points);
    const spTen = androidTensec(points, startMs, totalTime, 'speed');
    const stTen = androidTensec(points, startMs, totalTime, 'steps');
    const winDis = spTen.reduce((a, x) => a + x.distance, 0);
    const winSteps = stTen.reduce((a, x) => a + x.stepsNum, 0);
    const totalDisI = Math.round(roundTo(Math.max(winDis, totalDis), 0));
    const totalSteps = winSteps > 0 ? winSteps : totalStepsRaw;
    const weight = Number(opts.weight || 62);
    const power = avgPower(weight, totalDisI, totalTime);
    const kcal = officialKcal(weight, totalTime, totalDisI);
    const runUuid = C.uuidV4().toLowerCase();
    const disCeil = Math.ceil(totalDisI * 100) / 100;
    const speed = disCeil ? Math.round(totalTime / disCeil * 50 / 3 * 1000) : 0;
    const avgStepFreq = (totalTime && totalSteps) ? Math.max(1, Math.round(roundTo(totalSteps / totalTime * 60, 0))) : 0;
    const body = {
      allLocJson: '',
      sportType: opts.sportType === undefined ? 4 : opts.sportType,
      policy: opts.policy === undefined ? 0 : opts.policy,
      totalTime,
      startTime: startMs,
      stopTime: stopMs,
      getPrize: false,
      status: 0,
      uuid: runUuid,
      uid: opts.uid,
      selectedUnid: opts.unid,
      selRunTime: totalTime,
      selDistance: opts.minDistance === undefined ? 2000 : opts.minDistance,
      totalDis: totalDisI,
      speed,
      validDis: totalDisI,
      validTime: totalTime,
      complete: true,
      unCompleteReason: 0,
      calorie: kcal,
      useMobilityTools: 0,
      faceCheck: opts.faceCheck === undefined ? 0 : opts.faceCheck,
      totalAscent: Math.round(roundTo(ascent, 0)),
      avgPower: power,
      speedPerTenSec: spTen,
      isUpload: false,
      more: false,
      latitude: 0.0,
      longitude: 0.0,
      maxRunTime: 0,
      minSteps: 0,
      errorCode: 0,
      geeToken: opts.geeToken || '',
      unauthorized: 0,
      themeId: 0,
      goalId: null,
      address: opts.address || '',
    };
    if (opts.fivePointJson) body.fivePointJson = opts.fivePointJson;
    body.totalSteps = totalSteps;
    body.avgStepFreq = avgStepFreq;
    body.stepsPerTenSec = stTen;
    body.signature = signature(body, false);
    body.originalSign = originalSign(body, false);
    return {
      body,
      meta: {
        uuid: runUuid, start_ms: startMs, total_dis: totalDisI, total_time: totalTime,
        total_steps: totalSteps, avg_step_freq: avgStepFreq, speed, calorie: kcal,
        avg_power: power, ascent, sport_type: body.sportType, win_dis_sum: winDis,
        win_steps_sum: winSteps, points,
      },
    };
  }

  // ---- lightweight deterministic loop generator compatible with buildRecordBody ----
  function mulberry32(seed) {
    let a = seed >>> 0;
    return function () {
      a = (a + 0x6d2b79f5) >>> 0;
      let t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  function defaultCadenceForPace(paceSec) {
    const cad = Math.round(180 - (paceSec - 249) * 0.14);
    return Math.max(150, Math.min(190, cad));
  }

  function generateTrack(options = {}) {
    const startLat = Number(options.startLat);
    const startLon = Number(options.startLon);
    const distanceKm = Number(options.distanceKm);
    const paceSec = Number(options.paceSecPerKm);
    if (!Number.isFinite(startLat) || Math.abs(startLat) > 90) throw new Error('起点纬度无效');
    if (!Number.isFinite(startLon) || Math.abs(startLon) > 180) throw new Error('起点经度无效');
    if (!Number.isFinite(distanceKm) || distanceKm < 0.2 || distanceKm > 50) throw new Error('距离需在 0.2~50 km 之间');
    if (!Number.isFinite(paceSec) || paceSec < 120 || paceSec > 1200) throw new Error('配速需在 2:00~20:00 /km 之间');
    const totalDist = distanceKm * 1000;
    const duration = Math.max(30, Math.round(distanceKm * paceSec));
    const startMs = options.startMs ? Math.round(options.startMs) : Math.round(Date.now() - duration * 1000 - 120000);
    const weight = Number(options.weight || 62);
    const baseCad = Number(options.cadence || 0) > 0 ? Number(options.cadence) : defaultCadenceForPace(paceSec);
    const seed = (Number(options.seed) || (Math.floor(startMs / 1000) ^ Math.round(distanceKm * 1000))) >>> 0;
    const rng = mulberry32(seed);
    const n = Math.max(6, Math.min(1600, Math.round(duration / 5)));
    const totalMs = duration * 1000;
    const intervals = [];
    let remain = totalMs;
    let weightSum = 0;
    const weights = [];
    for (let i = 0; i < n; i += 1) {
      const w = 1 + (rng() - 0.5) * 0.06;
      weights.push(w); weightSum += w;
    }
    let allocated = 0;
    for (let i = 0; i < n; i += 1) {
      const ms = i === n - 1 ? totalMs - allocated : Math.max(1200, Math.round(totalMs * weights[i] / weightSum));
      intervals.push(ms); allocated += ms;
    }
    if (allocated !== totalMs) intervals[n - 1] += totalMs - allocated;
    const totalEff = intervals.reduce((a, b) => a + b, 0);
    // normalize intervals exactly
    const scale = totalMs / totalEff;
    let accMs = 0;
    for (let i = 0; i < n - 1; i += 1) {
      intervals[i] = Math.max(1000, Math.round(intervals[i] * scale));
      accMs += intervals[i];
    }
    intervals[n - 1] = totalMs - accMs;
    if (intervals[n - 1] < 500) { intervals[n - 2] += intervals[n - 1]; intervals[n - 1] = 500; }

    const speedFactors = [];
    let speedWeight = 0;
    for (let i = 0; i < n; i += 1) {
      const base = 1 + Math.sin(i / 17 + seed % 7) * 0.045 + (rng() - 0.5) * 0.035;
      const f = Math.max(0.86, Math.min(1.14, base));
      speedFactors.push(f); speedWeight += f;
    }
    const radiusM = totalDist / (2 * Math.PI);
    const latRad = startLat * Math.PI / 180;
    const centerLat = startLat;
    const centerLon = startLon;
    const cosLat = Math.max(0.05, Math.cos(centerLat * Math.PI / 180));
    const baseEle = options.elevationBase !== undefined && Number.isFinite(Number(options.elevationBase))
      ? Number(options.elevationBase) : (32 + rng() * 10);
    const points = [];
    let cumDist = 0;
    let accT = 0;
    let cumWeight = speedWeight;
    // distribute intervals as weights: interval_i = totalTime * weight_i / sum
    let timeWeights = intervals.map((ms) => ms);
    let timeWeightSum = timeWeights.reduce((a, b) => a + b, 0);
    for (let i = 0; i <= n; i += 1) {
      const tRel = i === 0 ? 0 : Math.min(duration, (accT / timeWeightSum) * duration);
      const frac = tRel / duration;
      const angle = frac * Math.PI * 2;
      const r = radiusM * (1 + 0.018 * Math.sin(3 * angle + seed % 11) + (rng() - 0.5) * 0.006);
      const lat = centerLat + (Math.sin(angle) * r) / 111320;
      const lon = centerLon + (Math.cos(angle) * r) / (111320 * cosLat);
      const ele = baseEle + Math.sin(angle * 2 + 0.4) * 1.8 + Math.sin(angle * 7 + 1.1) * 0.5;
      const cadence = Math.max(120, Math.min(220, baseCad + Math.sin(angle * 5 + 0.7) * 1.8 + (rng() - 0.5) * 1.2));
      let speedMps;
      const localFactor = i === 0 ? speedFactors[0] : speedFactors[Math.min(n - 1, i - 1)];
      speedMps = (totalDist / duration) * localFactor;
      const stride = Math.max(35, Math.min(180, speedMps * 60 / cadence * 100));
      points.push({
        ts: Math.round(startMs + tRel * 1000),
        lat: roundTo(lat, 7),
        lon: roundTo(lon, 7),
        ele: roundTo(ele, 2),
        dist: roundTo(cumDist, 3),
        cadence: roundTo(cadence, 2),
        stride_cm: roundTo(stride, 2),
        speed: roundTo(speedMps, 3),
      });
      if (i < n) {
        accT += timeWeights[i];
        const segmentDist = totalDist * (speedFactors[i] / speedWeight);
        cumDist += segmentDist;
      }
    }
    // enforce exact final distance and timestamps for record construction
    points[points.length - 1].dist = Math.round(totalDist * 1000) / 1000;
    points[points.length - 1].ts = startMs + duration * 1000;
    points[points.length - 1].lat = points[0].lat;
    points[points.length - 1].lon = points[0].lon;
    points[0].ts = startMs;
    return {
      points,
      metrics: {
        distance_m: totalDist,
        duration_s: duration,
        avg_cadence: baseCad,
        start_ms: startMs,
        start_time: new Date(startMs).toISOString(),
      },
      params: { startLat, startLon, distanceKm, paceSecPerKm: paceSec, weight, seed },
    };
  }

  root.RunSwRun = Object.freeze({
    androidValue, buildSignMap, originalSign, signature, prepPoints,
    androidTensec, totalAscent, avgPower, officialKcal, buildRecordBody,
    generateTrack, roundTo, defaultCadenceForPace,
  });
  if (typeof module !== 'undefined' && module.exports) module.exports = root.RunSwRun;
})(typeof window !== 'undefined' ? window : globalThis);
