// SPDX-License-Identifier: GPL-2.0-only
//
// AN7581 Hardware Acceleration & Offload animated data-path diagram,
// OpenNPU 8-hart collaboration panel, and on-demand Hardware Flow Table inspector.

'use strict';
'require baseclass';
'require dom';
'require rpc';
'require uci';
'require airoha-ui.ui as ahui';

var SVG_NS = 'http://www.w3.org/2000/svg';
var FLOW_LIMIT = 100;

var callPpeFlows = rpc.declare({
	object: 'luci.airoha-pon',
	method: 'ppeFlows',
	params: ['mode', 'limit', 'filter', 'proto']
});

var MODE_SHORT = {
	0: _('Off'),
	1: 'GPON',
	2: 'XG-PON',
	3: 'XGS-PON',
	4: 'EPON 1G',
	5: '10G-EPON',
	6: '10G-EPON Sym'
};

var PROTO_OPTIONS = [
	{ id: 'all', label: _('All') },
	{ id: 'ipv4', label: 'IPv4' },
	{ id: 'ipv6', label: 'IPv6' },
	{ id: 'l2b', label: 'L2B' },
	{ id: 'pppoe', label: 'PPPoE' },
	{ id: 'nat', label: 'NAT' },
	{ id: 'dpi', label: 'DPI' }
];

var ACNT_LABELS = {
	other: _('Other'),
	'default': _('Default'),
	mobile_game: _('Mobile Game'),
	pc_game: _('PC Game'),
	game: _('Game'),
	video_live: _('Live Video'),
	video: _('Video'),
	stream: _('Streaming'),
	download: _('Download'),
	p2p: _('P2P'),
	web: _('Web'),
	voip: _('VoIP'),
	iptv: _('IPTV'),
	bulk: _('Bulk')
};

var rateSample = null;

var flowUiState = {
	open: false,
	mode: 'bind',
	proto: 'all',
	filter: '',
	loading: false,
	data: null,
	error: null,
	reqSeq: 0,
	searchTimer: null
};

var mountedCard = null;
var inspectorRefs = null;
var lastContext = {
	bindTotal: 0,
	allTotal: 0,
	ppeAvail: false,
	sramCap: 16384,
	dramCap: 16384,
	totalCap: 32768,
	activeWan: null
};

function isNum(v) {
	return typeof v === 'number' && isFinite(v);
}

function toNum(v, fallback) {
	var n = Number(v);
	return isFinite(n) ? n : (fallback != null ? fallback : 0);
}

function ensureStyle() {
	if (typeof document === 'undefined')
		return;
	var href = ((typeof L !== 'undefined' && L.resource)
		? L.resource('airoha-pon/offload.css')
		: '/luci-static/resources/airoha-pon/offload.css') + '?v=20261222c';
	var existing = document.querySelector('link[data-airoha-pon="offload"]');
	if (!existing) {
		var link = document.createElement('link');
		link.rel = 'stylesheet';
		link.href = href;
		link.setAttribute('data-airoha-pon', 'offload');
		document.head.appendChild(link);
	} else if (existing.getAttribute('href') !== href) {
		existing.setAttribute('href', href);
	}
}

function svgEl(tag, attrs, children) {
	var el = document.createElementNS(SVG_NS, tag);
	if (attrs) {
		Object.keys(attrs).forEach(function (k) {
			if (attrs[k] != null)
				el.setAttribute(k, String(attrs[k]));
		});
	}
	if (Array.isArray(children)) {
		children.forEach(function (c) {
			if (c) el.appendChild(c);
		});
	}
	return el;
}

function formatRate(bps) {
	if (bps == null || !isFinite(bps) || bps < 0)
		return null;
	var units = ['B/s', 'KiB/s', 'MiB/s', 'GiB/s'];
	var v = bps;
	var i = 0;
	while (v >= 1024 && i < units.length - 1) {
		v /= 1024;
		i++;
	}
	return v.toFixed(i ? 1 : 0) + ' ' + units[i];
}

function formatBytes(bytes) {
	if (bytes == null || !isFinite(Number(bytes)) || Number(bytes) < 0)
		return '—';
	var units = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
	var v = Number(bytes);
	var i = 0;
	while (v >= 1024 && i < units.length - 1) {
		v /= 1024;
		i++;
	}
	return v.toFixed(i ? 1 : 0) + ' ' + units[i];
}

function fmtCompactNum(v) {
	var n = Number(v || 0);
	if (!isFinite(n) || n < 0) return '0';
	if (n >= 1e9) return (n / 1e9).toFixed(2) + 'G';
	if (n >= 1e6) return (n / 1e6).toFixed(2) + 'M';
	if (n >= 1e3) return (n / 1e3).toFixed(1) + 'K';
	return String(Math.round(n));
}

function fmtInt(v) {
	return isFinite(Number(v)) && v != null ? Math.round(Number(v)).toLocaleString() : '—';
}

function fmtCapK(v) {
	var n = Number(v);
	if (!isFinite(n) || n <= 0) return '0';
	if (n >= 1024)
		return (n % 1024 === 0 ? (n / 1024) : (n / 1024).toFixed(1)) + 'K';
	return String(Math.round(n));
}

function fmtSpeedShort(speed) {
	var n = Number(speed);
	if (!isFinite(n) || n <= 0) return null;
	return n >= 1000 ? (n / 1000).toFixed(n % 1000 ? 1 : 0) + 'G' : n + 'M';
}

function isEthWanActive(ov) {
	var aw = ov && ov.active_wan;
	return !!(aw && aw.device && aw.is_pon === false && aw.up === true);
}

function activeWanDeviceName(ov) {
	var aw = ov && ov.active_wan;
	if (aw && aw.device && (isEthWanActive(ov) || aw.is_pon === true))
		return String(aw.device);
	return 'pon0';
}

function getLanPortList(ov) {
	var ports = Array.isArray(ov && ov.ports) ? ov.ports : [];
	var aw = ov && ov.active_wan;
	var wanDev = (aw && aw.device) ? String(aw.device) : null;
	var wanBase = wanDev ? wanDev.split('.')[0] : null;
	var wanL3 = (aw && aw.l3_device) ? String(aw.l3_device) : null;
	if (ov && Array.isArray(ov.lan_devices)) {
		var allow = {};
		ov.lan_devices.forEach(function (d) {
			if (d != null && d !== wanDev && d !== wanBase && d !== wanL3)
				allow[String(d)] = true;
		});
		return ports.filter(function (p) {
			return p && p.device && !!allow[String(p.device)] && p.device !== wanDev && p.device !== wanBase && p.device !== wanL3;
		});
	}
	return ports.filter(function (p) {
		return p && /^lan/.test(p.device || '') && p.device !== wanDev && p.device !== wanBase && p.device !== wanL3;
	});
}

function formatGdmGroup(lanPorts) {
	var nums = [];
	var seen = {};
	(lanPorts || []).forEach(function (p) {
		if (!p || !p.gdm) return;
		var g = String(p.gdm);
		if (!seen[g]) {
			seen[g] = true;
			nums.push(g);
		}
	});
	nums.sort();
	if (!nums.length)
		return 'GDM';
	if (nums.length === 1)
		return nums[0];
	var shortNums = nums.map(function (g) { return g.replace(/^GDM/, ''); });
	return 'GDM' + shortNums.join('/');
}

function fwFlag(ov, name) {
	var sec = uci.sections('firewall', 'defaults')[0];
	if (sec && sec[name] != null)
		return sec[name] === '1';
	return !!(ov && ov.firewall && ov.firewall[name]);
}

function navLink(label, route, iconName) {
	var kids = [];
	if (iconName) kids.push(ahui.icon(iconName, 14));
	kids.push(document.createTextNode(label));
	return E('a', {
		'class': 'ah-btn ah-btn-sm',
		href: L.url.apply(L, route.split('/'))
	}, kids);
}

function flowSpeedCls(bps, hasFlows, active) {
	if (!active)
		return 'is-off';
	if (bps != null && bps >= 5 * 1024 * 1024)
		return 'is-fast';
	if (bps != null && bps >= 256 * 1024)
		return 'is-med';
	return (hasFlows || (bps != null && bps > 128)) ? 'is-slow' : 'is-idle';
}

function durationForSpeed(cls) {
	return cls === 'is-fast' ? 850 : cls === 'is-med' ? 1300 : cls === 'is-slow' ? 2000 : 0;
}

function phaseStyle(ms) {
	if (!ms)
		return null;
	var delay = -(Date.now() % ms);
	return 'animation-duration:' + ms + 'ms;animation-delay:' + delay + 'ms';
}

function sampleRates(ov) {
	var ports = Array.isArray(ov.ports) ? ov.ports : [];
	var wanDev = activeWanDeviceName(ov);
	var wanBase = wanDev.split('.')[0];
	var wanPort = ports.find(function (p) { return p.device === wanDev || p.device === wanBase; });
	var wStats = (wanPort && wanPort.statistics) || {};
	var lanPorts = getLanPortList(ov);
	var lanRxSum = 0;
	var lanTxSum = 0;
	var hasLanStats = false;
	lanPorts.forEach(function (p) {
		var s = p.statistics || {};
		if (s.rx_bytes != null) { lanRxSum += Number(s.rx_bytes); hasLanStats = true; }
		if (s.tx_bytes != null) { lanTxSum += Number(s.tx_bytes); hasLanStats = true; }
	});

	var pp = ov.ppe_paths || {};
	var up = pp.upstream || {};
	var down = pp.downstream || {};
	var nowMs = ov.uptime_ms != null ? Number(ov.uptime_ms) : Date.now();
	var curr = {
		ts: nowMs,
		wanDev: wanDev,
		wanTx: wStats.tx_bytes == null ? null : Number(wStats.tx_bytes),
		wanRx: wStats.rx_bytes == null ? null : Number(wStats.rx_bytes),
		lanRx: hasLanStats ? lanRxSum : null,
		lanTx: hasLanStats ? lanTxSum : null,
		ppeUp: up.bytes == null ? null : Number(up.bytes),
		ppeDown: down.bytes == null ? null : Number(down.bytes),
		rates: (rateSample && rateSample.wanDev === wanDev) ? rateSample.rates : {
			wanTxBps: null,
			wanRxBps: null,
			lanRxBps: null,
			lanTxBps: null,
			ppeUpBps: null,
			ppeDownBps: null
		}
	};

	if (rateSample && rateSample.wanDev !== wanDev) {
		/* Active WAN interface changed (e.g. pon0 <-> lan3); reset baseline cleanly. */
		rateSample = curr;
	} else if (rateSample && nowMs !== rateSample.ts) {
		var dt = (nowMs - rateSample.ts) / 1000;
		if (dt < 0) {
			/* Device rebooted or clock jumped backwards; reset baseline cleanly. */
			curr.rates = {
				wanTxBps: null, wanRxBps: null,
				lanRxBps: null, lanTxBps: null,
				ppeUpBps: null, ppeDownBps: null
			};
			rateSample = curr;
		} else if (dt >= 0.4 && dt <= 120) {
			var diffRate = function (a, b) {
				return (a != null && b != null && a >= b) ? (a - b) / dt : null;
			};
			curr.rates = {
				wanTxBps: diffRate(curr.wanTx, rateSample.wanTx),
				wanRxBps: diffRate(curr.wanRx, rateSample.wanRx),
				lanRxBps: diffRate(curr.lanRx, rateSample.lanRx),
				lanTxBps: diffRate(curr.lanTx, rateSample.lanTx),
				ppeUpBps: diffRate(curr.ppeUp, rateSample.ppeUp),
				ppeDownBps: diffRate(curr.ppeDown, rateSample.ppeDown)
			};
			rateSample = curr;
		}
	} else if (!rateSample) {
		rateSample = curr;
	}
	return curr.rates;
}

function isPortUp(p) {
	return !!(p && (p.carrier === '1' || p.operstate === 'up'));
}

function formatAcntLabel(lbl) {
	if (!lbl) return '';
	var key = String(lbl).toLowerCase();
	if (Object.prototype.hasOwnProperty.call(ACNT_LABELS, key))
		return ACNT_LABELS[key];
	return String(lbl).replace(/_/g, ' ');
}

