// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON Status Overview — pure live auto-polling read-only dashboard.
// Configuration lives on the dedicated Line & Authentication (config.js) page.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require uci';
'require airoha-ui.ui as ahui';
'require airoha-pon.offload as offload';

var callOverview = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'overview',
	params: []
});

var callOptical = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'optical',
	params: []
});

var MODE_LABELS = {
	0: _('Off'),
	1: _('GPON'),
	2: _('XG-PON'),
	3: _('XGS-PON'),
	4: _('EPON 1G'),
	5: _('10G-EPON Asym'),
	6: _('10G-EPON Sym')
};

var MODE_RATES = {
	0: _('Laser idle'),
	1: '2.5G / 1.25G',
	2: '10G / 2.5G',
	3: '10G / 10G',
	4: '1.25G / 1.25G',
	5: '10G / 1.25G',
	6: '10G / 10G'
};

var GPON_STEPS = [
	{ id: 1, label: 'O1', sub: _('Initial') },
	{ id: 2, label: 'O2', sub: _('Standby') },
	{ id: 3, label: 'O3', sub: _('Serial') },
	{ id: 4, label: 'O4', sub: _('Ranging') },
	{ id: 5, label: 'O5', sub: _('Operation') },
	{ id: 6, label: 'O6', sub: _('POPUP') },
	{ id: 7, label: 'O7', sub: _('E-Stop') }
];

var EPON_STEPS = [
	{ id: 0, label: _('Offline'), sub: _('No link') },
	{ id: 3, label: _('Discovery'), sub: _('Registering') },
	{ id: 5, label: _('Operational'), sub: _('Registered') }
];

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtInt(v) { return isNum(v) ? Math.round(v).toLocaleString() : '-'; }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function powerDbm(dbm, uw) {
	if (isNum(dbm)) return dbm;
	if (isNum(uw) && uw > 0) return 10 * Math.log10(uw / 1000);
	return null;
}

function isEponMode(mode) {
	return mode === 4 || mode === 5 || mode === 6;
}

function modeLabel(mode) {
	return MODE_LABELS[mode] != null ? MODE_LABELS[mode] : _('Unavailable');
}

function rxRangeTone(dbm) {
	if (!isNum(dbm)) return '';
	if (dbm >= -27 && dbm <= -8) return 'ok';
	if (dbm >= -30 && dbm < -27) return 'warn';
	return 'err';
}

function navLink(label, route, iconName) {
	var kids = [];
	if (iconName) kids.push(ahui.icon(iconName, 14));
	kids.push(document.createTextNode(label));
	return E('a', {
		'class': 'ah-btn ah-btn-sm',
		href: L.url.apply(L, route.split('/'))
	}, kids);
}

function heroStatus(st, bosa) {
	if (!st)
		return { text: _('Status Unavailable'), tone: '', help: _('Driver has not returned a valid line state yet.') };
	if (st.mode === 0)
		return { text: _('Disabled'), tone: '', help: _('Line protocol is set to Off. Configure under Line & Authentication.') };
	if (bosa && typeof bosa.rx_dbm === 'number' && bosa.rx_dbm < -30)
		return { text: _('RX LOS'), tone: 'err', help: _('Incoming optical power is below detection threshold. Check the fiber and uplink.') };
	if (bosa && bosa.tx_disable === true)
		return { text: _('Laser TX Shut Off'), tone: 'warn', help: _('Safety interlock is keeping the optical transmitter disabled.') };
	if (st.line_state === 2)
		return { text: isEponMode(st.mode) ? _('Registered · Operational') : _('Activated · O5 Operational'), tone: 'ok', help: _('Line registration does not guarantee Internet reachability; verify WAN status below.') };
	if (st.line_state === 1)
		return { text: isEponMode(st.mode) ? _('Registering') : _('Awaiting Activation'), tone: 'warn', help: _('Negotiating link parameters with the upstream OLT.') };
	if (st.line_state === 0)
		return { text: _('Link Down'), tone: 'err', help: _('No active optical session established.') };
	return { text: _('Status Unavailable'), tone: '', help: _('Awaiting initial link state reading.') };
}

function formatSpeed(speed) {
	var n = Number(speed);
	if (!isFinite(n) || n <= 0) return '-';
	if (n >= 1000) return (n / 1000).toFixed(n % 1000 ? 1 : 0) + ' Gbps';
	return n + ' Mbps';
}

