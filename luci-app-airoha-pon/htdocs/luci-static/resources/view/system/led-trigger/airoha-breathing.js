// SPDX-License-Identifier: GPL-2.0-only
//
// Native OpenWrt LED trigger plugin for Airoha AN7581/AN7583 0-CPU Hardware
// PWM Breathing Engine. Integrates directly into System -> LED Configuration:
// the CPU dispatches the parameters once via /etc/init.d/led, after which
// pwm-airoha auto-flash hardware drives the LED autonomously at 0% CPU.

'use strict';
'require baseclass';
'require form';
'require rpc';
'require uci';
'require dom';

var callHwPeripherals = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'hwPeripherals',
	params: []
});

var PRESETS = {
	gentle:    { period_ms: 32, step: 16, amp: 2 },
	standard:  { period_ms: 20, step: 10, amp: 4 },
	energetic: { period_ms: 12, step: 6,  amp: 8 },
	pulse:     { period_ms: 8,  step: 3,  amp: 12 }
};

var hwState = null;
var hwPromise = null;

function ensureHwState() {
	if (hwPromise)
		return hwPromise;

	hwPromise = Promise.resolve().then(function() {
		return callHwPeripherals();
	}).then(function(res) {
		hwState = (res && res.breathing) ? res.breathing : null;
		return hwState;
	}, function() {
		hwState = null;
		return null;
	});

	return hwPromise;
}

function findPresetKey(period, step, amp) {
	var p = Number(period), s = Number(step), a = Number(amp);
	for (var key in PRESETS) {
		if (PRESETS[key].period_ms === p &&
		    PRESETS[key].step === s &&
		    PRESETS[key].amp === a)
			return key;
	}
	return '';
}

function findSlotConflict(section_id, sysfs, ledMap) {
	if (!ledMap || !sysfs || !ledMap[sysfs] || !ledMap[sysfs].pwm_capable)
		return null;

	var targetSlot = ledMap[sysfs].slot;
	var sections = uci.sections('system', 'led') || [];

	for (var i = 0; i < sections.length; i++) {
		var sec = sections[i];
		if (sec['.name'] === section_id)
			continue;
		if (sec.trigger !== 'airoha-breathing')
			continue;
		var otherSysfs = sec.sysfs;
		if (!otherSysfs || otherSysfs === sysfs)
			continue;
		var otherInfo = ledMap[otherSysfs];
		if (otherInfo && otherInfo.pwm_capable && otherInfo.slot === targetSlot) {
			return {
				otherSysfs: otherSysfs,
				otherGpio: otherInfo.gpio,
				slot: targetSlot
			};
		}
	}
	return null;
}