function formatChannelQueues(pp) {
	if (pp && Array.isArray(pp.channels) && pp.channels.length) {
		return pp.channels.map(function (c) {
			if (!c || typeof c !== 'object') return null;
			var cnt = toNum(c.flows != null ? c.flows : c.count, 0);
			var ch = c.channel != null ? c.channel : c.ch;
			var q = c.qid != null ? c.qid : c.q;
			if (ch != null && q != null)
				return 'Ch' + ch + '·Q' + q + '×' + cnt;
			if (q != null)
				return 'Q' + q + '×' + cnt;
			if (ch != null)
				return 'Ch' + ch + '×' + cnt;
			return null;
		}).filter(Boolean).slice(0, 8).join(' · ');
	}
	if (pp && pp.channels && typeof pp.channels === 'object' && !Array.isArray(pp.channels)) {
		var chKeys = Object.keys(pp.channels);
		if (chKeys.length) {
			var parts = [];
			chKeys.sort().forEach(function (k) {
				var v = pp.channels[k];
				if (v && typeof v === 'object' && v.flows == null && v.count == null) {
					Object.keys(v).sort(function (a, b) { return Number(a) - Number(b); }).forEach(function (q) {
						parts.push('Ch' + k + '·Q' + q + '×' + toNum(v[q], 0));
					});
				} else {
					var cnt = (v && typeof v === 'object') ? toNum(v.flows != null ? v.flows : v.count, 0) : toNum(v, 0);
					var m = /^(\d+):(\d+)$/.exec(k);
					parts.push(m ? ('Ch' + m[1] + '·Q' + m[2] + '×' + cnt) : ('Ch' + k + '×' + cnt));
				}
			});
			if (parts.length) {
				var chSummary = parts.slice(0, 8).join(' · ');
				var hasQ = parts.some(function (s) { return s.indexOf('·Q') !== -1; });
				if (!hasQ && pp.queues && typeof pp.queues === 'object') {
					var qks = Object.keys(pp.queues).sort(function (a, b) { return Number(a) - Number(b); });
					if (qks.length) {
						var qPart = qks.map(function (q) {
							var qv = pp.queues[q];
							var cnt = (qv && typeof qv === 'object') ? toNum(qv.flows, 0) : toNum(qv, 0);
							return 'Q' + q + '×' + cnt;
						}).slice(0, 6).join(' · ');
						return chSummary + ' (' + qPart + ')';
					}
				}
				return chSummary;
			}
		}
	}
	var queueMap = (pp && pp.queues && typeof pp.queues === 'object') ? pp.queues : {};
	var qKeys = Object.keys(queueMap).sort(function (a, b) { return Number(a) - Number(b); });
	if (qKeys.length) {
		return qKeys.map(function (q) {
			var qv = queueMap[q];
			var cnt = (qv && typeof qv === 'object') ? toNum(qv.flows, 0) : toNum(qv, 0);
			return 'Q' + q + '×' + cnt;
		}).slice(0, 8).join(' · ');
	}
	return _('No bound queued flows yet');
}

function lanSummary(ov, pp) {
	var ports = getLanPortList(ov);
	var upPorts = ports.filter(isPortUp);
	var topLine = _('Disconnected');
	var subLine = _('No physical link');

	if (upPorts.length === 1) {
		var p = upPorts[0];
		var spd = fmtSpeedShort(p.speed) || _('Link Up');
		topLine = [p.device, spd, p.gdm ? String(p.gdm) : null].filter(Boolean).join(' · ');
	} else if (upPorts.length > 1) {
		topLine = _('%d ports up').format(upPorts.length);
	}

	var upFlows = pp && pp.upstream ? toNum(pp.upstream.flows, 0) : 0;
	var downFlows = pp && pp.downstream ? toNum(pp.downstream.flows, 0) : 0;
	if (upFlows > 0 || downFlows > 0) {
		subLine = '↑' + upFlows + ' ↓' + downFlows + ' ' + _('flows');
	} else if (upPorts.length) {
		subLine = upPorts.map(function (p) { return p.device; }).slice(0, 2).join(' · ');
		if (upPorts.length > 2)
			subLine += ' (+' + (upPorts.length - 2) + ')';
	}

	var tip = upPorts.map(function (p) {
		return [
			p.device,
			fmtSpeedShort(p.speed) || _('Link Up'),
			p.gdm ? String(p.gdm) : null,
			p.nbq != null ? ('NBQ' + p.nbq) : null
		].filter(Boolean).join(' · ');
	}).join('\n');

	return {
		top: topLine,
		sub: subLine,
		tip: tip || null,
		upCount: upPorts.length,
		ports: ports,
		gdmShort: formatGdmGroup(ports)
	};
}

function conduitTrack(dirCls, speedCls, label) {
	var ms = durationForSpeed(speedCls);
	var style = phaseStyle(ms);
	return E('div', { 'class': 'ah-off-track ' + dirCls + ' ' + speedCls }, [
		label ? E('span', { 'class': 'ah-off-track-lbl' }, [label]) : null,
		E('div', { 'class': 'ah-off-rail-line' }, [
			E('span', { 'class': 'ah-off-rail-track' }, [
				ms ? E('span', { 'class': 'ah-off-comet', style: style }) : null
			]),
			E('span', { 'class': 'ah-off-arrow-tip' })
		])
	]);
}

function verticalConduit(dirCls, colorCls, speedCls) {
	var ms = durationForSpeed(speedCls);
	var style = phaseStyle(ms);
	return E('div', { 'class': 'ah-off-vtrack ' + dirCls + ' ' + colorCls + ' ' + speedCls }, [
		E('span', { 'class': 'ah-off-vrail' }, [
			ms ? E('span', { 'class': 'ah-off-vcomet', style: style }) : null
		]),
		E('span', { 'class': 'ah-off-varrow' })
	]);
}

function cpuBridgeSvg(cpuCls, ms) {
	var svg = svgEl('svg', {
		'class': 'ah-off-cpu-svg ' + cpuCls,
		viewBox: '0 0 1000 64',
		preserveAspectRatio: 'none',
		'aria-hidden': 'true'
	});
	var style = phaseStyle(ms);
	[
		'M 220 64 L 220 26 C 220 10, 234 4, 254 4 L 340 4',
		'M 660 4 L 746 4 C 766 4, 780 10, 780 26 L 780 60'
	].forEach(function (d) {
		svg.appendChild(svgEl('path', { d: d, 'class': 'ah-off-cpu-rail' }));
		if (ms)
			svg.appendChild(svgEl('path', { d: d, 'class': 'ah-off-cpu-flow', style: style }));
	});
	return svg;
}

function computeClusterLoadPct(npuDetail) {
	if (!npuDetail || !npuDetail.ok)
		return null;
	if (npuDetail.avg_util_pct != null && isFinite(Number(npuDetail.avg_util_pct)))
		return Math.max(0, Math.min(100, Number(npuDetail.avg_util_pct)));
	var harts = Array.isArray(npuDetail.harts) ? npuDetail.harts : [];
	var onlineHarts = harts.filter(function (h) { return h && h.online; });
	if (onlineHarts.length > 0) {
		var sum = onlineHarts.reduce(function (acc, h) {
			return acc + Math.max(0, Math.min(100, toNum(h.util_pct, 0)));
		}, 0);
		return Math.max(0, Math.min(100, sum / onlineHarts.length));
	}
	var raw = toNum(npuDetail.total_util_pct, 0);
	var online = toNum(npuDetail.online, 0);
	if (raw > 100 && online > 1)
		raw = raw / online;
	return Math.max(0, Math.min(100, raw));
}

function classifyHartRole(h) {
	var r = String((h && (h.role_name || h.app)) || '').toLowerCase();
	if (!r) return null;
	if (r === 'wfo' || r.indexOf('wfo') !== -1 || r.indexOf('wifi') !== -1 || r.indexOf('wlan') !== -1)
		return 'wfo';
	if (r === 'dpi' || r === 'dba' || r.indexOf('dpi') !== -1 || r.indexOf('dba') !== -1)
		return 'dpi_dba';
	if (r === 'sqm' || r === 'sqm_dl' || r === 'sqm_ul' || r.indexOf('sqm') !== -1)
		return 'sqm';
	if (r === 'tunnel' || r === 'tunnel_decap' || r === 'm2u' || r.indexOf('tunnel') !== -1 || r.indexOf('m2u') !== -1 || r.indexOf('mcast') !== -1)
		return 'tunnel_m2u';
	return null;
}

function formatHartRoleLabel(h) {
	if (h.role_name && h.role_name !== 'none')
		return String(h.role_name);
	if (h.app)
		return String(h.app);
	return '';
}

function npuGroupCard(title, fallbackSub, harts) {
	var list = Array.isArray(harts) ? harts : [];
	var onlineList = list.filter(function (h) { return !!h.online; });
	var faultCount = list.reduce(function (acc, h) { return acc + toNum(h.faults, 0); }, 0);
	var avgUtil = onlineList.length
		? onlineList.reduce(function (acc, h) { return acc + toNum(h.util_pct, 0); }, 0) / onlineList.length
		: 0;
	var pctWidth = onlineList.length ? Math.max(avgUtil > 0 ? 4 : 0, Math.min(100, avgUtil)) : 0;

	var cardTone = faultCount > 0 ? 'is-warn' : (onlineList.length ? 'is-good' : '');
	var fillTone = faultCount > 0 ? 'is-warn' : (onlineList.length ? 'is-accent' : '');
	var badgeText = onlineList.length
		? (avgUtil.toFixed(1) + '%')
		: (list.length ? _('Offline') : _('Standby'));

	var roleNames = [];
	list.forEach(function (h) {
		var lbl = formatHartRoleLabel(h);
		if (lbl && roleNames.indexOf(lbl) === -1)
			roleNames.push(lbl);
	});
	var subText = roleNames.length ? roleNames.join(' · ') : fallbackSub;
	if (faultCount > 0)
		subText += ' · ' + _('%d faults').format(faultCount);

	var tipLines = list.map(function (h) {
		return 'Hart ' + h.hart + ': ' + (formatHartRoleLabel(h) || _('unassigned')) +
			' · ' + (h.online ? _('online') : _('offline')) +
			' · ' + toNum(h.util_pct, 0).toFixed(1) + '%' +
			(toNum(h.faults, 0) > 0 ? (' · ' + h.faults + ' faults') : '');
	}).join('\n');

	return E('div', { 'class': 'ah-off-npu-card ' + cardTone, title: tipLines || null }, [
		E('div', { 'class': 'ah-off-mod-top' }, [
			E('span', { 'class': 'ah-off-mod-name' }, [title]),
			E('span', { 'class': 'ah-off-mod-tag' }, [badgeText])
		]),
		E('div', { 'class': 'ah-off-npu-card-sub' }, [subText]),
		E('div', { 'class': 'ah-off-cap-bar' }, [
			E('span', { 'class': 'ah-off-cap-fill ' + fillTone, style: 'width:' + pctWidth.toFixed(1) + '%' })
		]),
		E('div', { 'class': 'ah-off-hart-row' }, list.length
			? list.map(function (h) {
				var cls = 'ah-off-hart-chip' +
					(toNum(h.faults, 0) > 0 ? ' is-fault' : (h.online ? ' is-online' : ''));
				return E('span', { 'class': cls }, [_('Hart %d').format(h.hart)]);
			})
			: [E('span', { 'class': 'ah-off-hart-chip' }, [_('Unassigned')])]
		)
	]);
}

