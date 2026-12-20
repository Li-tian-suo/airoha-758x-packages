// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV v2 Full Fusion Hub — Unicast Proxy & M3U Transformer tab:
//   - 4-engine selector (airoha-iptv-msd, rtp2httpd, msd_lite, udpxy)
//   - Live binary availability & running status + live stream/client telemetry
//   - Batch M3U playlist transformer (upload / paste / convert / download / publish)

'use strict';
'require view';
'require poll';
'require rpc';

var callOverview = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'overview',
	params: []
});

var callSetProxyConfig = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'setProxyConfig',
	params: [
		'enabled', 'engine', 'bind_ip', 'port',
		'mcast_if', 'igmp_if', 'ucast_if',
		'ring_kb', 'precache_kb', 'rcvbuf_kb',
		'max_clients', 'drop_slow', 'rejoin_sec',
		'fcc_enabled', 'fcc_addr', 'fcc_timeout_ms',
		'rtsp_enabled', 'rtsp_ua', 'token'
	]
});

var callSavePlaylist = rpc.declare({
	object: 'luci.airoha-iptv-v2',
	method: 'savePlaylist',
	params: ['m3u', 'txt', 'mcast_m3u']
});

var ENGINES = [
	{ id: 'airoha-iptv-msd', title: 'airoha-iptv-msd', desc: _('Built-in zero-dep C11 hub: MPEG-TS ring buffer, FCC, RTSP replay, /playlist.m3u, /status.json.') },
	{ id: 'rtp2httpd', title: 'rtp2httpd', desc: _('High-performance C proxy supporting FCC, RTSP timeshift, /rtp/ & /udp/.') },
	{ id: 'msd_lite', title: 'msd_lite', desc: _('Ultra-lightweight UDP-to-HTTP relay (/udp/<group>:<port>) with minimal RAM footprint.') },
	{ id: 'udpxy', title: 'udpxy', desc: _('Classic OpenWrt RTP/UDP-to-HTTP relay compatible with legacy IPTV playlists.') }
];

var CSS = [
	'.ai-iptv { --ai-card-bg: rgba(127,127,127,0.08); --ai-card-border: rgba(127,127,127,0.28); --ai-ok: #1a7f37; --ai-warn: #9a6700; --ai-bad: #cf222e; --ai-accent: #0969da; --ai-muted: rgba(110,118,129,0.95); color: inherit; line-height: 1.45; max-width: 1300px; }',
	'@media (prefers-color-scheme: dark) { .ai-iptv { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); } }',
	'html.dark .ai-iptv, body.dark .ai-iptv, [data-theme="dark"] .ai-iptv, [data-bs-theme="dark"] .ai-iptv { --ai-card-bg: rgba(255,255,255,0.06); --ai-card-border: rgba(255,255,255,0.17); --ai-ok: #56d364; --ai-warn: #e3b341; --ai-bad: #ff7b72; --ai-accent: #79c0ff; --ai-muted: rgba(200,205,212,0.85); }',
	'.ai-iptv h3.ai-heading { font-size: 1.02em; font-weight: 600; margin: 0 0 8px 0; color: inherit; background: none; border: 0; padding: 0; }',
	'.ai-iptv .ai-section { margin: 0 0 16px 0; }',
	'.ai-iptv .ai-card { background: var(--ai-card-bg); border: 1px solid var(--ai-card-border); border-radius: 6px; padding: 10px 12px; box-sizing: border-box; }',
	'.ai-iptv .ai-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(220px, 1fr)); gap: 8px; }',
	'.ai-iptv .ai-form-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(175px, 1fr)); gap: 8px 12px; align-items: end; }',
	'.ai-iptv .ai-badge { display: inline-block; padding: 0.05em 0.55em; border-radius: 999px; border: 1px solid currentColor; font-size: 0.8em; line-height: 1.5; white-space: nowrap; }',
	'.ai-iptv .ai-ok { color: var(--ai-ok); } .ai-iptv .ai-warn { color: var(--ai-warn); } .ai-iptv .ai-bad { color: var(--ai-bad); } .ai-iptv .ai-accent { color: var(--ai-accent); } .ai-iptv .ai-muted { color: var(--ai-muted); }',
	'.ai-iptv .ai-eng-card { cursor: pointer; transition: border-color .15s; }',
	'.ai-iptv .ai-eng-card.is-selected { border-color: var(--ai-accent); border-width: 2px; }',
	'.ai-iptv .ai-eng-head { display: flex; justify-content: space-between; align-items: center; gap: 8px; margin-bottom: 4px; font-weight: 600; }',
	'.ai-iptv .ai-field { display: flex; flex-direction: column; gap: 3px; min-width: 0; }',
	'.ai-iptv .ai-field label { font-size: 0.8em; opacity: 0.85; }',
	'.ai-iptv .ai-input { width: 100%; min-width: 0; box-sizing: border-box; }',
	'.ai-iptv textarea.ai-ta { width: 100%; min-height: 180px; font-family: monospace; font-size: 12px; box-sizing: border-box; }',
	'.ai-iptv .ai-row { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-top: 8px; }',
	'.ai-iptv .ai-summary { display: flex; flex-wrap: wrap; gap: 6px 16px; font-size: 0.88em; margin-bottom: 8px; }',
	'.ai-iptv .ai-msg { font-size: 0.85em; }',
	'.ai-iptv .ai-hint { font-size: 0.82em; opacity: 0.78; margin-top: 6px; }',
	'.ai-iptv .ai-table-wrap { overflow-x: auto; }',
	'.ai-iptv table.ai-table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; }',
	'.ai-iptv table.ai-table th, .ai-iptv table.ai-table td { padding: 5px 8px; text-align: left; border-bottom: 1px solid var(--ai-card-border); white-space: nowrap; }',
	'.ai-iptv table.ai-table th { font-size: 0.8em; font-weight: 600; opacity: 0.85; }'
].join('\n');

