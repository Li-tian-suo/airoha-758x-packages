// SPDX-License-Identifier: GPL-2.0-only
// Airoha Multi-WAN Services & Port Binding view: live physical port strip,
// modal workflow for Add Dial-Up WAN (PPPoE / DHCP / Static) and Attach Bridge Port.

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

var callAddDial = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'addDial',
	params: ['name', 'parent', 'vlan', 'proto', 'username', 'password', 'ipaddr', 'netmask', 'gateway']
});

var callDeleteDial = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'deleteDial',
	params: ['name']
});

var callAttachBridge = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'attachBridge',
	params: ['bridge', 'parent', 'vlan']
});

var callDetachBridge = rpc.declare({
	object: 'luci.airoha-multiwan',
	method: 'detachBridge',
	params: ['bridge', 'port']
});

function callSafe(fn) {
	return Promise.resolve().then(fn).then(null, function (err) {
		return { __rpcError: (err && err.message) ? err.message : '' };
	});
}

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function parentSourceLabel(source) {
	if (source === 'pon') return _('xPON netdev');
	if (source === 'base') return _('802.1Q base device');
	if (source === 'interface') return _('interface device');
	return _('network device');
}

function isDialProto(name, proto) {
	if (name === 'lan' || name === 'loopback') return false;
	return proto === 'pppoe' || proto === 'dhcp' || proto === 'dhcpv6' || proto === 'static';
}

function fmtSpeed(mbps) {
	if (!isNum(mbps) || mbps <= 0) return 'UP';
	if (mbps >= 1000) return (mbps / 1000).toFixed(mbps % 1000 === 0 ? 0 : 1) + 'G';
	return Math.round(mbps) + 'M';
}