function buildNpuPanel(npuDetail, hartCount, npuSummary, controlMode) {
	var hasDetail = !!(npuDetail && npuDetail.ok);
	if (!hasDetail && !(hartCount > 0))
		return null;

	var harts = (hasDetail && Array.isArray(npuDetail.harts)) ? npuDetail.harts : [];
	var online = hasDetail ? toNum(npuDetail.online, 0) : (npuSummary ? toNum(npuSummary.online, 0) : 0);
	var total = hasDetail ? toNum(npuDetail.total, harts.length || hartCount) : (npuSummary ? toNum(npuSummary.total, hartCount) : hartCount);
	var wifiProfile = hasDetail ? toNum(npuDetail.wifi_profile, 0) : 0;
	var mbTimeouts = hasDetail ? toNum(npuDetail.mailbox_timeouts, 0) : 0;
	var totalUtil = computeClusterLoadPct(npuDetail);
	var sumUtil = harts.reduce(function (acc, h) {
		return acc + (h && h.online ? Math.max(0, Math.min(100, toNum(h.util_pct, 0))) : 0);
	}, 0);

	var groups = { dpi_dba: [], sqm: [], tunnel_m2u: [], wfo: [] };
	var otherHarts = [];
	harts.forEach(function (h) {
		var g = classifyHartRole(h);
		if (g && groups[g])
			groups[g].push(h);
		else
			otherHarts.push(h);
	});

	var showWfo = wifiProfile > 0 || groups.wfo.length > 0;
	var cards = [
		npuGroupCard(_('DPI & xPON DBA'), _('L7 DPI · DBA scheduler'), groups.dpi_dba),
		npuGroupCard(_('Dual-Direction SQM'), _('UL / DL queue shaping'), groups.sqm),
		npuGroupCard(_('Tunnel & IPTV M2U'), _('Encap / decap · Multicast'), groups.tunnel_m2u)
	];
	if (showWfo)
		cards.push(npuGroupCard(_('Wi-Fi WFO Offload'), _('Wireless RX/TX rings'), groups.wfo));

	var panelTone = mbTimeouts > 0 ? 'is-warn' : (online > 0 ? 'is-good' : '');
	var headerTitle = hasDetail
		? _('OpenNPU RV32 Coprocessor Cluster (%d/%d Online)').format(online, total)
		: _('OpenNPU RV32 Coprocessor Cluster (%d Harts)').format(total || hartCount);

	var badges = [];
	if (totalUtil != null)
		badges.push(E('span', {
			'class': 'ah-off-mod-tag',
			title: online > 0
				? _('Cluster avg %s%% (%d online harts · sum %s%% / %d%%)').format(totalUtil.toFixed(1), online, sumUtil.toFixed(1), online * 100)
				: null
		}, [_('Load %s%%').format(totalUtil.toFixed(1))]));
	if (otherHarts.length) {
		var ctrlNames = otherHarts.map(function (h) {
			var r = formatHartRoleLabel(h);
			return 'H' + h.hart + (r ? (' ' + r) : '');
		}).slice(0, 3).join(' · ');
		badges.push(E('span', { 'class': 'ah-off-sub-muted ah-mono' }, [ctrlNames]));
	}
	if (mbTimeouts > 0)
		badges.push(E('span', { 'class': 'ah-off-tag is-warn' }, [_('MB Timeouts %d').format(mbTimeouts)]));

	return E('div', { 'class': 'ah-off-npu ' + panelTone }, [
		E('div', { 'class': 'ah-off-npu-head' }, [
			E('div', { 'class': 'ah-off-npu-title-wrap' }, [
				E('span', { 'class': 'ah-off-soc-title' }, [headerTitle])
			].concat(badges)),
			E('a', {
				'class': 'ah-off-npu-link',
				href: L.url('admin', 'network', 'airoha-npu')
			}, [_('Manage OpenNPU') + ' →'])
		]),
		E('div', { 'class': 'ah-off-npu-grid' + (showWfo ? ' is-4col' : '') }, cards),
		E('div', { 'class': 'ah-off-npu-note' }, [
			controlMode === 'npu_assisted'
				? _('256×256 SRAM mailbox · NPU-assisted PPE & WFO offload')
				: _('256×256 SRAM mailbox · Dispatched by CPU · Sideband offload only (does not control PPE)')
		])
	]);
}

function buildEipPanel(eip93) {
	if (!eip93 || !eip93.ok || !eip93.data)
		return null;
	var d = eip93.data;
	var pathStr = d.path ? String(d.path) : '1fb70000.crypto';
	var baseName = pathStr.split('/').pop() || '1fb70000.crypto';
	var katOk = d.kat_passed === true;
	var katBad = d.kat_passed === false;
	var timeouts = toNum(d.timeouts, 0);
	var isKtlsMode = (d.mode === 'eip93_ktls' || !!d.gcm_driver);
	var panelTone = (katBad || timeouts > 0) ? 'is-warn' : (katOk ? 'is-good' : '');
	var katLabel = katOk ? _('KAT Passed') : (katBad ? _('KAT Abnormal') : _('KAT Unknown'));
	var katCls = katOk ? 'is-ok' : (katBad ? 'is-warn' : '');

	var leftKids = [
		E('span', { 'class': 'ah-off-mod-name' }, [_('EIP-93 Hardware Crypto Engine')]),
		E('span', { 'class': 'ah-off-eip-path ah-mono' }, ['(' + baseName + ')']),
		E('span', { 'class': 'ah-off-tag ' + katCls }, [katLabel])
	];
	if (isKtlsMode) {
		leftKids.push(E('span', { 'class': 'ah-off-tag' }, [d.gcm_driver || 'gcm-aes-eip93']));
		if (d.ghash_4x_neon)
			leftKids.push(E('span', { 'class': 'ah-off-tag is-accent' }, ['4x NEON GHASH']));
		if (d.ktls_loaded)
			leftKids.push(E('span', { 'class': 'ah-off-tag is-ok' }, [d.ktls_rx_inplace ? 'kTLS In-Place' : 'kTLS']));
		if (d.trng_current && d.trng_current !== 'none')
			leftKids.push(E('span', { 'class': 'ah-off-tag' }, ['TRNG']));
	} else {
		leftKids.push(E('span', { 'class': 'ah-off-tag' }, ['AES / DES / 3DES']));
	}

	var rightKids = [];
	if (isKtlsMode && d.irq_count != null) {
		rightKids.push(E('span', { 'class': 'ah-off-eip-stat' }, [
			_('HW IRQs %s · %d Algs').format(fmtCompactNum(d.irq_count), toNum(d.eip93_alg_count, 0))
		]));
	} else if (d.ops_enc != null || d.ops_dec != null) {
		rightKids.push(E('span', { 'class': 'ah-off-eip-stat' }, [
			_('Enc %s · Dec %s').format(fmtCompactNum(d.ops_enc), fmtCompactNum(d.ops_dec))
		]));
	}
	if (timeouts > 0)
		rightKids.push(E('span', { 'class': 'ah-off-tag is-warn' }, [_('Timeouts %d').format(timeouts)]));

	return E('div', { 'class': 'ah-off-eip ' + panelTone, title: pathStr }, [
		E('div', { 'class': 'ah-off-eip-left' }, leftKids),
		E('div', { 'class': 'ah-off-eip-right' }, rightKids)
	]);
}

