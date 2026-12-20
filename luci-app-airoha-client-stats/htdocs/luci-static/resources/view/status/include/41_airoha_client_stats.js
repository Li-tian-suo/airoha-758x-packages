// SPDX-License-Identifier: GPL-2.0-only
// Per-client traffic, throughput, IPv4/IPv6, and MAC share widget for LuCI Status Overview.

'use strict';
'require baseclass';
'require rpc';
'require uci';
'require airoha-ui.ui as ahui';

var callStats = rpc.declare({
	object: 'luci.airoha-client-stats',
	method: 'stats',
	expect: { '': {} },
	reject: true
});

var callHostHints = rpc.declare({
	object: 'luci-rpc',
	method: 'getHostHints',
	expect: { '': {} }
});

function pickV6(hint) {
	var arr = (hint && Array.isArray(hint.ip6addrs)) ? hint.ip6addrs : [];
	var seen = {};
	var out = [];
	arr.forEach(function (raw) {
		var addr = String(raw || '').replace(/\/128$/, '');
		if (!addr) return;
		var low = addr.toLowerCase();
		var key = low.indexOf('fe80') === 0 ? 'll'
			: ((low.indexOf('fd') === 0 || low.indexOf('fc') === 0) ? 'ula' : low.split(':').slice(0, 4).join(':'));
		if (!seen[key]) {
			seen[key] = true;
			out.push(addr);
		}
	});
	return out;
}

function fmtRateBps(bytesPerSec) {
	var bps = (Number(bytesPerSec) || 0) * 8;
	return ahui.fmtBps(bps);
}

return baseclass.extend({
	title: _('Active Clients'),

	load: function () {
		return Promise.all([
			callStats().catch(function () { return {}; }),
			callHostHints().catch(function () { return {}; }),
			uci.load('luci').then(function () {
				return uci.get('luci', 'main', 'hide_client_ipv6');
			}).catch(function () { return null; })
		]).then(function (res) {
			return {
				stats: res[0] || {},
				hints: res[1] || {},
				showV6: res[2] != '1'
			};
		});
	},

	render: function (data) {
		ahui.loadCss();

		var stats = (data && data.stats) || {};
		var hosts = stats.hosts || {};
		var hints = (data && data.hints) || {};
		var showV6 = !(data && data.showV6 === false);

		var macSet = {};
		Object.keys(hosts).forEach(function (m) { macSet[m.toLowerCase()] = true; });
		Object.keys(hints).forEach(function (m) {
			var h = hints[m];
			if (h && (Array.isArray(h.ipaddrs) && h.ipaddrs.length || Array.isArray(h.ip6addrs) && h.ip6addrs.length))
				macSet[m.toLowerCase()] = true;
		});

		var clients = [];
		var sumRxBps = 0;
		var sumTxBps = 0;
		var sumTotalBytes = 0;

		Object.keys(macSet).forEach(function (mac) {
			var st = hosts[mac] || { rx: 0, tx: 0, rx_rate: 0, tx_rate: 0 };
			var h = hints[mac.toUpperCase()] || hints[mac] || {};
			var rxBytes = Number(st.rx) || 0;
			var txBytes = Number(st.tx) || 0;
			var rxRate = Number(st.rx_rate) || 0;
			var txRate = Number(st.tx_rate) || 0;
			var total = rxBytes + txBytes;

			sumRxBps += rxRate * 8;
			sumTxBps += txRate * 8;
			sumTotalBytes += total;

			clients.push({
				mac: mac,
				name: h.name || '',
				ip4: (Array.isArray(h.ipaddrs) && h.ipaddrs.length) ? String(h.ipaddrs[0]) : '-',
				ip6: showV6 ? pickV6(h) : [],
				rxRate: rxRate,
				txRate: txRate,
				rxBytes: rxBytes,
				txBytes: txBytes,
				totalBytes: total
			});
		});

		clients.sort(function (a, b) {
			if (b.totalBytes !== a.totalBytes) return b.totalBytes - a.totalBytes;
			return a.mac < b.mac ? -1 : (a.mac > b.mac ? 1 : 0);
		});

		var maxTotal = clients.reduce(function (m, c) { return c.totalBytes > m ? c.totalBytes : m; }, 1);
		var cols = [
			{ label: _('Client') },
			{ label: showV6 ? _('IPv4 / IPv6') : _('IPv4'), mono: true },
			{ label: _('MAC'), mono: true },
			{ label: _('Upload'), numeric: true },
			{ label: _('Download'), numeric: true },
			{ label: _('Total Traffic') }
		];

		var rows = clients.map(function (c) {
			var addrKids = [E('div', { 'class': 'ah-mono' }, c.ip4)];
			if (showV6 && c.ip6.length) {
				addrKids.push(E('div', { 'class': 'ah-mono', style: 'font-size:11px;color:var(--ah-text-3)' }, c.ip6[0]));
			}
			var shareBar = ahui.capacityBar(c.totalBytes, maxTotal, {
				label: ahui.fmtBytes(c.rxBytes) + ' / ' + ahui.fmtBytes(c.txBytes),
				rightText: sumTotalBytes > 0 ? ((c.totalBytes / sumTotalBytes) * 100).toFixed(1) + '%' : '0.0%'
			});
			return [
				c.name || E('span', { style: 'color:var(--ah-text-3)' }, _('Unnamed')),
				E('div', {}, addrKids),
				c.mac,
				fmtRateBps(c.rxRate),
				fmtRateBps(c.txRate),
				E('div', { style: 'min-width:160px' }, [shareBar])
			];
		});

		var summary = E('div', { 'class': 'ah-row' }, [
			ahui.pill(_('Online Clients') + ' ' + clients.length, clients.length > 0 ? 'accent' : ''),
			ahui.pill(_('UL') + ' ' + ahui.fmtBps(sumRxBps), ''),
			ahui.pill(_('DL') + ' ' + ahui.fmtBps(sumTxBps), ''),
			stats.mode === 'unavailable'
				? ahui.pill(_('Conntrack Unavailable'), 'warn')
				: ahui.pill(_('Total') + ' ' + ahui.fmtBytes(sumTotalBytes), 'ok')
		]);

		return E('div', { 'class': 'ah-widget' }, [
			summary,
			ahui.table(cols, rows, { emptyText: _('No active clients recorded.') })
		]);
	}
});
