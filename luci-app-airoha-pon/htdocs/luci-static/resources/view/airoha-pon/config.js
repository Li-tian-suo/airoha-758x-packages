// SPDX-License-Identifier: GPL-2.0-only
//
// Airoha xPON — Unified Line & Authentication (native LuCI CBI form.Map).
// Bound directly to /etc/config/airoha-xpon (config xpon 'main') with 4 tabs.
// All identity overrides are runtime-only; factory partition stays read-only.

'use strict';
'require view';
'require form';
'require dom';
'require poll';
'require rpc';
'require uci';
'require airoha-ui.ui as ahui';

var callIdentity = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'identity',
	params: []
});

var MODE_LABELS = {
	0: _('Off (Laser idle)'),
	1: _('GPON (2.5G / 1.25G)'),
	2: _('XG-PON (10G / 2.5G)'),
	3: _('XGS-PON (10G / 10G)'),
	4: _('EPON 1G (1.25G / 1.25G)'),
	5: _('10G-EPON Asymmetric (10G / 1.25G)'),
	6: _('10G-EPON Symmetric (10G / 10G)')
};

var MODE_SHORT = {
	0: _('Off'),
	1: 'GPON',
	2: 'XG-PON',
	3: 'XGS-PON',
	4: 'EPON 1G',
	5: '10G-EPON Asym',
	6: '10G-EPON Sym'
};

var PLOAM_NAMES = {
	'1': 'O1 (Initial)',
	'2': 'O2 (Standby)',
	'3': 'O3 (Serial)',
	'4': 'O4 (Ranging)',
	'5': 'O5 (Operation)',
	'6': 'O6 (POPUP)',
	'7': 'O7 (E-Stop)'
};

var MPCP_NAMES = {
	'0': _('Offline'),
	'3': _('Discovery'),
	'5': _('Registered')
};

