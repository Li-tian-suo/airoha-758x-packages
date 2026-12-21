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

var callSetLedBreathing = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setLedBreathing',
	params: ['gpio', 'gen', 'enabled', 'period_ms', 'step', 'amp']
});

var callSetDyingGasp = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setDyingGasp',
	params: ['emergency_sync']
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

		/* Batch 3: Dying Gasp Power-Loss Protection & Zero-CPU HW Breathing RGB LED */
		var dgInfoHost = E('div', {});
		var dgSwitchHost = E('div', {});
		var dgMsg = E('span', { 'class': 'ah-row' });
		var dgBusy = false;

		var ledPresetHost = E('div', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap;margin-bottom:8px' });
		var ledTableHost = E('div', {});
		var ledMsg = E('span', { 'class': 'ah-row' });
		var ledBusy = false;
		var inLedGpio = E('input', { type: 'number', min: '0', max: '51', step: '1', value: '44' });
		var inLedPeriod = E('input', { type: 'number', min: '1', max: '1000', step: '1', value: '20' });
		var inLedStep = E('input', { type: 'number', min: '0', max: '65535', step: '1', value: '10' });
		var inLedAmp = E('input', { type: 'number', min: '0', max: '255', step: '1', value: '4' });
		var btnLedStart = ahui.button(_('Start Breathing'), { kind: 'primary', small: true, icon: 'zap', disabled: !L.hasViewPermission() });
		var btnLedStop = ahui.button(_('Stop Breathing'), { small: true, disabled: !L.hasViewPermission() });

		function applyLedBreathing(enabled) {
			if (ledBusy) return;
			ledBusy = true;
			btnLedStart.disabled = true;
			btnLedStop.disabled = true;
			dom.content(ledMsg, [ahui.pill(_('Applying'), 'accent')]);
			var gpio = Number(inLedGpio.value);
			var period = Number(inLedPeriod.value) || 20;
			var step = Number(inLedStep.value);
			var amp = Number(inLedAmp.value);
			callSafe(function() {
				return callSetLedBreathing(
					isFinite(gpio) ? gpio : 44,
					'',
					enabled ? 1 : 0,
					period,
					isFinite(step) ? step : 10,
					isFinite(amp) ? amp : 4
				);
			}).then(function(res) {
				ledBusy = false;
				btnLedStart.disabled = !L.hasViewPermission();
				btnLedStop.disabled = !L.hasViewPermission();
				if (res && res.ok) {
					dom.content(ledMsg, [ahui.pill(enabled ? _('Breathing active on GPIO %d').format(gpio) : _('Stopped GPIO %d').format(gpio), 'ok')]);
					refresh();
				} else {
					dom.content(ledMsg, [ahui.pill(_('Failed') + ': ' + ((res && (res.error || res.__rpcError)) || _('no response')), 'err')]);
				}
			});
		}

		btnLedStart.addEventListener('click', function() { applyLedBreathing(true); });
		btnLedStop.addEventListener('click', function() { applyLedBreathing(false); });

		function renderPeripherals(hwp) {
			var dg = (hwp && hwp.dying_gasp) || {};
			if (dg.available) {
				dom.content(dgInfoHost, [
					ahui.kvList([
						[_('Power Rail Status'), ahui.pill(dg.status === 0 ? _('Normal') : _('Power Loss Alert'), dg.status === 0 ? 'ok' : 'err')],
						[_('Recorded Events / IRQs'), String(dg.events != null ? dg.events : 0) + ' / ' + String(dg.irq_count != null ? dg.irq_count : 0), 'ah-num ah-mono']
					])
				]);
				dom.content(dgSwitchHost, [
					ahui.toggleSwitch(dg.emergency_sync === 1, function(checked) {
						if (dgBusy) return;
						dgBusy = true;
						dom.content(dgMsg, [ahui.pill(_('Applying'), 'accent')]);
						callSafe(function() {
							return callSetDyingGasp(checked ? 1 : 0);
						}).then(function(res) {
							dgBusy = false;
							if (res && res.ok) {
								dom.content(dgMsg, [ahui.pill(checked ? _('Emergency sync enabled') : _('Emergency sync disabled'), 'ok')]);
								refresh();
							} else {
								dom.content(dgMsg, [ahui.pill(_('Failed') + ': ' + ((res && (res.error || res.__rpcError)) || _('no response')), 'err')]);
							}
						});
					}, {
						label: _('Trigger emergency filesystem sync on Dying Gasp interrupt'),
						disabled: !L.hasViewPermission() || dgBusy
					})
				]);
			} else {
				dom.content(dgInfoHost, [ahui.notice(_('Dying Gasp power-loss interrupt node not present.'), '')]);
				dom.content(dgSwitchHost, []);
			}

			var br = (hwp && hwp.breathing) || {};
			if (br.available) {
				var presets = br.is_xg2010 ? [
					{ gpio: 43, label: _('XG2010G Red (GPIO43)') },
					{ gpio: 44, label: _('XG2010G Green (GPIO44)') },
					{ gpio: 45, label: _('XG2010G Blue (GPIO45)') }
				] : [];
				dom.content(ledPresetHost, presets.length ? [
					E('span', { 'class': 'ah-field-label', style: 'margin-right:4px' }, [_('Quick Presets:')])
				].concat(presets.map(function(pr) {
					return ahui.button(pr.label, {
						small: true,
						onClick: function() { inLedGpio.value = String(pr.gpio); }
					});
				})) : []);

				var gens = Array.isArray(br.gens) ? br.gens : [];
				dom.content(ledTableHost, [
					ahui.table([
						{ key: 'gen', label: _('PWM Gen'), mono: true },
						{ key: 'used', label: _('Used') },
						{ key: 'breath', label: _('Breathing') },
						{ key: 'period', label: _('Period Ticks'), numeric: true },
						{ key: 'duty', label: _('Duty'), numeric: true },
						{ key: 'step', label: _('Step / Amp'), mono: true }
					], gens.map(function(g) {
						return {
							gen: 'gen' + g.gen,
							used: ahui.pill(g.used ? _('In Use') : _('Idle'), g.used ? 'accent' : ''),
							breath: ahui.pill(g.breath_en ? _('Active') : _('Off'), g.breath_en ? 'ok' : ''),
							period: String(g.period_ticks || 0),
							duty: String(g.duty || 0),
							step: String(g.step || 0) + ' / ' + String(g.amp || 0)
						};
					}), { emptyText: _('No PWM breathing generators reported.') })
				]);
			} else {
				dom.content(ledPresetHost, []);
				dom.content(ledTableHost, [ahui.notice(_('Hardware PWM breathing sysfs node not present.'), '')]);
			}
		}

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

			dom.content(headerHost, [ahui.header(_('CPU Frequency'), {
				icon: 'cpu',
				subtitle: _('Scaling governor, hardware OPP ceiling, and real-time SoC thermal monitoring.'),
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
				? E('div', { 'class': 'ah-stack', style: 'gap:12px' }, ths.map(function(t) {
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

			dom.content(liveHost, [
				E('div', { 'class': 'ah-stack', style: 'gap:16px' }, [
					heroCard,
					kpiGrid,
					ahui.card(_('Thermal Zones'), [
						thermalBars,
						policyTbl || ''
					], { icon: 'thermometer' })
				])
			]);

			renderPeripherals(res.hw_peripherals || null);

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
			if (!paused) return refresh();
		}, 3);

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
			], { icon: 'sliders' }),
			E('div', { 'class': 'ah-grid ah-grid-2' }, [
				ahui.card(_('Dying Gasp Power-Loss Protection'), [
					dgInfoHost,
					E('div', { style: 'margin-top:10px' }, [dgSwitchHost]),
					E('div', { 'class': 'ah-row', style: 'margin-top:8px' }, [dgMsg]),
					E('div', { 'class': 'ah-field-help' }, _('When DC power drops, AN7581 raises IRQ dying-gasp so the kernel can immediately flush pending filesystem writes before hold-up capacitors discharge.'))
				], { icon: 'shield', subtitle: 'dying-gasp' }),
				ahui.card(_('Hardware Breathing RGB LED'), [
					ledPresetHost,
					E('div', { 'class': 'ah-form-grid ah-form-grid-2' }, [
						ahui.field(_('GPIO Pin (0–51)'), inLedGpio),
						ahui.field(_('Period (ms)'), inLedPeriod),
						ahui.field(_('Step (0–65535)'), inLedStep),
						ahui.field(_('Amplitude (0–255)'), inLedAmp)
					]),
					E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap;margin:10px 0' }, [btnLedStart, btnLedStop, ledMsg]),
					ledTableHost,
					E('div', { 'class': 'ah-field-help' }, _('Autonomous AN7581 PWM waveform generator running at 0% CPU usage.'))
				], { icon: 'zap', subtitle: 'pwmchip0 · 0% CPU' })
			])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
