(function (root) {
  'use strict';
  const radians = Math.PI / 180;
  function distance(a, b) {
    const h = Math.sin((a.lat - b.lat) * radians / 2) ** 2 +
      Math.cos(a.lat * radians) * Math.cos(b.lat * radians) * Math.sin((a.lon - b.lon) * radians / 2) ** 2;
    return 12742000 * Math.asin(Math.sqrt(Math.min(1, h)));
  }
  function time(seconds) {
    if (!Number.isFinite(seconds) || seconds < 0) return '—';
    const s = Math.round(seconds), m = Math.floor(s / 60);
    return [Math.floor(m / 60), m % 60, s % 60].slice(m >= 60 ? 0 : 1)
      .map(n => String(n).padStart(2, '0')).join(':');
  }
  function plan(km, value, unit) {
    const pace = unit === 'm/s' ? 1000 / value : value * 60;
    if (![km, value, pace].every(n => Number.isFinite(n) && n > 0) || km > 1000 || pace > 36000) throw Error('请检查里程和配速');
    return {pace, seconds:km * pace, speed:3600 / pace};
  }
  function parse(text) {
    if (!text || text.length > 4194304 || /<!DOCTYPE/i.test(text)) throw Error('请选择 4 MB 内的 GPX 文件');
    const xml = new DOMParser().parseFromString(text, 'application/xml');
    if (xml.documentElement.localName !== 'gpx' || xml.querySelector('parsererror')) throw Error('GPX 文件格式不正确');
    const segments = [];
    let count = 0;
    for (const segment of xml.getElementsByTagNameNS('*', 'trkseg')) {
      const points = [];
      for (const node of segment.getElementsByTagNameNS('*', 'trkpt')) {
        if (++count > 50000) throw Error('轨迹超过 50000 点');
        const lat = Number(node.getAttribute('lat')?.trim() || NaN);
        const lon = Number(node.getAttribute('lon')?.trim() || NaN);
        if (!(Math.abs(lat) <= 90 && Math.abs(lon) <= 180)) throw Error('轨迹坐标无效');
        const field = key => node.getElementsByTagNameNS('*', key)[0]?.textContent.trim();
        points.push({lat, lon, t:Date.parse(field('time')), ele:Number(field('ele') || NaN)});
      }
      if (points.length > 1) segments.push(points);
    }
    if (!segments.length) throw Error('未发现有效 GPX 轨迹段');
    let meters = 0, seconds = 0, climb = 0;
    for (const points of segments) {
      for (let i = 1; i < points.length; i++) {
        const a = points[i-1], b = points[i];
        meters += distance(a,b);
        seconds += b.t > a.t ? (b.t - a.t) / 1000 : NaN;
        climb += Math.max(0, b.ele - a.ele);
      }
    }
    if (meters < 1) throw Error('轨迹距离不足 1 米');
    return {segments, km:meters/1000, seconds, climb, pace:seconds*1000/meters};
  }
  root.RunSport = Object.freeze({parse, plan, time, distance});
})(globalThis);
