// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha IPTV — HTTP Unicast Proxy:
//   - Live poll.add KPI strip (sparkline) + active channels & clients tables
//   - Interactive single-channel URL generator with one-click Copy URL
//   - 4-engine selector (airoha-iptv-msd, rtp2httpd, msd_lite, udpxy) + tuning
//   - Batch M3U / TXT Studio with live channel count & URL preview table

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-iptv',
	method: 'overview',
	params: []
});

var callSetProxyConfig = rpc.declare({
	object: 'luci.airoha-iptv',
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
	object: 'luci.airoha-iptv',
	method: 'savePlaylist',
	params: ['m3u', 'txt', 'mcast_m3u']
});

var ENGINES = [
	{ id: 'airoha-iptv-msd', title: 'airoha-iptv-msd', desc: _('Built-in C11 relay with ring buffer, FCC, RTSP replay, and live status.json.') },
	{ id: 'rtp2httpd', title: 'rtp2httpd', desc: _('HTTP multicast relay supporting FCC, RTSP timeshift, /rtp/, and /udp/.') },
	{ id: 'msd_lite', title: 'msd_lite', desc: _('Lightweight UDP-to-HTTP relay (/udp/<group>:<port>) with low RAM usage.') },
	{ id: 'udpxy', title: 'udpxy', desc: _('Standard OpenWrt RTP/UDP-to-HTTP relay for legacy IPTV players.') }
];

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function copyText(text, msg) {
	function fallback() {
		var ta = document.createElement('textarea');
		ta.value = text;
		ta.style.position = 'fixed';
		ta.style.left = '-9999px';
		document.body.appendChild(ta);
		ta.select();
		try { document.execCommand('copy'); } catch (e) {}
		document.body.removeChild(ta);
		ui.addNotification(null, E('p', msg || _('Copied to clipboard')), 'info');
	}
	if (navigator.clipboard && navigator.clipboard.writeText) {
		navigator.clipboard.writeText(text).then(function() {
			ui.addNotification(null, E('p', msg || _('Copied to clipboard')), 'info');
		}).catch(fallback);
	}
	else {
		fallback();
	}
}