function fill(node, children) {
	node.textContent = '';
	for (var i = 0; i < children.length; i++)
		node.appendChild(children[i]);
}

function badge(text, cls) {
	return E('span', { 'class': 'ai-badge ' + (cls || '') }, text);
}

function field(label, input) {
	return E('div', { 'class': 'ai-field' }, [E('label', {}, label), input]);
}

function fmtBytes(v) {
	if (typeof v !== 'number' || !isFinite(v))
		return '0 B';
	var units = ['B', 'KiB', 'MiB', 'GiB'];
	var i = 0, n = v;
	while (n >= 1024 && i < units.length - 1) { n /= 1024; i++; }
	return (i === 0 ? String(Math.round(n)) : n.toFixed(1)) + ' ' + units[i];
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { '__rpcError': (err && err.message) ? err.message : '' };
	});
}

function convertPlaylist(rawText, opts) {
	var host = opts.host || '192.168.1.1';
	var port = opts.port || 4088;
	var engine = opts.engine || 'airoha-iptv-msd';
	var routeMode = opts.routeMode || 'rtp';
	var fcc = (opts.fcc || '').trim();
	var token = (opts.token || '').trim();
	var usePath = (engine === 'msd_lite') ? 'udp' : routeMode;
	var lines = String(rawText || '').replace(/\r\n/g, '\n').replace(/\r/g, '\n').split('\n');

	var m3uOut = ['#EXTM3U'];
	var mcastOut = ['#EXTM3U'];
	var txtOut = [];
	var converted = 0;
	var pendingTitle = '';
	var pendingExtinf = '';

	for (var i = 0; i < lines.length; i++) {
		var line = lines[i].trim();
		if (!line)
			continue;
		if (line.indexOf('#EXTM3U') === 0)
			continue;
		if (line.indexOf('#EXTINF:') === 0) {
			pendingExtinf = line;
			var comma = line.lastIndexOf(',');
			pendingTitle = comma >= 0 ? line.slice(comma + 1).trim() : 'Channel';
			continue;
		}
		if (line.charAt(0) === '#')
			continue;

		/* Support "Name,rtp://239.x.x.x:port" TXT format as well as M3U */
		var name = pendingTitle;
		var url = line;
		if (line.indexOf(',') > 0 && line.indexOf('://') > line.indexOf(',')) {
			var c = line.indexOf(',');
			name = line.slice(0, c).trim();
			url = line.slice(c + 1).trim();
		}

		var m = url.match(/^(rtp|udp):\/\/@?([0-9]{1,3}(?:\.[0-9]{1,3}){3}:[0-9]{1,5})(\?.*)?$/i);
		if (m) {
			var addr = m[2];
			var qParts = [];
			if (fcc && (engine === 'airoha-iptv-msd' || engine === 'rtp2httpd'))
				qParts.push('fcc=' + encodeURIComponent(fcc));
			if (token)
				qParts.push((engine === 'rtp2httpd' ? 'r2h-token=' : 'token=') + encodeURIComponent(token));
			var qs = qParts.length ? ('?' + qParts.join('&')) : '';
			var httpUrl = 'http://' + host + ':' + port + '/' + usePath + '/' + addr + qs;
			var ext = pendingExtinf || ('#EXTINF:-1,' + (name || addr));
			m3uOut.push(ext);
			m3uOut.push(httpUrl);
			mcastOut.push(ext);
			mcastOut.push(url);
			txtOut.push((name || addr) + ',' + httpUrl);
			converted++;
		}
		else {
			if (pendingExtinf)
				m3uOut.push(pendingExtinf);
			m3uOut.push(url);
			if (name)
				txtOut.push(name + ',' + url);
		}
		pendingExtinf = '';
		pendingTitle = '';
	}

	return {
		count: converted,
		m3u: m3uOut.join('\n') + '\n',
		txt: txtOut.join('\n') + (txtOut.length ? '\n' : ''),
		mcast_m3u: mcastOut.join('\n') + '\n'
	};
}

