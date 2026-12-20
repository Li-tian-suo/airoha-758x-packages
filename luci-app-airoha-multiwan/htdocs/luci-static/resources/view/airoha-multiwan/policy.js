// SPDX-License-Identifier: GPL-2.0-only
// Airoha Multi-WAN Failover & Policy Steering view: live source-MAC bindings
// with kernel PPE sync badges and Add Steering Rule modal with DHCP client picker.

'use strict';
'require view';
'require dom';
'require poll';
'require rpc';
'require ui';
'require airoha-ui.ui as ahui';

var callOverview = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'overview',
	params: []
});

var callAddBinding = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'addBinding',
	params: ['mac', 'wan']
});

var callDelBinding = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'delBinding',
	params: ['mac']
});

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

return view.extend({
	render: function () {
		ahui.loadCss();

		var lastRes = null;
		var headerSlot = E('div', {});
		var syncNoticeSlot = E('div', {});
		var msgSlot = E('div', {});
		var tableSlot = E('div', {});
		var searchIn = E('input', {
			type: 'text',
			placeholder: _('Filter by client, MAC, or WAN'),
			style: 'max-width:260px'
		});

		function showMsg(text, tone) {
			dom.content(msgSlot, text ? ahui.notice(text, tone) : '');
		}

		function confirmDelete(mac) {
			var okBtn = ahui.button(_('Delete'), {
				kind: 'danger',
				onClick: function () {
					ui.hideModal();
					callSafe(function () { return callDelBinding(mac); }).then(function (r) {
						if (r && r.ok) {
							showMsg(_('Binding deleted'), 'ok');
							refresh();
						} else {
							showMsg(_('Deleting binding failed') + ': ' + (r && r.error ? r.error : _('no response')), 'err');
						}
					});
				}
			});
			ui.showModal(_('Delete Steering Rule'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('p', { style: 'margin:0;font-size:13px;color:var(--ah-text-2)' },
						_('Delete the source-MAC steering rule for %s?').format(mac)),
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						okBtn
					])
				])
			]);
		}

		function openAddRuleModal() {
			var res = lastRes || {};
			var clients = Array.isArray(res.clients) ? res.clients : [];
			var ifList = (res.netcfg && res.netcfg.ok && Array.isArray(res.netcfg.data.interfaces))
				? res.netcfg.data.interfaces : [];
			var wanNames = ifList.filter(function (i) {
				return i.name && i.name !== 'lan' && i.name !== 'loopback';
			}).map(function (i) { return i.name; });

			var macInput = E('input', {
				type: 'text',
				maxlength: '17',
				placeholder: 'aa:bb:cc:dd:ee:ff',
				autocomplete: 'off'
			});

			var clientOpts = [E('option', { value: '' }, _('Manual MAC entry'))];
			clients.forEach(function (c) {
				var label = (c.hostname || _('Unnamed')) + ' · ' + c.ip + ' · ' + c.mac;
				clientOpts.push(E('option', { value: c.mac }, label));
			});
			var clientPicker = E('select', {}, clientOpts);
			clientPicker.addEventListener('change', function () {
				if (clientPicker.value)
					macInput.value = clientPicker.value;
			});

			var wanSelect = E('select', {}, wanNames.length
				? wanNames.map(function (nm) { return E('option', { value: nm }, nm); })
				: [E('option', { value: '' }, _('No interface configured'))]);
			var errSlot = E('div', {});

			var saveBtn = ahui.button(_('Save Rule'), {
				kind: 'primary',
				icon: 'check',
				onClick: function () {
					var mac = macInput.value.trim().toLowerCase();
					var wan = wanSelect.value;
					if (!/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/.test(mac)) {
						dom.content(errSlot, ahui.notice(_('Enter a MAC address in the form aa:bb:cc:dd:ee:ff.'), 'err'));
						return;
					}
					if (!wan) {
						dom.content(errSlot, ahui.notice(_('Select a WAN interface first.'), 'err'));
						return;
					}
					saveBtn.disabled = true;
					callSafe(function () { return callAddBinding(mac, wan); }).then(function (r) {
						saveBtn.disabled = false;
						if (r && r.ok) {
							ui.hideModal();
							showMsg(r.updated ? _('Binding updated') : _('Binding added'), 'ok');
							refresh();
						} else {
							dom.content(errSlot, ahui.notice((r && r.error) || _('Saving binding failed'), 'err'));
						}
					});
				}
			});

			ui.showModal(_('Add Steering Rule'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					ahui.field(_('Quick-Select DHCP Client'), clientPicker, _('Pick an online device to fill its MAC address')),
					E('div', { 'class': 'ah-form-grid' }, [
						ahui.field(_('Source MAC'), macInput, _('Format: aa:bb:cc:dd:ee:ff')),
						ahui.field(_('Target WAN'), wanSelect)
					]),
					errSlot,
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						saveBtn
					])
				])
			]);
		}

		function renderTable(res) {
			var sync = res.srcmac_sync || { available: false, entries: {} };
			var entries = sync.entries || {};
			var bindings = (res.bindings && res.bindings.ok && Array.isArray(res.bindings.data)) ? res.bindings.data : [];
			var clients = Array.isArray(res.clients) ? res.clients : [];
			var clientByMac = {};
			clients.forEach(function (c) {
				if (c.mac) clientByMac[String(c.mac).toLowerCase()] = c;
			});

			var q = searchIn.value.trim().toLowerCase();
			var syncedCount = 0;
			var rows = [];

			bindings.forEach(function (b) {
				var mac = (b.mac || '').toLowerCase();
				var cl = clientByMac[mac] || null;
				var label = (cl && cl.hostname) ? cl.hostname : '';
				var hwWan = entries[mac] || null;
				var isSynced = Boolean(sync.available && hwWan && hwWan === b.wan);
				if (isSynced) syncedCount++;

				if (q) {
					var hay = (label + ' ' + mac + ' ' + (b.wan || '') + ' ' + ((cl && cl.ip) || '')).toLowerCase();
					if (hay.indexOf(q) < 0) return;
				}

				var statePill;
				if (!sync.available) {
					statePill = ahui.pill(_('nftables Mode'), '');
				} else if (isSynced) {
					statePill = ahui.pill(_('Synced'), 'ok');
				} else if (b.enabled === '1') {
					statePill = ahui.pill(_('Pending'), 'warn');
				} else {
					statePill = ahui.pill(_('Disabled'), '');
				}

				var delBtn = ahui.button(_('Delete'), {
					kind: 'danger',
					small: true,
					icon: 'trash',
					onClick: function () { confirmDelete(b.mac); }
				});

				rows.push([
					label ? E('div', {}, [
						E('div', { style: 'font-weight:500' }, label),
						cl && cl.ip ? E('div', { 'class': 'ah-mono', style: 'font-size:11px;color:var(--ah-text-3)' }, cl.ip) : ''
					]) : E('span', { style: 'color:var(--ah-text-3)' }, _('Unnamed')),
					b.mac || '-',
					b.wan || '-',
					statePill,
					delBtn
				]);
			});

			dom.content(tableSlot, ahui.table([
				{ label: _('Client Label') },
				{ label: _('Source MAC'), mono: true },
				{ label: _('Target WAN'), mono: true },
				{ label: _('Kernel Sync') },
				{ label: _('Action'), numeric: true }
			], rows, { emptyText: _('No source-MAC binding rule is configured.') }));

			dom.content(headerSlot, ahui.header(_('Failover & Policy Steering'), {
				icon: 'shield',
				subtitle: _('Source-MAC egress steering via ctmark 0x00ff0000 and PPE policy table'),
				badges: [
					ahui.pill(_('Rules') + ' ' + bindings.length, bindings.length > 0 ? 'accent' : ''),
					ahui.pill(sync.available ? (_('PPE Synced') + ' ' + syncedCount + '/' + bindings.length) : _('nftables Mode'), sync.available ? 'ok' : '')
				],
				actions: [
					ahui.button(_('Add Steering Rule'), { kind: 'primary', icon: 'plus', onClick: openAddRuleModal }),
					ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
				]
			}));

			dom.content(syncNoticeSlot, ahui.notice(
				sync.available
					? _('/proc/net/airoha_ppe_srcmac is active. Rules are programmed into both nftables ctmark 0x00ff0000 and the hardware PPE source-MAC table.')
					: _('/proc/net/airoha_ppe_srcmac is not exposed by the active kernel module. Rules are enforced via nftables ctmark 0x00ff0000 and per-WAN routing tables 201+.'),
				sync.available ? 'ok' : ''
			));
		}

		function refresh() {
			return callSafe(callOverview).then(function (res) {
				if (!res || res.__rpcError) {
					showMsg(_('RPC request failed'), 'err');
					return;
				}
				lastRes = res;
				renderTable(res);
			});
		}

		searchIn.addEventListener('input', function () {
			if (lastRes) renderTable(lastRes);
		});

		dom.content(headerSlot, ahui.header(_('Failover & Policy Steering'), {
			icon: 'shield',
			subtitle: _('Source-MAC egress steering via ctmark 0x00ff0000 and PPE policy table'),
			actions: [
				ahui.button(_('Add Steering Rule'), { kind: 'primary', icon: 'plus', onClick: openAddRuleModal }),
				ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })
			]
		}));

		refresh();
		poll.add(refresh, 4);

		return ahui.page([
			headerSlot,
			syncNoticeSlot,
			msgSlot,
			ahui.card(_('Source-MAC Steering Table'), [tableSlot], {
				icon: 'layers',
				subtitle: _('Client MAC addresses pinned to specific WAN uplinks'),
				actions: [searchIn]
			})
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
