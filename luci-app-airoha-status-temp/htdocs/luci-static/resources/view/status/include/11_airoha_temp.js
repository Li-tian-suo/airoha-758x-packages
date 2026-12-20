// SPDX-License-Identifier: GPL-2.0-only
// Airoha SoC, PHY, and Optical BOSA thermal sensors widget for LuCI Status Overview.

'use strict';
'require baseclass';
'require rpc';
'require airoha-ui.ui as ahui';

var callHardwareStatus = rpc.declare({
	object: 'luci.airoha-system',
	method: 'status',
	expect: { '': {} },
	reject: true
});

function tempTone(c) {
	if (c >= 80) return 'err';
	if (c >= 65) return 'warn';
	return 'ok';
}

function sensorLabel(name, source) {
	var s = String(name || '');
	if (/cpu|soc|core|tz/i.test(s)) return _('SoC CPU');
	if (/bosa|sfp|opt|en7572|pon/i.test(s)) return _('Optical BOSA');
	if (/phy|eth|switch/i.test(s)) return _('PHY');
	if (/wifi|wlan|mt79/i.test(s)) return _('Wi-Fi Radio');
	return s || (source === 'hwmon' ? _('Sensor') : _('Thermal Zone'));
}

function collectSensors(hw) {
	var sensors = [];
	if (!hw) return sensors;

	var seenBosa = false;
	if (Array.isArray(hw.zones)) {
		hw.zones.forEach(function (z) {
			if (!z || z.temp_mC == null) return;
			var mc = Number(z.temp_mC);
			if (!isFinite(mc) || mc <= -50000 || mc >= 150000) return;
			if (/bosa|sfp|en7572|opt/i.test(String(z.name || '') + ' ' + String(z.chip || '')))
				seenBosa = true;
			sensors.push({
				label: sensorLabel(z.name || z.chip, z.source),
				detail: z.chip && z.chip !== z.name ? String(z.chip) : String(z.name || z.source || ''),
				tempC: mc / 1000
			});
		});
	}

	if (!sensors.length && hw.temperature_mC != null && isFinite(Number(hw.temperature_mC))) {
		sensors.push({
			label: _('SoC CPU'),
			detail: _('Max thermal zone'),
			tempC: Number(hw.temperature_mC) / 1000
		});
	}

	if (!seenBosa && hw.bosa_temp_mC != null && isFinite(Number(hw.bosa_temp_mC))) {
		sensors.push({
			label: _('Optical BOSA'),
			detail: _('EN7572 transceiver'),
			tempC: Number(hw.bosa_temp_mC) / 1000
		});
	}

	return sensors;
}

return baseclass.extend({
	title: _('Thermal Sensors'),

	load: function () {
		return callHardwareStatus().catch(function (err) {
			return { temperature_error: (err && err.message) || 'RPC error' };
		});
	},

	render: function (hw) {
		ahui.loadCss();

		if (hw && hw.temperature_error) {
			return E('div', { 'class': 'ah-widget' }, [
				ahui.notice(_('Temperature read error') + ': ' + hw.temperature_error, 'err')
			]);
		}

		var sensors = collectSensors(hw);
		if (!sensors.length) {
			return E('div', { 'class': 'ah-widget' }, [
				ahui.notice(_('Temperature unavailable'), '')
			]);
		}

		var peakC = Math.max.apply(null, sensors.map(function (s) { return s.tempC; }));
		var peakTone = tempTone(peakC);
		var gridCols = sensors.length >= 4 ? 'ah-grid ah-grid-4' : (sensors.length === 3 ? 'ah-grid ah-grid-3' : (sensors.length === 2 ? 'ah-grid ah-grid-2' : 'ah-grid'));

		var cards = sensors.map(function (s) {
			var tone = tempTone(s.tempC);
			return E('div', { 'class': 'ah-kpi' }, [
				E('div', { 'class': 'ah-kpi-top' }, [
					E('span', { 'class': 'ah-kpi-label' }, s.label),
					ahui.pill(tone === 'err' ? _('Critical') : (tone === 'warn' ? _('Warm') : _('Normal')), tone)
				]),
				E('div', { 'class': 'ah-kpi-val-row' }, [
					E('span', { 'class': 'ah-kpi-val' }, s.tempC.toFixed(1)),
					E('span', { 'class': 'ah-kpi-unit' }, '°C')
				]),
				ahui.capacityBar(Math.max(0, Math.min(100, s.tempC)), 100, {
					tone: tone,
					label: s.detail || '-',
					rightText: Math.round(Math.max(0, Math.min(100, s.tempC))) + '% / 100°C'
				})
			]);
		});

		return E('div', { 'class': 'ah-widget' }, [
			E('div', { 'class': 'ah-row' }, [
				ahui.pill(_('Sensors') + ' ' + sensors.length, ''),
				ahui.pill(_('Peak') + ' ' + peakC.toFixed(1) + ' °C', peakTone)
			]),
			E('div', { 'class': gridCols }, cards)
		]);
	}
});