function buildDiagram(ctx) {
	var ov = ctx.ov;
	var st = ctx.st;
	var bosa = ctx.bosa;
	var pp = ctx.pp;
	var ppe = ctx.ppe;
	var fe = ctx.fe;
	var ifc = ctx.ifc;
	var qa = ctx.qdmaAcnt;
	var qdmaHwAcnt = !!(qa && qa.available && qa.hw_acnt);
	var rates = ctx.rates;
	var hwReady = ctx.hwReady;
	var swOffload = ctx.swOffload;
	var hwOffload = ctx.hwOffload;

	var bindTotal = ctx.bindTotal;
	var allTotal = ctx.allTotal;
	var sramBound = ctx.sramBound;
	var dramBound = ctx.dramBound;
	var sramCap = ctx.sramCap;
	var ppe1Cap = ctx.ppe1Cap;
	var ppe2Cap = ctx.ppe2Cap;
	var dramCap = ctx.dramCap;
	var totalCap = ctx.totalCap;
	var controlMode = ctx.controlMode;
	var unbCount = Math.max(0, allTotal - bindTotal);

	var upFlows = pp && pp.upstream ? toNum(pp.upstream.flows, 0) : 0;
	var downFlows = pp && pp.downstream ? toNum(pp.downstream.flows, 0) : 0;
	var hasUp = upFlows > 0 || bindTotal > 0;
	var hasDown = downFlows > 0 || bindTotal > 0;

	/* Prefer active WAN (lan3 or pon0) deltas; fall back to LAN aggregate when idle or down. */
	var upBps = (rates.wanTxBps != null && rates.wanTxBps > 0) ? rates.wanTxBps
		: (rates.lanRxBps != null && rates.lanRxBps > 0) ? rates.lanRxBps
		: rates.ppeUpBps;
	var downBps = (rates.wanRxBps != null && rates.wanRxBps > 0) ? rates.wanRxBps
		: (rates.lanTxBps != null && rates.lanTxBps > 0) ? rates.lanTxBps
		: rates.ppeDownBps;

	var upSpeed = flowSpeedCls(upBps, hasUp, hwReady);
	var downSpeed = flowSpeedCls(downBps, hasDown, hwReady);
	var cpuCls = hwReady ? 'is-subtle' : 'is-active';
	var cpuMs = hwReady ? 3200 : 1650;
	var bindStyle = phaseStyle(hwReady ? 2100 : 0);

	var lanInfo = lanSummary(ov, pp);
	var ports = Array.isArray(ov.ports) ? ov.ports : [];
	var ponPort = ports.find(function (p) { return p.device === 'pon0'; }) || null;
	var ponUp = isPortUp(ponPort);
	var hasXpon = ov.has_xpon != null ? !!ov.has_xpon : !!ponPort;
	var aw = ov.active_wan || null;
	var ethWanMode = isEthWanActive(ov) && !ponUp;
	var ppe2BoundPos = ctx.ppe2SramBound != null && ctx.ppe2SramBound > 0;
	var ppe1EthWanBidir = ethWanMode && hasXpon && !ppe2BoundPos;
	var modeNum = st && isNum(st.mode) ? st.mode : null;
	var ponProto = (modeNum != null && MODE_SHORT[modeNum] != null) ? MODE_SHORT[modeNum] : _('Unavailable');
	var laserOff = (modeNum === 0) || (bosa && bosa.tx_disable === true);
	var ponSub = laserOff ? _('Laser Off')
		: !ponUp ? _('Link Down')
		: (hwReady && bindTotal > 0) ? _('PPE Bound')
		: hwReady ? _('PPE Ready')
		: _('Link Up');

	var lanHeader = ctx.wfoBound > 0
		? _('LAN + Wi-Fi (%s · CDM4)').format(lanInfo.gdmShort)
		: _('LAN (%s)').format(lanInfo.gdmShort);
	var rightUp = ethWanMode ? true : ponUp;
	var wanDevLabel = ethWanMode ? String(aw.device) : 'PON';
	var wanGdmLabel = ethWanMode ? (aw.gdm || 'GDM4') : 'GDM2';
	var wanNbq = ethWanMode
		? (aw && aw.nbq != null ? aw.nbq : null)
		: ((aw && aw.is_pon && aw.nbq != null) ? aw.nbq : (ponPort && ponPort.nbq != null ? ponPort.nbq : null));
	var rightHeader = ethWanMode ? _('WAN (%s)').format(wanDevLabel) : _('PON (GDM2)');
	var rightVal = ethWanMode
		? [fmtSpeedShort(aw.speed), wanGdmLabel, aw.proto ? String(aw.proto).toUpperCase() : null].filter(Boolean).join(' · ') || _('Link Up')
		: ponProto;
	var rightSub = ethWanMode
		? ((hwReady && bindTotal > 0) ? _('PPE Bound') : (hwReady ? _('PPE Ready') : _('Link Up')))
		: ponSub;
	var rightNbqLine = wanNbq != null ? (wanGdmLabel + ' · NBQ' + wanNbq) : null;
	var rightWarnPills = [];
	if (ethWanMode) {
		if (aw.in_flowtable === false)
			rightWarnPills.push(E('span', { 'class': 'ah-off-tag is-warn', style: 'margin-top:5px' }, [_('Not in flowtable')]));
		if (aw.in_wan_zone === false)
			rightWarnPills.push(E('span', { 'class': 'ah-off-tag is-warn', style: 'margin-top:5px' }, [_('Not in wan zone')]));
	}

	var pseDesc = ethWanMode
		? (ppe1EthWanBidir
			? (lanInfo.gdmShort + ' (LAN) & ' + wanGdmLabel + ' (' + wanDevLabel + ') → PPE1 · GDM2 (PON) → PPE2 · ↔ IFC ↔ QDMA0/1')
			: (lanInfo.gdmShort + ' (LAN) → PPE1 · ' + wanGdmLabel + ' (' + wanDevLabel + ') → PPE2 · ↔ IFC ↔ QDMA0/1'))
		: (lanInfo.gdmShort + ' (LAN) → PPE1 · GDM2 (PON) → PPE2 · ↔ IFC ↔ QDMA0/1 ↔ CDM1/2');
	var upLegend = ethWanMode
		? _('Upstream Fast Path: LAN → PSE → IFC → PPE1 (8K SRAM) → QDMA0 (ACNT) → %s').format(wanDevLabel)
		: _('Upstream Fast Path: LAN → PSE → IFC → PPE1 (8K SRAM) → QDMA1 (T-CONT/ACNT) → PON');
	var downLegend = ethWanMode
		? (ppe1EthWanBidir
			? _('Downstream Fast Path: %s → PSE → IFC → PPE1 (8K SRAM) → QDMA0 (ACNT) → LAN (PPE2 reserved for GDM2/PON)').format(wanDevLabel)
			: _('Downstream Fast Path: %s → PSE → IFC → PPE2 (8K SRAM) → QDMA0 (ACNT) → LAN').format(wanDevLabel))
		: _('Downstream Fast Path: PON → PSE → IFC → PPE2 (8K SRAM) → QDMA0 (ACNT) → LAN');
	var qdmaSub = ethWanMode
		? _('QDMA0 4Ch×8Q (Eth) · QDMA1 (xPON/VIP)')
		: _('QDMA0 4Ch×8Q (LAN) · QDMA1 32T×8Q (PON)');

	var cpuSub = hwReady
		? (controlMode === 'npu_assisted'
			? _('NPU-assisted PPE · First-packet learning & policy')
			: _('Direct Dual-PPE Control (Standalone) · First-packet learning · OpenNPU dispatch'))
		: swOffload
			? _('Software flowtable / CPU forwarding')
			: _('Standard kernel forwarding (via CPU)');

	var socTone = (!swOffload || !hwOffload) ? 'is-muted' : (!ctx.ppeAvail ? 'is-err' : 'is-good');
	var chipText = hwReady ? _('CPU Bypass') : (swOffload && hwOffload && !ctx.ppeAvail ? _('Unavailable') : _('Bypassed'));
	var chipTone = hwReady ? 'is-good' : (swOffload && hwOffload && !ctx.ppeAvail ? 'is-err' : '');

	var ifcActive = ifc && ifc.ok ? toNum(ifc.active_slots, 0) : 0;
	var ifcTotal = ifc && ifc.ok ? Math.max(1, toNum(ifc.total_slots, 64)) : 64;
	var ifcPct = (ifc && ifc.ok)
		? Math.min(100, Math.max(ifcActive > 0 ? 4 : 0, (ifcActive / ifcTotal) * 100))
		: 0;
	var ifcLine1 = (ifc && ifc.ok)
		? _('IFC %d/%d · Hits %s').format(ifcActive, ifcTotal, fmtCompactNum(ifc.total_hits))
		: _('IFC unavailable');
	var ifcLine2 = (ifc && ifc.ok && toNum(ifc.total_bytes, 0) > 0)
		? formatBytes(ifc.total_bytes)
		: _('FE_VIP protection · Queue/priority tag');

	var foeMetaLine1 = !swOffload ? _('Not Enabled')
		: !hwOffload ? _('HW Bypassed')
		: !ctx.ppeAvail ? _('Unavailable')
		: _('BND %s / %s').format(fmtInt(bindTotal), fmtInt(totalCap));

	var ppe1Val = ctx.ppe1SramBound != null ? ctx.ppe1SramBound : sramBound;
	var ppe2Val = ctx.ppe2SramBound != null ? ctx.ppe2SramBound : 0;
	var ppe1Pct = (hwReady && ppe1Cap > 0)
		? Math.min(100, Math.max(ppe1Val > 0 ? 4 : 0, (ppe1Val / ppe1Cap) * 100))
		: 0;
	var ppe2Active = hwReady && (!ethWanMode || !hasXpon || ppe2BoundPos);
	var ppe2Pct = (ppe2Active && ppe2Cap > 0)
		? Math.min(100, Math.max(ppe2Val > 0 ? 4 : 0, (ppe2Val / ppe2Cap) * 100))
		: 0;
	var ppe1Badge = hwReady
		? _('BND %s').format(fmtInt(ppe1Val))
		: ((!swOffload || !hwOffload) ? _('Bypassed') : _('Idle'));
	var ppe2Badge = ppe2Active
		? _('BND %s').format(fmtInt(ppe2Val))
		: (hwReady ? _('Standby') : _('Bypassed'));
	var ppe1Role = ppe1EthWanBidir
		? _('LAN + %s Eth-WAN Bidirectional (%s)').format(wanDevLabel, lanInfo.gdmShort)
		: _('LAN Ingress (%s) · Upstream / Intra-LAN').format(lanInfo.gdmShort);
	var ppe2Role = !ethWanMode
		? _('PON Ingress (GDM2) · Downstream Line-Rate')
		: (hasXpon && !ppe2Active
			? _('Reserved for GDM2 (pon0) · Idle on Eth-WAN')
			: _('HW WAN Ingress (%s) · Downstream Line-Rate').format(wanGdmLabel));
	var ppeSub = ctx.wfoBound > 0
		? _('Symmetric lookup & rewrite · NAT / PPPoE / VLAN / L2B / WFO')
		: _('Symmetric lookup & rewrite · NAT / PPPoE / VLAN / L2B');
	var ppeTipLines = [
		'PPE1: 0x1fb50c00 · SRAM 0x0000..0x1fff (' + fmtCapK(ppe1Cap) + ')',
		ctx.isDualPpe ? ('PPE2: 0x1fb51c00 · SRAM 0x2000..0x3fff (' + fmtCapK(ppe2Cap) + ')') : null,
		'Shared DRAM: 0x4000..0x7fff (' + fmtCapK(dramCap) + ')',
		ctx.wfoBound > 0 ? ('CDM4 WFO Bound: ' + fmtInt(ctx.wfoBound) + ' (bypasses QDMA)') : null,
		'Control Mode: ' + (controlMode === 'npu_assisted' ? 'NPU-assisted' : 'CPU Standalone')
	].filter(Boolean);
	var ppeTip = ppeTipLines.join('\n');
	var ppeLanes = [
		E('div', { 'class': 'ah-off-ppe-lane ' + (hwReady ? 'is-ppe1' : 'is-bypassed') }, [
			E('div', { 'class': 'ah-off-ppe-lane-top' }, [
				E('span', { 'class': 'ah-off-ppe-lane-id' }, [
					E('span', { 'class': 'ah-off-ppe-name' }, ['PPE1']),
					E('span', { 'class': 'ah-off-ppe-sram' }, [fmtCapK(ppe1Cap) + ' SRAM'])
				]),
				E('span', { 'class': 'ah-off-ppe-badge' }, [ppe1Badge])
			]),
			E('div', { 'class': 'ah-off-ppe-role', title: ppe1Role }, [ppe1Role]),
			E('div', { 'class': 'ah-off-cap-bar' }, [
				E('span', { 'class': 'ah-off-cap-fill ' + (hwReady ? 'is-accent' : ''), style: 'width:' + ppe1Pct.toFixed(1) + '%' })
			])
		])
	];
	if (ctx.isDualPpe) {
		ppeLanes.push(E('div', { 'class': 'ah-off-ppe-lane ' + (ppe2Active ? 'is-ppe2' : 'is-standby') }, [
			E('div', { 'class': 'ah-off-ppe-lane-top' }, [
				E('span', { 'class': 'ah-off-ppe-lane-id' }, [
					E('span', { 'class': 'ah-off-ppe-name' }, ['PPE2']),
					E('span', { 'class': 'ah-off-ppe-sram' }, [fmtCapK(ppe2Cap) + ' SRAM'])
				]),
				E('span', { 'class': 'ah-off-ppe-badge' }, [ppe2Badge])
			]),
			E('div', { 'class': 'ah-off-ppe-role', title: ppe2Role }, [ppe2Role]),
			E('div', { 'class': 'ah-off-cap-bar' }, [
				E('span', { 'class': 'ah-off-cap-fill ' + (ppe2Active ? 'is-good' : ''), style: 'width:' + ppe2Pct.toFixed(1) + '%' })
			])
		]));
	}
	var ppeDramRight = hwReady
		? _('DRAM %s · UNB %s').format(fmtInt(dramBound), fmtInt(unbCount))
		: foeMetaLine1;

	var feData = (fe && fe.ok && fe.data) ? fe.data : null;
	var q0Free = feData && feData.qdma0_free_dscp != null ? toNum(feData.qdma0_free_dscp, null) : null;
	var q1Free = feData && feData.qdma1_free_dscp != null ? toNum(feData.qdma1_free_dscp, null) : null;
	var qLow = (q0Free != null && q0Free < 64) || (q1Free != null && q1Free < 64);
	var qdmaPct = !hwReady ? 0 : (feData ? (qLow ? 35 : 100) : (qdmaHwAcnt ? 100 : 60));
	var qdmaTone = !hwReady ? '' : (qLow ? 'is-warn' : 'is-good');
	var qdmaTag = qdmaHwAcnt ? '64-bit ACNT' : 'Q0 4Ch · Q1 32T';
	var qdmaLine1 = qdmaHwAcnt
		? ('↑ ' + formatBytes(qa.ul_bytes) + ' · ↓ ' + formatBytes(qa.dl_bytes))
		: (feData
			? (q0Free != null && q1Free != null
				? _('Free DSCP %s').format(fmtInt(q0Free + q1Free))
				: _('Free DSCP %s').format(fmtInt(q0Free != null ? q0Free : q1Free)))
			: _('QDMA status unavailable'));
	var qdmaLine2 = (feData && (q0Free != null || q1Free != null))
		? _('Q0 %s · Q1 %s free').format(fmtInt(q0Free), fmtInt(q1Free))
		: (qdmaHwAcnt
			? _('Groups %d/%d · Hosts %d/%d').format(toNum(qa.active_groups, 0), toNum(qa.total_groups, 0), toNum(qa.active_hosts, 0), toNum(qa.max_hosts, 0))
			: _('DSCP Ring · TX'));
	var qdmaTipLines = [];
	if (qdmaHwAcnt) {
		qdmaTipLines.push('QDMA0 ACNT: ' + formatBytes(qa.qdma0_bytes) + ' · ' + fmtCompactNum(qa.qdma0_pkts) + ' pkts');
		qdmaTipLines.push('QDMA1 ACNT: ' + formatBytes(qa.qdma1_bytes) + ' · ' + fmtCompactNum(qa.qdma1_pkts) + ' pkts');
		qdmaTipLines.push('ACNT_G0 Groups: ' + toNum(qa.active_groups, 0) + '/' + toNum(qa.total_groups, 0));
		qdmaTipLines.push('ACNT_G2 Hosts: ' + toNum(qa.active_hosts, 0) + '/' + toNum(qa.max_hosts, 0));
		qdmaTipLines.push('Mode: Native QDMA HW accounting (no NPU stats relay)');
	}
	if (feData) {
		qdmaTipLines.push('GDMA2 RX OK: ' + fmtInt(feData.gdma2_rx_ok));
		qdmaTipLines.push('GDMA2 RX Drop: ' + fmtInt(feData.gdma2_rx_drop));
		qdmaTipLines.push('P2 IQ: ' + fmtInt(feData.p2_iq_pcnt));
		qdmaTipLines.push('Total IQ: ' + fmtInt(feData.total_iq_pcnt));
	}
	var qdmaTip = qdmaTipLines.length ? qdmaTipLines.join('\n') : null;

	var upLabel = pp ? ('↑ ' + _('%d flows').format(upFlows)) : ('↑ ' + _('Upstream'));
	var downLabel = pp ? ('↓ ' + _('%d flows').format(downFlows)) : ('↓ ' + _('Downstream'));
	var npuPanel = buildNpuPanel(ctx.npuDetail, ctx.hartCount, ctx.npuSummary, controlMode);
	var eipPanel = buildEipPanel(ctx.eip93);

	return E('div', { 'class': 'ah-off-visual' }, [
		E('div', { 'class': 'ah-off-scroll' }, [
			E('div', { 'class': 'ah-off-board' }, [
				E('div', { 'class': 'ah-off-top-row' }, [
					cpuBridgeSvg(cpuCls, cpuMs),
					E('span', { 'class': 'ah-off-cpu-anchor is-rx ' + cpuCls, 'aria-hidden': 'true' }),
					E('span', { 'class': 'ah-off-cpu-tip is-up ' + cpuCls, 'aria-hidden': 'true' }),
					E('span', { 'class': 'ah-off-cpu-tip is-down ' + cpuCls, 'aria-hidden': 'true' }),
					E('div', { 'class': 'ah-off-cpu-pill ' + (hwReady ? '' : 'is-active') }, [
						E('span', { 'class': 'ah-off-cpu-name' }, [_('CPU · Cortex-A53 ×4 · Netfilter / Control Plane')]),
						E('span', { 'class': 'ah-off-cpu-desc' }, [cpuSub])
					]),
					E('div', { 'class': 'ah-off-top-links' }, [
						E('span', { 'class': 'ah-off-top-tag' }, ['↑ ' + (hwReady ? _('CDM1/CDM2 Slow-path RX') : _('CPU RX'))]),
						E('div', { 'class': 'ah-off-bind ' + (hwReady ? 'is-active' : 'is-muted') }, [
							E('span', { 'class': 'ah-off-bind-wrap' }, [
								E('span', { 'class': 'ah-off-bind-line' }, [
									hwReady ? E('span', { 'class': 'ah-off-bind-dot', style: bindStyle }) : null
								]),
								E('span', { 'class': 'ah-off-bind-arrow' })
							]),
							E('span', { 'class': 'ah-off-bind-txt' }, [hwReady ? _('CPU Direct-Program PPE1/2 + QDMA ACNT') : _('HW Offload Off')])
						]),
						E('span', { 'class': 'ah-off-top-tag' }, ['↓ ' + (hwReady ? _('CDM1/CDM2 Slow-path TX') : _('CPU TX'))])
					])
				]),
				E('div', { 'class': 'ah-off-arch' }, [
					E('div', { 'class': 'ah-off-endpoint ' + (lanInfo.upCount ? 'is-up' : ''), title: lanInfo.tip }, [
						E('div', { 'class': 'ah-off-node-head' }, [
							E('i', { 'class': 'ah-off-ndot' }),
							E('span', {}, [lanHeader])
						]),
						E('div', { 'class': 'ah-off-node-val', title: lanInfo.top }, [lanInfo.top]),
						E('div', { 'class': 'ah-off-node-sub' }, [lanInfo.sub])
					]),
					E('div', { 'class': 'ah-off-conduit' }, [
						conduitTrack('is-up is-ltr', upSpeed, upLabel),
						conduitTrack('is-down is-rtl', downSpeed, '← LAN')
					]),
					E('div', { 'class': 'ah-off-soc ' + socTone }, [
						E('div', { 'class': 'ah-off-soc-head' }, [
							E('span', { 'class': 'ah-off-soc-title' }, [_('Airoha AN7581 Frame Engine Hardware Acceleration')]),
							E('span', { 'class': 'ah-off-chip-tag ' + chipTone }, [chipText])
						]),
						E('div', { 'class': 'ah-off-pse-bus ' + (hwReady ? 'is-good' : '') }, [
							E('span', { 'class': 'ah-off-mod-name' }, [_('FE PSE 16K Shared-Buffer Switch Fabric')]),
							E('span', { 'class': 'ah-off-pse-desc' }, [pseDesc])
						]),
						E('div', { 'class': 'ah-off-pse-drops' }, [
							E('div', { 'class': 'ah-off-vpair ah-off-drop-c1' }, [
								verticalConduit('is-ttb', 'is-up', upSpeed),
								verticalConduit('is-btt', 'is-down', downSpeed),
								E('span', { 'class': 'ah-off-vlabel' }, [_('Ingress Classify')])
							]),
							E('div', { 'class': 'ah-off-vpair ah-off-drop-c2' }, [
								verticalConduit('is-ttb', 'is-up', upSpeed),
								verticalConduit('is-btt', 'is-down', downSpeed),
								E('span', { 'class': 'ah-off-vlabel' }, [_('Ingress GDM Split')])
							]),
							E('div', { 'class': 'ah-off-vpair ah-off-drop-c3' }, [
								verticalConduit('is-ttb', 'is-up', upSpeed),
								verticalConduit('is-btt', 'is-down', downSpeed),
								E('span', { 'class': 'ah-off-vlabel' }, [_('Schedule / ACNT')])
							])
						]),
						E('div', { 'class': 'ah-off-core-row' }, [
							E('div', { 'class': 'ah-off-mod ' + (hwReady ? 'is-accent' : '') }, [
								E('div', { 'class': 'ah-off-mod-top' }, [
									E('span', { 'class': 'ah-off-mod-name' }, [_('IFC Classifier')]),
									E('span', { 'class': 'ah-off-mod-tag' }, [_('64-Slot TCAM')])
								]),
								E('div', { 'class': 'ah-off-mod-sub' }, [_('8 VIP (Ring 15) · 56 Policy')]),
								E('div', { 'class': 'ah-off-cap-bar' }, [
									E('span', { 'class': 'ah-off-cap-fill ' + (hwReady ? 'is-accent' : ''), style: 'width:' + ifcPct.toFixed(1) + '%' })
								]),
								E('div', { 'class': 'ah-off-mod-meta' }, [
									E('span', { 'class': 'ah-off-mod-meta-line' }, [ifcLine1]),
									E('span', { 'class': 'ah-off-mod-meta-line' }, [ifcLine2])
								])
							]),
							E('div', { 'class': 'ah-off-dual-link' }, [
								conduitTrack('is-up is-ltr', upSpeed, null),
								conduitTrack('is-down is-ltr', downSpeed, null)
							]),
							E('div', { 'class': 'ah-off-mod ah-off-mod-ppe ' + (hwReady ? 'is-good' : ''), title: ppeTip }, [
								E('div', { 'class': 'ah-off-mod-top' }, [
									E('span', { 'class': 'ah-off-mod-name' }, [_('Dual-PPE Engines')]),
									E('span', { 'class': 'ah-off-mod-tag' }, [fmtCapK(totalCap) + ' FOE'])
								]),
								E('div', { 'class': 'ah-off-mod-sub' }, [ppeSub]),
								E('div', { 'class': 'ah-off-ppe-lanes' }, ppeLanes),
								E('div', { 'class': 'ah-off-ppe-dram' }, [
									E('span', { 'class': 'ah-off-ppe-dram-lbl' }, [_('Shared DRAM Overflow (%s)').format(fmtCapK(dramCap))]),
									E('span', { 'class': 'ah-off-ppe-dram-val' }, [ppeDramRight])
								])
							]),
							E('div', { 'class': 'ah-off-dual-link' }, [
								conduitTrack('is-up is-ltr', upSpeed, null),
								conduitTrack('is-down is-ltr', downSpeed, null)
							]),
							E('div', { 'class': 'ah-off-mod ' + qdmaTone, title: qdmaTip }, [
								E('div', { 'class': 'ah-off-mod-top' }, [
									E('span', { 'class': 'ah-off-mod-name' }, [_('QDMA0/1 & ACNT')]),
									E('span', { 'class': 'ah-off-mod-tag' }, [qdmaTag])
								]),
								E('div', { 'class': 'ah-off-mod-sub', title: qdmaSub }, [qdmaSub]),
								E('div', { 'class': 'ah-off-cap-bar' }, [
									E('span', { 'class': 'ah-off-cap-fill ' + qdmaTone, style: 'width:' + qdmaPct + '%' })
								]),
								E('div', { 'class': 'ah-off-mod-meta' }, [
									E('span', { 'class': 'ah-off-mod-meta-line' }, [qdmaLine1]),
									E('span', { 'class': 'ah-off-mod-meta-line' }, [qdmaLine2])
								])
							])
						]),
						npuPanel,
						eipPanel
					]),
					E('div', { 'class': 'ah-off-conduit' }, [
						conduitTrack('is-up is-ltr', upSpeed, wanDevLabel + ' →'),
						conduitTrack('is-down is-rtl', downSpeed, downLabel)
					]),
					E('div', { 'class': 'ah-off-endpoint ' + (rightUp ? 'is-up' : '') }, [
						E('div', { 'class': 'ah-off-node-head' }, [
							E('i', { 'class': 'ah-off-ndot' }),
							E('span', {}, [rightHeader])
						]),
						E('div', { 'class': 'ah-off-node-val', title: rightVal }, [rightVal]),
						E('div', { 'class': 'ah-off-node-sub' }, [rightSub]),
						rightNbqLine ? E('div', { 'class': 'ah-off-node-nbq ah-mono' }, [rightNbqLine]) : null
					].concat(rightWarnPills).filter(Boolean))
				])
			])
		]),
		E('div', { 'class': 'ah-off-legend' }, [
			E('span', { 'class': 'ah-off-leg-item' }, [E('i', { 'class': 'ah-off-swatch is-up' }), upLegend]),
			E('span', { 'class': 'ah-off-leg-item' }, [E('i', { 'class': 'ah-off-swatch is-down' }), downLegend]),
			E('span', { 'class': 'ah-off-leg-item' }, [E('i', { 'class': 'ah-off-swatch is-cpu' }), _('CPU Control Plane: Direct PPE1/2 FOE & aging · First-packet learning (CDM1/2)')]),
			(npuPanel || eipPanel) ? E('span', { 'class': 'ah-off-leg-item' }, [E('i', { 'class': 'ah-off-swatch is-npu' }), _('Sideband Offload: OpenNPU 8-Hart (mailbox, not inline with PPE) · EIP-93 Crypto')]) : null
		].filter(Boolean))
	]);
}