function buildSingleUrl(host, port, proto, ip, udpPort, engine, token, fcc) {
	var prefix = (engine === 'msd_lite') ? 'udp' : (proto === 'udp' ? 'udp' : 'rtp');
	var safeIp = (ip || '239.45.3.209').trim();
	var safePort = (String(udpPort || '5140')).trim();
	var q = [];
	if (fcc && (engine === 'airoha-iptv-msd' || engine === 'rtp2httpd'))
		q.push('fcc=' + encodeURIComponent(fcc.trim()));
	if (token && token.trim())
		q.push((engine === 'rtp2httpd' ? 'r2h-token=' : 'token=') + encodeURIComponent(token.trim()));
	return 'http://' + (host || '192.168.1.1') + ':' + (port || 4088) + '/' + prefix + '/' + safeIp + ':' + safePort +
		(q.length ? ('?' + q.join('&')) : '');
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
	var previewRows = [];
	var converted = 0;
	var pendingTitle = '';
	var pendingExtinf = '';

	for (var i = 0; i < lines.length; i++) {
		var line = lines[i].trim();
		if (!line || line.indexOf('#EXTM3U') === 0)
			continue;
		if (line.indexOf('#EXTINF:') === 0) {
			pendingExtinf = line;
			var comma = line.lastIndexOf(',');
			pendingTitle = comma >= 0 ? line.slice(comma + 1).trim() : _('Channel');
			continue;
		}
		if (line.charAt(0) === '#')
			continue;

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
			var chName = name || addr;
			var ext = pendingExtinf || ('#EXTINF:-1,' + chName);
			m3uOut.push(ext);
			m3uOut.push(httpUrl);
			mcastOut.push(ext);
			mcastOut.push(url);
			txtOut.push(chName + ',' + httpUrl);
			if (previewRows.length < 50)
				previewRows.push({ name: chName, src: m[1].toLowerCase() + '://' + addr, http: httpUrl });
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
		preview: previewRows,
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
	load: function() {
		return callSafe(callOverview);
	},

	render: function(initial) {
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var formLoaded = false;
		var lastEngines = (lastData && lastData.engines) || {};
		var lastLanIp = (lastData && lastData.msd && lastData.msd.lan_ip) || window.location.hostname || '192.168.1.1';
		var lastConverted = null;
		var kbpsHistory = [0, 0];
		var pending = null;
		var lastUpdated = lastData ? new Date() : null;

		var flags = {
			enabled: false,
			drop_slow: true,
			fcc_enabled: true,
			rtsp_enabled: true
		};

		var genState = {
			proto: 'rtp',
			group_ip: '239.45.3.209',
			group_port: '5140',
			fcc_srv: ''
		};

		var headerHost = E('div', {});
		var kpiHost = E('div', {});
		var liveHost = E('div', {});
		var engHost = E('div', {});
		var togglesHost = E('div', {});
		var genHost = E('div', {});
		var previewHost = E('div', {});
		var formMsg = E('span', { 'class': 'ah-row' });
		var plMsg = E('span', { 'class': 'ah-row' });
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);

		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var saveBtn = ahui.button(_('Save and apply'), { kind: 'primary', icon: 'check', disabled: !L.hasViewPermission() });
		var btnConvert = ahui.button(_('Convert'), { icon: 'refresh' });
		var btnDlM3u = ahui.button(_('Download .m3u'), { icon: 'download' });
		var btnDlTxt = ahui.button(_('Download .txt'), { icon: 'download' });
		var btnPublish = ahui.button(_('Publish /playlist.m3u'), { kind: 'primary', icon: 'upload', disabled: !L.hasViewPermission() });

		var inEngine = E('select', {}, ENGINES.map(function(e) {
			return E('option', { value: e.id }, e.title);
		}));
		var inBindIp = E('input', { type: 'text', 'class': 'ah-mono', value: '0.0.0.0' });
		var inPort = E('input', { type: 'number', min: '1024', max: '65535', value: '4088' });
		var inMcastIf = E('input', { type: 'text', placeholder: _('default') });
		var inIgmpIf = E('input', { type: 'text', placeholder: _('default') });
		var inUcastIf = E('input', { type: 'text', placeholder: _('default') });
		var inRing = E('input', { type: 'number', min: '256', max: '32768', value: '2048' });
		var inPrecache = E('input', { type: 'number', min: '0', max: '8192', value: '512' });
		var inRcvbuf = E('input', { type: 'number', min: '128', max: '16384', value: '1024' });
		var inMaxCli = E('input', { type: 'number', min: '1', max: '128', value: '32' });
		var inRejoin = E('input', { type: 'number', min: '0', max: '3600', value: '60' });
		var inFccAddr = E('input', { type: 'text', 'class': 'ah-mono', placeholder: '10.1.2.3:8027' });
		var inFccTimeout = E('input', { type: 'number', min: '1000', max: '15000', value: '4000' });
		var inRtspUa = E('input', { type: 'text', 'class': 'ah-mono', value: 'Lavf/60.16.100' });
		var inToken = E('input', { type: 'text', 'class': 'ah-mono', placeholder: _('Optional token') });

		var inHost = E('input', { type: 'text', 'class': 'ah-mono', value: lastLanIp });
		var inProto = E('select', {}, [
			E('option', { value: 'rtp' }, '/rtp/<group>:<port>'),
			E('option', { value: 'udp' }, '/udp/<group>:<port>')
		]);
		var inFile = E('input', { type: 'file', accept: '.m3u,.m3u8,.txt' });
		var taIn = E('textarea', {
			style: 'min-height:170px',
			placeholder: '#EXTM3U\n#EXTINF:-1,CCTV-1 HD\nrtp://239.45.3.1:5140\n#EXTINF:-1,CCTV-2 HD\nudp://239.45.3.2:5140'
		});
		var taOut = E('textarea', {
			style: 'min-height:170px',
			readonly: 'readonly',
			placeholder: _('Converted playlist appears here.')
		});

		function renderHeader() {
			var msd = (lastData && lastData.msd) || {};
			var playlistReady = !!msd.playlist_ready;
			var engSt = lastEngines[inEngine.value || 'airoha-iptv-msd'] || {};
			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting read');

			dom.content(headerHost, [ahui.header(_('Unicast Proxy'), {
				icon: 'globe',
				subtitle: _('HTTP multicast relay engine selection, live telemetry, single-channel URL generator, and M3U/TXT studio.'),
				badges: [
					ahui.pill(inEngine.value || 'airoha-iptv-msd', 'accent', { dot: false }),
					ahui.pill(engSt.running ? _('Running') : _('Stopped'), engSt.running ? 'ok' : ''),
					ahui.pill(playlistReady ? _('Playlist ready') : _('No playlist'), playlistReady ? 'ok' : '')
				],
				actions: [updatedBadge, refreshBtn]
			})]);
		}

		function renderLive() {
			var msd = (lastData && lastData.msd) || {};
			var rt = msd.runtime || null;
			var playlistReady = !!msd.playlist_ready;
			var chCount = rt ? (rt.active_channels != null ? rt.active_channels : 0) : null;
			var cliCount = rt ? (rt.active_clients != null ? rt.active_clients : 0) : null;
			var kbps = rt ? (Number(rt.total_kbps) || 0) : null;

			if (kbps != null) {
				kbpsHistory.push(kbps);
				if (kbpsHistory.length > 24) kbpsHistory.shift();
			}

			dom.content(kpiHost, [ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Active Channels'),
					value: chCount != null ? String(chCount) : '-',
					icon: 'tv',
					sub: rt ? (_('Uptime') + ' ' + (rt.uptime || 0) + ' s') : _('No status.json')
				}),
				ahui.kpiCard({
					label: _('Active Clients'),
					value: cliCount != null ? String(cliCount) : '-',
					icon: 'network',
					sub: _('Max') + ' ' + (inMaxCli.value || '32')
				}),
				ahui.kpiCard({
					label: _('Total Throughput'),
					value: kbps != null ? ahui.fmtKbps(kbps) : '-',
					sparkline: ahui.sparkline(kbpsHistory, { height: 38, color: 'var(--ah-accent)' }),
					sub: playlistReady ? _('Published /playlist.m3u') : _('No published playlist')
				})
			], 3)]);

			var chs = (rt && Array.isArray(rt.channels)) ? rt.channels : [];
			var chTable = ahui.table([
				{ key: 'group', label: _('Group'), mono: true },
				{ key: 'mode', label: _('Mode') },
				{ key: 'clients', label: _('Clients'), numeric: true },
				{ key: 'rate', label: _('Bitrate'), numeric: true },
				{ key: 'bytes', label: _('Transferred'), numeric: true }
			], chs.map(function(ch) {
				return {
					group: ch.group || '-',
					mode: ahui.pill(ch.mode || 'multicast', ch.mode === 'fcc_burst' ? 'accent' : 'ok'),
					clients: String(ch.clients != null ? ch.clients : 0),
					rate: ahui.fmtKbps(Number(ch.kbps) || 0),
					bytes: ahui.fmtBytes(Number(ch.bytes) || 0)
				};
			}), { emptyText: _('No active multicast channels streaming.') });

			var clis = (rt && Array.isArray(rt.clients)) ? rt.clients : [];
			var cliTable = ahui.table([
				{ key: 'ip', label: _('Client IP'), mono: true },
				{ key: 'stream', label: _('Stream'), mono: true },
				{ key: 'type', label: _('Type') },
				{ key: 'uptime', label: _('Uptime'), numeric: true },
				{ key: 'bytes', label: _('Sent'), numeric: true }
			], clis.map(function(c) {
				return {
					ip: c.ip || '-',
					stream: c.stream || '-',
					type: c.type || '-',
					uptime: (c.uptime != null ? c.uptime : 0) + ' s',
					bytes: ahui.fmtBytes(Number(c.bytes) || 0)
				};
			}), { emptyText: _('No active HTTP clients connected.') });

			dom.content(liveHost, [E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('Active Streams'), chTable, { icon: 'tv' }),
				ahui.card(_('Connected Clients'), cliTable, { icon: 'network' })
			])]);
		}

		function renderEngines() {
			var selected = inEngine.value;
			dom.content(engHost, [E('div', { 'class': 'ah-grid ah-grid-4' }, ENGINES.map(function(e) {
				var st = lastEngines[e.id] || {};
				var statusNode = st.running
					? ahui.pill(_('Running'), 'ok')
					: (st.installed ? ahui.pill(_('Installed'), 'accent') : ahui.pill(_('Missing'), ''));
				var el = E('div', {
					'class': 'ah-choice-card' + (selected === e.id ? ' is-selected' : ''),
					role: 'button',
					tabindex: '0'
				}, [
					E('div', { 'class': 'ah-between', style: 'gap:8px' }, [
						E('strong', { 'class': 'ah-mono', style: 'font-size:13px' }, e.title),
						statusNode
					]),
					E('div', { 'class': 'ah-field-help' }, e.desc)
				]);
				el.addEventListener('click', function() {
					inEngine.value = e.id;
					renderHeader();
					renderEngines();
					renderGen();
				});
				return el;
			}))]);
		}

		function renderToggles() {
			dom.content(togglesHost, [E('div', { 'class': 'ah-grid ah-grid-4', style: 'gap:12px' }, [
				ahui.toggleSwitch(flags.enabled, function(on) { flags.enabled = on; }, { label: _('Enable HTTP proxy'), disabled: !L.hasViewPermission() }),
				ahui.toggleSwitch(flags.drop_slow, function(on) { flags.drop_slow = on; }, { label: _('Drop slow clients'), disabled: !L.hasViewPermission() }),
				ahui.toggleSwitch(flags.fcc_enabled, function(on) { flags.fcc_enabled = on; }, { label: _('FCC fast switching'), disabled: !L.hasViewPermission() }),
				ahui.toggleSwitch(flags.rtsp_enabled, function(on) { flags.rtsp_enabled = on; }, { label: _('RTSP replay'), disabled: !L.hasViewPermission() })
			])]);
		}

		function renderGen() {
			var gProto = E('select', {
				change: function(ev) { genState.proto = ev.target.value; renderGen(); }
			}, [
				E('option', { value: 'rtp', selected: genState.proto === 'rtp' ? 'selected' : null }, 'RTP (rtp://)'),
				E('option', { value: 'udp', selected: genState.proto === 'udp' ? 'selected' : null }, 'UDP (udp://)')
			]);
			var gIp = E('input', {
				type: 'text',
				'class': 'ah-mono',
				value: genState.group_ip,
				placeholder: '239.45.3.209',
				input: function(ev) { genState.group_ip = ev.target.value.trim(); updateGenUrls(); }
			});
			var gPort = E('input', {
				type: 'number',
				min: '1',
				max: '65535',
				value: genState.group_port,
				placeholder: '5140',
				input: function(ev) { genState.group_port = ev.target.value.trim(); updateGenUrls(); }
			});
			var gFcc = E('input', {
				type: 'text',
				'class': 'ah-mono',
				value: genState.fcc_srv,
				placeholder: '10.1.2.3:8027',
				input: function(ev) { genState.fcc_srv = ev.target.value.trim(); updateGenUrls(); }
			});

			var urlOutBox = E('div', { 'class': 'ah-stack', style: 'gap:8px' });

			function updateGenUrls() {
				var curHost = inHost.value.trim() || lastLanIp;
				var curPort = parseInt(inPort.value, 10) || 4088;
				var curEng = inEngine.value || 'airoha-iptv-msd';
				var curTok = inToken.value.trim();
				var curFcc = genState.fcc_srv.trim();
				var u = buildSingleUrl(curHost, curPort, genState.proto, genState.group_ip, genState.group_port, curEng, curTok, curFcc);
				var alias = (curEng === 'airoha-iptv-msd' && curFcc)
					? ('http://' + curHost + ':' + curPort + '/fcc/' + curFcc + '/' + (genState.group_ip || '239.45.3.209') + ':' + (genState.group_port || '5140') +
						(curTok ? ('?token=' + encodeURIComponent(curTok)) : ''))
					: '';

				var nodes = [
					E('div', {
						'class': 'ah-between',
						style: 'padding:10px 12px;border-radius:10px;background:var(--ah-elevated);gap:10px;flex-wrap:wrap'
					}, [
						E('code', { 'class': 'ah-mono', style: 'font-size:12px;word-break:break-all' }, [u]),
						ahui.button(_('Copy URL'), {
							kind: 'primary',
							small: true,
							onClick: function() { copyText(u, _('Stream URL copied to clipboard')); }
						})
					])
				];
				if (alias) {
					nodes.push(E('div', {
						'class': 'ah-between',
						style: 'padding:10px 12px;border-radius:10px;background:var(--ah-elevated);gap:10px;flex-wrap:wrap'
					}, [
						E('code', { 'class': 'ah-mono', style: 'font-size:12px;word-break:break-all' }, [alias]),
						ahui.button(_('Copy FCC Alias'), {
							small: true,
							onClick: function() { copyText(alias, _('FCC alias URL copied to clipboard')); }
						})
					]));
				}
				dom.content(urlOutBox, nodes);
			}

			updateGenUrls();

			dom.content(genHost, [
				ahui.card(_('Single-Channel URL Generator'), [
					E('div', { 'class': 'ah-form-grid ah-form-grid-3' }, [
						ahui.field(_('Source protocol'), gProto),
						ahui.field(_('Multicast group IP'), gIp),
						ahui.field(_('Multicast UDP port'), gPort),
						ahui.field(_('FCC server (optional)'), gFcc)
					]),
					urlOutBox
				], {
					icon: 'play',
					subtitle: _('Generates an immediate playback URL for VLC, Kodi, PotPlayer, or Smart TV apps.')
				})
			]);
		}

		function renderPreview(res) {
			if (!res || !res.preview || !res.preview.length) {
				dom.content(previewHost, []);
				return;
			}
			dom.content(previewHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:8px' }, [
					E('div', { 'class': 'ah-between' }, [
						E('span', { 'class': 'ah-field-label' }, _('Preview (first %d of %d channels)').format(res.preview.length, res.count)),
						ahui.pill(_('%d valid multicast').format(res.count), 'ok', { dot: false })
					]),
					ahui.table([
						{ key: 'name', label: _('Channel') },
						{ key: 'src', label: _('Source'), mono: true },
						{ key: 'http', label: _('Proxy URL'), mono: true }
					], res.preview)
				])
			]);
		}

		function hydrateForm() {
			var msd = (lastData && lastData.msd) || {};
			var mc = msd.config || {};
			flags.enabled = !!mc.enabled;
			flags.drop_slow = mc.drop_slow !== false;
			flags.fcc_enabled = mc.fcc_enabled !== false;
			flags.rtsp_enabled = mc.rtsp_enabled !== false;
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
			inRejoin.value = String(mc.rejoin_sec != null ? mc.rejoin_sec : 60);
			inFccAddr.value = mc.fcc_addr || '';
			inFccTimeout.value = String(mc.fcc_timeout_ms || 4000);
			inRtspUa.value = mc.rtsp_ua || 'Lavf/60.16.100';
			inToken.value = mc.token || '';
			inHost.value = lastLanIp;
			genState.fcc_srv = mc.fcc_addr || '';
			formLoaded = true;
		}

		function refreshLive() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = callSafe(callOverview).then(function(res) {
				if (res && !res.__rpcError) {
					lastData = res;
					lastEngines = res.engines || {};
					if (res.msd && res.msd.lan_ip)
						lastLanIp = res.msd.lan_ip;
					lastUpdated = new Date();
					if (!formLoaded) {
						hydrateForm();
						renderToggles();
						renderGen();
					}
				}
				renderHeader();
				renderEngines();
				renderLive();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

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
			dom.content(plMsg, [ahui.pill(_('Converted %d channels').format(lastConverted.count), lastConverted.count > 0 ? 'ok' : 'warn')]);
			renderPreview(lastConverted);
			return lastConverted;
		}

		refreshBtn.addEventListener('click', refreshLive);
		inEngine.addEventListener('change', function() { renderHeader(); renderEngines(); renderGen(); });
		[inHost, inPort, inToken].forEach(function(inp) {
			inp.addEventListener('input', renderGen);
		});
		inFccAddr.addEventListener('input', function() {
			genState.fcc_srv = inFccAddr.value.trim();
			renderGen();
		});
		inProto.addEventListener('change', function() {
			genState.proto = inProto.value;
			renderGen();
		});

		saveBtn.addEventListener('click', function() {
			saveBtn.disabled = true;
			dom.content(formMsg, [ahui.pill(_('Applying'), '')]);
			callSafe(function() {
				return callSetProxyConfig(
					flags.enabled ? 1 : 0,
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
					flags.drop_slow ? 1 : 0,
					parseInt(inRejoin.value, 10) || 0,
					flags.fcc_enabled ? 1 : 0,
					inFccAddr.value.trim(),
					parseInt(inFccTimeout.value, 10) || 4000,
					flags.rtsp_enabled ? 1 : 0,
					inRtspUa.value.trim() || 'Lavf/60.16.100',
					inToken.value.trim()
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					dom.content(formMsg, [ahui.pill(_('Saved and reloaded'), 'ok')]);
					ui.addNotification(null, E('p', _('HTTP unicast proxy settings saved and reloaded.')), 'info');
					formLoaded = false;
					refreshLive();
				}
				else {
					dom.content(formMsg, [ahui.pill(_('Failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err')]);
				}
			});
		});

		inFile.addEventListener('change', function() {
			var f = inFile.files && inFile.files[0];
			if (!f) return;
			var reader = new FileReader();
			reader.onload = function() {
				taIn.value = String(reader.result || '');
				dom.content(plMsg, [ahui.pill(_('Loaded %s (%d bytes)').format(f.name, f.size), '')]);
				runConvert();
			};
			reader.readAsText(f);
		});

		taIn.addEventListener('input', function() {
			if (taIn.value.trim())
				runConvert();
			else {
				lastConverted = null;
				taOut.value = '';
				dom.content(plMsg, []);
				renderPreview(null);
			}
		});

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
			dom.content(plMsg, [ahui.pill(_('Publishing'), '')]);
			callSafe(function() {
				return callSavePlaylist(res.m3u, res.txt, res.mcast_m3u);
			}).then(function(r) {
				btnPublish.disabled = false;
				if (r && r.ok) {
					dom.content(plMsg, [ahui.pill(_('Published playlist files'), 'ok')]);
					refreshLive();
				}
				else {
					dom.content(plMsg, [ahui.pill(_('Failed') + ': ' + (r && r.error ? r.error : _('no response')), 'err')]);
				}
			});
		});

		if (lastData)
			hydrateForm();
		renderHeader();
		renderEngines();
		renderToggles();
		renderLive();
		renderGen();
		poll.add(refreshLive, 5);

		return ahui.page([
			headerHost,
			kpiHost,
			liveHost,
			genHost,
			ahui.card(_('Proxy Engine'), engHost, { icon: 'server', compact: true }),
			ahui.card(_('Tuning Parameters'), [
				togglesHost,
				E('div', { 'class': 'ah-form-grid ah-form-grid-3' }, [
					ahui.field(_('Active engine'), inEngine),
					ahui.field(_('Bind IP'), inBindIp),
					ahui.field(_('HTTP port'), inPort),
					ahui.field(_('Multicast interface'), inMcastIf),
					ahui.field(_('IGMP control interface'), inIgmpIf),
					ahui.field(_('Unicast/FCC interface'), inUcastIf),
					ahui.field(_('Ring buffer (KiB)'), inRing),
					ahui.field(_('Precache (KiB)'), inPrecache),
					ahui.field(_('UDP rcvbuf (KiB)'), inRcvbuf),
					ahui.field(_('Max clients'), inMaxCli),
					ahui.field(_('IGMP rejoin (s)'), inRejoin),
					ahui.field(_('Default FCC (ip:port)'), inFccAddr),
					ahui.field(_('FCC timeout (ms)'), inFccTimeout),
					ahui.field(_('RTSP User-Agent'), inRtspUa),
					ahui.field(_('Access token (optional)'), inToken)
				]),
				E('div', { 'class': 'ah-row' }, [saveBtn, formMsg])
			], { icon: 'sliders' }),
			ahui.card(_('Batch M3U / TXT Studio'), [
				E('div', { 'class': 'ah-form-grid ah-form-grid-3' }, [
					ahui.field(_('LAN proxy host'), inHost),
					ahui.field(_('URL prefix'), inProto),
					ahui.field(_('Import file'), inFile)
				]),
				E('div', { 'class': 'ah-grid ah-grid-2' }, [
					ahui.field(_('Source playlist (rtp:// or udp://)'), taIn),
					ahui.field(_('Converted HTTP playlist'), taOut)
				]),
				E('div', { 'class': 'ah-row' }, [btnConvert, btnDlM3u, btnDlTxt, btnPublish, plMsg]),
				previewHost
			], { icon: 'upload' })
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
