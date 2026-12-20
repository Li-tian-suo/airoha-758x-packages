// SPDX-License-Identifier: GPL-2.0-only
// Airoha Multi-WAN cockpit: live 3s telemetry, dual-series throughput/RTT SVG chart,
// Session Persistence Inspector modal with one-click Pin Rule, per-WAN status cards,
// weight distribution, and mwan-tcn CBF safety telemetry.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'overview',
	params: []
});

var callAddBinding = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'addBinding',
	params: ['mac', 'wan']
});

var LINE_LABELS = [
	_('Down'),
	_('Registering'),
	_('Online (O5)')
];

var MAX_SAMPLES = 24;

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function fmtUptime(sec) {
	if (!isNum(sec) || sec < 0) return '-';
	var s = Math.floor(sec);
	var d = Math.floor(s / 86400);
	var h = Math.floor((s % 86400) / 3600);
	var m = Math.floor((s % 3600) / 60);
	if (d > 0) return d + 'd ' + h + 'h';
	if (h > 0) return h + 'h ' + m + 'm';
	if (m > 0) return m + 'm ' + (s % 60) + 's';
	return s + 's';
}

function lineTone(v) {
	if (v === 2) return 'ok';
	if (v === 1) return 'warn';
	if (v === 0) return 'err';
	return '';
}

function isWanProto(name, proto) {
	if (name === 'lan' || name === 'loopback') return false;
	return proto === 'pppoe' || proto === 'dhcp' || proto === 'dhcpv6' || proto === 'static';
}

function collectWans(res) {
	var netcfg = (res && res.netcfg && res.netcfg.ok) ? res.netcfg.data : null;
	var ifList = (res && res.ifstatus && res.ifstatus.ok) ? res.ifstatus.data : [];
	var svcs = (res && res.tracking && res.tracking.runtime && res.tracking.runtime.services) || {};

	var statusByName = {};
	for (var i = 0; i < ifList.length; i++) {
		if (ifList[i].name)
			statusByName[ifList[i].name] = ifList[i];
	}

	var dials = [];
	var seen = {};
	if (netcfg && Array.isArray(netcfg.interfaces)) {
		for (var j = 0; j < netcfg.interfaces.length; j++) {
			var iface = netcfg.interfaces[j];
			if (!iface.name || !isWanProto(iface.name, iface.proto)) continue;
			seen[iface.name] = true;
			var st = statusByName[iface.name] || null;
			dials.push({
				name: iface.name,
				proto: iface.proto || '-',
				device: (st && st.device) || iface.device || '-',
				status: st,
				probe: svcs[iface.name] || null
			});
		}
	}

	Object.keys(svcs).sort().forEach(function (id) {
		if (seen[id] || id === 'lan' || id === 'loopback') return;
		var s = svcs[id];
		var st = statusByName[id] || null;
		dials.push({
			name: id,
			proto: s.proto || '-',
			device: (st && st.device) || s.dev || '-',
			status: st,
			probe: s
		});
	});

	return dials;
}

function fmtMbps(v) {
	if (!isNum(v) || v < 0) return '0.00';
	if (v >= 100) return v.toFixed(1);
	return v.toFixed(2);
}