function buildFacts(ctx) {
	var pp = ctx.pp;
	var ifc = ctx.ifc;
	var qa = ctx.qdmaAcnt;
	var eip93 = ctx.eip93;
	var npuDetail = ctx.npuDetail;
	var npuSummary = ctx.npuSummary;
	var rates = ctx.rates;

	var modeParts = [
		ctx.swOffload ? _('SW On') : _('SW Off'),
		ctx.hwOffload ? _('HW On') : _('HW Off'),
		ctx.fullcone ? _('FullCone On') : _('FullCone Off'),
		ctx.controlMode === 'npu_assisted'
			? _('Dual-PPE (NPU-Assisted)')
			: _('CPU-Controlled Dual-PPE (Standalone)')
	];
	if (qa && qa.available && qa.hw_acnt)
		modeParts.push(_('QDMA 64-bit ACNT'));

	var rows = [
		[_('Offload Mode'), modeParts.join(' · ')]
	];

	if (qa && qa.available) {
		var acntText = qa.hw_acnt
			? _('↑ %s (%s pkts) · ↓ %s (%s pkts) · Groups %d/%d · Hosts %d/%d').format(
				formatBytes(qa.ul_bytes), fmtCompactNum(qa.ul_pkts),
				formatBytes(qa.dl_bytes), fmtCompactNum(qa.dl_pkts),
				toNum(qa.active_groups, 0), toNum(qa.total_groups, 0),
				toNum(qa.active_hosts, 0), toNum(qa.max_hosts, 0))
			: _('Hardware accounting inactive');
		if (toNum(qa.ext_acnt_bytes, 0) > 0 || toNum(qa.ext_acnt_pkts, 0) > 0)
			acntText += ' · ' + _('WFO/Ext %s (%s pkts)').format(formatBytes(qa.ext_acnt_bytes), fmtCompactNum(qa.ext_acnt_pkts));
		rows.push([_('QDMA 64-bit HW Accounting'), E('span', {}, [
			acntText,
			' · ',
			E('a', {
				'class': 'ah-off-facts-link',
				href: L.url('admin', 'network', 'airoha_audit')
			}, [_('Traffic Audit')])
		])]);
	}

	if (npuDetail && npuDetail.ok) {
		var roleSet = [];
		(npuDetail.harts || []).forEach(function (h) {
			var r = formatHartRoleLabel(h);
			if (h.online && r && roleSet.indexOf(r) === -1)
				roleSet.push(r);
		});
		var clusterPct = computeClusterLoadPct(npuDetail);
		var npuParts = [
			_('%d/%d Online').format(toNum(npuDetail.online, 0), toNum(npuDetail.total, 0)),
			_('Cluster Load %s%%').format((clusterPct != null ? clusterPct : 0).toFixed(1))
		];
		if (roleSet.length)
			npuParts.push(_('Roles: %s').format(roleSet.join(', ')));
		if (toNum(npuDetail.mailbox_timeouts, 0) > 0)
			npuParts.push(_('MB Timeouts: %d').format(toNum(npuDetail.mailbox_timeouts, 0)));

		rows.push([_('OpenNPU Cluster'), E('span', {}, [
			npuParts.join(' · '),
			' · ',
			E('a', {
				'class': 'ah-off-facts-link',
				href: L.url('admin', 'network', 'airoha-npu')
			}, [_('Manage OpenNPU')])
		])]);
	} else if (ctx.hartCount > 0) {
		rows.push([_('OpenNPU Cluster'), E('span', {}, [
			npuSummary
				? _('%d/%d Online').format(toNum(npuSummary.online, 0), toNum(npuSummary.total, ctx.hartCount))
				: _('%d Harts').format(ctx.hartCount),
			' · ',
			E('a', {
				'class': 'ah-off-facts-link',
				href: L.url('admin', 'network', 'airoha-npu')
			}, [_('Manage OpenNPU')])
		])]);
	}

	var protos = (pp && pp.protocols) || {};
	var unbCount = Math.max(0, ctx.allTotal - ctx.bindTotal);
	var protoParts = [];
	if (pp) {
		protoParts.push(
			'IPv4 ' + fmtInt(protos.ipv4),
			'IPv6 ' + fmtInt(protos.ipv6),
			'L2B ' + fmtInt(protos.l2b),
			'PPPoE ' + fmtInt(protos.pppoe)
		);
		if (toNum(protos.nat, 0) > 0) protoParts.push('NAT ' + fmtInt(protos.nat));
		if (toNum(protos.tunnel, 0) > 0) protoParts.push(_('Tunnel %s').format(fmtInt(protos.tunnel)));
		if (toNum(protos.dpi, 0) > 0) protoParts.push('DPI ' + fmtInt(protos.dpi));
	}
	if (ctx.wfoBound > 0)
		protoParts.push(_('WFO CDM4 %s').format(fmtInt(ctx.wfoBound)));
	var tierSummary = (ctx.ppe1SramBound != null && ctx.ppe2SramBound != null)
		? [
			_('BND %s / %s').format(fmtInt(ctx.bindTotal), fmtInt(ctx.totalCap)),
			_('PPE1 SRAM %s').format(fmtInt(ctx.ppe1SramBound)),
			_('PPE2 SRAM %s').format(fmtInt(ctx.ppe2SramBound)),
			_('DRAM %s').format(fmtInt(ctx.dramBound)),
			_('Learning (UNB) %s').format(fmtInt(unbCount))
		]
		: [
			_('BND %s / %s').format(fmtInt(ctx.bindTotal), fmtInt(ctx.totalCap)),
			_('SRAM %s / DRAM %s').format(fmtInt(ctx.sramBound), fmtInt(ctx.dramBound)),
			_('Learning (UNB) %s').format(fmtInt(unbCount))
		];
	rows.push([_('Active HW Flows'), tierSummary.concat(protoParts).join(' · ')]);

	var ports = Array.isArray(ctx.ov.ports) ? ctx.ov.ports : [];
	var wanDev = activeWanDeviceName(ctx.ov);
	var wanBase = wanDev.split('.')[0];
	var wanPort = ports.find(function (p) { return p.device === wanDev || p.device === wanBase; }) || null;
	var wanUp = isPortUp(wanPort);
	var wanUpRate = wanUp ? formatRate(rates.wanTxBps) : null;
	var wanDownRate = wanUp ? formatRate(rates.wanRxBps) : null;
	var upRateStr = (wanUpRate && rates.wanTxBps > 0) ? wanUpRate
		: (rates.lanRxBps != null && rates.lanRxBps > 0) ? (formatRate(rates.lanRxBps) + ' LAN')
		: (wanUpRate || (rates.lanRxBps != null ? (formatRate(rates.lanRxBps) + ' LAN') : null));
	var downRateStr = (wanDownRate && rates.wanRxBps > 0) ? wanDownRate
		: (rates.lanTxBps != null && rates.lanTxBps > 0) ? (formatRate(rates.lanTxBps) + ' LAN')
		: (wanDownRate || (rates.lanTxBps != null ? (formatRate(rates.lanTxBps) + ' LAN') : null));
	var upObj = (pp && pp.upstream) || {};
	var downObj = (pp && pp.downstream) || {};
	var upText = _('%d flows').format(toNum(upObj.flows, 0)) + (upRateStr ? ' · ' + upRateStr : '');
	var downText = _('%d flows').format(toNum(downObj.flows, 0)) + (downRateStr ? ' · ' + downRateStr : '');
	rows.push([_('Up / Down Paths'), '↑ ' + upText + '  |  ↓ ' + downText]);

	var qText = formatChannelQueues(pp);
	var ifcText = (ifc && ifc.ok)
		? (_('IFC %d/%d slots').format(toNum(ifc.active_slots, 0), toNum(ifc.total_slots, 64)) +
			(toNum(ifc.total_hits, 0) > 0 ? ' · ' + _('%s hits').format(fmtCompactNum(ifc.total_hits)) : ''))
		: null;
	var eipText = null;
	if (eip93 && eip93.ok && eip93.data) {
		var ed = eip93.data;
		if (ed.mode === 'eip93_ktls' || ed.gcm_driver) {
			var parts = ['EIP-93 (' + (ed.gcm_driver || 'gcm-aes-eip93') + ')'];
			if (ed.ghash_4x_neon) parts.push('ghash-neon');
			if (ed.ktls_loaded) parts.push(ed.ktls_rx_inplace ? 'kTLS In-Place' : 'kTLS');
			if (ed.irq_count != null) parts.push(_('IRQs %s').format(fmtCompactNum(ed.irq_count)));
			if (ed.trng_current && ed.trng_current !== 'none') parts.push('TRNG');
			eipText = parts.join(' · ');
		} else {
			eipText = ed.kat_passed === true
				? _('EIP-93 KAT Passed')
				: (ed.kat_passed === false ? _('EIP-93 KAT Abnormal') : _('EIP-93 Present'));
			if (toNum(ed.timeouts, 0) > 0)
				eipText += ' · ' + _('Timeouts %d').format(toNum(ed.timeouts, 0));
		}
	}
	rows.push([_('HW Queues, IFC & Crypto'), [qText, ifcText, eipText].filter(Boolean).join(' · ')]);

	var nodes = [];
	rows.forEach(function (r) {
		nodes.push(E('dt', {}, [r[0]]));
		nodes.push(E('dd', {}, [r[1]]));
	});
	return E('dl', { 'class': 'ah-off-facts' }, nodes);
}

