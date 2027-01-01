(function () {
  'use strict';
  const $ = (id) => document.getElementById(id);
  const MapTools = window.RunSwMap;
  const LS_AMAP_KEY = 'run-journal.amap.key.v1';
  let map = null;
  let tileLayer = null;
  let startMarker = null;
  let routeLine = null;
  let amapKey = '';
  let initialized = false;

  function readStoredKey() {
    try {
      const raw = localStorage.getItem(LS_AMAP_KEY);
      if (raw) {
        const parsed = JSON.parse(raw);
        return String(parsed || '');
      }
    } catch (_) { /* sandbox has no localStorage */ }
    return '';
  }
  function writeStoredKey(value) {
    amapKey = value;
    try { localStorage.setItem(LS_AMAP_KEY, JSON.stringify(value)); } catch (_) { /* ignore */ }
    const host = window.jsspaceMini;
    if (host && typeof host.setStorage === 'function') {
      try { Promise.resolve(host.setStorage(LS_AMAP_KEY, value)).catch(() => {}); } catch (_) { /* ignore */ }
    }
  }
  function setMapStatus(text, kind) {
    const el = $('map-status');
    if (!el) return;
    el.textContent = text;
    el.classList.remove('ok', 'err');
    if (kind) el.classList.add(kind);
  }
  function keyValid() { return /^[a-f0-9]{32}$/i.test(amapKey); }
  function updateKeyStatus() {
    if (keyValid()) setMapStatus('地图使用高德公开瓦片（GCJ-02），已配置高德 Web 服务 Key，可搜索地点。', 'ok');
    else setMapStatus('地图使用高德公开瓦片（GCJ-02），点击地图即可选起点；按地名搜索需填写高德 Web 服务 Key。');
  }
  function setLayer(kind) {
    if (!map || !window.L || !MapTools) return;
    if (tileLayer) map.removeLayer(tileLayer);
    const url = kind === 'sat' ? MapTools.tileSatellite : MapTools.tileVector;
    tileLayer = L.tileLayer(url, { subdomains: '1234', maxZoom: 19, minZoom: 3, attribution: '© 高德地图' }).addTo(map);
  }
  function placeMarker(lat, lng) {
    if (!map || !window.L) return;
    if (startMarker) map.removeLayer(startMarker);
    startMarker = L.circleMarker([lat, lng], {
      radius: 7, color: '#ffffff', weight: 2, fillColor: '#f4c44d', fillOpacity: 1,
    }).addTo(map);
  }
  function updateMarker(pan) {
    if (!map || !MapTools) return;
    const lat = Number($('start-lat').value), lng = Number($('start-lon').value);
    if (!Number.isFinite(lat) || !Number.isFinite(lng) || Math.abs(lat) > 90 || Math.abs(lng) > 180) return;
    const [glat, glng] = MapTools.wgs84ToGcj02(lat, lng);
    placeMarker(glat, glng);
    if (pan) map.setView([glat, glng], Math.max(map.getZoom(), 15));
  }
  function setInputsFromWgs(lat, lng) {
    $('start-lat').value = lat.toFixed(6);
    $('start-lon').value = lng.toFixed(6);
    $('start-lat').dispatchEvent(new Event('change', { bubbles: true }));
    $('start-lon').dispatchEvent(new Event('change', { bubbles: true }));
    updateMarker(false);
  }
  function drawTrack(points) {
    if (!map || !window.L || !MapTools || !Array.isArray(points) || !points.length) return;
    if (routeLine) map.removeLayer(routeLine);
    const latlngs = points.map((p) => {
      const [glat, glng] = MapTools.wgs84ToGcj02(Number(p.lat), Number(p.lon));
      return [glat, glng];
    });
    routeLine = L.polyline(latlngs, { color: '#66d9ef', weight: 4, opacity: 0.9 }).addTo(map);
    placeMarker(latlngs[0][0], latlngs[0][1]);
    map.fitBounds(routeLine.getBounds(), { padding: [24, 24] });
  }
  function saveKey() {
    const value = $('amap-key').value.trim();
    if (value && !/^[a-f0-9]{32}$/i.test(value)) {
      setMapStatus('高德 Web 服务 Key 应为 32 位字母数字', 'err');
      return;
    }
    writeStoredKey(value);
    updateKeyStatus();
  }
  function clearKey() {
    $('amap-key').value = '';
    writeStoredKey('');
    updateKeyStatus();
  }
  async function searchPlaces() {
    const query = $('place-query').value.trim();
    if (!query) { setMapStatus('请输入要搜索的地点名称', 'err'); return; }
    if (!keyValid()) { setMapStatus('请先填写并保存高德 Web 服务 Key（高德开放平台 → Web服务 → Key）', 'err'); return; }
    const sport = window.jsspaceMini && window.jsspaceMini.sport;
    if (!sport || typeof sport.http !== 'function') { setMapStatus('当前宿主未提供运动网络桥', 'err'); return; }
    const results = $('place-results');
    results.innerHTML = '';
    setMapStatus('正在搜索地点…');
    try {
      const url = 'https://restapi.amap.com/v3/place/text?key=' + encodeURIComponent(amapKey)
        + '&keywords=' + encodeURIComponent(query) + '&offset=8&page=1&extensions=base';
      const res = await sport.http({ method: 'GET', url, headers: { 'User-Agent': 'Mozilla/5.0' } });
      let data;
      try { data = JSON.parse(res && res.body || ''); } catch (_) { throw new Error('高德返回内容无法解析'); }
      if (!data || String(data.status) !== '1') throw new Error((data && (data.info || data.infocode)) || '高德接口返回失败');
      const pois = Array.isArray(data.pois) ? data.pois.filter((p) => p && typeof p.location === 'string') : [];
      if (!pois.length) { setMapStatus('没有找到匹配地点，可直接点击地图选点。', 'err'); return; }
      for (const poi of pois) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.textContent = [poi.name, poi.adname || poi.cityname].filter(Boolean).join(' · ');
        btn.onclick = () => {
          const parts = String(poi.location).split(',');
          const gcjLng = Number(parts[0]), gcjLat = Number(parts[1]);
          if (!Number.isFinite(gcjLat) || !Number.isFinite(gcjLng)) return;
          const [wlat, wlon] = MapTools.gcj02ToWgs84(gcjLat, gcjLng);
          setInputsFromWgs(wlat, wlon);
          const address = $('address');
          if (address && !address.value.trim()) {
            address.value = [poi.cityname, poi.adname].filter(Boolean).join(' ');
            address.dispatchEvent(new Event('change', { bubbles: true }));
          }
          if (map) map.setView([gcjLat, gcjLng], 16);
          setMapStatus(`已选地点：${poi.name}（已转换为 WGS-84）`, 'ok');
        };
        results.appendChild(btn);
      }
      setMapStatus(`找到 ${pois.length} 个地点，点击地点即可设为起点。`, 'ok');
    } catch (err) {
      setMapStatus('地点搜索失败：' + (err && err.message ? err.message : String(err)), 'err');
    }
  }
  async function loadKey() {
    const host = window.jsspaceMini;
    if (host && typeof host.getStorage === 'function') {
      try {
        const value = await host.getStorage(LS_AMAP_KEY);
        if (value !== null && value !== undefined) amapKey = String(value || '');
        else amapKey = readStoredKey();
      } catch (_) { amapKey = readStoredKey(); }
    } else {
      amapKey = readStoredKey();
    }
    if ($('amap-key')) $('amap-key').value = amapKey;
    updateKeyStatus();
  }
  async function init() {
    if (initialized) return;
    initialized = true;
    const box = $('map');
    if (!box) return;
    if (!window.L || !MapTools) {
      setMapStatus('地图组件未加载，仍可手动填写起点经纬度。', 'err');
      return;
    }
    map = L.map(box, { zoomControl: true, attributionControl: true }).setView([35, 105], 4);
    setLayer('vec');
    map.on('click', (e) => {
      const [wlat, wlon] = MapTools.gcj02ToWgs84(e.latlng.lat, e.latlng.lng);
      setInputsFromWgs(wlat, wlon);
      setMapStatus(`已选起点：${wlat.toFixed(6)}, ${wlon.toFixed(6)}（WGS-84）`, 'ok');
    });
    $('map-layer').onchange = () => setLayer($('map-layer').value);
    $('save-amap-key').onclick = saveKey;
    $('clear-amap-key').onclick = clearKey;
    $('place-search').onclick = searchPlaces;
    $('place-query').addEventListener('keydown', (e) => { if (e.key === 'Enter') searchPlaces(); });
    $('start-lat').addEventListener('change', () => updateMarker(false));
    $('start-lon').addEventListener('change', () => updateMarker(false));
    window.addEventListener('resize', () => { if (map) map.invalidateSize(); });
    await loadKey();
    if ($('start-lat').value && $('start-lon').value) updateMarker(true);
  }
  window.RunJournalMap = Object.freeze({ init, drawTrack, updateMarker, searchPlaces });
})();