return view.extend({
	render: function () {
		ahui.loadCss();

		var lastRes = null;
		var lastSampleTs = 0;
		var prevDevBytes = {};
		var devRates = {};
		var rttHistory = {};
		var aggRxHist = [0, 0];
		var aggTxHist = [0, 0];
		var aggRttHist = [0, 0];
		var chartTab = 'throughput';

		var headerSlot = E('div', {});
		var alertSlot = E('div', { 'class': 'ah-stack' });
		var kpiSlot = E('div', {});
		var chartSlot = E('div', {});
		var wanGridSlot = E('div', {});
		var weightSlot = E('div', {});
		var tcnSlot = E('div', {});
		var opticalSlot = E('div', {});

		function openPinModal(client, wans, onDone) {
			var wanNames = wans.map(function (w) { return w.name; });
			var selOpts = wanNames.length
				? wanNames.map(function (nm) {
					return E('option', { value: nm, selected: client.wan === nm ? 'selected' : null }, nm);
				})
				: [E('option', { value: '' }, _('No WAN interface available'))];
			var selWan = E('select', {}, selOpts);
			var macIn = E('input', { type: 'text', value: client.mac || '', placeholder: 'aa:bb:cc:dd:ee:ff' });
			var errSlot = E('div', {});

			var saveBtn = ahui.button(_('Pin Rule'), {
				kind: 'primary',
				icon: 'check',
				onClick: function () {
					var mac = macIn.value.trim().toLowerCase();
					var wan = selWan.value;
					if (!/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/.test(mac)) {
						dom.content(errSlot, ahui.notice(_('Enter a MAC address in the form aa:bb:cc:dd:ee:ff.'), 'err'));
						return;
					}
					if (!wan) {
						dom.content(errSlot, ahui.notice(_('Select a WAN interface first.'), 'err'));
						return;
					}
					saveBtn.disabled = true;
					callSafe(function () { return callAddBinding(mac, wan); }).then(function (r) {
						saveBtn.disabled = false;
						if (r && r.ok) {
							ui.hideModal();
							ui.addNotification(null, E('p', _('Pinned source MAC %s to %s').format(mac, wan)), 'info');
							if (onDone) onDone();
						} else {
							dom.content(errSlot, ahui.notice((r && r.error) || _('Saving binding failed'), 'err'));
						}
					});
				}
			});

			ui.showModal(_('Pin Source-MAC Rule'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('div', { style: 'font-size:13px;color:var(--ah-text-2)' },
						_('Creates a persistent source-MAC steering rule synced to UCI, nftables ctmark 0x00ff0000, and the PPE table.')),
					client.hostname
						? ahui.kvList([[_('Client'), client.hostname], [_('IPv4'), client.ip || '-', 'ah-mono']])
						: '',
					E('div', { 'class': 'ah-form-grid' }, [
						ahui.field(_('Source MAC'), macIn),
						ahui.field(_('Target WAN'), selWan)
					]),
					errSlot,
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						saveBtn
					])
				])
			]);
		}

		function openSessionInspector() {
			var res = lastRes || {};
			var wans = collectWans(res);
			var bindings = (res.bindings && res.bindings.ok && Array.isArray(res.bindings.data)) ? res.bindings.data : [];
			var clients = Array.isArray(res.clients) ? res.clients : [];
			var sync = res.srcmac_sync || { available: false, entries: {} };
			var syncMap = sync.entries || {};

			var bindByMac = {};
			bindings.forEach(function (b) {
				if (b.mac) bindByMac[String(b.mac).toLowerCase()] = b;
			});

			var rowsMap = {};
			bindings.forEach(function (b) {
				var mac = String(b.mac || '').toLowerCase();
				if (!mac) return;
				rowsMap[mac] = {
					mac: mac,
					hostname: '',
					ip: '',
					wan: b.wan || '-',
					pinned: b.enabled === '1',
					hwWan: syncMap[mac] || null
				};
			});
			clients.forEach(function (c) {
				var mac = String(c.mac || '').toLowerCase();
				if (!mac) return;
				if (!rowsMap[mac]) {
					rowsMap[mac] = {
						mac: mac,
						hostname: c.hostname || '',
						ip: c.ip || '',
						wan: syncMap[mac] || '',
						pinned: false,
						hwWan: syncMap[mac] || null
					};
				} else {
					rowsMap[mac].hostname = c.hostname || rowsMap[mac].hostname;
					rowsMap[mac].ip = c.ip || rowsMap[mac].ip;
				}
			});

			var allItems = Object.keys(rowsMap).sort().map(function (k) { return rowsMap[k]; });
			var searchIn = E('input', {
				type: 'text',
				placeholder: _('Filter by hostname, IP, MAC, or WAN'),
				style: 'max-width:280px'
			});
			var tableSlot = E('div', {});

			function drawTable() {
				var q = searchIn.value.trim().toLowerCase();
				var filtered = allItems.filter(function (it) {
					if (!q) return true;
					return (it.hostname || '').toLowerCase().indexOf(q) >= 0 ||
						(it.ip || '').toLowerCase().indexOf(q) >= 0 ||
						(it.mac || '').toLowerCase().indexOf(q) >= 0 ||
						(it.wan || '').toLowerCase().indexOf(q) >= 0;
				});

				var tRows = filtered.map(function (it) {
					var assignPill = it.pinned
						? ahui.pill(it.wan, 'accent')
						: (it.hwWan ? ahui.pill(it.hwWan, 'ok') : ahui.pill(_('Dynamic'), ''));
					var pinBtn = ahui.button(_('Pin Rule'), {
						kind: it.pinned ? 'secondary' : 'primary',
						small: true,
						icon: 'shield',
						onClick: function () {
							openPinModal(it, wans, function () { refresh(); });
						}
					});
					return [
						it.hostname || E('span', { style: 'color:var(--ah-text-3)' }, _('Unnamed')),
						it.ip || '-',
						it.mac,
						assignPill,
						pinBtn
					];
				});

				dom.content(tableSlot, ahui.table([
					{ label: _('Client') },
					{ label: _('IPv4'), mono: true },
					{ label: _('Source MAC'), mono: true },
					{ label: _('Assigned WAN') },
					{ label: _('Action'), numeric: true }
				], tRows, { emptyText: _('No active source-MAC bindings or DHCP leases matched.') }));
			}

			searchIn.addEventListener('input', drawTable);
			drawTable();

			ui.showModal(_('Session Persistence Inspector'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('div', { 'class': 'ah-between', style: 'flex-wrap:wrap;gap:8px' }, [
						searchIn,
						E('div', { 'class': 'ah-row' }, [
							ahui.pill(_('Bindings') + ' ' + bindings.length, bindings.length > 0 ? 'accent' : ''),
							ahui.pill(_('Clients') + ' ' + clients.length, '')
						])
					]),
					E('div', { style: 'max-height:360px;overflow-y:auto' }, [tableSlot]),
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Close'), { onClick: ui.hideModal })
					])
				])
			]);
		}

		function refresh() {
			return callSafe(callOverview).then(function (res) {
				apply(res);
			});
		}

		function renderHeader(onlineCount, totalCount, tcnActive, trackingOn) {
			var wanPill = ahui.pill(
				_('Active WANs') + ' ' + onlineCount + ' / ' + totalCount,
				onlineCount > 0 ? 'ok' : (totalCount > 0 ? 'warn' : '')
			);
			var tcnPill = ahui.pill(
				tcnActive ? _('mwan-tcn Active') : (trackingOn ? _('Trackd Active') : _('Trackd Standby')),
				tcnActive ? 'accent' : (trackingOn ? 'ok' : '')
			);
			dom.content(headerSlot, ahui.header(_('Multi-WAN Cockpit'), {
				icon: 'globe',
				subtitle: _('Link health, real-time throughput, policy steering, and congestion forecasting'),
				badges: [wanPill, tcnPill],
				actions: [
					ahui.button(_('Session Inspector'), { icon: 'eye', onClick: openSessionInspector }),
					ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
				]
			}));
		}

		function renderChartCard(aggRx, aggTx, meanRttNum) {
			var tabs = ahui.tabBar([
				{ id: 'throughput', label: _('Throughput RX / TX'), icon: 'activity' },
				{ id: 'rtt', label: _('Mean RTT'), icon: 'clock' }
			], chartTab, function (id) {
				chartTab = id;
				renderChartCard(aggRx, aggTx, meanRttNum);
			});

			var body;
			if (chartTab === 'rtt') {
				body = ahui.dualChart(aggRttHist, aggRttHist.map(function () { return 0; }), {
					labelA: _('Mean RTT') + ' (' + (meanRttNum != null ? meanRttNum.toFixed(1) + ' ms' : '-') + ')',
					labelB: _('Baseline'),
					colorA: 'var(--ah-accent)',
					colorB: 'var(--ah-text-3)',
					height: 150,
					rightText: _('Live 3s window')
				});
			} else {
				body = ahui.dualChart(aggRxHist, aggTxHist, {
					labelA: _('Aggregate RX') + ' (' + fmtMbps(aggRx) + ' Mbps)',
					labelB: _('Aggregate TX') + ' (' + fmtMbps(aggTx) + ' Mbps)',
					colorA: 'var(--ah-accent)',
					colorB: 'var(--ah-ok)',
					height: 150,
					rightText: _('Live 3s window')
				});
			}

			dom.content(chartSlot, ahui.card(_('Real-Time Traffic & Latency'), [body], {
				icon: 'chart',
				subtitle: _('Computed from interface byte deltas across polling intervals'),
				actions: [tabs]
			}));
		}

		function apply(res) {
			if (!res || res.__rpcError) {
				renderHeader(0, 0, false, false);
				dom.content(alertSlot, ahui.notice(_('RPC request failed') + (res && res.__rpcError ? ': ' + res.__rpcError : ''), 'err'));
				return;
			}

			lastRes = res;
			var notices = [];
			if (!res.cli) {
				notices.push(ahui.notice(
					_('SoC control CLI (airoha-soc-ctl) is not installed. Optical and PCS telemetry is unavailable; netifd and steering configuration remain active.'),
					'warn'
				));
			}
			dom.content(alertSlot, notices);

			var nowTs = isNum(res.ts) ? res.ts : (Date.now() / 1000);
			var dt = lastSampleTs > 0 ? Math.max(0.5, nowTs - lastSampleTs) : 0;
			var devStats = res.dev_stats || {};
			if (dt > 0) {
				Object.keys(devStats).forEach(function (dev) {
					var cur = devStats[dev];
					var prev = prevDevBytes[dev];
					if (prev && cur) {
						var drx = cur.rx_bytes >= prev.rx_bytes ? (cur.rx_bytes - prev.rx_bytes) : 0;
						var dtx = cur.tx_bytes >= prev.tx_bytes ? (cur.tx_bytes - prev.tx_bytes) : 0;
						devRates[dev] = {
							rx_mbps: (drx * 8) / dt / 1e6,
							tx_mbps: (dtx * 8) / dt / 1e6
						};
					}
				});
			}
			Object.keys(devStats).forEach(function (dev) {
				prevDevBytes[dev] = {
					rx_bytes: Number(devStats[dev].rx_bytes) || 0,
					tx_bytes: Number(devStats[dev].tx_bytes) || 0
				};
			});
			lastSampleTs = nowTs;

			var tr = res.tracking || {};
			var tc = tr.config || {};
			var rt = tr.runtime || {};
			var tcnRes = rt.tcn || null;
			var wans = collectWans(res);

			var onlineCount = 0;
			var rttSum = 0;
			var rttCount = 0;
			var aggRx = 0;
			var aggTx = 0;
			var wanCards = [];
			var segValues = [];
			var seenDevs = {};

			var tcnWeights = {};
			if (tcnRes && Array.isArray(tcnRes.results)) {
				tcnRes.results.forEach(function (item) {
					if (item && item.id != null && isNum(item.weight))
						tcnWeights[item.id] = item.weight;
				});
			} else if (tcnRes && tcnRes.weights && typeof tcnRes.weights === 'object') {
				tcnWeights = tcnRes.weights;
			}

			wans.forEach(function (w) {
				var st = w.status;
				var pr = w.probe;
				var isUp = pr ? pr.ok === true : (st ? st.up === true : false);
				if (isUp) onlineCount++;

				var rtt = (pr && isNum(pr.rtt_ms)) ? Number(pr.rtt_ms) : null;
				if (rtt != null) {
					rttSum += rtt;
					rttCount++;
				}

				if (!rttHistory[w.name]) rttHistory[w.name] = [0, 0];
				if (rtt != null) {
					rttHistory[w.name].push(rtt);
					if (rttHistory[w.name].length > 20)
						rttHistory[w.name].shift();
				}

				var liveRate = devRates[w.device] || null;
				var rxMbps = (liveRate && isNum(liveRate.rx_mbps)) ? liveRate.rx_mbps
					: ((pr && isNum(pr.rx_mbps)) ? Number(pr.rx_mbps) : 0);
				var txMbps = (liveRate && isNum(liveRate.tx_mbps)) ? liveRate.tx_mbps
					: ((pr && isNum(pr.tx_mbps)) ? Number(pr.tx_mbps) : 0);

				if (w.device && !seenDevs[w.device]) {
					seenDevs[w.device] = true;
					aggRx += rxMbps;
					aggTx += txMbps;
				}

				var lossText = pr ? (pr.ok ? '0.0%' : '100.0%') : '-';
				var weightVal = isNum(tcnWeights[w.name]) ? tcnWeights[w.name] : (isUp ? 1 : 0);
				segValues.push({ name: w.name, value: weightVal, up: isUp });

				var sparkColor = isUp ? 'var(--ah-accent)' : 'var(--ah-text-3)';
				var statusBadge = pr
					? ahui.pill(pr.ok ? _('Online') : _('Offline'), pr.ok ? 'ok' : 'err')
					: (st
						? ahui.pill(st.up ? _('Up') : _('Down'), st.up ? 'ok' : 'err')
						: ahui.pill(_('Unknown'), ''));

				var kvRows = [
					[_('Protocol'), w.proto.toUpperCase(), 'ah-mono'],
					[_('Device'), w.device, 'ah-mono'],
					[_('IPv4'), (st && st.ipv4) || (pr && pr.ip4) || '-', 'ah-mono'],
					[_('IPv6'), (st && st.ipv6) || '-', 'ah-mono'],
					[_('Live RX / TX'), fmtMbps(rxMbps) + ' / ' + fmtMbps(txMbps) + ' Mbps', 'ah-num'],
					[_('RTT / Loss'), (rtt != null ? rtt.toFixed(1) + ' ms' : '-') + ' / ' + lossText, 'ah-num'],
					[_('Weight'), isUp ? String(weightVal) : '0', 'ah-num'],
					[_('Uptime'), st ? fmtUptime(st.uptime) : '-', 'ah-num']
				];

				wanCards.push(ahui.card(w.name, [
					E('div', { 'class': 'ah-stack', style: 'gap:6px' }, [
						E('div', { 'class': 'ah-between', style: 'font-size:12px;color:var(--ah-text-3)' }, [
							E('span', {}, _('RTT Trend')),
							E('span', { 'class': 'ah-num' }, rtt != null ? rtt.toFixed(1) + ' ms' : _('no data'))
						]),
						ahui.sparkline(rttHistory[w.name], { color: sparkColor, height: 38 })
					]),
					ahui.kvList(kvRows)
				], { compact: true, icon: 'network', badge: statusBadge }));
			});

			aggRxHist.push(aggRx);
			aggTxHist.push(aggTx);
			if (aggRxHist.length > MAX_SAMPLES) aggRxHist.shift();
			if (aggTxHist.length > MAX_SAMPLES) aggTxHist.shift();

			var meanRttNum = rttCount > 0 ? (rttSum / rttCount) : null;
			aggRttHist.push(meanRttNum != null ? meanRttNum : 0);
			if (aggRttHist.length > MAX_SAMPLES) aggRttHist.shift();

			var bindingsList = (res.bindings && res.bindings.ok && Array.isArray(res.bindings.data)) ? res.bindings.data : [];
			var activeBindings = bindingsList.filter(function (b) { return b.enabled === '1'; }).length;
			var meanRtt = meanRttNum != null ? meanRttNum.toFixed(1) : '-';

			renderHeader(onlineCount, wans.length, Boolean(tc.tcn_enabled && tr.tcn_binary), Boolean(tc.enabled));

			dom.content(kpiSlot, ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Online WANs'),
					value: onlineCount,
					unit: '/ ' + wans.length,
					icon: 'globe',
					sub: onlineCount > 0 ? _('Forwarding ready') : _('No active uplink')
				}),
				ahui.kpiCard({
					label: _('Aggregate Throughput'),
					value: fmtMbps(aggRx + aggTx),
					unit: 'Mbps',
					icon: 'zap',
					sub: 'RX ' + fmtMbps(aggRx) + ' / TX ' + fmtMbps(aggTx) + ' Mbps'
				}),
				ahui.kpiCard({
					label: _('Mean RTT'),
					value: meanRtt,
					unit: meanRttNum != null ? 'ms' : '',
					icon: 'activity',
					sub: rttCount > 0 ? _('Samples from ') + rttCount + _(' link(s)') : _('Enable probe to measure')
				}),
				ahui.kpiCard({
					label: _('Active Policy Bindings'),
					value: activeBindings,
					unit: '/ ' + bindingsList.length,
					icon: 'layers',
					sub: _('Source-MAC steering rules')
				})
			], 4));

			renderChartCard(aggRx, aggTx, meanRttNum);

			if (wanCards.length > 0) {
				var colsClass = wanCards.length >= 3 ? 'ah-grid ah-grid-3' : (wanCards.length === 2 ? 'ah-grid ah-grid-2' : 'ah-grid');
				dom.content(wanGridSlot, E('div', { 'class': colsClass }, wanCards));
			} else {
				dom.content(wanGridSlot, ahui.card(_('WAN Uplinks'), ahui.notice(_('No dial interface is configured yet. Add one under Dial & Ports.'), '')));
			}

			var totalWeight = segValues.reduce(function (acc, s) { return acc + (s.value > 0 ? s.value : 0); }, 0);
			var opacities = ['1', '0.68', '0.45', '0.3'];
			var segs = segValues.map(function (s, idx) {
				var pct = totalWeight > 0 ? ((s.value / totalWeight) * 100) : 0;
				return {
					label: s.name,
					value: s.value,
					color: s.up ? 'var(--ah-accent-fill)' : 'var(--ah-text-3)',
					opacity: s.up ? opacities[idx % opacities.length] : '0.35',
					text: pct.toFixed(1) + '%'
				};
			});

			var tcnRows = [
				[_('Probe Daemon'), ahui.pill(tc.enabled ? _('Enabled') : _('Disabled'), tc.enabled ? 'ok' : '')],
				[_('mwan-tcn Binary'), ahui.pill(tr.tcn_binary ? _('Installed') : _('Missing'), tr.tcn_binary ? 'ok' : 'warn')],
				[_('Prediction Mode'), tc.tcn_enabled ? _('1D-TCN Forecast') : _('Disabled')],
				[_('Probe Target'), (tc.probe_ip || '223.5.5.5') + ':' + (tc.probe_port || 443), 'ah-mono'],
				[_('Probe Interval'), String(tc.track_interval || 5) + ' s', 'ah-num']
			];
			if (tcnRes && typeof tcnRes === 'object') {
				if (tcnRes.cbf_safe != null)
					tcnRows.push([_('CBF Safety Guard'), ahui.pill(tcnRes.cbf_safe ? _('Safe') : _('Clamped'), tcnRes.cbf_safe ? 'ok' : 'warn')]);
				if (tcnRes.mode != null)
					tcnRows.push([_('Engine Mode'), String(tcnRes.mode), 'ah-mono']);
				if (isNum(tcnRes.confidence))
					tcnRows.push([_('Confidence'), (tcnRes.confidence * 100).toFixed(1) + '%', 'ah-num']);
				if (tcnRes.reason != null)
					tcnRows.push([_('Last Decision'), String(tcnRes.reason)]);
			} else if (rt.ts != null) {
				tcnRows.push([_('Last Sample'), new Date(Number(rt.ts) * 1000).toLocaleTimeString(), 'ah-num']);
			}

			dom.content(tcnSlot, E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('Weight Distribution'), [
					totalWeight > 0
						? ahui.stackedBar(segs, totalWeight, { legend: true })
						: E('div', { 'class': 'ah-empty' }, _('No active uplink weight to distribute'))
				], {
					compact: true,
					icon: 'chart',
					subtitle: _('Proportional egress share across online WAN uplinks')
				}),
				ahui.card(_('mwan-tcn Safety Telemetry'), [
					ahui.kvList(tcnRows)
				], {
					compact: true,
					icon: 'shield',
					badge: ahui.pill(
						tc.tcn_enabled ? _('Guard Active') : _('Standby'),
						tc.tcn_enabled ? 'accent' : ''
					)
				})
			]));

			var optBody = [];
			if (res.state && res.state.ok && res.state.data) {
				var stData = res.state.data;
				var lsLabel = (stData.line_state != null && LINE_LABELS[stData.line_state]) ? LINE_LABELS[stData.line_state] : _('Unavailable');
				optBody.push(ahui.kvList([
					[_('Optical Line'), ahui.pill(lsLabel, lineTone(stData.line_state))],
					[_('Mode'), stData.mode != null ? String(stData.mode) : '-', 'ah-num'],
					[_('xPON Netdev'), stData.netdev || '-', 'ah-mono'],
					[_('Chip Family'), (res.caps && res.caps.ok && res.caps.data && res.caps.data.chip) || '-']
				]));
			} else {
				optBody.push(E('div', { 'class': 'ah-empty' }, _('Optical line telemetry is unavailable')));
			}

			if (res.pcs && res.pcs.ok && Array.isArray(res.pcs.data) && res.pcs.data.length > 0) {
				optBody.push(ahui.table(
					[
						{ label: _('Port'), numeric: true },
						{ label: _('Link') },
						{ label: _('Speed'), numeric: true },
						{ label: _('Rate Adapt') },
						{ label: _('Resets'), numeric: true }
					],
					res.pcs.data.map(function (p) {
						return [
							p.port != null ? String(p.port) : '-',
							typeof p.link === 'boolean' ? ahui.pill(p.link ? _('Up') : _('Down'), p.link ? 'ok' : 'err') : '-',
							isNum(p.speed_mbps) ? String(Math.round(p.speed_mbps)) + ' Mbps' : '-',
							typeof p.rate_adaptation === 'boolean' ? (p.rate_adaptation ? _('On') : _('Off')) : '-',
							isNum(p.global_reset_count) ? String(Math.round(p.global_reset_count)) : '-'
						];
					})
				));
			}

			dom.content(opticalSlot, ahui.fold(_('Optical & PCS Links'), 'mwan_optical', optBody, {
				icon: 'radio',
				defaultOpen: false
			}));
		}

		renderHeader(0, 0, false, false);
		refresh();
		poll.add(refresh, 3);

		return ahui.page([
			headerSlot,
			alertSlot,
			kpiSlot,
			chartSlot,
			wanGridSlot,
			weightSlot,
			tcnSlot,
			opticalSlot
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