function inspectorSummaryText(bindTotal, allTotal) {
	if (!lastContext.ppeAvail && bindTotal === 0 && allTotal === 0)
		return _('Inspect Hardware Flow Table (unavailable)');
	if (bindTotal === 0 && allTotal > 0)
		return _('Inspect Hardware Flow Table (0 bound · %d learning entries)').format(allTotal);
	if (allTotal > 0)
		return _('Inspect Hardware Flow Table (%d bound · %d total entries)').format(bindTotal, allTotal);
	return _('Inspect Hardware Flow Table (no active entries)');
}

function formatSlotHex(slot, slotNum) {
	if (slot != null && String(slot) !== '') {
		var s = String(slot);
		return /^0x/i.test(s) ? s : ('0x' + s);
	}
	if (slotNum != null && isFinite(Number(slotNum)))
		return '0x' + Number(slotNum).toString(16).padStart(5, '0');
	return '—';
}

function renderFlowTableContent() {
	if (!inspectorRefs)
		return;

	var bindBtn = inspectorRefs.bindBtn;
	var allBtn = inspectorRefs.allBtn;
	var protoSel = inspectorRefs.protoSel;
	var refreshBtn = inspectorRefs.refreshBtn;
	var countEl = inspectorRefs.countEl;
	var bodyHost = inspectorRefs.bodyHost;

	bindBtn.classList.toggle('is-active', flowUiState.mode === 'bind');
	allBtn.classList.toggle('is-active', flowUiState.mode === 'all');
	if (protoSel.value !== flowUiState.proto)
		protoSel.value = flowUiState.proto;
	refreshBtn.disabled = !!flowUiState.loading;

	if (flowUiState.loading && !flowUiState.data) {
		countEl.textContent = _('Loading…');
		dom.content(bodyHost, [E('div', { 'class': 'ah-empty' }, [_('Reading Dual-PPE flow entries…')])]);
		return;
	}

	if (flowUiState.error) {
		countEl.textContent = _('Error');
		dom.content(bodyHost, [ahui.notice(_('Failed to read hardware flow table: %s').format(flowUiState.error), 'warn')]);
		return;
	}

	var data = flowUiState.data;
	if (!data) {
		countEl.textContent = '';
		dom.content(bodyHost, [E('div', { 'class': 'ah-empty' }, [_('Click Refresh Flows to inspect live PPE1/PPE2 entries.')])]);
		return;
	}

	if (data.ok === false || data.available === false) {
		countEl.textContent = _('Unavailable');
		dom.content(bodyHost, [ahui.notice(_('Hardware flow table debug interface is currently unavailable.'), '')]);
		return;
	}

	var entries = Array.isArray(data.entries) ? data.entries : [];
	var matched = toNum(data.total_matched, entries.length);
	var bindCnt = toNum(data.bind_count, lastContext.bindTotal);
	var unbCnt = toNum(data.unb_count, Math.max(0, lastContext.allTotal - lastContext.bindTotal));
	countEl.textContent = flowUiState.loading
		? _('Refreshing…')
		: _('Showing %d of %d').format(entries.length, matched);

	if (!entries.length) {
		var msgKids = [];
		if (flowUiState.mode === 'bind' && (unbCnt > 0 || (lastContext.allTotal > 0 && lastContext.bindTotal === 0)) && !flowUiState.filter && flowUiState.proto === 'all') {
			msgKids.push(E('div', { style: 'margin-bottom:10px' }, [
				_('No bound (BND) entries right now; %d learning (UNB) entries exist in Dual-PPE.').format(unbCnt || lastContext.allTotal)
			]));
			msgKids.push(ahui.button(_('Show All Entries (BND+UNB)'), {
				small: true,
				kind: 'primary',
				onClick: function () {
					flowUiState.mode = 'all';
					fetchFlows();
				}
			}));
		} else {
			msgKids.push(document.createTextNode(
				(flowUiState.filter || flowUiState.proto !== 'all')
					? _('No Dual-PPE flow entries match the current filter.')
					: _('The Dual-PPE flow table returned no entries.')
			));
		}
		dom.content(bodyHost, [E('div', { 'class': 'ah-empty' }, msgKids)]);
		return;
	}

	var tbodyRows = entries.map(function (row) {
		var isBnd = row.state === 'BND';
		var stateTag = E('span', { 'class': 'ah-off-tag ' + (isBnd ? 'is-ok' : 'is-warn') }, [row.state || '—']);
		var engineLabel = null;
		var engineCls = '';
		if (row.ppe_unit) {
			var pu = String(row.ppe_unit);
			if (pu === 'DRAM') {
				engineLabel = 'DRAM';
			} else {
				engineLabel = row.tier && row.tier !== pu ? (pu + ' ' + row.tier) : pu;
				engineCls = (row.tier === 'SRAM' || !row.tier) ? 'is-accent' : '';
			}
		} else if (row.tier) {
			engineLabel = String(row.tier);
			engineCls = row.tier === 'SRAM' ? 'is-accent' : '';
		}
		var tierTag = engineLabel ? E('span', { 'class': 'ah-off-tag ' + engineCls }, [engineLabel]) : null;
		var slotEl = E('span', { 'class': 'ah-off-slot' }, [formatSlotHex(row.slot, row.slot_num)]);

		var typeLine = [row.type, row.l4].filter(Boolean).join(' · ') || '—';
		var encapTags = [];
		if (row.pppoe) encapTags.push(E('span', { 'class': 'ah-off-tag' }, ['PPPoE']));
		if (row.nat) encapTags.push(E('span', { 'class': 'ah-off-tag is-accent' }, ['NAT']));
		if (row.dpi) encapTags.push(E('span', { 'class': 'ah-off-tag is-accent' }, ['DPI']));
		if (row.tunnel) encapTags.push(E('span', { 'class': 'ah-off-tag' }, ['TUN']));
		if (row.vlan && String(row.vlan) !== '0' && String(row.vlan) !== '0,0')
			encapTags.push(E('span', { 'class': 'ah-off-tag' }, ['VLAN ' + row.vlan]));

		var isWfo = !!(row.wfo_offload || row.pse_port === 7);
		var wanCtx = (data && data.active_wan) || lastContext.activeWan || null;
		var isPonWan = !wanCtx || wanCtx.is_pon !== false;
		var portName = row.pse_port_name
			? String(row.pse_port_name)
			: (row.pse_port != null ? ('PSE P' + row.pse_port) : '');
		var dirLabel;
		var egressSub = '';
		if (!isBnd) {
			dirLabel = _('Learning (CPU)');
		} else if (isWfo) {
			dirLabel = isPonWan ? _('PON → Wi-Fi (WFO)') : _('WAN → Wi-Fi (WFO)');
		} else if (row.dir === 'up') {
			dirLabel = isPonWan ? _('LAN → PON') : _('LAN → WAN');
		} else if (row.dir === 'down') {
			dirLabel = isPonWan ? _('PON → LAN') : _('WAN → LAN');
		} else {
			dirLabel = (portName || _('Other')) + ' (' + _('HW') + ')';
		}
		if (isBnd) {
			if (isWfo) {
				egressSub = row.pse_port_name
					? String(row.pse_port_name)
					: ('CDM4 Band' + toNum(row.wdma_band, 0) + (row.wdma_wcid != null ? (' WCID ' + row.wdma_wcid) : '') + ' (Wi-Fi WFO)');
			} else {
				var hasNbqTag = /NBQ\d|T-CONT\d/i.test(portName);
				var hasDevTag = !!(row.egress_dev && portName.indexOf(String(row.egress_dev)) !== -1);
				if (portName && (row.dir === 'up' || row.dir === 'down')) {
					if (hasNbqTag) {
						egressSub = hasDevTag || !row.egress_dev ? portName : (portName + ' (' + row.egress_dev + ')');
					} else {
						var extra = [portName];
						if (row.nbq != null) extra.push('NBQ' + row.nbq);
						if (row.egress_dev && !hasDevTag) extra.push(String(row.egress_dev));
						egressSub = extra.join(' · ');
					}
				} else {
					var otherParts = [];
					if (row.nbq != null && !hasNbqTag) otherParts.push('NBQ' + row.nbq);
					if (row.egress_dev && !hasDevTag) otherParts.push(String(row.egress_dev));
					egressSub = otherParts.join(' · ');
				}
			}
		} else if (row.egress_dev) {
			egressSub = String(row.egress_dev);
		}

		var qLine = '—';
		var qSub = '';
		if (isBnd && isWfo) {
			qLine = 'CDM4 · WFO';
			qSub = [
				'Band ' + toNum(row.wdma_band, 0),
				row.wdma_wcid != null ? ('WCID ' + row.wdma_wcid) : null,
				row.wdma_bss != null ? ('BSS ' + row.wdma_bss) : null
			].filter(Boolean).join(' · ');
		} else if (isBnd && (row.qdma_id != null || row.channel != null || row.qid != null)) {
			var qMain = [];
			if (row.qdma_id != null) qMain.push('QDMA' + row.qdma_id);
			if (row.channel != null || row.qid != null) {
				qMain.push('Ch' + toNum(row.channel, 0));
				qMain.push('Q' + toNum(row.qid, 0));
			}
			qLine = qMain.join(' · ');
			var qParts = [];
			if (row.dscp != null) qParts.push('DSCP ' + row.dscp);
			if (row.pse_qos) qParts.push('QoS');
			var shaperId = toNum(row.shaper_id, 0);
			if (shaperId > 0 && shaperId < 127)
				qParts.push('Shaper #' + shaperId);
			qSub = qParts.join(' · ');
		}

		var hasAcnt = row.acnt_g0 != null && isFinite(Number(row.acnt_g0));
		var hasFlowHits = toNum(row.packets, 0) > 0 || toNum(row.bytes, 0) > 0;
		var acntCellKids = [];
		var acntTip = null;
		if (isBnd && isWfo) {
			acntCellKids.push(E('span', { 'class': 'ah-off-tag is-accent' }, ['WFO / WTBL']));
			acntTip = _('CDM4 bypasses QDMA ACNT');
		} else if (hasAcnt) {
			var acntDirBadge = null;
			if (row.acnt_dir === 'up')
				acntDirBadge = E('span', { 'class': 'ah-off-tag is-accent' }, ['↑']);
			else if (row.acnt_dir === 'down')
				acntDirBadge = E('span', { 'class': 'ah-off-tag is-ok' }, ['↓']);
			var acntLbl = formatAcntLabel(row.acnt_label);
			var g0Txt = 'G0#' + row.acnt_g0 + (acntLbl ? (' · ' + acntLbl) : '');
			acntCellKids.push(E('div', { 'class': 'ah-off-acnt-top' }, [
				acntDirBadge,
				E('span', { 'class': 'ah-mono' }, [g0Txt])
			].filter(Boolean)));
			if (row.acnt_bytes != null || row.acnt_pkts != null) {
				acntCellKids.push(E('span', { 'class': 'ah-off-sub-muted ah-mono' }, [
					formatBytes(row.acnt_bytes) + ' · ' + fmtCompactNum(row.acnt_pkts) + ' pkts'
				]));
			}
			acntTip = 'ACNT_G0 #' + row.acnt_g0 +
				(row.acnt_grp != null ? (' · ' + _('Group %d').format(toNum(row.acnt_grp, 0))) : '') +
				(acntLbl ? (' · ' + acntLbl) : '');
		}
		if (hasFlowHits) {
			acntCellKids.push(E('span', { 'class': 'ah-off-sub-muted ah-mono' }, [
				formatBytes(row.bytes) + ' · ' + fmtCompactNum(row.packets) + ' ' + _('flow pkts')
			]));
		}
		var acntContent = acntCellKids.length
			? E('div', { 'class': 'ah-off-acnt-cell', title: acntTip }, acntCellKids)
			: '—';

		return E('tr', {}, [
			E('td', {}, [
				E('div', { 'class': 'ah-off-cell-stack' }, [
					E('div', { 'class': 'ah-off-cell-badges' }, [stateTag, tierTag].filter(Boolean)),
					slotEl
				])
			]),
			E('td', {}, [
				E('div', { 'class': 'ah-off-cell-stack' }, [
					E('span', {}, [typeLine]),
					encapTags.length ? E('div', { 'class': 'ah-off-cell-badges' }, encapTags) : null
				].filter(Boolean))
			]),
			E('td', {}, [
				E('div', { 'class': 'ah-off-cell-stack' }, [
					E('span', {}, [dirLabel]),
					egressSub ? E('span', { 'class': 'ah-off-sub-muted ah-mono' }, [egressSub]) : null
				].filter(Boolean))
			]),
			E('td', {}, [
				E('div', { 'class': 'ah-off-cell-stack' }, [
					E('span', { 'class': 'ah-off-tuple' }, [row.orig || '—']),
					(row.nat && row.new_tuple)
						? E('span', { 'class': 'ah-off-tuple-nat' }, ['→ ' + row.new_tuple])
						: null
				].filter(Boolean))
			]),
			E('td', {}, [
				E('div', { 'class': 'ah-off-cell-stack' }, [
					E('span', {}, [qLine]),
					qSub ? E('span', { 'class': 'ah-off-sub-muted' }, [qSub]) : null
				].filter(Boolean))
			]),
			E('td', { 'class': 'is-num' }, [acntContent])
		]);
	});

	var fnSram = (data.sram_capacity != null && toNum(data.sram_capacity, 0) > 0) ? toNum(data.sram_capacity, 0) : lastContext.sramCap;
	var fnDram = (data.dram_capacity != null && toNum(data.dram_capacity, 0) >= 0) ? toNum(data.dram_capacity, 0) : lastContext.dramCap;
	var fnTotal = (data.total_capacity != null && toNum(data.total_capacity, 0) > 0) ? toNum(data.total_capacity, 0) : (fnSram + fnDram);
	var footParts = [
		_('AN7581 Dual-PPE (PPE1 %s + PPE2 %s SRAM + %s DRAM, %s total) offloads BND entries at line rate with zero CPU overhead. Group and host traffic is metered by QDMA0/1 64-bit ACNT_G0/G2 hardware counters without closed NPU flow-stats relay; UNB entries are hardware learning candidates.').format(fmtCapK(fnSram / 2), fmtCapK(fnSram / 2), fmtCapK(fnDram), fmtInt(fnTotal))
	];
	if (data.truncated)
		footParts.push(_('Showing first %d of %d matching entries (BND %d · UNB %d). Narrow with protocol or text filters.').format(entries.length, matched, bindCnt, unbCnt));

	dom.content(bodyHost, [
		E('div', { 'class': 'ah-off-table-wrap' }, [
			E('table', { 'class': 'ah-off-table' }, [
				E('thead', {}, [
					E('tr', {}, [
						E('th', {}, [_('State / Engine')]),
						E('th', {}, [_('Type / Encap')]),
						E('th', {}, [_('Direction / Egress')]),
						E('th', {}, [_('5-Tuple (Orig → NAT)')]),
						E('th', {}, [_('QDMA Queue / DSCP')]),
						E('th', { 'class': 'is-num' }, [_('QDMA HW Accounting')])
					])
				]),
				E('tbody', {}, tbodyRows)
			])
		]),
		E('p', { 'class': 'ah-off-footnote' }, [footParts.join(' ')])
	]);
}

