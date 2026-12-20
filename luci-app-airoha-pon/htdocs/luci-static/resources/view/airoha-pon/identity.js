// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — Hardware Identity & Factory Calibration (Plan A: Read-Only).
// Strictly reads factory calibration and runtime state without writing flash.
// Includes chunked read-only raw factory partition backup (.bin) with SHA-256.

'use strict';
'require view';
'require dom';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callIdentity = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'identity',
	params: []
});

var callBackupFactory = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'backupFactory',
	params: []
});

var callBackupFactoryChunk = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'backupFactoryChunk',
	params: ['offset', 'length']
});

var MODE_LABELS = {
	0: _('Off'),
	1: 'GPON',
	2: 'XG-PON',
	3: 'XGS-PON',
	4: 'EPON 1G',
	5: '10G-EPON Asym',
	6: '10G-EPON Sym'
};

var ROLE_LABELS = {
	pon: _('PON Uplink'),
	lan: _('LAN Port'),
	cpu: _('CPU Master'),
	bridge: _('LAN Bridge')
};

function isNum(v) { return typeof v === 'number' && isFinite(v); }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function fmtSize(bytes) {
	if (!isNum(bytes) || bytes <= 0) return '-';
	if (bytes >= 1048576) return (bytes / 1048576).toFixed(1) + ' MiB';
	if (bytes >= 1024) return (bytes / 1024).toFixed(1) + ' KiB';
	return bytes + ' B';
}

function fmtSpeed(speed) {
	var n = Number(speed);
	if (!isFinite(n) || n <= 0) return '-';
	if (n >= 1000) return (n / 1000).toFixed(n % 1000 ? 1 : 0) + ' Gbps';
	return n + ' Mbps';
}

function rxTone(dbm) {
	if (!isNum(dbm)) return '';
	if (dbm >= -27 && dbm <= -8) return 'ok';
	if (dbm >= -30 && dbm < -27) return 'warn';
	return 'err';
}

function b64ToBytes(b64) {
	var bin = atob(b64);
	var out = new Uint8Array(bin.length);
	for (var i = 0; i < bin.length; i++)
		out[i] = bin.charCodeAt(i);
	return out;
}

function bytesToHex(buf) {
	var arr = new Uint8Array(buf);
	var hex = '';
	for (var i = 0; i < arr.length; i++) {
		var h = arr[i].toString(16);
		hex += (h.length === 1 ? '0' : '') + h;
	}
	return hex;
}

function triggerDownload(blob, filename) {
	var url = URL.createObjectURL(blob);
	var a = document.createElement('a');
	a.href = url;
	a.download = filename;
	document.body.appendChild(a);
	a.click();
	document.body.removeChild(a);
	setTimeout(function() { URL.revokeObjectURL(url); }, 1500);
}

function sourcePill(isOverride, hasValue) {
	if (!hasValue)
		return ahui.pill(_('Unavailable'), '', { dot: false });
	if (isOverride)
		return ahui.pill(_('Runtime Override'), 'accent');
	return ahui.pill(_('Factory Default'), 'ok');
}

function kvGrid(rows) {
	return E('div', { 'class': 'ah-grid ah-grid-2', style: 'gap:0 24px' },
		rows.map(function(r) {
			return E('div', { 'class': 'ah-kv-row' }, [
				E('span', { 'class': 'ah-kv-key' }, [String(r[0])]),
				E('span', { 'class': 'ah-kv-val' + (r[2] ? (' ' + r[2]) : '') }, [
					(typeof r[1] === 'object' && r[1] !== null) ? r[1] : String(r[1] != null && r[1] !== '' ? r[1] : '-')
				])
			]);
		})
	);
}

