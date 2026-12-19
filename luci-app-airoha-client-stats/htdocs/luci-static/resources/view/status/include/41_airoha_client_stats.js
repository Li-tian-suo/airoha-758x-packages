// SPDX-License-Identifier: GPL-2.0-only
//
// Appends IPv6 address, upload rate, download rate and total traffic columns
// onto LuCI's DHCP Leases table without modifying feeds/luci.

'use strict';
'require baseclass';
'require rpc';
'require uci';
'require dom';
'require view.status.include.40_dhcp as dhcpInclude';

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

var ALL_COLS = [
	{ key: 'v6',    label: _('IPv6 address') },
	{ key: 'up',    label: _('Upload rate') },
	{ key: 'down',  label: _('Download rate') },
	{ key: 'total', label: _('Total traffic (up / down)') }
];

var state = { stats: {}, hints: {}, show_v6: true };

function cols() {
	return state.show_v6 ? ALL_COLS : ALL_COLS.filter(function(c) { return c.key != 'v6'; });
}

function fmtBytes(b) {
	if (b == null)
		return '-';
	var u = [ 'B', 'KB', 'MB', 'GB', 'TB' ], i = 0, v = Number(b);
	while (v >= 1024 && i < u.length - 1) {
		v /= 1024;
		i++;
	}
	return (i ? v.toFixed(1) : v) + ' ' + u[i];
}

function fmtRate(v) {
	var n = Number(v || 0);
	if (n <= 0)
		return '0 B/s';
	if (n < 1024)
		return Math.round(n) + ' B/s';
	if (n < 1048576)
		return (n / 1024).toFixed(1) + ' KB/s';
	if (n < 1073741824)
		return (n / 1048576).toFixed(1) + ' MB/s';
	return (n / 1073741824).toFixed(2) + ' GB/s';
}

function textOf(v) {
	if (v == null)
		return '';
	if (typeof(v) === 'string' || typeof(v) === 'number')
		return String(v);
	if (v.textContent != null)
		return String(v.textContent);
	return '';
}

function macOf(v) {
	var m = textOf(v).match(/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/);
	return m ? m[0].toLowerCase() : null;
}

function v6Addrs(mac) {
	var h = state.hints ? state.hints[mac.toUpperCase()] : null;
	var arr = (h && Array.isArray(h.ip6addrs) ? h.ip6addrs : []).map(function(a) {
		return a.replace(/\/128$/, '');
	});

	var seen = {}, keep = [];
	arr.forEach(function(a) {
		var low = a.toLowerCase(), key;
		if (low.indexOf('fe80') === 0)
			key = 'll';
		else if (low.indexOf('fd') === 0 || low.indexOf('fc') === 0)
			key = 'ula';
		else
			key = low.split(':').slice(0, 4).join(':');
		if (!seen[key]) {
			seen[key] = 1;
			keep.push(a);
		}
	});
	return keep;
}

function cellContent(col, mac) {
	var st = state.stats && state.stats.hosts ? state.stats.hosts[mac] : null;

	switch (col.key) {
	case 'v6':
		var addrs = v6Addrs(mac);
		if (!addrs.length)
			return '-';
		return E('div', {}, addrs.map(function(a) {
			return E('div', { 'style': 'white-space:nowrap;line-height:1.4' }, [ a ]);
		}));
	case 'up':
		return E('span', { 'data-value': String(st ? st.rx_rate : 0) },
			[ fmtRate(st ? st.rx_rate : 0) ]);
	case 'down':
		return E('span', { 'data-value': String(st ? st.tx_rate : 0) },
			[ fmtRate(st ? st.tx_rate : 0) ]);
	case 'total':
		var total = st ? (Number(st.rx) + Number(st.tx)) : 0;
		return E('span', { 'data-value': String(total) },
			[ fmtBytes(st ? st.rx : 0) + ' / ' + fmtBytes(st ? st.tx : 0) ]);
	}
	return '-';
}

