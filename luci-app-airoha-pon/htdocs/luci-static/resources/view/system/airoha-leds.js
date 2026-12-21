// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha AN7581/AN7583 — System -> Hardware Breathing LED (Zero-CPU PWM Engine).

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callHwPeripherals = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'hwPeripherals',
	params: []
});

var callSetLedBreathing = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'setLedBreathing',
	params: ['gpio', 'gen', 'enabled', 'period_ms', 'step', 'amp']
});

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

return view.extend({
	load: function() {
		return callSafe(callHwPeripherals);
	},

	render: function(initial) {
		var lastData = (initial && !initial.__rpcError) ? initial : null;
		var pending = null;
		var lastUpdated = lastData ? new Date() : null;
		var ledBusy = false;

		var headerHost = E('div', {});
		var kpiHost = E('div', {});
		var ledPresetHost = E('div', { 'class': 'ah-row', style: 'gap:6px;flex-wrap:wrap' });
		var ledTableHost = E('div', {});
		var ledMsg = E('span', { 'class': 'ah-row' });
		var updatedBadge = E('span', { 'class': 'ah-pill ah-num' }, [_('Waiting')]);
		var refreshBtn = ahui.button(_('Refresh Now'), { icon: 'refresh', small: true });

		var inLedGpio = E('input', { type: 'number', min: '0', max: '51', step: '1', value: '44' });
		var inLedPeriod = E('input', { type: 'number', min: '1', max: '1000', step: '1', value: '20' });
		var inLedStep = E('input', { type: 'number', min: '0', max: '65535', step: '1', value: '10' });
		var inLedAmp = E('input', { type: 'number', min: '0', max: '255', step: '1', value: '4' });
		var btnLedStart = ahui.button(_('Start Breathing'), { kind: 'primary', icon: 'zap', disabled: !L.hasViewPermission() });
		var btnLedStop = ahui.button(_('Stop Breathing'), { disabled: !L.hasViewPermission() });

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

		function renderAll() {
			var br = (lastData && lastData.breathing) || {};
			var gens = Array.isArray(br.gens) ? br.gens : [];
			var activeCount = typeof br.active_gens === 'number' ? br.active_gens : gens.filter(function(g) { return !!g.breath_en; }).length;
			var usedCount = gens.filter(function(g) { return !!g.used; }).length;

			updatedBadge.textContent = lastUpdated
				? _('Updated %s · 5s refresh').format(lastUpdated.toLocaleTimeString())
				: _('Awaiting initial read');

			var badges = [];
			if (br.available)
				badges.push(ahui.pill(activeCount > 0 ? _('%d Active').format(activeCount) : _('Idle'), activeCount > 0 ? 'ok' : ''));
			else
				badges.push(ahui.pill(_('Unavailable'), 'warn'));

			dom.content(headerHost, [ahui.header(_('Hardware Breathing LED'), {
				icon: 'zap',
				subtitle: _('Autonomous AN7581 PWM waveform generator running at 0% CPU usage.'),
				badges: badges,
				actions: [updatedBadge, refreshBtn]
			})]);

			dom.content(kpiHost, [ahui.kpiGrid([
				ahui.kpiCard({
					label: _('Active Breathing Channels'),
					value: br.available ? String(activeCount) : '-',
					unit: br.available ? ('/ ' + gens.length) : '',
					badge: br.available ? ahui.pill(activeCount > 0 ? _('Active') : _('Off'), activeCount > 0 ? 'ok' : '') : '',
					icon: 'zap',
					sub: br.available ? _('%d of %d PWM generators in use').format(usedCount, gens.length) : _('PWM sysfs unavailable')
				}),
				ahui.kpiCard({
					label: _('CPU Overhead'),
					value: '0',
					unit: '%',
					badge: ahui.pill(_('Hardware PWM'), 'accent', { dot: false }),
					icon: 'cpu',
					sub: _('Driven autonomously by pwmchip0')
				}),
				ahui.kpiCard({
					label: _('Sysfs Interface'),
					value: br.available ? _('Ready') : _('Missing'),
					badge: ahui.pill(br.available ? 'pwmchip0' : _('Unavailable'), br.available ? 'ok' : 'warn', { dot: false }),
					icon: 'sliders',
					sub: '/sys/class/pwm/pwmchip0/device/breathing'
				})
			], 3)]);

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

		function refresh() {
			if (pending) return pending;
			refreshBtn.disabled = true;
			pending = callSafe(callHwPeripherals).then(function(res) {
				if (res && !res.__rpcError) {
					lastData = res;
					lastUpdated = new Date();
				}
				renderAll();
			}).finally(function() {
				pending = null;
				refreshBtn.disabled = false;
			});
			return pending;
		}

		refreshBtn.addEventListener('click', refresh);
		renderAll();
		poll.add(refresh, 5);

		return ahui.page([
			headerHost,
			kpiHost,
			ahui.card(_('Hardware Breathing RGB LED'), [
				ledPresetHost,
				E('div', { 'class': 'ah-form-grid ah-form-grid-2' }, [
					ahui.field(_('GPIO Pin (0–51)'), inLedGpio),
					ahui.field(_('Period (ms)'), inLedPeriod),
					ahui.field(_('Step (0–65535)'), inLedStep),
					ahui.field(_('Amplitude (0–255)'), inLedAmp)
				]),
				E('div', { 'class': 'ah-row', style: 'gap:8px;flex-wrap:wrap' }, [btnLedStart, btnLedStop, ledMsg]),
				E('div', { 'class': 'ah-field-help' }, _('Autonomous AN7581 PWM waveform generator running at 0% CPU usage.'))
			], { icon: 'zap', subtitle: 'pwmchip0 · 0% CPU' }),
			ahui.card(_('PWM Breathing Generators'), [
				ledTableHost
			], { icon: 'sliders', subtitle: '/sys/class/pwm/pwmchip0/device/breathing' })
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