function buildStatusNode(section_id, sysfs, br) {
	if (!br) {
		return E('span', { style: 'opacity:0.75' }, [
			_('AN7581 hardware PWM auto-flash engine (0% CPU after dispatch).')
		]);
	}

	if (!br.available) {
		return E('span', { style: 'color:#e6a23c;font-weight:500' }, [
			_('Hardware PWM breathing sysfs node (/sys/class/pwm/pwmchip0/device/breathing) is not available on this device.')
		]);
	}

	var gens = Array.isArray(br.gens) ? br.gens : [];
	var totalGens = gens.length || 8;
	var activeGens = typeof br.active_gens === 'number' ? br.active_gens : 0;
	var ledMap = br.led_map || {};
	var info = sysfs ? ledMap[sysfs] : null;
	var parts = [];

	if (!sysfs) {
		parts.push(E('div', {}, [
			_('Select a SoC GPIO LED above to check hardware PWM pin mapping.')
		]));
	} else if (info && info.pwm_capable) {
		var isActive = br.active_leds && br.active_leds[sysfs] != null;
		parts.push(E('div', { style: 'color:#52c41a;font-weight:500' }, [
			_('%s -> SoC GPIO %d (PWM slot %d · 0%% CPU hardware handoff supported)%s')
				.format(sysfs, info.gpio, info.slot, isActive ? ' · ' + _('Hardware active') : '')
		]));
		var conflict = findSlotConflict(section_id, sysfs, ledMap);
		if (conflict) {
			parts.push(E('div', { style: 'color:#ff4d4f;margin-top:4px;font-weight:500' }, [
				_('Slot conflict with "%s" (GPIO %d) on flash-map slot %d — only one can breathe at a time.')
					.format(conflict.otherSysfs, conflict.otherGpio, conflict.slot)
			]));
		}
	} else if (info && info.reason === 'gpio_no_pwm') {
		parts.push(E('div', { style: 'color:#ff4d4f;font-weight:500' }, [
			_('%s -> SoC GPIO %d (AN7581 GPIO 32–35 have no hardware PWM engine; select another LED).')
				.format(sysfs, info.gpio)
		]));
	} else if (info) {
		parts.push(E('div', { style: 'color:#ff4d4f;font-weight:500' }, [
			_('%s is controlled by an external/switch PHY rather than a PWM-capable AN7581 SoC GPIO.')
				.format(sysfs)
		]));
	}

	parts.push(E('div', { style: 'opacity:0.75;margin-top:4px;font-size:90%' }, [
		_('Hardware PWM waveform generators: %d / %d breathing active · 0%% CPU steady-state.')
			.format(activeGens, totalGens)
	]));

	return E('div', {}, parts);
}

function setModalInput(map, section_id, optName, val) {
	var el = map.findElement('id', 'widget.cbid.system.%s.%s'.format(section_id, optName)) ||
		map.findElement('id', 'cbid.system.%s.%s'.format(section_id, optName));
	if (!el)
		return;
	var input = (el.tagName === 'INPUT') ? el : el.querySelector('input');
	if (!input)
		return;
	input.value = String(val);
	input.dispatchEvent(new Event('input', { bubbles: true }));
	input.dispatchEvent(new Event('change', { bubbles: true }));
	input.dispatchEvent(new Event('blur', { bubbles: true }));
}

