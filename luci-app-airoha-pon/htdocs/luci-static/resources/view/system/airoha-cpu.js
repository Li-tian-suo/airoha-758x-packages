// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha AN7581/AN7583 — System -> CPU Frequency & Thermal control.
// Live 3s poll.add dashboard with Pause/Resume toggle, OPP rail, thermal bars,
// and persistent governor/ceiling policy stored in /etc/config/airoha_cpufreq.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callCpufreq = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'cpufreq',
	params: []
});

var callSetCpufreq = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setCpufreq',
	params: ['enabled', 'governor', 'min_freq', 'max_freq', 'fixed_freq', 'rate_limit_us']
});

var DYNAMIC_GOVS = ['schedutil', 'ondemand', 'conservative'];

function isNum(v) { return typeof v === 'number' && isFinite(v); }
function fmtMhz(khz) { return isNum(khz) ? (khz / 1000).toFixed(0) : '-'; }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function populateFreqSelect(sel, freqs, emptyLabel, curVal) {
	sel.textContent = '';
	sel.appendChild(E('option', { value: '' }, emptyLabel));
	for (var i = 0; i < freqs.length; i++) {
		var f = String(freqs[i]);
		sel.appendChild(E('option', { value: f }, (freqs[i] / 1000) + ' MHz (' + f + ' kHz)'));
	}
	sel.value = curVal || '';
}