return view.extend({
	render: function () {
		ahui.loadCss();

		var lastRes = null;
		var headerSlot = E('div', {});
		var msgSlot = E('div', {});
		var portStripSlot = E('div', {});
		var dialsCardSlot = E('div', {});
		var bridgesCardSlot = E('div', {});

		function showMsg(text, tone) {
			dom.content(msgSlot, text ? ahui.notice(text, tone) : '');
		}

		function confirmModal(title, desc, confirmLabel, onConfirm) {
			var okBtn = ahui.button(confirmLabel, {
				kind: 'danger',
				onClick: function () {
					ui.hideModal();
					onConfirm();
				}
			});
			ui.showModal(title, [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('p', { style: 'margin:0;font-size:13px;color:var(--ah-text-2)' }, desc),
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						okBtn
					])
				])
			]);
		}

		function openAddDialModal() {
			var netcfg = (lastRes && lastRes.netcfg && lastRes.netcfg.ok) ? lastRes.netcfg.data : null;
			var parents = (netcfg && Array.isArray(netcfg.parents)) ? netcfg.parents : [];

			var inName = E('input', { type: 'text', maxlength: '15', placeholder: 'wan2', autocomplete: 'off' });
			var inParent = E('select', {}, parents.length
				? parents.map(function (p) {
					return E('option', { value: p.name }, p.name + ' (' + parentSourceLabel(p.source) + ')');
				})
				: [E('option', { value: '' }, _('No parent device available'))]);
			var inVlan = E('input', { type: 'number', min: '0', max: '4094', step: '1', value: '0' });
			var inProto = E('select', {}, [
				E('option', { value: 'pppoe' }, _('PPPoE')),
				E('option', { value: 'dhcp' }, _('DHCPv4')),
				E('option', { value: 'static' }, _('Static IPv4'))
			]);
			var inUser = E('input', { type: 'text', maxlength: '64', autocomplete: 'off' });
			var inPass = E('input', { type: 'password', maxlength: '64', autocomplete: 'new-password' });
			var inIp = E('input', { type: 'text', placeholder: '192.168.100.2', autocomplete: 'off' });
			var inMask = E('input', { type: 'text', value: '255.255.255.0', autocomplete: 'off' });
			var inGw = E('input', { type: 'text', placeholder: '192.168.100.1', autocomplete: 'off' });

			var pppBox = E('div', { 'class': 'ah-form-grid' }, [
				ahui.field(_('PPPoE Username'), inUser),
				ahui.field(_('PPPoE Password'), inPass)
			]);
			var staticBox = E('div', { 'class': 'ah-form-grid' }, [
				ahui.field(_('Static IPv4'), inIp),
				ahui.field(_('Netmask'), inMask),
				ahui.field(_('Gateway'), inGw)
			]);
			var errSlot = E('div', {});

			function syncProto() {
				var p = inProto.value;
				pppBox.style.display = (p === 'pppoe') ? '' : 'none';
				staticBox.style.display = (p === 'static') ? '' : 'none';
			}
			inProto.addEventListener('change', syncProto);
			syncProto();

			var saveBtn = ahui.button(_('Save'), {
				kind: 'primary',
				icon: 'check',
				onClick: function () {
					var name = inName.value.trim();
					var parent = inParent.value;
					var vlanText = inVlan.value.trim();
					var vlan = parseInt(vlanText, 10);
					var proto = inProto.value;
					var username = inUser.value.trim();
					var password = inPass.value;
					var ipaddr = inIp.value.trim();
					var netmask = inMask.value.trim() || '255.255.255.0';
					var gateway = inGw.value.trim();

					if (!/^[A-Za-z0-9_]{1,15}$/.test(name)) {
						dom.content(errSlot, ahui.notice(_('Interface name must be 1 to 15 letters, digits, or underscores.'), 'err'));
						return;
					}
					if (!parent) {
						dom.content(errSlot, ahui.notice(_('Select a parent device first.'), 'err'));
						return;
					}
					if (!/^[0-9]+$/.test(vlanText) || vlan < 0 || vlan > 4094) {
						dom.content(errSlot, ahui.notice(_('VLAN must be an integer between 0 and 4094.'), 'err'));
						return;
					}
					if (proto === 'pppoe' && (username.length < 1 || username.length > 64)) {
						dom.content(errSlot, ahui.notice(_('PPPoE requires a username of 1 to 64 characters.'), 'err'));
						return;
					}
					if (proto === 'static' && !/^(\d{1,3}\.){3}\d{1,3}$/.test(ipaddr)) {
						dom.content(errSlot, ahui.notice(_('Enter a valid static IPv4 address.'), 'err'));
						return;
					}

					saveBtn.disabled = true;
					callSafe(function () {
						return callAddDial(name, parent, vlan, proto, username, password, ipaddr, netmask, gateway);
					}).then(function (res) {
						saveBtn.disabled = false;
						if (res && res.ok) {
							ui.hideModal();
							if (res.warning)
								showMsg(_('Dial added with reload warning') + ': ' + res.warning, 'warn');
							else
								showMsg(_('Dial added on %s').format(res.device || parent), 'ok');
							refresh();
						} else {
							dom.content(errSlot, ahui.notice((res && res.error) || _('Adding dial failed'), 'err'));
						}
					});
				}
			});

			ui.showModal(_('Add Dial-Up WAN'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('div', { 'class': 'ah-form-grid' }, [
						ahui.field(_('Interface Name'), inName, _('1 to 15 alphanumeric characters')),
						ahui.field(_('Parent Interface'), inParent),
						ahui.field(_('VLAN ID'), inVlan, _('0 for untagged')),
						ahui.field(_('Protocol'), inProto)
					]),
					pppBox,
					staticBox,
					errSlot,
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						saveBtn
					])
				])
			]);
		}

		function openAttachBridgeModal() {
			var netcfg = (lastRes && lastRes.netcfg && lastRes.netcfg.ok) ? lastRes.netcfg.data : null;
			var bridges = (netcfg && Array.isArray(netcfg.bridges)) ? netcfg.bridges : [];
			var parents = (netcfg && Array.isArray(netcfg.parents)) ? netcfg.parents : [];

			var inBridge = E('select', {}, bridges.length
				? bridges.map(function (b) {
					return E('option', { value: b.name }, b.name + ' (' + (b.kind === 'device' ? _('Device') : _('Interface')) + ')');
				})
				: [E('option', { value: '' }, _('No bridge configured'))]);
			var inParent = E('select', {}, parents.length
				? parents.map(function (p) {
					return E('option', { value: p.name }, p.name + ' (' + parentSourceLabel(p.source) + ')');
				})
				: [E('option', { value: '' }, _('No parent device available'))]);
			var inVlan = E('input', { type: 'number', min: '0', max: '4094', step: '1', value: '0' });
			var errSlot = E('div', {});

			var saveBtn = ahui.button(_('Save'), {
				kind: 'primary',
				icon: 'check',
				onClick: function () {
					var bridge = inBridge.value;
					var parent = inParent.value;
					var vlanText = inVlan.value.trim();
					var vlan = parseInt(vlanText, 10);

					if (!bridge) {
						dom.content(errSlot, ahui.notice(_('Select a bridge first.'), 'err'));
						return;
					}
					if (!parent) {
						dom.content(errSlot, ahui.notice(_('Select a parent device first.'), 'err'));
						return;
					}
					if (!/^[0-9]+$/.test(vlanText) || vlan < 0 || vlan > 4094) {
						dom.content(errSlot, ahui.notice(_('VLAN must be an integer between 0 and 4094.'), 'err'));
						return;
					}

					saveBtn.disabled = true;
					callSafe(function () { return callAttachBridge(bridge, parent, vlan); }).then(function (res) {
						saveBtn.disabled = false;
						if (res && res.ok) {
							ui.hideModal();
							if (res.warning)
								showMsg(_('Port attached with reload warning') + ': ' + res.warning, 'warn');
							else
								showMsg(_('Port %s attached to bridge %s').format(res.port || parent, bridge), 'ok');
							refresh();
						} else {
							dom.content(errSlot, ahui.notice((res && res.error) || _('Attaching port failed'), 'err'));
						}
					});
				}
			});

			ui.showModal(_('Attach Bridge Port'), [
				E('div', { 'class': 'ah-modal-body ah-page', style: 'padding:0;gap:12px' }, [
					E('div', { 'class': 'ah-form-grid' }, [
						ahui.field(_('Target Bridge'), inBridge),
						ahui.field(_('Parent Interface'), inParent),
						ahui.field(_('VLAN ID'), inVlan, _('0 for untagged'))
					]),
					errSlot,
					E('div', { 'class': 'ah-modal-actions' }, [
						ahui.button(_('Cancel'), { onClick: ui.hideModal }),
						saveBtn
					])
				])
			]);
		}

		function renderPorts(ports) {
			var list = Array.isArray(ports) ? ports : [];
			var stripItems = list.map(function (p) {
				var totalBytes = (Number(p.rx_bytes) || 0) + (Number(p.tx_bytes) || 0);
				return {
					name: p.name,
					up: !!p.up,
					speed: fmtSpeed(p.speed_mbps),
					downLabel: _('Down'),
					sub: ahui.fmtBytes(totalBytes)
				};
			});
			dom.content(portStripSlot, ahui.card(_('Physical Ports'), [
				stripItems.length
					? ahui.portStrip(stripItems)
					: E('div', { 'class': 'ah-empty' }, _('No physical port telemetry available.'))
			], {
				compact: true,
				icon: 'radio',
				subtitle: _('Live link state and speed for Ethernet and optical interfaces')
			}));
		}

		function renderDials(netcfg, ifstatus) {
			var body;
			var count = 0;
			if (!netcfg || !netcfg.ok) {
				body = ahui.notice(_('Network configuration is unavailable'), 'err');
			} else {
				var statusByName = {};
				var list = (ifstatus && ifstatus.ok) ? ifstatus.data : [];
				list.forEach(function (it) { if (it.name) statusByName[it.name] = it; });

				var dials = (netcfg.data.interfaces || []).filter(function (iface) {
					return isDialProto(iface.name, iface.proto);
				});
				count = dials.length;

				var rows = dials.map(function (d) {
					var st = statusByName[d.name];
					var delBtn = ahui.button(_('Delete'), {
						kind: 'danger',
						small: true,
						icon: 'trash',
						onClick: function () {
							confirmModal(
								_('Delete Dial-Up WAN'),
								_('Delete interface %s and reload the network?').format(d.name),
								_('Delete'),
								function () {
									delBtn.disabled = true;
									callSafe(function () { return callDeleteDial(d.name); }).then(function (res) {
										delBtn.disabled = false;
										if (res && res.ok) {
											showMsg(res.warning ? (_('Interface deleted with warning') + ': ' + res.warning) : _('Interface deleted'), res.warning ? 'warn' : 'ok');
											refresh();
										} else {
											showMsg(_('Deleting interface failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err');
										}
									});
								}
							);
						}
					});
					return [
						d.name,
						(d.proto || '-').toUpperCase(),
						d.device || '-',
						st ? ahui.pill(st.up ? _('Up') : _('Down'), st.up ? 'ok' : 'err') : ahui.pill(_('Down'), ''),
						st && isNum(st.uptime) ? String(Math.round(st.uptime)) + ' s' : '-',
						(st && st.ipv4) ? st.ipv4 : '-',
						delBtn
					];
				});

				body = ahui.table([
					{ label: _('Interface') },
					{ label: _('Protocol'), mono: true },
					{ label: _('Device'), mono: true },
					{ label: _('Status') },
					{ label: _('Uptime'), numeric: true },
					{ label: _('IPv4'), mono: true },
					{ label: _('Action'), numeric: true }
				], rows, { emptyText: _('No dial interface is configured yet.') });
			}

			dom.content(dialsCardSlot, ahui.card(_('Dial-Up WANs'), [body], {
				icon: 'globe',
				subtitle: _('Standard netifd PPPoE, DHCPv4, and Static IPv4 interfaces'),
				actions: [
					ahui.button(_('Add Dial-Up WAN'), {
						kind: 'primary',
						icon: 'plus',
						onClick: openAddDialModal
					})
				]
			}));
			return count;
		}

		function renderBridges(netcfg) {
			var body;
			var count = 0;
			if (!netcfg || !netcfg.ok) {
				body = ahui.notice(_('Network configuration is unavailable'), 'err');
			} else {
				var bridges = netcfg.data.bridges || [];
				count = bridges.length;
				var rows = bridges.map(function (b) {
					var chips = [];
					(b.ports || []).forEach(function (port) {
						var rm = ahui.button('', {
							kind: 'ghost',
							small: true,
							icon: 'trash',
							title: _('Detach port'),
							onClick: function () {
								confirmModal(
									_('Detach Bridge Port'),
									_('Detach %s from bridge %s?').format(port, b.name),
									_('Detach'),
									function () {
										rm.disabled = true;
										callSafe(function () { return callDetachBridge(b.name, port); }).then(function (res) {
											rm.disabled = false;
											if (res && res.ok) {
												showMsg(res.warning ? (_('Port detached with warning') + ': ' + res.warning) : _('Port detached'), res.warning ? 'warn' : 'ok');
												refresh();
											} else {
												showMsg(_('Detaching port failed') + ': ' + (res && res.error ? res.error : _('no response')), 'err');
											}
										});
									}
								);
							}
						});
						chips.push(E('span', { 'class': 'ah-pill' }, [
							E('span', { 'class': 'ah-mono' }, port),
							rm
						]));
					});
					return [
						b.name,
						b.kind === 'device' ? _('Bridge Device') : _('Bridge Interface'),
						chips.length ? E('div', { 'class': 'ah-row' }, chips) : E('span', { style: 'color:var(--ah-text-3)' }, _('None'))
					];
				});

				body = ahui.table([
					{ label: _('Bridge'), mono: true },
					{ label: _('Type') },
					{ label: _('Ports') }
				], rows, { emptyText: _('No bridge is configured in /etc/config/network.') });
			}

			dom.content(bridgesCardSlot, ahui.card(_('Bridge Port Attachments'), [body], {
				icon: 'layers',
				subtitle: _('Attach tagged or untagged optical and copper ports to bridges'),
				actions: [
					ahui.button(_('Attach Bridge Port'), {
						icon: 'plus',
						onClick: openAttachBridgeModal
					})
				]
			}));
			return count;
		}

		function refresh() {
			return callSafe(callOverview).then(function (res) {
				if (!res || res.__rpcError) {
					showMsg(_('RPC request failed'), 'err');
					return;
				}
				lastRes = res;
				renderPorts(res.ports);
				var dialCount = renderDials(res.netcfg, res.ifstatus);
				var brCount = renderBridges(res.netcfg);
				dom.content(headerSlot, ahui.header(_('Services & Port Binding'), {
					icon: 'network',
					subtitle: _('Multi-dial netifd interfaces and L2 bridge port attachments'),
					badges: [
						ahui.pill(_('Dials') + ' ' + dialCount, dialCount > 0 ? 'accent' : ''),
						ahui.pill(_('Bridges') + ' ' + brCount, '')
					],
					actions: [ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })]
				}));
			});
		}

		dom.content(headerSlot, ahui.header(_('Services & Port Binding'), {
			icon: 'network',
			subtitle: _('Multi-dial netifd interfaces and L2 bridge port attachments'),
			actions: [ahui.button(_('Refresh'), { icon: 'refresh', onClick: refresh })]
		}));

		refresh();
		poll.add(refresh, 5);

		return ahui.page([
			headerSlot,
			msgSlot,
			portStripSlot,
			dialsCardSlot,
			bridgesCardSlot
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
