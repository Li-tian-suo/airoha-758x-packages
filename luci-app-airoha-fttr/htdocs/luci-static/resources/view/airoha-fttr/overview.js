// SPDX-License-Identifier: GPL-2.0-only
// Airoha FTTR cockpit: runtime HAS_FTTR_OLT (AN7583 native OLT MAC at
// 0x1fbe4000) capability, boot detection state, and re-detection control.

'use strict';
'require view';
'require poll';
'require rpc';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-fttr',
	method: 'overview',
	params: []
});

var callRedetect = rpc.declare({
	object: 'luci.airoha-fttr',
	method: 'redetect',
	params: []
});

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function fill(node, kids) {
	node.textContent = '';
	for (var i = 0; i < kids.length; i++) {
		if (kids[i]) node.appendChild(kids[i]);
	}
}

function boxErrorText(box) {
	if (box && box.__rpcError)
		return _('RPC request failed') + (box.__rpcError ? ': ' + box.__rpcError : '');
	if (box && box.error)
		return box.error;
	return _('no data');
}

return view.extend({
	render: function () {
		ahui.loadCss();

		var headerSlot = E('div', {});
		var alertSlot = E('div', { 'class': 'ah-stack' });
		var kpiSlot = E('div', {});
		var detectSlot = E('div', {});
		var msgSlot = E('div', {});

		function showMsg(text, tone) {
			fill(msgSlot, text ? [ahui.notice(text, tone)] : []);
		}

		var redetectBtn = ahui.button(_('Re-run Detection'), {
			kind: 'primary',
			icon: 'refresh',
			onClick: function () {
				redetectBtn.disabled = true;
				showMsg(_('Running detection'), '');
				callSafe(callRedetect).then(function (res) {
					redetectBtn.disabled = false;
					if (res && res.ok) {
						showMsg(_('Detection finished; menu state updated.'), 'ok');
					} else {
						showMsg(_('Detection failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err');
					}
					if (res && res.overview)
						apply(res.overview);
				});
			}
		});

		function renderHeader(present, menuVisible) {
			var capPill = present === true
				? ahui.pill(_('OLT Present'), 'ok')
				: (present === false ? ahui.pill(_('OLT Absent'), '') : ahui.pill(_('Unknown'), ''));
			var menuPill = menuVisible === true
				? ahui.pill(_('Menu Visible'), 'accent')
				: ahui.pill(_('Menu Hidden'), '');
			fill(headerSlot, [
				ahui.header(_('FTTR OLT'), {
					icon: 'radio',
					subtitle: _('AN7583 native FTTR OLT MAC capability and detection state'),
					badges: [capPill, menuPill],
					actions: [
						redetectBtn,
						ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
					]
				})
			]);
		}

		function apply(res) {
			if (!res || res.__rpcError) {
				renderHeader(null, false);
				fill(alertSlot, [ahui.notice(boxErrorText(res), 'err')]);
				fill(kpiSlot, []);
				fill(detectSlot, [E('div', { 'class': 'ah-empty' }, _('Unavailable'))]);
				return;
			}

			var det = res.detected || null;
			var menuVisible = Boolean(det && det.has_fttr_olt === '1');
			var caps = (res.caps && res.caps.ok && res.caps.data) ? res.caps.data : null;

			var notices = [];
			if (!res.cli) {
				notices.push(ahui.notice(_('SoC control CLI (airoha-soc-ctl) is not installed. FTTR capability telemetry is unavailable.'), 'warn'));
			} else if (!res.caps || !res.caps.ok) {
				notices.push(ahui.notice(_('FTTR capability is unavailable') + ': ' + boxErrorText(res.caps), 'err'));
			} else if (caps && caps.fttr_olt === false) {
				notices.push(ahui.notice(_('Runtime capabilities do not report HAS_FTTR_OLT. The FTTR menu entry stays hidden on this platform.'), 'warn'));
			}
			fill(alertSlot, notices);

			renderHeader(caps ? caps.fttr_olt : null, menuVisible);

			fill(kpiSlot, [
				ahui.kpiGrid([
					ahui.kpiCard({
						label: _('HAS_FTTR_OLT'),
						value: caps ? (caps.fttr_olt ? _('Present') : _('Absent')) : '-',
						icon: 'radio',
						sub: _('OLT MAC at 0x1fbe4000')
					}),
					ahui.kpiCard({
						label: _('Chip Family'),
						value: (caps && caps.chip) ? String(caps.chip) : '-',
						icon: 'cpu',
						sub: (caps && caps.revision != null) ? (_('Revision') + ' ' + String(caps.revision)) : _('Revision unavailable')
					}),
					ahui.kpiCard({
						label: _('NPU Harts'),
						value: (caps && caps.harts != null) ? String(caps.harts) : '-',
						icon: 'server',
						sub: _('PPE2') + ': ' + (caps && typeof caps.ppe2 === 'boolean' ? (caps.ppe2 ? _('Present') : _('Absent')) : '-')
					}),
					ahui.kpiCard({
						label: _('Driver ABI'),
						value: (caps && caps.driver_abi != null) ? String(caps.driver_abi) : '-',
						icon: 'layers',
						sub: _('Runtime contract version')
					})
				], 4)
			]);

			if (det) {
				var capState = det.has_fttr_capability;
				fill(detectSlot, [
					ahui.kvList([
						[_('Detected Menu State'), ahui.pill(menuVisible ? _('Visible') : _('Hidden'), menuVisible ? 'ok' : '')],
						[_('Capability Flag'), capState === '1' ? ahui.pill(_('Reported'), 'ok') : (capState === '0' ? ahui.pill(_('Not Reported'), 'warn') : '-')],
						[_('Detection Reason'), det.reason || '-'],
						[_('Detected Chip'), det.chip_family || '-', 'ah-mono'],
						[_('Last Detection'), isNum(det.detected_at) ? new Date(det.detected_at * 1000).toLocaleString() : '-', 'ah-num']
					])
				]);
			} else {
				fill(detectSlot, [E('div', { 'class': 'ah-empty' }, _('No detection record stored in /etc/config/airoha_fttr.'))]);
			}
		}

		function refresh() {
			return callSafe(callOverview).then(apply);
		}

		renderHeader(null, false);
		refresh();
		poll.add(refresh, 5);

		var hwCard = ahui.card(_('Hardware Address Map'), [
			ahui.kvList([
				[_('OLT MAC Base'), '0x1fbe4000', 'ah-mono'],
				[_('OLT PHY Base'), '0x1fbe5000', 'ah-mono'],
				[_('OLT MAC SPI IRQ'), '216', 'ah-num'],
				[_('OLT PHY SPI IRQ'), '215', 'ah-num']
			])
		], {
			compact: true,
			icon: 'server',
			subtitle: _('Definitions from airoha_soc_map.h')
		});

		var detectCard = ahui.card(_('Detection State'), [
			detectSlot,
			msgSlot
		], {
			compact: true,
			icon: 'shield',
			subtitle: _('Driven by /etc/init.d/airoha-fttr-detect at boot')
		});

		return ahui.page([
			headerSlot,
			alertSlot,
			kpiSlot,
			E('div', { 'class': 'ah-grid ah-grid-2' }, [detectCard, hwCard])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