return view.extend({
	load: function() {
		return callSafe(callIdentity);
	},

	render: function(loaded) {
		var lastData = (loaded && !loaded.__rpcError) ? loaded : null;
		var backupState = null; /* { busy, pct, label, tone, filename, size, sha256, error } */

		var headerHost = E('div', {});
		var alertHost = E('div', {});
		var backupHost = E('div', {});
		var bodyHost = E('div', {});

		var canBackup = L.hasViewPermission();
		var refreshBtn = ahui.button(_('Refresh'), { icon: 'refresh', small: true });
		var backupBtn = ahui.button(_('Backup Factory (.bin)'), { icon: 'download', small: true, disabled: !canBackup });
		var configLink = E('a', {
			'class': 'ah-btn ah-btn-primary ah-btn-sm',
			href: L.url('admin/onu/config')
		}, [
			document.createTextNode(_('Configure Runtime Identity')),
			ahui.icon('chevron-right', 14)
		]);

		function renderBackupPanel() {
			if (!backupState) {
				dom.content(backupHost, []);
				return;
			}
			var kids = [];
			if (backupState.busy) {
				kids.push(ahui.capacityBar(backupState.pct, 100, {
					label: backupState.label || _('Reading factory partition (read-only)…'),
					rightText: Math.round(backupState.pct) + '%',
					tone: 'accent'
				}));
			}
			else if (backupState.error) {
				kids.push(ahui.notice(_('Factory backup failed') + ': ' + backupState.error, 'err'));
			}
			else if (backupState.sha256) {
				kids.push(ahui.notice(E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
					E('div', { style: 'font-weight:600' }, [
						_('Factory partition backup completed') + ' · ' + backupState.filename + ' (' + fmtSize(backupState.size) + ')'
					]),
					E('div', { 'class': 'ah-mono', style: 'font-size:12px;word-break:break-all' }, [
						'SHA-256: ' + backupState.sha256
					])
				]), 'ok', { icon: 'check' }));
			}
			dom.content(backupHost, kids);
		}

		function startBackup() {
			if (!canBackup || (backupState && backupState.busy))
				return;
			backupBtn.disabled = true;
			refreshBtn.disabled = true;
			backupState = { busy: true, pct: 0, label: _('Calculating SHA-256 checksum…') };
			renderBackupPanel();

			callSafe(callBackupFactory).then(function(meta) {
				if (!meta || meta.__rpcError || meta.ok !== true) {
					throw new Error((meta && (meta.error || meta.__rpcError)) || _('Backup metadata unavailable'));
				}
				var sizeBytes = Number(meta.size_bytes);
				var chunkSize = Number(meta.chunk_size) || 65536;
				if (!isNum(sizeBytes) || sizeBytes <= 0)
					throw new Error(_('Invalid factory partition size'));

				var chunks = [];
				var received = 0;

				function nextChunk(offset) {
					if (offset >= sizeBytes)
						return Promise.resolve();
					var want = Math.min(chunkSize, sizeBytes - offset);
					backupState = {
						busy: true,
						pct: (received / sizeBytes) * 100,
						label: _('Downloading %s (%s / %s)…').format(meta.filename, fmtSize(received), fmtSize(sizeBytes))
					};
					renderBackupPanel();

					return callSafe(function() {
						return callBackupFactoryChunk(offset, want);
					}).then(function(res) {
						if (!res || res.__rpcError || res.ok !== true || !res.data_b64)
							throw new Error((res && (res.error || res.__rpcError)) || _('Chunk read failed at offset %d').format(offset));
						var bytes = b64ToBytes(res.data_b64);
						if (!bytes.length)
							throw new Error(_('Empty chunk returned at offset %d').format(offset));
						chunks.push(bytes);
						received += bytes.length;
						return nextChunk(offset + bytes.length);
					});
				}

				return nextChunk(0).then(function() {
					if (received !== sizeBytes)
						throw new Error(_('Size mismatch: expected %d bytes, received %d bytes').format(sizeBytes, received));
					var blob = new Blob(chunks, { type: 'application/octet-stream' });
					if (window.crypto && window.crypto.subtle && typeof blob.arrayBuffer === 'function') {
						return blob.arrayBuffer().then(function(ab) {
							return window.crypto.subtle.digest('SHA-256', ab);
						}).then(function(digest) {
							var clientSha = bytesToHex(digest);
							if (clientSha !== String(meta.sha256).toLowerCase())
								throw new Error(_('SHA-256 verification failed'));
							return { blob: blob, meta: meta };
						});
					}
					return { blob: blob, meta: meta };
				});
			}).then(function(done) {
				triggerDownload(done.blob, done.meta.filename);
				backupState = {
					busy: false,
					filename: done.meta.filename,
					size: Number(done.meta.size_bytes),
					sha256: String(done.meta.sha256)
				};
				renderBackupPanel();
			}).catch(function(err) {
				backupState = {
					busy: false,
					error: (err && err.message) ? err.message : _('Unexpected backup error')
				};
				renderBackupPanel();
			}).finally(function() {
				backupBtn.disabled = !canBackup || !(lastData && lastData.factory && lastData.factory.available);
				refreshBtn.disabled = false;
			});
		}

		function renderAll() {
			var res = lastData || {};
			var board = res.board || {};
			var fac = res.factory || {};
			var eff = res.effective || {};
			var bosa = res.bosa || null;
			var ports = Array.isArray(res.ports) ? res.ports : [];
			var daemons = res.daemons || {};

			var badges = [];
			if (fac.available)
				badges.push(ahui.pill(_('Factory Read-Only'), 'ok', { icon: 'lock', dot: false }));
			else
				badges.push(ahui.pill(_('Factory Unavailable'), 'warn'));
			if (eff.mode != null)
				badges.push(ahui.pill(MODE_LABELS[eff.mode] || _('Off'), eff.mode === 0 ? '' : 'accent', { dot: false }));

			var storageParts = [];
			if (fac.device_path_label) storageParts.push(fac.device_path_label);
			else if (fac.storage_type) storageParts.push(fac.storage_type.toUpperCase());
			if (isNum(fac.size_bytes) && fac.size_bytes > 0) storageParts.push(fmtSize(fac.size_bytes));
			storageParts.push(_('Read-Only Protected'));
			var storageLabel = fac.available ? storageParts.join(' · ') : _('Not detected');

			backupBtn.disabled = !canBackup || !fac.available;

			dom.content(headerHost, [ahui.header(_('Hardware Identity & Factory Calibration'), {
				icon: 'shield',
				subtitle: _('Factory partition (%s) is strictly read-only to protect BOSA optical calibration. All ONU identity cloning is applied safely at runtime in RAM.').format(fac.device_path_label || (fac.storage_type ? fac.storage_type.toUpperCase() : 'factory')),
				badges: badges,
				actions: [refreshBtn, backupBtn, configLink]
			})]);

			dom.content(alertHost, lastData
				? []
				: [ahui.notice(_('Failed to read hardware identity data.'), 'warn')]);

			renderBackupPanel();

			/* Card 1: Device & Factory Hardware */
			var fwKernel = [board.firmware_version, board.kernel_version ? ('Linux ' + board.kernel_version) : null]
				.filter(Boolean).join(' · ') || '-';
			var deviceCard = ahui.card(_('Device & Factory Hardware'), [
				kvGrid([
					[_('Model'), board.model || _('Not provided')],
					[_('SoC Platform'), board.chipset || 'Airoha AN7581', 'ah-mono'],
					[_('Manufacturer'), fac.manufacturer || _('Not provided')],
					[_('Chassis S/N'), fac.chassis_serial || _('Not provided'), 'ah-mono'],
					[_('CLEI Code'), fac.clei_code || _('Not provided'), 'ah-mono'],
					[_('BOSA Optical Header'), fac.bosa_header || (bosa && bosa.vendor) || _('Not provided'), 'ah-mono'],
					[_('Factory Storage'), storageLabel, 'ah-mono'],
					[_('Firmware & Kernel'), fwKernel]
				])
			], { icon: 'server' });

			/* Card 2: Factory vs Runtime Identity */
			var brPort = null;
			for (var pi = 0; pi < ports.length; pi++) {
				if (ports[pi].name === 'br-lan') { brPort = ports[pi]; break; }
			}
			var lanRuntime = (brPort && brPort.mac) ? brPort.mac : fac.lan_base_mac;
			var lanOverride = !!(fac.lan_base_mac && brPort && brPort.mac &&
				brPort.mac.toLowerCase() !== fac.lan_base_mac.toLowerCase());

			var cmpRows = [
				{
					field: _('PON Serial Number (FSAN / 12-char)'),
					factory: fac.pon_sn || '-',
					runtime: eff.pon_sn_ascii || '-',
					status: sourcePill(!!eff.pon_sn_override, !!(fac.pon_sn || eff.pon_sn_ascii))
				},
				{
					field: _('PON Serial Number (16-hex)'),
					factory: fac.pon_sn_hex || '-',
					runtime: eff.pon_sn_hex || '-',
					status: sourcePill(!!eff.pon_sn_override, !!(fac.pon_sn_hex || eff.pon_sn_hex))
				},
				{
					field: _('ONU / WAN MAC (pon0)'),
					factory: fac.pon_mac || '-',
					runtime: eff.onu_mac || '-',
					status: sourcePill(!!eff.onu_mac_override, !!(fac.pon_mac || eff.onu_mac))
				},
				{
					field: _('Vendor ID'),
					factory: fac.vendor_id || '-',
					runtime: eff.vendor_id || '-',
					status: sourcePill(!!eff.vendor_override, !!(fac.vendor_id || eff.vendor_id))
				},
				{
					field: _('LAN Base MAC'),
					factory: fac.lan_base_mac || '-',
					runtime: lanRuntime || '-',
					status: sourcePill(lanOverride, !!(fac.lan_base_mac || lanRuntime))
				}
			];

			var daemonBadges = [];
			if (daemons.omci && daemons.omci.running)
				daemonBadges.push(ahui.pill(_('OMCI running'), 'ok'));
			if (daemons.oam && daemons.oam.running)
				daemonBadges.push(ahui.pill(_('OAM running'), 'ok'));

			var identityCard = ahui.card(_('Factory vs Runtime Identity'), [
				ahui.table([
					{ key: 'field', label: _('Identity Field') },
					{ key: 'factory', label: _('Factory Value (Read-Only)'), mono: true },
					{ key: 'runtime', label: _('Active Runtime Value'), mono: true },
					{ key: 'status', label: _('Source') }
				], cmpRows),
				ahui.notice(_('To change SN, ONU MAC, or LOID, open Line & Authentication. Clearing an override field immediately restores the factory default without writing flash.'), '', { icon: 'lock' })
			], {
				icon: 'layers',
				actions: daemonBadges
			});

			/* Card 3: BOSA DDMI Summary KPI Strip */
			var rxVal = bosa ? (isNum(bosa.rx_power_dbm) ? bosa.rx_power_dbm : (isNum(bosa.rx_dbm) ? bosa.rx_dbm : null)) : null;
			var txVal = bosa ? (isNum(bosa.tx_power_dbm) ? bosa.tx_power_dbm : (isNum(bosa.tx_dbm) ? bosa.tx_dbm : null)) : null;
			var tempC = (bosa && isNum(bosa.temperature_c)) ? bosa.temperature_c : null;
			var voltV = (bosa && isNum(bosa.voltage_v)) ? bosa.voltage_v : null;
			var biasMa = (bosa && isNum(bosa.bias_ma)) ? bosa.bias_ma : null;
			var txDis = (bosa && typeof bosa.tx_disable === 'boolean') ? bosa.tx_disable : (typeof eff.tx_disable === 'boolean' ? eff.tx_disable : null);
			var rxStatus = rxVal == null ? '' : (rxVal < -30 ? _('RX LOS') : (rxVal < -27 ? _('Low signal') : _('Normal')));

			var bosaCard = ahui.card(_('Optical Transceiver Telemetry (BOSA DDMI)'), [
				ahui.kpiGrid([
					ahui.kpiCard({
						label: _('RX Power'),
						value: rxVal != null ? rxVal.toFixed(2) : '-',
						unit: rxVal != null ? 'dBm' : '',
						badge: rxVal != null ? ahui.pill(rxStatus, rxTone(rxVal)) : ''
					}),
					ahui.kpiCard({
						label: _('TX Power'),
						value: txVal != null ? txVal.toFixed(2) : '-',
						unit: txVal != null ? 'dBm' : '',
						icon: 'upload'
					}),
					ahui.kpiCard({
						label: _('Temperature'),
						value: tempC != null ? tempC.toFixed(1) : '-',
						unit: tempC != null ? '°C' : '',
						badge: tempC != null ? ahui.pill(tempC >= 70 ? _('Hot') : (tempC >= 55 ? _('Warm') : _('Normal')), tempC >= 70 ? 'err' : (tempC >= 55 ? 'warn' : 'ok')) : ''
					}),
					ahui.kpiCard({
						label: _('Supply Voltage'),
						value: voltV != null ? voltV.toFixed(3) : '-',
						unit: voltV != null ? 'V' : '',
						icon: 'zap'
					}),
					ahui.kpiCard({
						label: _('Bias Current'),
						value: biasMa != null ? biasMa.toFixed(2) : '-',
						unit: biasMa != null ? 'mA' : '',
						icon: 'activity'
					}),
					ahui.kpiCard({
						label: _('Laser TX'),
						value: txDis === true ? _('Shut Off') : (txDis === false ? _('Enabled') : '-'),
						badge: txDis === true
							? ahui.pill(_('Safe'), 'warn')
							: (txDis === false ? ahui.pill(_('Emitting'), 'ok') : '')
					})
				], 3)
			], {
				icon: 'radio',
				subtitle: (bosa && bosa.vendor) ? bosa.vendor : (fac.bosa_header || _('Live A2h optical DDMI readout'))
			});

			/* Card 4: Interface MAC Table */
			var portRows = ports.map(function(p) {
				var st = String(p.operstate || 'unknown').toLowerCase();
				var up = st === 'up';
				var stateLabel = up ? _('Up') : (st === 'down' ? _('Down') : (st === 'lowerlayerdown' ? _('Lower Layer Down') : st));
				return {
					name: p.name,
					role: ROLE_LABELS[p.role] || p.role || '-',
					mac: p.mac || '-',
					state: ahui.pill(stateLabel, up ? 'ok' : ''),
					speed: up && isNum(p.speed) && p.speed > 0 ? fmtSpeed(p.speed) : '-'
				};
			});

			var portsCard = ahui.card(_('Interface MAC Addresses'), [
				ahui.table([
					{ key: 'name', label: _('Interface'), mono: true },
					{ key: 'role', label: _('Role') },
					{ key: 'mac', label: _('MAC Address'), mono: true },
					{ key: 'state', label: _('Link State') },
					{ key: 'speed', label: _('Speed'), numeric: true }
				], portRows, { emptyText: _('No network interfaces detected.') })
			], { icon: 'network' });

			dom.content(bodyHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					deviceCard,
					identityCard,
					bosaCard,
					portsCard
				])
			]);
		}

		function refresh() {
			refreshBtn.disabled = true;
			return callSafe(callIdentity).then(function(res) {
				if (res && !res.__rpcError)
					lastData = res;
				renderAll();
			}).finally(function() {
				refreshBtn.disabled = false;
			});
		}

		refreshBtn.addEventListener('click', refresh);
		backupBtn.addEventListener('click', startBackup);

		renderAll();
		return ahui.page([
			headerHost,
			alertHost,
			backupHost,
			bodyHost
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