function ensureHeader(table) {
	var headRow = table.querySelector('tr.table-titles') || table.querySelector('tr');
	if (!headRow)
		return -1;

	var list = cols();
	var injected = headRow.querySelectorAll('th[data-airoha="1"]');

	if (injected.length != list.length) {
		for (var d = injected.length - 1; d >= 0; d--)
			if (injected[d].parentNode)
				injected[d].parentNode.removeChild(injected[d]);
	}

	var ths = headRow.querySelectorAll('th');
	var macIdx = -1;
	for (var i = 0; i < ths.length; i++) {
		if (/^MAC/i.test(textOf(ths[i]).trim())) {
			macIdx = i;
			break;
		}
	}
	if (macIdx < 0)
		return -1;

	if (!headRow.querySelector('th[data-airoha="1"]')) {
		var anchor = ths[macIdx];
		for (var c = list.length - 1; c >= 0; c--) {
			var th = E('th', {
				'class': 'th',
				'data-airoha': '1',
				'data-sortable-row': 'true',
				'style': 'white-space:nowrap'
			}, [ list[c].label ]);
			anchor.parentNode.insertBefore(th, anchor.nextSibling);
		}
	}
	return macIdx;
}

function wrapTable(table) {
	if (!table || table.__airohaBound)
		return;

	var inst = (L && L.dom && typeof(L.dom.findClassInstance) === 'function')
		? L.dom.findClassInstance(table) : null;
	if (!inst || typeof(inst.update) !== 'function')
		return;

	var orig = inst.update;

	inst.update = function(data, placeholder) {
		var macIdx = ensureHeader(table);
		var list = cols();

		if (Array.isArray(data) && macIdx >= 0) {
			var want = table.querySelectorAll('tr.table-titles th').length;
			data = data.map(function(row) {
				if (!Array.isArray(row) || row.length >= want)
					return row;
				var mac = macOf(row[macIdx]);
				var out = row.slice();
				for (var k = 0; k < list.length; k++)
					out.splice(macIdx + 1 + k, 0, cellContent(list[k], mac));
				return out;
			});
		}

		return orig.call(this, data, placeholder);
	};

	table.__airohaBound = true;
}

if (dhcpInclude && !dhcpInclude.__airohaStatsPatched &&
    typeof(dhcpInclude.load) === 'function' &&
    typeof(dhcpInclude.render) === 'function') {
	var origLoad = dhcpInclude.load;
	var origRender = dhcpInclude.render;

	dhcpInclude.__airohaStatsPatched = true;

	dhcpInclude.load = function() {
		return Promise.all([
			origLoad.call(this),
			callStats().catch(function() { return {}; }),
			callHostHints().catch(function() { return {}; }),
			uci.load('luci').then(function() {
				return uci.get('luci', 'main', 'hide_client_ipv6');
			}).catch(function() { return null; })
		]).then(function(res) {
			state.show_v6 = (res[3] != '1');
			return { __airohaStats: true, orig: res[0], stats: res[1], hints: res[2] };
		});
	};

	dhcpInclude.render = function(data) {
		var wrapped = (data && data.__airohaStats === true);
		var origData = wrapped ? data.orig : data;
		var stats = wrapped ? data.stats : null;
		var hints = wrapped ? data.hints : null;
		var node = origRender.call(this, origData);

		if (stats)
			state.stats = stats;
		if (hints)
			state.hints = hints;

		if (node && typeof(node.querySelector) === 'function') {
			var table = node.querySelector('#status_leases') || node;
			if (table && table.querySelector) {
				ensureHeader(table);
				wrapTable(table);
				var inst = (L && L.dom && typeof(L.dom.findClassInstance) === 'function')
					? L.dom.findClassInstance(table) : null;
				if (inst && inst.data)
					inst.update(inst.data);
			}
		}
		return node;
	};
}

return baseclass.extend({
	title: '',
	render: function() {
		return null;
	}
});