function downloadText(filename, content, mime) {
	var blob = new Blob([content], { type: (mime || 'text/plain') + ';charset=utf-8' });
	var url = URL.createObjectURL(blob);
	var a = document.createElement('a');
	a.href = url;
	a.download = filename;
	document.body.appendChild(a);
	a.click();
	document.body.removeChild(a);
	setTimeout(function() { URL.revokeObjectURL(url); }, 1000);
}

return view.extend({
	render: function() {
		var formLoaded = false;
		var lastEngines = {};
		var lastLanIp = window.location.hostname || '192.168.1.1';
		var lastConverted = null;

		var engGrid = E('div', { 'class': 'ai-grid' });
		var liveSummary = E('div', { 'class': 'ai-summary' });
		var liveChannels = E('div', {});
		var liveClients = E('div', {});
		var formMsg = E('span', { 'class': 'ai-msg' });
		var plMsg = E('span', { 'class': 'ai-msg' });

		var inEnabled = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '0' }, _('Disabled')),
			E('option', { 'value': '1' }, _('Enabled'))
		]);
		var inEngine = E('select', { 'class': 'ai-input cbi-input-select' }, ENGINES.map(function(e) {
			return E('option', { 'value': e.id }, e.title);
		}));
		var inBindIp = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': '0.0.0.0' });
		var inPort = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1024', 'max': '65535', 'value': '4088' });
		var inMcastIf = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'auto' });
		var inIgmpIf = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'auto' });
		var inUcastIf = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'auto' });
		var inRing = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '256', 'max': '32768', 'value': '2048' });
		var inPrecache = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '8192', 'value': '512' });
		var inRcvbuf = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '128', 'max': '16384', 'value': '1024' });
		var inMaxCli = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1', 'max': '128', 'value': '32' });
		var inDropSlow = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Enabled')),
			E('option', { 'value': '0' }, _('Disabled'))
		]);
		var inRejoin = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '0', 'max': '3600', 'value': '60' });
		var inFccEn = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Enabled')),
			E('option', { 'value': '0' }, _('Disabled'))
		]);
		var inFccAddr = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'ip:port (optional)' });
		var inFccTimeout = E('input', { 'type': 'number', 'class': 'ai-input cbi-input-text', 'min': '1000', 'max': '15000', 'value': '4000' });
		var inRtspEn = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': '1' }, _('Enabled')),
			E('option', { 'value': '0' }, _('Disabled'))
		]);
		var inRtspUa = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': 'Lavf/60.16.100' });
		var inToken = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'placeholder': 'optional auth token' });
		var saveBtn = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Save & apply proxy'));

		/* M3U Transformer controls */
		var inHost = E('input', { 'type': 'text', 'class': 'ai-input cbi-input-text', 'value': lastLanIp });
		var inProto = E('select', { 'class': 'ai-input cbi-input-select' }, [
			E('option', { 'value': 'rtp' }, '/rtp/<group>:<port>'),
			E('option', { 'value': 'udp' }, '/udp/<group>:<port>')
		]);
		var inFile = E('input', { 'type': 'file', 'accept': '.m3u,.m3u8,.txt' });
		var taIn = E('textarea', {
			'class': 'ai-ta cbi-input-textarea',
			'placeholder': '#EXTM3U\n#EXTINF:-1,CCTV-1 HD\nrtp://239.45.3.1:5140\n#EXTINF:-1,CCTV-2 HD\nudp://239.45.3.2:5140'
		});
		var taOut = E('textarea', { 'class': 'ai-ta cbi-input-textarea', 'readonly': 'readonly', 'placeholder': _('Converted playlist will appear here…') });
		var btnConvert = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-action' }, _('Convert M3U / TXT'));
		var btnDlM3u = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, _('Download .m3u'));
		var btnDlTxt = E('button', { 'type': 'button', 'class': 'btn cbi-button' }, _('Download .txt'));
		var btnPublish = E('button', { 'type': 'button', 'class': 'btn cbi-button cbi-button-apply' }, _('Publish to router (/playlist.m3u)'));

		function setMsg(node, text, cls) {
			node.textContent = text || '';
			node.className = 'ai-msg ' + (cls || 'ai-muted');
		}

		function renderEngines() {
			var selected = inEngine.value;
			var cards = ENGINES.map(function(e) {
				var st = lastEngines[e.id] || {};
				var cls = st.running ? 'ai-ok' : (st.installed ? 'ai-accent' : 'ai-muted');
				var label = st.running ? _('running') : (st.installed ? _('installed') : _('not installed'));
				var card = E('div', {
					'class': 'ai-card ai-eng-card' + (selected === e.id ? ' is-selected' : '')
				}, [
					E('div', { 'class': 'ai-eng-head' }, [
						E('span', {}, e.title),
						badge(label, cls)
					]),
					E('div', { 'class': 'ai-hint', 'style': 'margin-top:0' }, e.desc)
				]);
				card.addEventListener('click', function() {
					inEngine.value = e.id;
					renderEngines();
				});
				return card;
			});
			fill(engGrid, cards);
		}

		function renderLive(rt, playlistReady) {
			if (!rt) {
				fill(liveSummary, [E('span', { 'class': 'ai-muted' }, _('No live airoha-iptv-msd runtime telemetry (status.json not present).'))]);
				fill(liveChannels, []);
				fill(liveClients, []);
				return;
			}
			var kbps = Number(rt.total_kbps) || 0;
			var items = [
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Active channels') + ': '), E('strong', {}, String(rt.active_channels ?? 0))]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Active clients') + ': '), E('strong', {}, String(rt.active_clients ?? 0))]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Bitrate') + ': '), E('strong', {}, (kbps / 1000).toFixed(2) + ' Mbps')]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Uptime') + ': '), E('strong', {}, String(rt.uptime ?? 0) + ' s')]),
				E('span', {}, [E('span', { 'class': 'ai-muted' }, _('Published /playlist.m3u') + ': '), playlistReady ? badge(_('ready'), 'ai-ok') : badge(_('none'), 'ai-muted')])
			];
			fill(liveSummary, items);

			var chs = Array.isArray(rt.channels) ? rt.channels : [];
			if (chs.length > 0) {
				fill(liveChannels, [E('div', { 'class': 'ai-table-wrap' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Group')), E('th', {}, _('Mode')), E('th', {}, _('Clients')), E('th', {}, _('Bitrate')), E('th', {}, _('Transferred'))])),
					E('tbody', {}, chs.map(function(ch) {
						return E('tr', {}, [
							E('td', {}, ch.group || '-'),
							E('td', {}, badge(ch.mode || 'multicast', ch.mode === 'fcc_burst' ? 'ai-accent' : 'ai-ok')),
							E('td', {}, String(ch.clients ?? 0)),
							E('td', {}, ((Number(ch.kbps) || 0) / 1000).toFixed(2) + ' Mbps'),
							E('td', {}, fmtBytes(Number(ch.bytes) || 0))
						]);
					}))
				]))]);
			}
			else {
				fill(liveChannels, [E('div', { 'class': 'ai-hint' }, _('No active multicast channels streaming right now.'))]);
			}

			var clis = Array.isArray(rt.clients) ? rt.clients : [];
			if (clis.length > 0) {
				fill(liveClients, [E('div', { 'class': 'ai-table-wrap', 'style': 'margin-top:8px' }, E('table', { 'class': 'table ai-table' }, [
					E('thead', {}, E('tr', {}, [E('th', {}, _('Client IP')), E('th', {}, _('Stream')), E('th', {}, _('Type')), E('th', {}, _('Uptime')), E('th', {}, _('Sent'))])),
					E('tbody', {}, clis.map(function(c) {
						return E('tr', {}, [
							E('td', {}, c.ip || '-'),
							E('td', {}, c.stream || '-'),
							E('td', {}, c.type || '-'),
							E('td', {}, String(c.uptime ?? 0) + ' s'),
							E('td', {}, fmtBytes(Number(c.bytes) || 0))
						]);
					}))
				]))]);
			}
			else {
				fill(liveClients, []);
			}
		}

		function applyOverview(res) {
			if (!res || res.__rpcError)
				return;
			lastEngines = res.engines || {};
			var msd = res.msd || {};
			var mc = msd.config || {};
			if (msd.lan_ip)
				lastLanIp = msd.lan_ip;

			if (!formLoaded) {
				inEnabled.value = mc.enabled ? '1' : '0';
				inEngine.value = mc.engine || 'airoha-iptv-msd';
				inBindIp.value = mc.bind_ip || '0.0.0.0';
				inPort.value = String(mc.port || 4088);
				inMcastIf.value = mc.mcast_if || '';
				inIgmpIf.value = mc.igmp_if || '';
				inUcastIf.value = mc.ucast_if || '';
				inRing.value = String(mc.ring_kb || 2048);
				inPrecache.value = String(mc.precache_kb != null ? mc.precache_kb : 512);
				inRcvbuf.value = String(mc.rcvbuf_kb || 1024);
				inMaxCli.value = String(mc.max_clients || 32);
				inDropSlow.value = mc.drop_slow === false ? '0' : '1';
				inRejoin.value = String(mc.rejoin_sec != null ? mc.rejoin_sec : 60);
				inFccEn.value = mc.fcc_enabled === false ? '0' : '1';
				inFccAddr.value = mc.fcc_addr || '';
				inFccTimeout.value = String(mc.fcc_timeout_ms || 4000);
				inRtspEn.value = mc.rtsp_enabled === false ? '0' : '1';
				inRtspUa.value = mc.rtsp_ua || 'Lavf/60.16.100';
				inToken.value = mc.token || '';
				inHost.value = lastLanIp;
				formLoaded = true;
			}
			renderEngines();
			renderLive(msd.runtime, msd.playlist_ready);
		}

		function refresh() {
			return callSafe(callOverview).then(applyOverview);
		}

		inEngine.addEventListener('change', renderEngines);

		saveBtn.addEventListener('click', function() {
			saveBtn.disabled = true;
			setMsg(formMsg, _('Applying…'), 'ai-muted');
			callSafe(function() {
				return callSetProxyConfig(
					parseInt(inEnabled.value, 10),
					inEngine.value,
					inBindIp.value.trim() || '0.0.0.0',
					parseInt(inPort.value, 10) || 4088,
					inMcastIf.value.trim(),
					inIgmpIf.value.trim(),
					inUcastIf.value.trim(),
					parseInt(inRing.value, 10) || 2048,
					parseInt(inPrecache.value, 10) || 0,
					parseInt(inRcvbuf.value, 10) || 1024,
					parseInt(inMaxCli.value, 10) || 32,
					parseInt(inDropSlow.value, 10),
					parseInt(inRejoin.value, 10) || 0,
					parseInt(inFccEn.value, 10),
					inFccAddr.value.trim(),
					parseInt(inFccTimeout.value, 10) || 4000,
					parseInt(inRtspEn.value, 10),
					inRtspUa.value.trim() || 'Lavf/60.16.100',
					inToken.value.trim()
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					setMsg(formMsg, _('Proxy settings saved and reloaded'), 'ai-ok');
					formLoaded = false;
					refresh();
				}
				else {
					setMsg(formMsg, _('Saving failed') + ': ' + (res && res.error ? res.error : _('no response')), 'ai-bad');
				}
			});
		});

		inFile.addEventListener('change', function() {
			var f = inFile.files && inFile.files[0];
			if (!f)
				return;
			var reader = new FileReader();
			reader.onload = function() {
				taIn.value = String(reader.result || '');
				setMsg(plMsg, _('Loaded %s (%d bytes)').format(f.name, f.size), 'ai-muted');
			};
			reader.readAsText(f);
		});

		function runConvert() {
			lastConverted = convertPlaylist(taIn.value, {
				host: inHost.value.trim() || lastLanIp,
				port: parseInt(inPort.value, 10) || 4088,
				engine: inEngine.value,
				routeMode: inProto.value,
				fcc: inFccAddr.value.trim(),
				token: inToken.value.trim()
			});
			taOut.value = lastConverted.m3u;
			setMsg(plMsg, _('Converted %d multicast channels').format(lastConverted.count), lastConverted.count > 0 ? 'ai-ok' : 'ai-warn');
			return lastConverted;
		}

		btnConvert.addEventListener('click', runConvert);
		btnDlM3u.addEventListener('click', function() {
			var res = lastConverted || runConvert();
			downloadText('airoha-iptv.m3u', res.m3u, 'audio/x-mpegurl');
		});
		btnDlTxt.addEventListener('click', function() {
			var res = lastConverted || runConvert();
			downloadText('airoha-iptv.txt', res.txt, 'text/plain');
		});
		btnPublish.addEventListener('click', function() {
			var res = lastConverted || runConvert();
			btnPublish.disabled = true;
			setMsg(plMsg, _('Publishing…'), 'ai-muted');
			callSafe(function() {
				return callSavePlaylist(res.m3u, res.txt, res.mcast_m3u);
			}).then(function(r) {
				btnPublish.disabled = false;
				if (r && r.ok)
					setMsg(plMsg, _('Published to /playlist.m3u, /playlist.txt, and /playlist-mcast.m3u'), 'ai-ok');
				else
					setMsg(plMsg, _('Publish failed') + ': ' + (r && r.error ? r.error : _('no response')), 'ai-bad');
			});
		});

		var content = E('div', { 'class': 'ai-iptv' }, [
			E('style', {}, CSS),
			E('div', { 'class': 'ai-section' }, [
				E('h3', { 'class': 'ai-heading' }, _('Unicast Proxy Engine Selector (4 Engines)')),
				engGrid
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Proxy Engine Parameters')),
				E('div', { 'class': 'ai-form-grid' }, [
					field(_('Status'), inEnabled),
					field(_('Active engine'), inEngine),
					field(_('Bind IP'), inBindIp),
					field(_('HTTP Port'), inPort),
					field(_('Multicast IF'), inMcastIf),
					field(_('IGMP control IF'), inIgmpIf),
					field(_('Unicast/FCC IF'), inUcastIf),
					field(_('Ring buffer (KiB)'), inRing),
					field(_('Precache (KiB)'), inPrecache),
					field(_('UDP rcvbuf (KiB)'), inRcvbuf),
					field(_('Max clients'), inMaxCli),
					field(_('Drop slow clients'), inDropSlow),
					field(_('IGMP rejoin (s)'), inRejoin),
					field(_('FCC fast switching'), inFccEn),
					field(_('Default FCC (ip:port)'), inFccAddr),
					field(_('FCC timeout (ms)'), inFccTimeout),
					field(_('RTSP replay'), inRtspEn),
					field(_('RTSP User-Agent'), inRtspUa),
					field(_('Access token (optional)'), inToken)
				]),
				E('div', { 'class': 'ai-row' }, [saveBtn, formMsg])
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Live Proxy Telemetry (airoha-iptv-msd)')),
				liveSummary,
				liveChannels,
				liveClients
			]),
			E('div', { 'class': 'ai-section ai-card' }, [
				E('h3', { 'class': 'ai-heading' }, _('Batch M3U / TXT Playlist Transformer')),
				E('div', { 'class': 'ai-form-grid', 'style': 'margin-bottom:8px' }, [
					field(_('Proxy LAN host'), inHost),
					field(_('URL path prefix'), inProto),
					field(_('Upload .m3u / .txt'), inFile)
				]),
				E('div', { 'class': 'ai-grid' }, [
					field(_('Source playlist (rtp:// or udp:// multicast)'), taIn),
					field(_('Converted HTTP unicast playlist'), taOut)
				]),
				E('div', { 'class': 'ai-row' }, [btnConvert, btnDlM3u, btnDlTxt, btnPublish, plMsg]),
				E('div', { 'class': 'ai-hint' }, _('Converts rtp:// and udp:// multicast URLs into http://<lan_ip>:<port>/rtp/... or /udp/... URLs for the selected proxy engine (with optional FCC & token parameters).'))
			])
		]);

		refresh();
		poll.add(refresh, 5);
		return content;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