function buildStateRail(st) {
	var mode = st ? st.mode : 0;
	var raw = st && st.ploam_state != null ? parseInt(String(st.ploam_state), 10) : null;
	var isEpon = isEponMode(mode);
	var steps = isEpon ? EPON_STEPS : GPON_STEPS;
	var cols = isEpon ? 'grid-template-columns:repeat(3,minmax(0,1fr))' : '';

	return E('div', { 'class': 'ah-state-rail', style: cols }, steps.map(function(s) {
		var cls = 'ah-state-step';
		if (isNum(raw)) {
			if (isEpon) {
				if (s.id === raw)
					cls += (raw === 5 ? ' is-done' : (raw === 3 ? ' is-active' : ' is-err'));
				else if (raw > s.id && raw !== 0)
					cls += ' is-done';
			}
			else {
				if (raw === 7 && s.id === 7)
					cls += ' is-err';
				else if (raw === s.id)
					cls += (raw === 5 ? ' is-done' : ' is-active');
				else if (raw > s.id && raw <= 5)
					cls += ' is-done';
			}
		}
		return E('div', { 'class': cls }, [
			E('div', { 'class': 'ah-num', style: 'font-weight:600' }, s.label),
			E('div', { style: 'font-size:11px;opacity:0.8' }, s.sub)
		]);
	}));
}

var PON_OV_CACHE_KEY = 'ah_pon_ov_v1';