function isNum(v) { return typeof v === 'number' && isFinite(v); }

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function(err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function byteLen(str) {
	return new TextEncoder().encode(str).length;
}

function byteLimit(limit) {
	return function(section, text) {
		if (!text) return true;
		if (/[\x00-\x1f\x7f]/.test(text))
			return _('Control characters are not allowed.');
		return byteLen(text) <= limit || _('Maximum %d bytes.').format(limit);
	};
}

function getSupportedMask(eff) {
	if (!eff) return null;
	if (isNum(eff.supported_modes) && eff.supported_modes >= 0)
		return eff.supported_modes;
	if (Array.isArray(eff.supported_modes)) {
		var mask = 0;
		eff.supported_modes.forEach(function(m) {
			if (isNum(m) && m >= 0 && m <= 31)
				mask |= (1 << m);
		});
		return mask;
	}
	return null;
}

function isModeSupported(mask, id) {
	if (id === 0 || mask === null) return true;
	return (mask & (1 << id)) !== 0;
}

function formatSupportedList(mask) {
	if (mask === null)
		return _('Capability list unavailable');
	var names = [];
	[1, 2, 3, 4, 5, 6].forEach(function(id) {
		if ((mask & (1 << id)) !== 0)
			names.push(MODE_SHORT[id]);
	});
	return names.length ? names.join(', ') : _('None reported');
}

function formatLineState(eff) {
	if (!eff) return _('Unavailable');
	var mode = eff.mode;
	var ploam = eff.ploam_state != null ? String(eff.ploam_state) : '';
	if (mode === 4 || mode === 5 || mode === 6) {
		if (MPCP_NAMES[ploam]) return MPCP_NAMES[ploam];
	}
	else if (mode === 1 || mode === 2 || mode === 3) {
		if (PLOAM_NAMES[ploam]) return PLOAM_NAMES[ploam];
	}
	if (eff.line_state === 2) return _('Operational');
	if (eff.line_state === 1) return _('Registering');
	if (eff.line_state === 0) return _('Link Down');
	return eff.line_state_raw || (ploam || '-');
}

function addDependsModes(opt, modes, extra) {
	modes.forEach(function(m) {
		var cond = { mode: String(m) };
		if (extra) {
			Object.keys(extra).forEach(function(k) {
				cond[k] = String(extra[k]);
			});
		}
		opt.depends(cond);
	});
}

function validatePonSn(section, text) {
	if (!text || text.trim() === '') return true;
	var s = text.trim();
	if (/^[0-9a-fA-F]{16}$/.test(s)) return true;
	if (/^[A-Za-z0-9]{4}[0-9a-fA-F]{8}$/.test(s)) return true;
	return _('Enter 12-character FSAN (e.g. AXON10502603) or 16 hex digits, or leave empty for factory default.');
}

function validateOnuMac(section, text) {
	if (!text || text.trim() === '') return true;
	var s = text.trim().toLowerCase();
	if (!/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/.test(s))
		return _('Enter MAC address as aa:bb:cc:dd:ee:ff or leave empty for factory default.');
	if (s === '00:00:00:00:00:00' || s === 'ff:ff:ff:ff:ff:ff')
		return _('All-zero or broadcast MAC address is not allowed.');
	var first = parseInt(s.slice(0, 2), 16);
	if ((first & 1) !== 0)
		return _('Multicast MAC address is not allowed.');
	return true;
}

function validatePloamPassword(section, text) {
	if (!text || text.trim() === '') return true;
	var s = text.trim();
	if (/^hex:/i.test(s)) {
		return /^hex:[0-9a-fA-F]{20}$/i.test(s) ||
			_('Hex PLOAM password must be "hex:" followed by exactly 20 hex digits (10 bytes).');
	}
	if (/[\x00-\x1f\x7f]/.test(s))
		return _('Control characters are not allowed.');
	return byteLen(s) <= 10 || _('Plain PLOAM password must be at most 10 bytes.');
}

function validateRegId(section, text) {
	if (!text || text.trim() === '') return true;
	var s = text.trim();
	if (/^hex:/i.test(s)) {
		return /^hex:(?:[0-9a-fA-F]{2}){1,36}$/i.test(s) ||
			_('Hex Registration-ID must be "hex:" followed by an even number of hex digits (up to 72).');
	}
	var body = /^text:/i.test(s) ? s.slice(5) : s;
	if (/[\x00-\x1f\x7f]/.test(body))
		return _('Control characters are not allowed.');
	return byteLen(body) <= 36 || _('Registration-ID text must be at most 36 bytes.');
}

function daemonSummary(daemons) {
	if (!daemons)
		return { text: _('Not running'), tone: '', detail: '' };
	var omci = daemons.omci;
	var oam = daemons.oam;
	if (omci && omci.running) {
		var omciAuth = omci.auth_state || omci.state || '';
		return {
			text: 'OMCI',
			tone: 'ok',
			detail: omciAuth ? String(omciAuth) : _('Running')
		};
	}
	if (oam && oam.running) {
		var oamAuth = oam.auth_state || oam.state || '';
		return {
			text: 'OAM',
			tone: 'ok',
			detail: oamAuth ? String(oamAuth) : _('Running')
		};
	}
	return { text: _('Not running'), tone: '', detail: '' };
}

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('airoha-xpon').catch(function() { return null; }),
			callSafe(callIdentity)
		]);
	},

	render: function(loaded) {
		var lastId = (loaded && loaded[1] && !loaded[1].__rpcError) ? loaded[1] : {};
		var initFac = lastId.factory || {};
		var initEff = lastId.effective || {};
		var initMask = getSupportedMask(initEff);

		var bannerHost = E('div', {});
		var refreshBtn = ahui.button(_('Refresh Status'), { icon: 'refresh', small: true });

		function renderBanner() {
			var res = lastId || {};
			var eff = res.effective || {};
			var daemons = res.daemons || null;
			var mask = getSupportedMask(eff);
			var modeLabel = eff.mode != null ? (MODE_SHORT[eff.mode] || String(eff.mode)) : _('Unavailable');
			var lineText = formatLineState(eff);
			var lineTone = eff.line_state === 2 ? 'ok' : (eff.line_state === 1 ? 'warn' : (eff.line_state === 0 ? 'err' : ''));
			var txDis = (typeof eff.tx_disable === 'boolean') ? eff.tx_disable : null;
			var dSum = daemonSummary(daemons);

			var macText = eff.onu_mac || '-';
			var macPill = eff.onu_mac
				? ahui.pill(eff.onu_mac_override ? _('Runtime Override') : _('Factory'), eff.onu_mac_override ? 'accent' : 'ok', { dot: false })
				: '';

			dom.content(bannerHost, [
				ahui.card(_('Live Optical & Auth Status'), [
					E('div', { 'class': 'ah-grid ah-grid-4' }, [
						E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
							E('span', { 'class': 'ah-field-label' }, _('Active Mode')),
							E('span', { 'class': 'ah-num', style: 'font-weight:600;font-size:15px' }, modeLabel),
							E('span', { 'class': 'ah-field-help' }, _('Supported: %s').format(formatSupportedList(mask)))
						]),
						E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
							E('span', { 'class': 'ah-field-label' }, _('Line / PLOAM / MPCP')),
							E('div', { 'class': 'ah-row', style: 'gap:6px' }, [ahui.pill(lineText, lineTone)])
						]),
						E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
							E('span', { 'class': 'ah-field-label' }, _('Laser TX & Daemon')),
							E('div', { 'class': 'ah-row', style: 'gap:6px' }, [
								txDis === true
									? ahui.pill(_('Shut Off (Safe)'), 'warn')
									: (txDis === false ? ahui.pill(_('Enabled'), 'ok') : ahui.pill(_('Unknown'), '')),
								ahui.pill(dSum.text + (dSum.detail ? (' · ' + dSum.detail) : ''), dSum.tone)
							])
						]),
						E('div', { 'class': 'ah-stack', style: 'gap:4px' }, [
							E('span', { 'class': 'ah-field-label' }, _('Active pon0 MAC')),
							E('span', { 'class': 'ah-mono ah-num', style: 'font-weight:600;font-size:14px' }, macText),
							E('div', { 'class': 'ah-row', style: 'gap:6px' }, [macPill])
						])
					])
				], {
					icon: 'radio',
					compact: true,
					actions: [refreshBtn]
				})
			]);
		}

		function refreshStatus() {
			refreshBtn.disabled = true;
			return callSafe(callIdentity).then(function(res) {
				if (res && !res.__rpcError)
					lastId = res;
				renderBanner();
			}).finally(function() {
				refreshBtn.disabled = false;
			});
		}

		refreshBtn.addEventListener('click', refreshStatus);
		renderBanner();
		poll.add(refreshStatus, 5);
		document.addEventListener('uci-applied', refreshStatus);

		/* Unified native LuCI CBI form.Map for /etc/config/airoha-xpon */
		var m = new form.Map(
			'airoha-xpon',
			_('Line & Authentication Configuration'),
			_('All settings are stored in /etc/config/airoha-xpon and applied at runtime without writing factory flash. Save & Apply triggers procd reload of airoha-xpon, airoha-omcid, and airoha-oamd.')
		);
		if (!L.hasViewPermission())
			m.readonly = true;

		var s = m.section(form.NamedSection, 'main', 'xpon');
		s.tab('link', _('Optical Link & Protocol'));
		s.tab('auth', _('ISP Authentication'), _('Leave SN or ONU MAC empty to use factory defaults. Clearing an override never modifies flash.'));
		s.tab('protocol', _('OMCI / OAM Identity'), _('Protocol-level vendor and device identity attributes announced to the upstream OLT.'));
		s.tab('advanced', _('Advanced Parameters'));

		var o;

		/* ---------- Tab 1: link ---------- */
		o = s.taboption('link', form.ListValue, 'mode', _('PON Protocol Mode'));
		o.rmempty = false;
		o.default = '0';
		[0, 1, 2, 3, 4, 5, 6].forEach(function(id) {
			var label = MODE_LABELS[id];
			if (!isModeSupported(initMask, id))
				label += ' (' + _('Unsupported by optical module') + ')';
			o.value(String(id), label);
		});
		o.description = initMask !== null
			? _('Hardware supported modes: %s. Mode 0 (Off) is always allowed.').format(formatSupportedList(initMask))
			: _('Select the mode matching your ISP fiber line. Mode 0 (Off) keeps the laser parked.');
		o.validate = function(section, val) {
			var id = parseInt(String(val || '0'), 10);
			if (isNaN(id) || id < 0 || id > 6)
				return _('Invalid PON protocol mode.');
			if (!isModeSupported(getSupportedMask(lastId.effective), id))
				return _('Warning: the current optical module does not support %s. Select a supported mode or Off (0).').format(MODE_SHORT[id] || String(id));
			return true;
		};

		o = s.taboption('link', form.ListValue, 'tx_disable', _('Laser Transmitter (TX)'));
		o.rmempty = false;
		o.default = '1';
		o.value('1', _('Disable Laser TX (Safe Parked)'));
		o.value('0', _('Enable Laser TX (Only after fiber is connected and protocol verified)'));
		o.description = _('Defaults to disabled (1) for laser safety. Enable only after confirming fiber termination and line protocol.');

		o = s.taboption('link', form.ListValue, 'carrier', _('ISP Carrier Profile'));
		o.rmempty = false;
		o.default = 'auto';
		o.value('auto', _('Auto Detect'));
		o.value('ctc', _('China Telecom (CTC)'));
		o.value('cuc', _('China Unicom (CUC)'));
		o.value('cmcc', _('China Mobile (CMCC)'));
		o.description = _('Selects carrier-specific protocol defaults when fields are left automatic.');

		o = s.taboption('link', form.ListValue, 'onu_type', _('ONU Device Type'));
		o.rmempty = false;
		o.default = '0';
		o.retain = true;
		o.value('0', _('SFU (Bridge)'));
		o.value('1', _('HGU (Gateway)'));
		o.value('2', _('SBU'));
		o.description = _('Applies to ITU-T GPON / XG-PON / XGS-PON modes.');
		addDependsModes(o, [1, 2, 3]);

		/* ---------- Tab 2: auth ---------- */
		o = s.taboption('auth', form.DummyValue, '_auth_off_note', _('Protocol Disabled'));
		o.depends('mode', '0');
		o.cfgvalue = function() {
			return _('Select an active GPON / XG(S)-PON or EPON mode in Optical Link & Protocol to edit authentication fields. Saved fields remain intact.');
		};

		o = s.taboption('auth', form.ListValue, 'auth_mode', _('ITU-T Authentication Mode'));
		o.rmempty = false;
		o.default = 'loid';
		o.retain = true;
		o.value('loid', _('LOID + Password (OMCI Authentication)'));
		o.value('password', _('PLOAM Password / Registration-ID Authentication'));
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('auth', form.Value, 'serial', _('GPON / XG(S)-PON Serial Number (SN)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = initFac.pon_sn || 'AXON10502603';
		o.description = initFac.pon_sn
			? _('Factory SN: %s (%s). Leave empty to use factory SN. Accepts 12-char FSAN or 16 hex digits.').format(initFac.pon_sn, initFac.pon_sn_hex || '-')
			: _('Leave empty to use factory SN. Accepts 12-char FSAN (e.g. AXON10502603) or 16 hex digits.');
		o.validate = validatePonSn;
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('auth', form.Value, 'onu_mac', _('ONU / WAN MAC Override (pon0)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = initFac.pon_mac || '1c:e5:04:06:55:e7';
		o.description = initFac.pon_mac
			? _('Factory MAC: %s. Applied to pon0 at runtime without writing factory flash; clear to restore factory MAC.').format(initFac.pon_mac)
			: _('Applied to pon0 at runtime without writing factory flash; clear to restore factory MAC.');
		o.validate = validateOnuMac;
		addDependsModes(o, [1, 2, 3, 4, 5, 6]);

		o = s.taboption('auth', form.Value, 'loid', _('LOID (Logical ONU ID)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional');
		o.description = _('Logical ONU identifier (maximum 24 bytes). Required for EPON CTC or ITU-T LOID authentication.');
		o.validate = byteLimit(24);
		addDependsModes(o, [4, 5, 6]);
		addDependsModes(o, [1, 2, 3], { auth_mode: 'loid' });

		o = s.taboption('auth', form.Value, 'password', _('LOID Password'));
		o.password = true;
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional');
		o.description = _('LOID password (maximum 12 bytes). Stored locally in /etc/config/airoha-xpon.');
		o.validate = byteLimit(12);
		addDependsModes(o, [4, 5, 6]);
		addDependsModes(o, [1, 2, 3], { auth_mode: 'loid' });

		o = s.taboption('auth', form.Value, 'ploam_password', _('GPON PLOAM Password (10 bytes)'));
		o.password = true;
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('ASCII (<=10B) or hex:20 hex digits');
		o.description = _('For GPON PLOAM password authentication. Enter up to 10 printable ASCII bytes, or "hex:" followed by 20 hex digits.');
		o.validate = validatePloamPassword;
		o.depends({ mode: '1', auth_mode: 'password' });

		o = s.taboption('auth', form.Value, 'reg_id', _('XG/XGS-PON Registration-ID (36 bytes)'));
		o.password = true;
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('text:<=36B or hex:up to 72 hex digits');
		o.description = _('For XG-PON / XGS-PON Registration-ID authentication. Accepts plain text, "text:" prefix (<=36 bytes), or "hex:" prefix (up to 72 hex digits).');
		o.validate = validateRegId;
		addDependsModes(o, [2, 3], { auth_mode: 'password' });

		/* ---------- Tab 3: protocol ---------- */
		o = s.taboption('protocol', form.DummyValue, '_proto_off_note', _('Protocol Disabled'));
		o.depends('mode', '0');
		o.cfgvalue = function() {
			return _('Select an active GPON / XG(S)-PON or EPON mode in Optical Link & Protocol to edit OMCI / OAM identity fields.');
		};

		/* Common identity fields (modes 1..6) */
		o = s.taboption('protocol', form.Value, 'vendor', _('Vendor ID (4 chars)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = initFac.vendor_id || 'AXON';
		o.description = initFac.vendor_id
			? _('Factory Vendor ID: %s. 4 ASCII alphanumeric characters.').format(initFac.vendor_id)
			: _('4 ASCII alphanumeric characters (e.g. AXON, HWTC, ZTEG).');
		o.validate = function(section, text) {
			return !text || /^[A-Za-z0-9]{4}$/.test(text.trim()) || _('Vendor ID must be exactly 4 alphanumeric characters.');
		};
		addDependsModes(o, [1, 2, 3, 4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'equipment_id', _('Equipment ID'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional (max 20 bytes)');
		o.validate = byteLimit(20);
		addDependsModes(o, [1, 2, 3, 4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'hardware_version', _('Hardware Version'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional (max 14 bytes)');
		o.validate = byteLimit(14);
		addDependsModes(o, [1, 2, 3, 4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'software_version', _('Software Version'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional (max 14 bytes)');
		o.validate = byteLimit(14);
		addDependsModes(o, [1, 2, 3, 4, 5, 6]);

		/* ITU-T OMCI fields (modes 1..3) */
		o = s.taboption('protocol', form.Value, 'operator_id', _('Operator ID (4 bytes)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = 'CTC ';
		o.description = _('Optional 4-byte operator ID (e.g. CTC , CUCC, CMCC).');
		o.validate = byteLimit(4);
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('protocol', form.ListValue, 'omcc_version', _('OMCC Version'));
		o.rmempty = true;
		o.retain = true;
		o.value('', _('Auto / Default'));
		o.value('0x80', '0x80 (G.984.4 Base)');
		o.value('0x86', '0x86 (G.984.4 Amd 2)');
		o.value('0x96', '0x96 (G.988 Base)');
		o.value('0xa0', '0xa0 (G.988 Amd 1)');
		o.value('0xa3', '0xa3 (G.988 Amd 2)');
		o.value('0xb0', '0xb0 (G.988 2017)');
		o.value('0xb4', '0xb4 (G.988 2020)');
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('protocol', form.ListValue, 'vendor_profile', _('OMCI Vendor Profile'));
		o.rmempty = false;
		o.default = 'auto';
		o.retain = true;
		['auto', 'huawei', 'zte', 'fiberhome', 'nokia', 'ctc', 'cuc', 'cmcc'].forEach(function(p) {
			o.value(p, p === 'auto' ? _('Auto') : p);
		});
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('protocol', form.Flag, 'disable_enhanced_security', _('Disable Enhanced Security (ME 332)'));
		o.rmempty = false;
		o.default = '0';
		o.retain = true;
		o.description = _('Only enable if required by legacy OLTs that do not support ITU-T G.988 Class 332 enhanced security.');
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('protocol', form.Value, 'omci_psk', _('OMCI Class 332 PSK (32 hex)'));
		o.password = true;
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('32 hexadecimal digits (16 bytes)');
		o.validate = function(section, text) {
			return !text || /^[0-9a-fA-F]{32}$/.test(text.trim()) || _('OMCI PSK must be exactly 32 hexadecimal digits.');
		};
		addDependsModes(o, [1, 2, 3], { disable_enhanced_security: '0' });

		/* EPON / 10G-EPON OAM fields (modes 4..6) */
		o = s.taboption('protocol', form.ListValue, 'oam_operator', _('EPON OAM Protocol Profile'));
		o.rmempty = false;
		o.default = 'ctc';
		o.retain = true;
		o.value('ctc', _('China Telecom CTC Extended OAM'));
		o.value('ieee', _('Standard IEEE 802.3ah'));
		addDependsModes(o, [4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'ctc_oui', _('CTC Organization OUI (6 hex)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = '111111';
		o.description = _('Default 111111 (CTC). 6 hexadecimal digits without colons.');
		o.validate = function(section, text) {
			return !text || /^[0-9a-fA-F]{6}$/.test(text.trim()) || _('CTC OUI must be exactly 6 hexadecimal digits.');
		};
		addDependsModes(o, [4, 5, 6], { oam_operator: 'ctc' });

		o = s.taboption('protocol', form.Value, 'ctc_versions', _('CTC OAM Versions'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = '21 30';
		o.description = _('Space-separated 2-digit hex versions (e.g. 21 30).');
		o.validate = function(section, text) {
			return !text || /^[0-9a-fA-F]{2}(\s+[0-9a-fA-F]{2})*$/.test(text.trim()) ||
				_('Enter space-separated 2-digit hex version codes (e.g. 21 30).');
		};
		addDependsModes(o, [4, 5, 6], { oam_operator: 'ctc' });

		o = s.taboption('protocol', form.ListValue, 'loid_pad', _('EPON LOID Zero-Padding'));
		o.rmempty = false;
		o.default = 'right';
		o.retain = true;
		o.value('right', _('Right zero-pad (CTC default)'));
		o.value('left', _('Left zero-pad'));
		addDependsModes(o, [4, 5, 6], { oam_operator: 'ctc' });

		o = s.taboption('protocol', form.Value, 'oam_model', _('OAM ONU Model Identifier'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional (max 20 bytes)');
		o.validate = byteLimit(20);
		addDependsModes(o, [4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'firmware_version', _('OAM Firmware Version'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = _('Optional (max 20 bytes)');
		o.validate = byteLimit(20);
		addDependsModes(o, [4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'chipset_id', _('OAM Chipset ID (16 hex)'));
		o.rmempty = true;
		o.retain = true;
		o.placeholder = '0000000000000000';
		o.description = _('8-byte wire-order chipset ID as 16 hexadecimal digits.');
		o.validate = function(section, text) {
			return !text || /^[0-9a-fA-F]{16}$/.test(text.trim()) || _('Chipset ID must be exactly 16 hexadecimal digits.');
		};
		addDependsModes(o, [4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'ge_ports', _('GE Port Count'));
		o.rmempty = true;
		o.retain = true;
		o.datatype = 'range(1,8)';
		o.placeholder = '4';
		addDependsModes(o, [4, 5, 6]);

		o = s.taboption('protocol', form.Value, 'llid_count', _('LLID Count'));
		o.rmempty = true;
		o.retain = true;
		o.datatype = 'range(1,8)';
		o.placeholder = '1';
		addDependsModes(o, [4, 5, 6]);

		/* ---------- Tab 4: advanced ---------- */
		o = s.taboption('advanced', form.DummyValue, '_adv_off_note', _('ITU-T Advanced Tuning'));
		o.depends('mode', '0');
		o.depends('mode', '4');
		o.depends('mode', '5');
		o.depends('mode', '6');
		o.cfgvalue = function() {
			return _('OMCI GEM Port Override and Alloc-ID Timeout apply to ITU-T GPON / XG-PON / XGS-PON modes.');
		};

		o = s.taboption('advanced', form.Value, 'omci_gem', _('OMCI GEM Port Override'));
		o.rmempty = true;
		o.retain = true;
		o.datatype = 'range(1,4095)';
		o.placeholder = _('Leave empty for OLT-provisioned default');
		o.description = _('Optional 12-bit GEM Port-ID (1–4095) for non-standard OLT profiles.');
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('advanced', form.Value, 'alloc_id_timeout', _('Alloc-ID Timeout (seconds)'));
		o.rmempty = true;
		o.retain = true;
		o.datatype = 'uinteger';
		o.default = '0';
		o.placeholder = '0';
		o.description = _('Timeout in seconds for Alloc-ID watchdog recovery (0 disables).');
		addDependsModes(o, [1, 2, 3]);

		o = s.taboption('advanced', form.DummyValue, '_wan_link', _('WAN Interface Settings'));
		o.rawhtml = true;
		o.description = _('Configure PPPoE/DHCP dial-up, VLANs, IPv6, and bridging on the Interfaces page.');
		o.cfgvalue = function() {
			return E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/network/network') }, [
				ahui.icon('network', 14),
				document.createTextNode(_('Open Interfaces'))
			]);
		};

		return m.render().then(function(formNode) {
			return ahui.page([
				ahui.header(_('Line & Authentication'), {
					icon: 'sliders',
					subtitle: _('Unified runtime configuration for optical protocol, laser safety, ISP credentials, and OMCI/OAM identity.'),
					actions: [
						E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/onu/hardware') }, [
							ahui.icon('shield', 14),
							document.createTextNode(_('Hardware Identity'))
						]),
						E('a', { 'class': 'ah-btn ah-btn-sm', href: L.url('admin/onu/status') }, [
							ahui.icon('activity', 14),
							document.createTextNode(_('Back to Status'))
						])
					]
				}),
				bannerHost,
				E('div', { 'class': 'ah-cbi-wrap' }, [formNode])
			]);
		});
	}
});