function fetchFlows() {
	var mySeq = ++flowUiState.reqSeq;
	flowUiState.loading = true;
	flowUiState.error = null;
	renderFlowTableContent();

	return Promise.resolve().then(function () {
		return callPpeFlows(flowUiState.mode, FLOW_LIMIT, flowUiState.filter, flowUiState.proto);
	}).then(function (res) {
		if (mySeq !== flowUiState.reqSeq)
			return;
		flowUiState.loading = false;
		flowUiState.data = res || { ok: false };
		flowUiState.error = null;
		renderFlowTableContent();
	}, function (err) {
		if (mySeq !== flowUiState.reqSeq)
			return;
		flowUiState.loading = false;
		flowUiState.error = (err && err.message) ? err.message : _('RPC request failed');
		renderFlowTableContent();
	});
}

function ensureInspector() {
	if (inspectorRefs)
		return inspectorRefs;

	var summaryText = E('span', {}, [inspectorSummaryText(lastContext.bindTotal, lastContext.allTotal)]);
	var summaryEl = E('summary', { 'class': 'ah-off-details-summary' }, [
		E('span', { 'class': 'ah-off-details-chev' }, [ahui.icon('chevron-right', 14)]),
		summaryText
	]);

	var bindBtn = E('button', {
		type: 'button',
		'class': 'ah-off-seg-btn' + (flowUiState.mode === 'bind' ? ' is-active' : ''),
		click: function () {
			if (flowUiState.mode === 'bind') return;
			flowUiState.mode = 'bind';
			fetchFlows();
		}
	}, [_('Bound Only (BND)')]);

	var allBtn = E('button', {
		type: 'button',
		'class': 'ah-off-seg-btn' + (flowUiState.mode === 'all' ? ' is-active' : ''),
		click: function () {
			if (flowUiState.mode === 'all') return;
			flowUiState.mode = 'all';
			fetchFlows();
		}
	}, [_('All Entries (BND+UNB)')]);

	var protoSel = E('select', {
		'class': 'ah-off-select',
		'aria-label': _('Protocol filter'),
		change: function () {
			flowUiState.proto = protoSel.value || 'all';
			fetchFlows();
		}
	}, PROTO_OPTIONS.map(function (o) {
		return E('option', {
			value: o.id,
			selected: o.id === flowUiState.proto ? 'selected' : null
		}, [o.label]);
	}));

	var searchInput = E('input', {
		type: 'text',
		'class': 'ah-off-search',
		placeholder: _('Filter IP, port, slot…'),
		value: flowUiState.filter,
		input: function () {
			flowUiState.filter = searchInput.value.trim();
			if (flowUiState.searchTimer)
				clearTimeout(flowUiState.searchTimer);
			flowUiState.searchTimer = setTimeout(function () {
				flowUiState.searchTimer = null;
				if (flowUiState.open)
					fetchFlows();
			}, 280);
		}
	});

	var refreshBtn = ahui.button(_('Refresh Flows'), {
		icon: 'refresh',
		small: true,
		onClick: function () { fetchFlows(); }
	});

	var countEl = E('span', { 'class': 'ah-off-count' }, ['']);
	var bodyHost = E('div', { 'class': 'ah-stack', style: 'gap:8px' }, []);

	var detailsEl = E('details', {
		'class': 'ah-off-details',
		open: flowUiState.open ? 'open' : null,
		toggle: function () {
			flowUiState.open = !!detailsEl.open;
			if (flowUiState.open && !flowUiState.data && !flowUiState.loading)
				fetchFlows();
		}
	}, [
		summaryEl,
		E('div', { 'class': 'ah-off-inspector-body' }, [
			E('div', { 'class': 'ah-off-toolbar' }, [
				E('div', { 'class': 'ah-off-toolbar-group' }, [
					E('div', { 'class': 'ah-off-seg', role: 'group' }, [bindBtn, allBtn]),
					protoSel,
					searchInput
				]),
				E('div', { 'class': 'ah-off-toolbar-group' }, [
					countEl,
					refreshBtn
				])
			]),
			bodyHost
		])
	]);

	inspectorRefs = {
		root: detailsEl,
		summaryText: summaryText,
		bindBtn: bindBtn,
		allBtn: allBtn,
		protoSel: protoSel,
		searchInput: searchInput,
		refreshBtn: refreshBtn,
		countEl: countEl,
		bodyHost: bodyHost
	};

	renderFlowTableContent();
	return inspectorRefs;
}