return view.extend({
	load: function() {
		return callSafe(callCpufreq);
	},

	render: function(initial) {
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var formLoaded = false;
		var paused = false;
		var pending = null;
		var lastUpdated = lastData ? new Date() : null;
		var persistEnabled = false;

		var headerHost = E('div', {});
		var liveHost = E('div', {});
		var formMsg = E('span', { 'class': 'ah-row' });
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);

		var togglePollBtn = ahui.button(_('Pause Refresh'), { small: true });
		var refreshBtn = ahui.button(_('Refresh Now'), { icon: 'refresh', small: true });
		var saveBtn = ahui.button(_('Save and apply'), { kind: 'primary', icon: 'check', disabled: !L.hasViewPermission() });

		var inGov = E('select', {});
		var inMin = E('select', {});
		var inMax = E('select', {});
		var inFixed = E('select', {});
		var inRate = E('input', { type: 'number', min: '1000', step: '1000', value: '100000' });

		var switchHost = E('div', {});

		function renderSwitch() {
			dom.content(switchHost, [
				ahui.toggleSwitch(persistEnabled, function(checked) {
					persistEnabled = checked;
				}, {
					label: _('Persist policy on boot (/etc/config/airoha_cpufreq)'),
					disabled: !L.hasViewPermission()
				})
			]);
		}

		function renderHeader(p0, cfg) {
			var badges = [];
			if (p0 && p0.governor)
				badges.push(ahui.pill(p0.governor, 'accent', { dot: false }));
			if (cfg)
				badges.push(ahui.pill(cfg.enabled ? _('Persistent') : _('Stock default'), cfg.enabled ? 'ok' : ''));

			updatedBadge.textContent = paused
				? _('Paused')
				: (lastUpdated ? _('Updated %s · 3s refresh').format(lastUpdated.toLocaleTimeString()) : _('Awaiting read'));

			dom.content(headerHost, [ahui.header(_('CPU & Thermal'), {
				icon: 'cpu',
				subtitle: _('Scaling governor, hardware OPP ceiling, thermal zones, and board hwmon sensors.'),
				badges: badges,
				actions: [updatedBadge, togglePollBtn, refreshBtn]
			})]);
		}

		function renderLive() {
			var res = lastData || {};
			var policies = Array.isArray(res.policies) ? res.policies : [];
			var p0 = policies[0] || {};
			var cfg = res.config || {};
			var freqs = Array.isArray(p0.available_frequencies) ? p0.available_frequencies : [];
			var govs = Array.isArray(p0.available_governors) ? p0.available_governors : [];
			var ths = Array.isArray(res.thermals) ? res.thermals : [];
			var hwm = Array.isArray(res.hwmon) ? res.hwmon : [];

			renderHeader(p0, cfg);

			var peakTemp = null;
			ths.forEach(function(t) {
				if (isNum(t.temp_c) && (peakTemp === null || t.temp_c > peakTemp))
					peakTemp = t.temp_c;
			});

			var curKhz = isNum(p0.cur_khz) ? p0.cur_khz : null;
			var hwMax = isNum(p0.hw_max_khz) ? p0.hw_max_khz : (freqs.length ? freqs[freqs.length - 1] : null);
			var pct = (curKhz != null && hwMax && hwMax > 0) ? Math.max(0, Math.min(100, Math.round((curKhz / hwMax) * 100))) : 0;
			var freqTone = pct <= 60 ? 'ok' : (pct > 88 ? 'warn' : 'accent');
			var tempTone = peakTemp == null ? '' : (peakTemp >= 85 ? 'err' : (peakTemp >= 75 ? 'warn' : 'ok'));

			var oppNode = freqs.length
				? E('div', { 'class': 'ah-state-rail', style: 'grid-template-columns:repeat(' + Math.min(freqs.length, 8) + ',minmax(0,1fr))' }, freqs.map(function(khz) {
					var isCur = (khz === curKhz);
					var inRange = (!isNum(p0.min_khz) || khz >= p0.min_khz) && (!isNum(p0.max_khz) || khz <= p0.max_khz);
					var cls = 'ah-state-step' + (isCur ? ' is-active' : (inRange ? ' is-done' : ''));
					return E('div', { 'class': cls }, [
						E('div', { 'class': 'ah-num', style: 'font-weight:600' }, (khz / 1000) + ' MHz'),
						E('div', { style: 'font-size:11px;opacity:0.8' }, isCur ? _('Active') : (inRange ? _('Allowed') : _('Capped')))
					]);
				}))
				: E('div', { 'class': 'ah-empty' }, _('No scaling_available_frequencies reported.'));

			var heroCard = ahui.card(_('Live CPU Frequency'), [
				E('div', { 'class': 'ah-between', style: 'align-items:baseline;flex-wrap:wrap;gap:10px' }, [
					E('div', { 'class': 'ah-kpi-val-row' }, [
						E('span', { 'class': 'ah-kpi-val' }, fmtMhz(curKhz)),
						E('span', { 'class': 'ah-kpi-unit' }, curKhz != null ? ('MHz / ' + fmtMhz(hwMax) + ' MHz') : '')
					]),
					ahui.pill(curKhz != null ? (pct + '%') : '-', freqTone, { dot: false })
				]),
				ahui.capacityBar(pct, 100, { tone: freqTone }),
				oppNode,
				E('div', { 'class': 'ah-field-help' },
					(isNum(p0.min_khz) && isNum(p0.max_khz))
						? _('Active range: %s – %s MHz · Shared policy domain: %s').format(fmtMhz(p0.min_khz), fmtMhz(p0.max_khz), p0.policy || 'policy0')
						: _('Shared CPU policy domain'))
			], { icon: 'zap' });

			var isDyn = DYNAMIC_GOVS.indexOf(p0.governor) >= 0;
			var cfgStatusText = !cfg.enabled
				? _('Stock default')
				: (cfg.governor && p0.governor && cfg.governor !== p0.governor
					? _('Pending apply')
					: _('Applied'));
			var cfgStatusTone = !cfg.enabled ? '' : (cfgStatusText === _('Applied') ? 'ok' : 'warn');

			var perCoreRows = policies.map(function(p) {
				return {
					policy: p.policy || '-',
					gov: p.governor || '-',
					cur: fmtMhz(p.cur_khz) + (isNum(p.cur_khz) ? ' MHz' : ''),
					range: (isNum(p.min_khz) && isNum(p.max_khz)) ? (fmtMhz(p.min_khz) + ' – ' + fmtMhz(p.max_khz) + ' MHz') : '-'
				};
			});

			var kpiGrid = ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Live SoC Temperature'),
					value: peakTemp != null ? peakTemp.toFixed(1) : '-',
					unit: peakTemp != null ? '°C' : '',
					icon: 'thermometer',
					bar: ahui.capacityBar(peakTemp != null ? Math.min(100, peakTemp) : 0, 100, {
						label: _('Thermal headroom'),
						rightText: peakTemp != null ? peakTemp.toFixed(1) + ' / 100 °C' : '-',
						tone: tempTone
					}),
					sub: ths.length + ' ' + _('sensors')
				}),
				ahui.kpiCard({
					label: _('Active Governor'),
					value: p0.governor || '-',
					badge: p0.governor ? ahui.pill(isDyn ? _('Dynamic') : _('Static'), isDyn ? 'ok' : '', { dot: false }) : '',
					icon: 'sliders',
					sub: _('%d OPP steps · %d governors').format(freqs.length, govs.length)
				}),
				ahui.kpiCard({
					label: _('Policy Status'),
					value: cfgStatusText,
					badge: ahui.pill(cfg.enabled ? _('Persistent') : _('Default'), cfgStatusTone),
					icon: 'activity',
					sub: cfg.enabled ? (_('Saved governor') + ': ' + (cfg.governor || '-')) : _('Managed by kernel default')
				})
			], 3);

			var thermalBars = ths.length
				? E('div', {
					'class': ths.length >= 2 ? 'ah-grid ah-grid-2' : 'ah-stack',
					style: ths.length >= 2 ? 'gap:14px 20px' : 'gap:12px'
				}, ths.map(function(t) {
					var tc = isNum(t.temp_c) ? t.temp_c : 0;
					var tn = isNum(t.temp_c) ? (tc >= 85 ? 'err' : (tc >= 75 ? 'warn' : 'ok')) : '';
					return ahui.capacityBar(Math.min(100, tc), 100, {
						label: t.type || t.zone,
						rightText: isNum(t.temp_c) ? t.temp_c.toFixed(1) + ' °C' : '-',
						tone: tn
					});
				}))
				: E('div', { 'class': 'ah-empty' }, _('No thermal zones reported.'));

			var policyTbl = perCoreRows.length > 1
				? ahui.table([
					{ key: 'policy', label: _('Policy'), mono: true },
					{ key: 'gov', label: _('Governor'), mono: true },
					{ key: 'cur', label: _('Current'), numeric: true },
					{ key: 'range', label: _('Min – Max'), numeric: true }
				], perCoreRows)
				: null;

			var hwmonCard = hwm.length
				? ahui.card(_('Board hwmon Sensors'), [
					ahui.table([
						{ key: 'chip', label: _('Chip'), mono: true },
						{ key: 'label', label: _('Sensor') },
						{ key: 'value', label: _('Reading'), numeric: true }
					], hwm.map(function(h) {
						return {
							chip: h.chip || '-',
							label: h.label || '-',
							value: isNum(h.value) ? (h.value.toFixed(2) + (h.unit ? ' ' + h.unit : '')) : '-'
						};
					}), { emptyText: _('No hwmon sensor inputs reported.') })
				], { icon: 'chart' })
				: null;

			dom.content(liveHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					heroCard,
					kpiGrid,
					ahui.card(_('Thermal Zones'), [
						thermalBars,
						policyTbl || ''
					], { icon: 'thermometer' }),
					hwmonCard || ''
				])
			]);

			if (!formLoaded && lastData) {
				persistEnabled = !!cfg.enabled;
				renderSwitch();
				inGov.textContent = '';
				var govList = govs.length ? govs : ['schedutil', 'ondemand', 'performance', 'powersave', 'userspace'];
				govList.forEach(function(g) {
					inGov.appendChild(E('option', { value: g }, g));
				});
				inGov.value = cfg.governor || p0.governor || govList[0];
				populateFreqSelect(inMin, freqs, _('Hardware minimum'), cfg.min_freq);
				populateFreqSelect(inMax, freqs, _('Hardware maximum'), cfg.max_freq);
				populateFreqSelect(inFixed, freqs, _('Not locked'), cfg.fixed_freq);
				inRate.value = cfg.rate_limit_us || '100000';
				formLoaded = true;
			}
		}

		function refresh() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = callSafe(callCpufreq).then(function(res) {
				if (res && !res.__rpcError) {
					lastData = res;
					lastUpdated = new Date();
				}
				renderLive();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		togglePollBtn.addEventListener('click', function() {
			paused = !paused;
			togglePollBtn.textContent = paused ? _('Resume Refresh') : _('Pause Refresh');
			var p0 = (lastData && Array.isArray(lastData.policies) && lastData.policies[0]) || {};
			var cfg = (lastData && lastData.config) || {};
			renderHeader(p0, cfg);
			if (!paused) refresh();
		});

		refreshBtn.addEventListener('click', refresh);

		saveBtn.addEventListener('click', function() {
			saveBtn.disabled = true;
			dom.content(formMsg, [ahui.pill(_('Applying'), '')]);
			callSafe(function() {
				return callSetCpufreq(
					persistEnabled ? 1 : 0,
					inGov.value,
					inMin.value,
					inMax.value,
					inFixed.value,
					inRate.value.trim() || '100000'
				);
			}).then(function(res) {
				saveBtn.disabled = false;
				if (res && res.ok) {
					dom.content(formMsg, [ahui.pill(_('Policy saved and applied'), 'ok')]);
					formLoaded = false;
					refresh();
				}
				else {
					dom.content(formMsg, [ahui.pill(_('Failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err')]);
				}
			});
		});

		renderSwitch();
		renderLive();
		poll.add(function() {
			if (paused || (typeof document !== 'undefined' && document.hidden)) return;
			return refresh();
		}, 3);
		ahui.onVisible(function() { if (!paused) refresh(); });

		return ahui.page([
			headerHost,
			liveHost,
			ahui.card(_('Governor and Ceiling Policy'), [
				switchHost,
				E('div', { 'class': 'ah-form-grid ah-form-grid-3' }, [
					ahui.field(_('Governor'), inGov),
					ahui.field(_('Min frequency'), inMin),
					ahui.field(_('Max frequency ceiling'), inMax),
					ahui.field(_('Fixed speed (userspace)'), inFixed),
					ahui.field(_('schedutil rate limit (µs)'), inRate)
				]),
				E('div', { 'class': 'ah-row' }, [saveBtn, formMsg]),
				E('div', { 'class': 'ah-field-help' }, _('On fanless 10G builds, schedutil or a capped max frequency keeps sustained SoC temperatures below 75 °C.'))
			], { icon: 'sliders' })
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