return view.extend({
	load: function() {
		var cached = ahui.cacheGet(PON_OV_CACHE_KEY, 300000);
		if (cached && cached.ov) {
			return Promise.all([
				uci.load('firewall').catch(function() { return null; }),
				Promise.resolve(cached.ov),
				Promise.resolve(cached.opt || null),
				Promise.resolve(true)
			]);
		}
		return Promise.all([
			uci.load('firewall').catch(function() { return null; }),
			callSafe(callOverview),
			callSafe(callOptical),
			Promise.resolve(false)
		]);
	},

	render: function(loaded) {
		var lastOv = (loaded && loaded[1] && !loaded[1].__rpcError) ? loaded[1] : null;
		var lastOpt = (loaded && loaded[2] && !loaded[2].__rpcError) ? loaded[2] : null;
		var fromCache = !!(loaded && loaded[3]);
		if (!fromCache && lastOv)
			ahui.cacheSet(PON_OV_CACHE_KEY, { ov: lastOv, opt: lastOpt });
		var tcontFilter = 'active';
		var lastUpdated = (lastOv || lastOpt) ? new Date() : null;
		var pending = null;

		var headerHost = E('div', {});
		var warnHost = E('div', {});
		var heroHost = E('div', {});
		var kpiHost = E('div', {});
		var authHost = E('div', {});
		var offloadHost = E('div', {});
		var netHost = E('div', {});
		var portsHost = E('div', {});
		var tcontHost = E('div', {});
		var footerHost = E('div', { 'class': 'ah-field-help', style: 'padding:0 4px' });
		var liveHost = E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
			heroHost,
			kpiHost,
			authHost,
			offloadHost,
			netHost,
			portsHost,
			tcontHost,
			footerHost
		]);
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Awaiting read')]);
		var refreshBtn = ahui.button(_('Refresh Status'), { icon: 'refresh', small: true });

		offload.ensureStyle();
		offload.resetState();

		function renderHeader(st, bosa) {
			var badges = [];
			if (st)
				badges.push(ahui.pill(modeLabel(st.mode), st.mode === 0 ? '' : 'accent'));
			if (bosa && isNum(bosa.rx_dbm)) {
				var rTone = rxRangeTone(bosa.rx_dbm);
				badges.push(ahui.pill(rTone === 'err' ? _('RX LOS') : _('No LOS'), rTone));
			}
			if (bosa && typeof bosa.tx_disable === 'boolean')
				badges.push(ahui.pill(bosa.tx_disable ? _('Optical TX Shut Off') : _('Optical TX Allowed'), bosa.tx_disable ? 'warn' : 'ok'));

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			dom.content(headerHost, [ahui.header(_('Status'), {
				icon: 'radio',
				subtitle: _('Optical link, service networks, and hardware offload at a glance. Interface up does not imply Internet reachability.'),
				badges: badges,
				actions: [updatedBadge, refreshBtn]
			})]);
		}

		function buildTcontBody() {
			var tcBox = lastOv && lastOv.tconts;
			var tabs = ahui.tabBar([
				{ id: 'active', label: _('Active') },
				{ id: 'all', label: _('All') }
			], tcontFilter, function(id) {
				tcontFilter = id;
				renderLive();
			});

			if (!tcBox || !tcBox.ok) {
				return E('div', { 'class': 'ah-stack' }, [
					E('div', { 'class': 'ah-between' }, [tabs]),
					ahui.notice(_('T-CONT and GEM table unavailable.'), '')
				]);
			}

			var all = Array.isArray(tcBox.data) ? tcBox.data : [];
			var rows = tcontFilter === 'active'
				? all.filter(function(r) { return r.valid === true || (r.tx_packets || 0) > 0 || (r.rx_packets || 0) > 0; })
				: all;

			var tbl = rows.length
				? ahui.table([
					{ key: 'tcont', label: _('T-CONT'), numeric: true },
					{ key: 'gem', label: _('GEM / LLID'), numeric: true },
					{ key: 'vid', label: _('Outer VID'), numeric: true },
					{ key: 'valid', label: _('State') },
					{ key: 'tx_packets', label: _('TX Packets'), numeric: true },
					{ key: 'tx_bytes', label: _('TX Bytes'), numeric: true },
					{ key: 'rx_packets', label: _('RX Packets'), numeric: true },
					{ key: 'rx_bytes', label: _('RX Bytes'), numeric: true }
				], rows.map(function(r) {
					return {
						tcont: fmtInt(r.tcont),
						gem: fmtInt(r.gem),
						vid: fmtInt(r.vid),
						valid: typeof r.valid === 'boolean'
							? ahui.pill(r.valid ? _('Active') : _('Inactive'), r.valid ? 'ok' : '')
							: '-',
						tx_packets: fmtInt(r.tx_packets),
						tx_bytes: isNum(r.tx_bytes) ? ahui.fmtBytes(r.tx_bytes) : '-',
						rx_packets: fmtInt(r.rx_packets),
						rx_bytes: isNum(r.rx_bytes) ? ahui.fmtBytes(r.rx_bytes) : '-'
					};
				}))
				: E('div', { 'class': 'ah-empty' }, tcontFilter === 'active'
					? _('No active T-CONT or GEM entries.')
					: _('No T-CONT entries reported.'));

			return E('div', { 'class': 'ah-stack' }, [
				E('div', { 'class': 'ah-between', style: 'flex-wrap:wrap' }, [
					tabs,
					E('span', { 'class': 'ah-field-help ah-num' }, _('%d / %d slots shown').format(rows.length, all.length))
				]),
				tbl
			]);
		}

		function buildPortsBody() {
			var ports = (lastOv && Array.isArray(lastOv.ports)) ? lastOv.ports : [];
			if (!ports.length)
				return E('div', { 'class': 'ah-empty' }, _('No physical Ethernet or PON interfaces detected.'));

			var stripItems = ports.map(function(p) {
				var up = p.carrier === '1' || p.operstate === 'up';
				return {
					name: p.device,
					up: up,
					speed: p.speed ? (p.speed >= 1000 ? (p.speed / 1000) + 'G' : p.speed + 'M') : 'UP',
					downLabel: _('Down'),
					sub: p.mtu ? ('MTU ' + p.mtu) : ''
				};
			});

			var tbl = ahui.table([
				{ key: 'device', label: _('Port'), mono: true },
				{ key: 'state', label: _('Link') },
				{ key: 'speed', label: _('Speed / Duplex'), numeric: true },
				{ key: 'mtu', label: _('MTU'), numeric: true },
				{ key: 'rx', label: _('RX Bytes'), numeric: true },
				{ key: 'tx', label: _('TX Bytes'), numeric: true },
				{ key: 'drop', label: _('Dropped RX / TX'), numeric: true }
			], ports.map(function(p) {
				var up = p.carrier === '1' || p.operstate === 'up';
				var stats = p.statistics || {};
				return {
					device: p.device,
					state: ahui.pill(up ? _('Connected') : _('Disconnected'), up ? 'ok' : ''),
					speed: up && p.speed ? (formatSpeed(p.speed) + (p.duplex ? ' · ' + p.duplex : '')) : '-',
					mtu: p.mtu != null ? String(p.mtu) : '-',
					rx: isNum(stats.rx_bytes) ? ahui.fmtBytes(stats.rx_bytes) : '-',
					tx: isNum(stats.tx_bytes) ? ahui.fmtBytes(stats.tx_bytes) : '-',
					drop: (isNum(stats.rx_dropped) ? fmtInt(stats.rx_dropped) : '-') + ' / ' +
						(isNum(stats.tx_dropped) ? fmtInt(stats.tx_dropped) : '-')
				};
			}));

			return E('div', { 'class': 'ah-stack' }, [
				ahui.portStrip(stripItems),
				tbl
			]);
		}

		function renderLive() {
			var ov = lastOv || {};
			var st = (lastOpt && lastOpt.state && lastOpt.state.ok && lastOpt.state.data)
				? lastOpt.state.data
				: (ov.state && ov.state.ok && ov.state.data ? ov.state.data : null);
			var bosa = (lastOpt && lastOpt.bosa && lastOpt.bosa.ok && lastOpt.bosa.data) ? lastOpt.bosa.data : null;
			var auth = (ov.auth && ov.auth.ok && ov.auth.data) ? ov.auth.data : null;
			var omci = (ov.omci && ov.omci.ok && ov.omci.data) ? ov.omci.data : null;
			var oamd = (ov.oamd && ov.oamd.ok && ov.oamd.data) ? ov.oamd.data : null;
			var eip = (ov.eip93 && ov.eip93.ok && ov.eip93.data) ? ov.eip93.data : null;
			var caps = (ov.caps && ov.caps.ok && ov.caps.data) ? ov.caps.data : null;
			var board = (ov.board && ov.board.ok && ov.board.data) ? ov.board.data : {};

			renderHeader(st, bosa);

			var alerts = [];
			if (!lastOv && !lastOpt)
				alerts.push(ahui.notice(_('Failed to read live ONU status. Retrying automatically every 5 seconds.'), 'warn'));
			else if (ov.cli === null)
				alerts.push(ahui.notice(_('airoha-soc-ctl is not installed. Optical and line telemetry is unavailable.'), 'err'));
			else if (ov.has_xpon === false)
				alerts.push(ahui.notice(_('No xPON interface (pon0) is active on this board profile.'), ''));
			dom.content(warnHost, alerts);

			var hs = heroStatus(st, bosa);
			var heroCard = ahui.card(_('Optical Link'), [
				E('div', { 'class': 'ah-between', style: 'flex-wrap:wrap;gap:12px' }, [
					E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
						E('div', { 'class': 'ah-row', style: 'gap:10px' }, [
							ahui.pill(hs.text, hs.tone),
							st ? ahui.pill(modeLabel(st.mode), st.mode === 0 ? '' : 'accent', { dot: false }) : ''
						]),
						E('div', { 'class': 'ah-field-help' }, hs.help)
					]),
					navLink(_('Line & Authentication'), 'admin/onu/config', 'sliders')
				]),
				buildStateRail(st)
			], { icon: 'activity', subtitle: _('ITU-T G.984/G.987 O1-O7 and EPON registration pipeline') });

			var rx = bosa ? powerDbm(bosa.rx_dbm, bosa.rx_uw) : null;
			var tx = bosa ? powerDbm(bosa.tx_dbm, bosa.tx_uw) : null;
			var rxPct = isNum(rx) ? Math.max(0, Math.min(30, rx + 35)) : 0;
			var tempC = (bosa && isNum(bosa.temperature_c)) ? bosa.temperature_c : null;
			var tempTone = tempC == null ? '' : (tempC >= 70 ? 'err' : (tempC >= 55 ? 'warn' : 'ok'));
			var cryptoOps = (eip && isNum(eip.ops_enc) && isNum(eip.ops_dec)) ? (eip.ops_enc + eip.ops_dec) : null;
			var katText = (eip && typeof eip.kat_passed === 'boolean')
				? (eip.kat_passed ? _('KAT Passed') : _('KAT Failed'))
				: _('Unavailable');
			var katTone = (eip && typeof eip.kat_passed === 'boolean') ? (eip.kat_passed ? 'ok' : 'err') : '';
			var frontendVal = (bosa && bosa.vendor) ? bosa.vendor : 'EN7572 Zero-FW';
			var supNames = (st && Array.isArray(st.supported_modes) && st.supported_modes.length)
				? st.supported_modes.filter(function(m) { return m !== 0; }).map(modeLabel).join(', ')
				: '';

			var kpiGrid = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Active Protocol'),
					value: st ? modeLabel(st.mode) : _('Unavailable'),
					icon: 'layers',
					sub: st ? (MODE_RATES[st.mode] || _('From active driver mode')) : _('Awaiting driver state'),
					delta: (st && st.netdev) ? st.netdev : ''
				}),
				ahui.kpiCard({
					label: _('Optical Temperature'),
					value: tempC != null ? tempC.toFixed(1) : '-',
					unit: tempC != null ? '°C' : '',
					icon: 'thermometer',
					bar: ahui.capacityBar(tempC != null ? Math.min(100, tempC) : 0, 100, {
						label: _('Module thermal'),
						rightText: tempC != null ? tempC.toFixed(1) + ' °C' : '-',
						tone: tempTone
					}),
					sub: (bosa && isNum(bosa.voltage_v)) ? (bosa.voltage_v.toFixed(3) + ' V') : _('From A2h DDMI')
				}),
				ahui.kpiCard({
					label: _('Rx / Tx Power'),
					value: (rx != null ? rx.toFixed(2) : '-') + ' / ' + (tx != null ? tx.toFixed(2) : '-'),
					unit: 'dBm',
					icon: 'download',
					bar: ahui.capacityBar(rxPct, 30, {
						label: _('RX range -35 to -5 dBm'),
						rightText: rx != null ? rx.toFixed(2) + ' dBm' : '-',
						tone: rxRangeTone(rx)
					}),
					sub: (bosa && isNum(bosa.bias_ma)) ? (_('Bias') + ' ' + bosa.bias_ma.toFixed(2) + ' mA') : _('A2h optical telemetry')
				}),
				ahui.kpiCard({
					label: _('Optical TX'),
					value: (bosa && typeof bosa.tx_disable === 'boolean')
						? (bosa.tx_disable ? _('Shut Off') : _('Allowed'))
						: _('Unavailable'),
					badge: (bosa && typeof bosa.tx_disable === 'boolean')
						? ahui.pill(bosa.tx_disable ? _('Safe') : _('Emitting'), bosa.tx_disable ? 'warn' : 'ok')
						: '',
					icon: 'power',
					sub: _('Laser interlock state')
				}),
				ahui.kpiCard({
					label: _('Optical Frontend'),
					value: frontendVal,
					icon: 'radio',
					sub: supNames || _('Hardware calibration active')
				}),
				ahui.kpiCard({
					label: _('Hardware Crypto'),
					value: katText,
					badge: eip ? ahui.pill(_('EIP-93'), katTone, { dot: false }) : '',
					icon: 'lock',
					sub: cryptoOps != null
						? (_('Ops') + ': ' + ahui.fmtNum(cryptoOps) + ' · ' + _('Timeouts') + ': ' + (isNum(eip.timeouts) ? eip.timeouts : '-'))
						: _('1fb70000.crypto')
				})
			], 3);

			var authLeftRows = [
				[_('LOID'), (auth && auth.loid) ? auth.loid : '-', 'ah-mono'],
				[_('Serial Number'), (auth && auth.sn) ? auth.sn : '-', 'ah-mono']
			];
			if (auth && auth.serial_ascii)
				authLeftRows.push([_('Serial (ASCII)'), auth.serial_ascii, 'ah-mono']);
			if (auth && auth.onu_mac)
				authLeftRows.push([_('ONU / WAN MAC (pon0)'), auth.onu_mac, 'ah-mono']);
			authLeftRows.push([_('Vendor'), (auth && auth.vendor) ? auth.vendor : '-', 'ah-mono']);

			var authRightRows = [
				[_('Password'), (auth && typeof auth.password_set === 'boolean')
					? ahui.pill(auth.password_set ? _('Configured') : _('Not set'), auth.password_set ? 'ok' : '')
					: '-']
			];
			if (auth && typeof auth.ploam_password_set === 'boolean') {
				authRightRows.push([_('PLOAM Password'), ahui.pill(auth.ploam_password_set ? _('Configured') : _('Not set'), auth.ploam_password_set ? 'ok' : '')]);
			}
			authRightRows.push([
				_('Registration ID'),
				(auth && typeof auth.reg_id_set === 'boolean')
					? ahui.pill(auth.reg_id_set ? _('Configured') : _('Not set'), auth.reg_id_set ? 'ok' : '')
					: ((auth && isNum(auth.reg_id)) ? String(auth.reg_id) : '-'),
				(auth && typeof auth.reg_id_set === 'boolean') ? '' : 'ah-num'
			]);
			authRightRows.push(
				[_('OMCI Profile'), omci ? ((omci.vendor_profile || 'auto') + (typeof omci.enabled === 'boolean' ? (omci.enabled ? ' · ' + _('Active') : ' · ' + _('Off')) : '')) : '-'],
				[_('EPON OAMD OUI'), oamd ? (oamd.oui + ' · ' + oamd.loid_pad + (oamd.enabled ? ' · ' + _('Enabled') : ' · ' + _('Off'))) : '-', 'ah-mono']
			);

			var authCard = ahui.card(_('Registration & Authentication'), [
				E('div', { 'class': 'ah-grid ah-grid-2' }, [
					ahui.kvList(authLeftRows),
					ahui.kvList(authRightRows)
				])
			], {
				icon: 'lock',
				actions: [navLink(_('Configure'), 'admin/onu/config', 'edit')]
			});

			var offloadCardEl = offload.renderOffloadCard(lastOv, lastOpt);

			var nets = Array.isArray(ov.networks) ? ov.networks : [];
			var netCard = ahui.card(_('Service Networks'), [
				nets.length ? ahui.table([
					{ key: 'name', label: _('Interface'), mono: true },
					{ key: 'status', label: _('State') },
					{ key: 'proto', label: _('Protocol / Device'), mono: true },
					{ key: 'ipv4', label: 'IPv4', mono: true },
					{ key: 'ipv6', label: 'IPv6', mono: true }
				], nets.map(function(n) {
					return {
						name: n.name,
						status: ahui.pill(n.up ? _('Up') : _('Down'), n.up ? 'ok' : ''),
						proto: (n.proto || '-') + ' / ' + (n.device || '-'),
						ipv4: (n.ipv4 && n.ipv4.length) ? n.ipv4.join(', ') : '-',
						ipv6: (n.ipv6 && n.ipv6.length) ? n.ipv6.join(', ') : '-'
					};
				})) : E('div', { 'class': 'ah-empty' }, _('No active service interfaces found.'))
			], {
				icon: 'globe',
				actions: [
					navLink(_('MultiWAN'), 'admin/network/airoha-multiwan', 'network'),
					navLink(_('Interfaces'), 'admin/network/network', 'layers')
				]
			});

			var portsFold = ahui.fold(
				_('Physical Ports & Cumulative Traffic'),
				'pon-ports',
				buildPortsBody(),
				{ icon: 'network' }
			);

			var tcontFold = ahui.fold(
				_('OLT-Provisioned T-CONT & GEM Channels'),
				'pon-tconts',
				buildTcontBody(),
				{ icon: 'layers' }
			);

			var footerText = (board.model || (caps && caps.chip) || 'Airoha SoC') +
				' · ' + (ov.release || _('Firmware info unavailable'));

			dom.content(heroHost, [heroCard]);
			dom.content(kpiHost, [kpiGrid]);
			dom.content(authHost, [authCard]);
			if (offloadCardEl.parentNode !== offloadHost)
				dom.content(offloadHost, [offloadCardEl]);
			dom.content(netHost, [netCard]);
			dom.content(portsHost, [portsFold]);
			dom.content(tcontHost, [tcontFold]);
			footerHost.textContent = footerText;
		}

		function refresh() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = Promise.all([
				callSafe(callOverview),
				callSafe(callOptical)
			]).then(function(res) {
				if (res[0] && !res[0].__rpcError) lastOv = res[0];
				if (res[1] && !res[1].__rpcError) lastOpt = res[1];
				if ((res[0] && !res[0].__rpcError) || (res[1] && !res[1].__rpcError)) {
					lastUpdated = new Date();
					if (lastOv)
						ahui.cacheSet(PON_OV_CACHE_KEY, { ov: lastOv, opt: lastOpt });
				}
				renderLive();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		refreshBtn.addEventListener('click', refresh);

		renderLive();
		if (fromCache)
			refresh();
		poll.add(function() {
			if (typeof document !== 'undefined' && document.hidden)
				return;
			return refresh();
		}, 5);
		ahui.onVisible(function() { refresh(); });

		return ahui.page([
			headerHost,
			warnHost,
			liveHost
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