function buildContext(ov, opt) {
	ov = ov || {};
	var st = (opt && opt.state && opt.state.ok && opt.state.data)
		? opt.state.data
		: (ov.state && ov.state.ok && ov.state.data ? ov.state.data : null);
	var bosa = (opt && opt.bosa && opt.bosa.ok && opt.bosa.data) ? opt.bosa.data : null;
	var ppe = (ov.ppe && ov.ppe.ok && ov.ppe.data) ? ov.ppe.data : null;
	var caps = (ov.caps && ov.caps.ok && ov.caps.data) ? ov.caps.data : null;
	var pp = ov.ppe_paths || null;
	var fe = ov.fe_status || null;
	var ifc = ov.ifc_summary || null;
	var qdmaAcnt = ov.qdma_acnt || null;
	var eip93 = ov.eip93 || null;
	var npuDetail = ov.npu_detail || null;
	var npuSummary = ov.npu_summary || null;

	var swOffload = fwFlag(ov, 'flow_offloading');
	var hwOffload = fwFlag(ov, 'flow_offloading_hw');
	var fullcone = fwFlag(ov, 'fullcone');

	var ppeAvail = pp ? (pp.available !== false) : !!ppe;
	var bindTotal = pp ? toNum(pp.bind_total, 0) : (ppe ? toNum(ppe.entries, 0) : 0);
	var allTotal = pp ? toNum(pp.all_total, bindTotal) : (ppe ? toNum(ppe.total_entries, bindTotal) : 0);
	var sramBound = pp ? toNum(pp.sram_bound, 0) : (ppe ? toNum(ppe.sram_entries, 0) : 0);
	var dramBound = pp ? toNum(pp.dram_bound, 0) : (ppe ? toNum(ppe.dram_entries, 0) : 0);
	var wfoBound = pp ? toNum(pp.wfo_bound, 0) : 0;
	var ppe1SramBound = (pp && pp.ppe1_sram_bound != null && isFinite(Number(pp.ppe1_sram_bound)))
		? toNum(pp.ppe1_sram_bound, 0) : null;
	var ppe2SramBound = (pp && pp.ppe2_sram_bound != null && isFinite(Number(pp.ppe2_sram_bound)))
		? toNum(pp.ppe2_sram_bound, 0) : null;
	var isDualPpe = (ppe && typeof ppe.ppe2_present === 'boolean')
		? ppe.ppe2_present
		: ((caps && typeof caps.ppe2 === 'boolean') ? caps.ppe2 : true);
	var sramCap = (pp && toNum(pp.sram_capacity, 0) > 0)
		? toNum(pp.sram_capacity, 0)
		: ((ppe && toNum(ppe.sram_entries, 0) > 0) ? toNum(ppe.sram_entries, 0) : (isDualPpe ? 16384 : 8192));
	var ppe1Cap = (pp && toNum(pp.ppe1_sram_capacity, 0) > 0)
		? toNum(pp.ppe1_sram_capacity, 0)
		: (sramCap >= 16384 ? 8192 : sramCap);
	var ppe2Cap = (pp && pp.ppe2_sram_capacity != null && toNum(pp.ppe2_sram_capacity, 0) >= 0)
		? toNum(pp.ppe2_sram_capacity, 0)
		: (sramCap >= 16384 ? (sramCap - 8192) : 0);
	var dramCap = (pp && pp.dram_capacity != null && toNum(pp.dram_capacity, 0) >= 0)
		? toNum(pp.dram_capacity, 0)
		: ((ppe && ppe.dram_entries != null && toNum(ppe.dram_entries, 0) >= 0) ? toNum(ppe.dram_entries, 0) : 16384);
	var totalCap = (pp && toNum(pp.total_capacity, 0) > 0)
		? toNum(pp.total_capacity, 0)
		: ((ppe && toNum(ppe.total_entries, 0) > 0) ? toNum(ppe.total_entries, 0) : (sramCap + dramCap));
	var controlMode = (pp && pp.control_mode === 'npu_assisted') ? 'npu_assisted' : 'cpu_standalone';

	var hartCount = (caps && isNum(caps.harts)) ? caps.harts : 0;
	var npuReady = !!(npuDetail && npuDetail.ok && (npuDetail.ready !== false) && toNum(npuDetail.online, 0) > 0);
	var hwReady = swOffload && hwOffload && ppeAvail;

	return {
		ov: ov,
		st: st,
		bosa: bosa,
		ppe: ppe,
		pp: pp,
		fe: fe,
		ifc: ifc,
		qdmaAcnt: qdmaAcnt,
		eip93: eip93,
		npuDetail: npuDetail,
		npuSummary: npuSummary,
		hartCount: hartCount,
		npuReady: npuReady,
		swOffload: swOffload,
		hwOffload: hwOffload,
		fullcone: fullcone,
		ppeAvail: ppeAvail,
		hwReady: hwReady,
		bindTotal: bindTotal,
		allTotal: allTotal,
		sramBound: sramBound,
		dramBound: dramBound,
		wfoBound: wfoBound,
		ppe1SramBound: ppe1SramBound,
		ppe2SramBound: ppe2SramBound,
		isDualPpe: isDualPpe,
		sramCap: sramCap,
		ppe1Cap: ppe1Cap,
		ppe2Cap: ppe2Cap,
		dramCap: dramCap,
		totalCap: totalCap,
		controlMode: controlMode,
		rates: sampleRates(ov)
	};
}

function statusPillFor(ctx) {
	if (!ctx.swOffload)
		return ahui.pill(_('HW Offload Off'), '');
	if (!ctx.hwOffload)
		return ahui.pill(_('SW Flowtable Only'), 'warn');
	if (!ctx.ppeAvail)
		return ahui.pill(_('Unavailable'), 'err');
	if (ctx.npuReady)
		return ahui.pill(_('Dual-PPE + OpenNPU'), 'ok');
	return ahui.pill(_('Dual-PPE Active'), 'ok');
}

function renderOffloadCard(ov, opt) {
	ensureStyle();
	var ctx = buildContext(ov, opt);
	lastContext = {
		bindTotal: ctx.bindTotal,
		allTotal: ctx.allTotal,
		ppeAvail: ctx.ppeAvail,
		sramCap: ctx.sramCap,
		dramCap: ctx.dramCap,
		totalCap: ctx.totalCap,
		activeWan: (ctx.ov && ctx.ov.active_wan) || null
	};

	var pillNode = statusPillFor(ctx);
	var diagramNode = buildDiagram(ctx);
	var factsNode = buildFacts(ctx);
	var noteNode = (!ctx.swOffload && ctx.hwOffload)
		? ahui.notice(_('Hardware offloading requires software flow offloading to be enabled in Firewall settings.'), 'warn')
		: null;

	var insp = ensureInspector();
	insp.summaryText.textContent = inspectorSummaryText(ctx.bindTotal, ctx.allTotal);

	if (!mountedCard) {
		var pillHost = E('span', {}, [pillNode]);
		var liveHost = E('div', { 'class': 'ah-off' }, [diagramNode, factsNode, noteNode].filter(Boolean));
		var cardBody = E('div', { 'class': 'ah-off' }, [liveHost, insp.root]);
		var cardEl = ahui.card(_('Hardware Acceleration & Offload'), cardBody, {
			icon: 'cpu',
			badge: pillHost,
			actions: [
				navLink(_('Hardware Acceleration'), 'admin/network/airoha_accel/offload', 'zap'),
				navLink(_('Optical Diagnostics'), 'admin/onu/diagnostics', 'eye'),
				navLink(_('Traffic Audit'), 'admin/network/airoha_qos/audit', 'activity'),
				navLink(_('OpenNPU'), 'admin/network/airoha_accel/npu', 'cpu'),
				navLink(_('Firewall'), 'admin/network/firewall', 'shield')
			]
		});
		mountedCard = {
			card: cardEl,
			pillHost: pillHost,
			liveHost: liveHost
		};
		return cardEl;
	}

	dom.content(mountedCard.pillHost, [pillNode]);
	dom.content(mountedCard.liveHost, [diagramNode, factsNode, noteNode].filter(Boolean));
	return mountedCard.card;
}

function resetState() {
	if (flowUiState.searchTimer) {
		clearTimeout(flowUiState.searchTimer);
		flowUiState.searchTimer = null;
	}
	flowUiState.reqSeq++;
	flowUiState.loading = false;
	rateSample = null;
	mountedCard = null;
	inspectorRefs = null;
}

return baseclass.extend({
	ensureStyle: ensureStyle,
	renderOffloadCard: renderOffloadCard,
	resetState: resetState
});
