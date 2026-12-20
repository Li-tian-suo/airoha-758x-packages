// SPDX-License-Identifier: GPL-2.0-only
// Airoha Multi-WAN Probe & Rollback view: interactive toggle switches for trackd
// and mwan-tcn, failover sensitivity presets, probe settings, and diagnostic JSON export.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'overview',
	params: []
});

var callSetTracking = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'setTracking',
	params: ['enabled', 'track_interval', 'tcn_enabled', 'probe_ip']
});

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

var PRESETS = [
	{ value: 3, label: _('Fast (3s)') },
	{ value: 5, label: _('Balanced (5s)') },
	{ value: 10, label: _('Conservative (10s)') }
];

return view.extend({
	render: function () {
		ahui.loadCss();

		var loaded = false;
		var lastRes = null;
		var trackEnabled = false;
		var tcnEnabled = false;

		var headerSlot = E('div', {});
		var switchSlot = E('div', {});
		var presetSlot = E('div', {});
		var msgSlot = E('div', {});
		var diagSlot = E('div', {});
		var foldSlot = E('div', {});

		var intervalInput = E('input', { type: 'number', min: '2', max: '60', step: '1', value: '5' });
		var probeIpInput = E('input', { type: 'text', placeholder: '223.5.5.5', autocomplete: 'off' });

		function showMsg(text, tone) {
			dom.content(msgSlot, text ? ahui.notice(text, tone) : '');
		}

		function renderPresets() {
			dom.content(presetSlot, ahui.presetPills(PRESETS, intervalInput.value.trim(), function (val) {
				intervalInput.value = String(val);
				renderPresets();
			}));
		}
		intervalInput.addEventListener('input', renderPresets);

		function renderSwitches(tcnBinary) {
			var trackCard = E('div', { 'class': 'ah-card ah-card-compact' }, [
				E('div', { 'class': 'ah-between' }, [
					E('div', { 'class': 'ah-stack', style: 'gap:2px' }, [
						E('div', { style: 'font-size:14px;font-weight:600;color:var(--ah-text)' }, _('Health Tracking (trackd)')),
						E('div', { style: 'font-size:12px;color:var(--ah-text-3)' }, _('Runs airoha-multiwan-trackd to monitor WAN reachability and RTT.'))
					]),
					ahui.toggleSwitch(trackEnabled, function (on) {
						trackEnabled = on;
					})
				])
			]);

			var tcnCard = E('div', { 'class': 'ah-card ah-card-compact' }, [
				E('div', { 'class': 'ah-between' }, [
					E('div', { 'class': 'ah-stack', style: 'gap:2px' }, [
						E('div', { style: 'font-size:14px;font-weight:600;color:var(--ah-text)' }, _('TCN Adaptive Scheduler (mwan-tcn)')),
						E('div', { style: 'font-size:12px;color:var(--ah-text-3)' },
							tcnBinary
								? _('Enables 1D-TCN congestion forecasting with CBF safety clamping.')
								: _('Requires /usr/sbin/airoha-mwan-tcn to be installed.'))
					]),
					ahui.toggleSwitch(tcnEnabled, function (on) {
						tcnEnabled = on;
					}, { disabled: !tcnBinary })
				])
			]);

			dom.content(switchSlot, E('div', { 'class': 'ah-grid ah-grid-2' }, [trackCard, tcnCard]));
		}

		function downloadSnapshot() {
			var payload = JSON.stringify(lastRes || {}, null, 2);
			var blob = new Blob([payload], { type: 'application/json' });
			var url = URL.createObjectURL(blob);
			var a = document.createElement('a');
			a.href = url;
			a.download = 'airoha-multiwan-snapshot.json';
			document.body.appendChild(a);
			a.click();
			document.body.removeChild(a);
			setTimeout(function () { URL.revokeObjectURL(url); }, 1000);
			showMsg(_('Diagnostic snapshot downloaded'), 'ok');
		}

		var saveBtn = ahui.button(_('Save & Apply'), {
			kind: 'primary',
			icon: 'check',
			onClick: function () {
				var en = trackEnabled ? 1 : 0;
				var iv = parseInt(intervalInput.value.trim(), 10);
				var tcn = tcnEnabled ? 1 : 0;
				var ip = probeIpInput.value.trim() || '223.5.5.5';

				if (!isNum(iv) || iv < 2 || iv > 60) {
					showMsg(_('Probe interval must be between 2 and 60 seconds.'), 'err');
					return;
				}
				if (!/^(\d{1,3}\.){3}\d{1,3}$/.test(ip)) {
					showMsg(_('Probe target must be a valid IPv4 address.'), 'err');
					return;
				}

				saveBtn.disabled = true;
				showMsg(_('Applying changes'), '');
				callSafe(function () {
					return callSetTracking(en, iv, tcn, ip);
				}).then(function (res) {
					saveBtn.disabled = false;
					if (res && res.ok) {
						showMsg(_('Tracking policy updated'), 'ok');
						loaded = false;
						refresh();
					} else {
						showMsg(_('Updating tracking failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err');
					}
				});
			}
		});

		function refresh() {
			return callSafe(callOverview).then(function (res) {
				if (!res || res.__rpcError) {
					showMsg(_('RPC request failed'), 'err');
					return;
				}
				lastRes = res;
				var tr = res.tracking || {};
				var tc = tr.config || {};
				var rt = tr.runtime || {};

				if (!loaded) {
					trackEnabled = !!tc.enabled;
					tcnEnabled = !!tc.tcn_enabled;
					intervalInput.value = String(tc.track_interval || 5);
					probeIpInput.value = tc.probe_ip || '223.5.5.5';
					loaded = true;
					renderSwitches(!!tr.tcn_binary);
					renderPresets();
				}

				dom.content(headerSlot, ahui.header(_('Probe & Rollback'), {
					icon: 'sliders',
					subtitle: _('trackd probe interval, target endpoint, 1D-TCN scheduler, and diagnostic export'),
					badges: [
						ahui.pill(tc.enabled ? _('Daemon Enabled') : _('Daemon Stopped'), tc.enabled ? 'ok' : ''),
						ahui.pill(tr.tcn_binary ? _('mwan-tcn Ready') : _('mwan-tcn Missing'), tr.tcn_binary ? 'accent' : 'warn')
					],
					actions: [
						ahui.button(_('Download Snapshot'), { icon: 'download', onClick: downloadSnapshot }),
						ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
					]
				}));

				var kvRows = [
					[_('Tracking Status'), ahui.pill(tc.enabled ? _('Enabled') : _('Disabled'), tc.enabled ? 'ok' : '')],
					[_('1D-TCN Binary'), ahui.pill(tr.tcn_binary ? _('Installed') : _('Not Installed'), tr.tcn_binary ? 'ok' : 'warn')],
					[_('Probe Target'), (tc.probe_ip || '223.5.5.5') + ':' + (tc.probe_port || 443), 'ah-mono'],
					[_('Interval'), String(tc.track_interval || 5) + ' s', 'ah-num'],
					[_('Last Runtime Snapshot'), rt.ts != null ? new Date(Number(rt.ts) * 1000).toLocaleString() : _('None'), 'ah-num']
				];

				var svcs = rt.services || {};
				var svcRows = Object.keys(svcs).sort().map(function (id) {
					var s = svcs[id];
					return [
						id,
						s.dev || '-',
						ahui.pill(s.ok ? _('Online') : _('Offline'), s.ok ? 'ok' : 'err'),
						isNum(s.rtt_ms) ? s.rtt_ms.toFixed(1) + ' ms' : '-',
						isNum(s.rx_mbps) ? s.rx_mbps.toFixed(1) + ' Mbps' : '-',
						isNum(s.tx_mbps) ? s.tx_mbps.toFixed(1) + ' Mbps' : '-'
					];
				});

				dom.content(diagSlot, [
					ahui.kvList(kvRows),
					ahui.table([
						{ label: _('WAN') },
						{ label: _('Device'), mono: true },
						{ label: _('Probe') },
						{ label: _('RTT'), numeric: true },
						{ label: _('RX'), numeric: true },
						{ label: _('TX'), numeric: true }
					], svcRows, { emptyText: _('No probe samples recorded yet.') })
				]);

				dom.content(foldSlot, ahui.fold(_('Diagnostic Snapshot JSON'), 'mwan_diag_json', [
					E('pre', {
						'class': 'ah-mono',
						style: 'margin:0;max-height:280px;overflow:auto;font-size:12px;line-height:1.45;background:var(--ah-elevated);padding:12px;border-radius:8px;color:var(--ah-text-2)'
					}, JSON.stringify(res, null, 2))
				], { icon: 'terminal', defaultOpen: false }));
			});
		}

		dom.content(headerSlot, ahui.header(_('Probe & Rollback'), {
			icon: 'sliders',
			subtitle: _('trackd probe interval, target endpoint, 1D-TCN scheduler, and diagnostic export'),
			actions: [
				ahui.button(_('Download Snapshot'), { icon: 'download', onClick: downloadSnapshot }),
				ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
			]
		}));

		renderSwitches(false);
		renderPresets();
		refresh();
		poll.add(refresh, 5);

		return ahui.page([
			headerSlot,
			switchSlot,
			msgSlot,
			E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('Probe Configuration'), [
					ahui.field(_('Sensitivity Preset'), presetSlot),
					E('div', { 'class': 'ah-form-grid' }, [
						ahui.field(_('Probe Interval (s)'), intervalInput, _('Range: 2 to 60 seconds')),
						ahui.field(_('Probe Target IP'), probeIpInput, _('IPv4 endpoint for TCP/ICMP checks'))
					]),
					E('div', { 'class': 'ah-row' }, [saveBtn])
				], { icon: 'sliders' }),
				ahui.card(_('Runtime Diagnostics'), [diagSlot], { icon: 'activity' })
			]),
			foldSlot
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