return baseclass.extend({
	trigger: _('Hardware breathing (Airoha 0-CPU PWM)'),
	description: _('CPU dispatches parameters once, then the AN7581 hardware PWM auto-flash engine takes over the GPIO pin autonomously at 0% CPU load.'),
	kernel: false,

	addFormOptions: function(s) {
		var o;

		ensureHwState();

		o = s.option(form.DummyValue, '_airoha_breath_info', _('Hardware PWM Offload'));
		o.modalonly = true;
		o.depends('trigger', 'airoha-breathing');
		o.write = function() {};
		o.remove = function() {};
		o.renderWidget = function(section_id) {
			var box = E('div', {
				'id': this.cbid(section_id),
				'class': 'cbi-value-field-text',
				'style': 'line-height:1.5;padding:4px 0'
			}, [_('Checking hardware PWM pin mapping...')]);

			var self = this;
			var refreshBox = function() {
				var curSysfs = self.section.formvalue(section_id, 'sysfs') ||
					uci.get('system', section_id, 'sysfs') || '';
				dom.content(box, [buildStatusNode(section_id, curSysfs, hwState)]);
			};

			// Refresh hardware generator state when modal opens so counts are live.
			hwPromise = null;
			ensureHwState().then(refreshBox);

			// Live-update pin compatibility whenever the user changes LED Name.
			window.setTimeout(function() {
				var sysfsWrap = self.map.findElement('id', 'widget.cbid.system.%s.sysfs'.format(section_id)) ||
					self.map.findElement('id', 'cbid.system.%s.sysfs'.format(section_id));
				var sysfsEl = sysfsWrap
					? ((sysfsWrap.tagName === 'SELECT' || sysfsWrap.tagName === 'INPUT')
						? sysfsWrap : sysfsWrap.querySelector('select, input'))
					: null;
				if (sysfsEl && !sysfsEl._ahBreathBound) {
					sysfsEl._ahBreathBound = true;
					sysfsEl.addEventListener('change', refreshBox);
				}
				refreshBox();
			}, 0);

			return box;
		};

		o = s.option(form.ListValue, '_airoha_breath_preset', _('Breathing Preset'),
			_('Quickly populate hardware PWM period, step, and amplitude values.'));
		o.modalonly = true;
		o.rmempty = true;
		o.depends('trigger', 'airoha-breathing');
		o.value('', _('Custom parameters'));
		o.value('gentle', _('Gentle / Slow (32ms · step 16 · amp 2)'));
		o.value('standard', _('Standard (20ms · step 10 · amp 4)'));
		o.value('energetic', _('Energetic / Fast (12ms · step 6 · amp 8)'));
		o.value('pulse', _('Pulse (8ms · step 3 · amp 12)'));
		o.cfgvalue = function(section_id) {
			var period = uci.get('system', section_id, 'period_ms') || '20';
			var step = uci.get('system', section_id, 'step') || '10';
			var amp = uci.get('system', section_id, 'amp') || '4';
			return findPresetKey(period, step, amp);
		};
		o.onchange = function(ev, section_id, value) {
			var pr = PRESETS[value];
			if (!pr)
				return;
			setModalInput(this.map, section_id, 'period_ms', pr.period_ms);
			setModalInput(this.map, section_id, 'step', pr.step);
			setModalInput(this.map, section_id, 'amp', pr.amp);
		};
		o.write = function() {};
		o.remove = function() {};

		o = s.option(form.Value, 'period_ms', _('PWM Period (ms)'),
			_('Base PWM carrier period in milliseconds (4–1000 ms, hardware tick is 4 ms).'));
		o.modalonly = true;
		o.rmempty = true;
		o.datatype = 'range(4,1000)';
		o.default = '20';
		o.placeholder = '20';
		o.depends('trigger', 'airoha-breathing');
		o.validate = function(section_id, value) {
			if (value != null && value !== '') {
				if (!/^[0-9]+$/.test(value))
					return _('Expecting an integer between 4 and 1000.');
				var num = Number(value);
				if (num < 4 || num > 1000)
					return _('Expecting an integer between 4 and 1000.');
			}

			var sysfs = this.section.formvalue(section_id, 'sysfs') ||
				uci.get('system', section_id, 'sysfs') || '';

			if (hwState) {
				if (!hwState.available)
					return _('Hardware PWM breathing engine is not available on this device.');

				var info = (hwState.led_map && sysfs) ? hwState.led_map[sysfs] : null;
				if (info && !info.pwm_capable) {
					if (info.reason === 'gpio_no_pwm')
						return _('LED "%s" uses GPIO %d, which does not support hardware PWM on AN7581 (GPIO 32–35 are GPIO-only).')
							.format(sysfs, info.gpio);
					return _('LED "%s" is not backed by a PWM-capable AN7581 SoC GPIO.')
						.format(sysfs);
				}

				var conflict = findSlotConflict(section_id, sysfs, hwState.led_map);
				if (conflict) {
					return _('Hardware PWM slot conflict: "%s" (GPIO %d) and "%s" (GPIO %d) share flash-map slot %d.')
						.format(sysfs, info.gpio, conflict.otherSysfs, conflict.otherGpio, conflict.slot);
				}
			}

			return true;
		};

		o = s.option(form.Value, 'step', _('Breathing Step'),
			_('PWM cycles held per brightness step (0–65535). Larger values breathe slower.'));
		o.modalonly = true;
		o.rmempty = true;
		o.datatype = 'range(0,65535)';
		o.default = '10';
		o.placeholder = '10';
		o.depends('trigger', 'airoha-breathing');

		o = s.option(form.Value, 'amp', _('Brightness Amplitude Step'),
			_('Duty-cycle delta per step (0–255). Smaller values produce smoother transitions.'));
		o.modalonly = true;
		o.rmempty = true;
		o.datatype = 'range(0,255)';
		o.default = '4';
		o.placeholder = '4';
		o.depends('trigger', 'airoha-breathing');
	}
});
