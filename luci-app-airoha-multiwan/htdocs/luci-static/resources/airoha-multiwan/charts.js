// SPDX-License-Identifier: GPL-2.0-or-later
'use strict';
'require baseclass';

var SVG_NS = 'http://www.w3.org/2000/svg';

var WAN_PALETTE = [
	'var(--v-chart-1, #5e72e4)',
	'var(--v-chart-2, #2dce89)',
	'var(--v-chart-3, #fb6340)',
	'var(--v-chart-4, #11cdef)',
	'var(--v-chart-5, #8965e0)',
	'var(--v-chart-6, #f5365c)',
	'var(--v-ok, #2bffc6)',
	'var(--v-warn, #f5b84a)'
];

function svgEl(tag, attrs, children) {
	var el = document.createElementNS(SVG_NS, tag);
	if (attrs) {
		Object.keys(attrs).forEach(function(k) {
			if (attrs[k] !== null && attrs[k] !== undefined)
				el.setAttribute(k, String(attrs[k]));
		});
	}
	if (Array.isArray(children)) {
		children.forEach(function(ch) {
			if (ch !== null && ch !== undefined)
				el.appendChild(typeof ch === 'string' ? document.createTextNode(ch) : ch);
		});
	} else if (typeof children === 'string') {
		el.appendChild(document.createTextNode(children));
	}
	return el;
}

function wanColor(idx) {
	return WAN_PALETTE[idx % WAN_PALETTE.length];
}

function fmtRateShort(bps) {
	var v = Math.max(0, Number(bps) || 0);
	if (v >= 1e9)
		return (v / 1e9).toFixed(2) + ' Gbps';
	if (v >= 1e6)
		return (v / 1e6).toFixed(1) + ' Mbps';
	if (v >= 1e3)
		return (v / 1e3).toFixed(0) + ' Kbps';
	return Math.round(v) + ' bps';
}

function fmtTimeShort(ts) {
	var t = Number(ts) || 0;
	if (!t)
		return '';
	var d = new Date(t * 1000);
	var pad = function(n) { return n < 10 ? ('0' + n) : String(n); };
	return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
}

/**
 * Render an interactive multi-series SVG area/line chart for WAN RX/TX/Total bps or RTT ms.
 */
function renderTimeSeriesChart(history, wanList, metric, opts) {
	var o = opts || {};
	var W = 1000, H = 184;
	var padT = 10, padB = 10;
	var plotW = W;
	var plotH = H - padT - padB;
	var isRtt = (metric === 'rtt');
	var samples = Array.isArray(history) ? history : [];

	var wrap = E('div', { 'class': 'mw-chart-canvas-wrap' });
	if (samples.length < 2 || !wanList || !wanList.length) {
		wrap.appendChild(E('div', { 'class': 'mw-empty', 'style': 'padding:44px 12px' },
			_('Collecting live 2-second samples... Chart populates automatically once Multi-WAN traffic flows.')));
		return wrap;
	}

	function sampleVal(s, wid) {
		var w = (s && s.wans && s.wans[wid]) || null;
		if (!w)
			return isRtt ? null : 0;
		if (metric === 'rx')
			return Number(w.rx_bps) || 0;
		if (metric === 'tx')
			return Number(w.tx_bps) || 0;
		if (metric === 'total')
			return (Number(w.rx_bps) || 0) + (Number(w.tx_bps) || 0);
		return (w.latency_ms != null) ? Number(w.latency_ms) : null;
	}

	function aggVal(s) {
		if (isRtt)
			return null;
		if (metric === 'rx')
			return Number(s.total_rx_bps) || 0;
		if (metric === 'tx')
			return Number(s.total_tx_bps) || 0;
		return (Number(s.total_rx_bps) || 0) + (Number(s.total_tx_bps) || 0);
	}

	var maxY = isRtt ? 20 : 1000000;
	samples.forEach(function(s) {
		wanList.forEach(function(w) {
			var v = sampleVal(s, w.id);
			if (v != null && v > maxY)
				maxY = v;
		});
		var av = aggVal(s);
		if (av != null && av > maxY)
			maxY = av;
	});
	if (o.thresholdBps && !isRtt && o.thresholdBps > maxY)
		maxY = o.thresholdBps;
	maxY = maxY * 1.15;

	var n = samples.length;
	var xAt = function(i) { return (i / Math.max(1, n - 1)) * plotW; };
	var yAt = function(v) {
		var clamped = Math.max(0, Math.min(maxY, Number(v) || 0));
		return padT + plotH - (clamped / maxY) * plotH;
	};

	var defs = svgEl('defs');
	wanList.forEach(function(w, idx) {
		var col = wanColor(idx);
		var grad = svgEl('linearGradient', {
			id: 'mw-grad-' + idx + '-' + metric,
			x1: '0%', y1: '0%', x2: '0%', y2: '100%'
		}, [
			svgEl('stop', { offset: '0%', 'stop-color': col, 'stop-opacity': '0.28' }),
			svgEl('stop', { offset: '100%', 'stop-color': col, 'stop-opacity': '0.02' })
		]);
		defs.appendChild(grad);
	});

	var svg = svgEl('svg', {
		viewBox: '0 0 ' + W + ' ' + H,
		'class': 'mw-svg-chart',
		preserveAspectRatio: 'none'
	}, [ defs ]);

	/* Horizontal gridlines (non-scaling) + crisp HTML Y labels */
	var yAxisEl = E('div', { 'class': 'mw-chart-yaxis' });
	var gridSteps = 4;
	for (var gi = 0; gi <= gridSteps; gi++) {
		var gv = (maxY * gi) / gridSteps;
		var gy = yAt(gv);
		svg.appendChild(svgEl('line', {
			x1: 0, y1: gy.toFixed(1), x2: W, y2: gy.toFixed(1),
			'class': 'mw-svg-grid',
			'vector-effect': 'non-scaling-stroke'
		}));
		var lbl = isRtt ? (gv.toFixed(0) + ' ms') : fmtRateShort(gv);
		yAxisEl.appendChild(E('span', {
			'class': 'mw-chart-y-lbl',
			style: 'top:' + ((gy / H) * 100).toFixed(2) + '%'
		}, lbl));
	}

	/* Optional overflow threshold horizontal line + crisp HTML label */
	var threshLabelEl = null;
	if (o.thresholdBps && !isRtt) {
		var ty = yAt(o.thresholdBps);
		svg.appendChild(svgEl('line', {
			x1: 0, y1: ty.toFixed(1), x2: W, y2: ty.toFixed(1),
			stroke: 'var(--mw-danger)', 'stroke-width': '1.2', 'stroke-dasharray': '5,4',
			'vector-effect': 'non-scaling-stroke'
		}));
		threshLabelEl = E('span', {
			'class': 'mw-chart-thresh-lbl',
			style: 'top:' + ((ty / H) * 100).toFixed(2) + '%'
		}, _('Overflow Threshold'));
	}

	/* Per-WAN area + polyline */
	wanList.forEach(function(w, idx) {
		var col = wanColor(idx);
		var pts = [];
		var seg = [];
		for (var i = 0; i < n; i++) {
			var v = sampleVal(samples[i], w.id);
			if (v == null) {
				if (seg.length) {
					pts.push(seg);
					seg = [];
				}
				continue;
			}
			seg.push([xAt(i), yAt(v)]);
		}
		if (seg.length)
			pts.push(seg);

		pts.forEach(function(chunk) {
			if (chunk.length < 2)
				return;
			var lineD = chunk.map(function(p, k) {
				return (k === 0 ? 'M' : 'L') + p[0].toFixed(1) + ',' + p[1].toFixed(1);
			}).join(' ');
			if (!isRtt) {
				var baseY = (padT + plotH).toFixed(1);
				var areaD = lineD + ' L' + chunk[chunk.length - 1][0].toFixed(1) + ',' + baseY +
					' L' + chunk[0][0].toFixed(1) + ',' + baseY + ' Z';
				svg.appendChild(svgEl('path', {
					d: areaD,
					fill: 'url(#mw-grad-' + idx + '-' + metric + ')'
				}));
			}
			svg.appendChild(svgEl('path', {
				d: lineD,
				fill: 'none',
				stroke: col,
				'stroke-width': '2',
				'stroke-linejoin': 'round',
				'stroke-linecap': 'round',
				'vector-effect': 'non-scaling-stroke'
			}));
		});
	});

	/* Aggregate dashed line when >= 2 WANs */
	if (!isRtt && wanList.length >= 2) {
		var aggD = samples.map(function(s, i) {
			return (i === 0 ? 'M' : 'L') + xAt(i).toFixed(1) + ',' + yAt(aggVal(s)).toFixed(1);
		}).join(' ');
		svg.appendChild(svgEl('path', {
			d: aggD,
			fill: 'none',
			stroke: 'var(--mw-text)',
			'stroke-opacity': '0.55',
			'stroke-width': '1.4',
			'stroke-dasharray': '4,3',
			'vector-effect': 'non-scaling-stroke'
		}));
	}

	/* Interactive hover crosshair + tooltip */
	var crossLine = svgEl('line', {
		x1: 0, y1: padT, x2: 0, y2: padT + plotH,
		stroke: 'var(--mw-muted)', 'stroke-width': '1', 'stroke-dasharray': '3,3',
		'vector-effect': 'non-scaling-stroke',
		style: 'display:none'
	});
	svg.appendChild(crossLine);

	var tooltip = E('div', { 'class': 'mw-chart-tooltip', 'style': 'display:none' });

	var overlay = svgEl('rect', {
		x: 0, y: padT, width: plotW, height: plotH,
		fill: 'transparent', style: 'cursor:crosshair'
	});
	overlay.addEventListener('mousemove', function(ev) {
		var rect = svg.getBoundingClientRect();
		if (!rect.width)
			return;
		var frac = Math.max(0, Math.min(1, (ev.clientX - rect.left) / rect.width));
		var idx = Math.round(frac * (n - 1));
		var s = samples[idx];
		var cx = xAt(idx);
		crossLine.setAttribute('x1', cx.toFixed(1));
		crossLine.setAttribute('x2', cx.toFixed(1));
		crossLine.style.display = '';

		var rows = [ E('div', { 'class': 'mw-tt-time' }, fmtTimeShort(s.ts)) ];
		if (!isRtt && wanList.length >= 2) {
			rows.push(E('div', { 'class': 'mw-tt-row' }, [
				E('span', {}, _('Aggregate')),
				E('strong', { 'class': 'mw-mono' }, fmtRateShort(aggVal(s)))
			]));
		}
		wanList.forEach(function(w, wi) {
			var v = sampleVal(s, w.id);
			rows.push(E('div', { 'class': 'mw-tt-row' }, [
				E('span', {}, [
					E('span', { 'class': 'mw-pill-dot', 'style': 'background:' + wanColor(wi) }),
					w.name || w.id
				]),
				E('strong', { 'class': 'mw-mono' }, isRtt ? (v != null ? (v + ' ms') : '-') : fmtRateShort(v))
			]));
		});
		tooltip.innerHTML = '';
		rows.forEach(function(r) { tooltip.appendChild(r); });
		tooltip.style.display = '';
		var leftPct = Math.max(4, Math.min(72, (cx / W) * 100));
		tooltip.style.left = leftPct + '%';
	});
	overlay.addEventListener('mouseleave', function() {
		crossLine.style.display = 'none';
		tooltip.style.display = 'none';
	});
	svg.appendChild(overlay);

	/* Crisp HTML X-axis timestamps (start, mid, end) */
	var xIdxs = [0, Math.floor((n - 1) / 2), n - 1];
	var xAxisEl = E('div', { 'class': 'mw-chart-xaxis' }, xIdxs.map(function(xi) {
		return E('span', {}, fmtTimeShort(samples[xi].ts));
	}));

	var plotBox = E('div', { 'class': 'mw-chart-plot' }, [
		svg,
		threshLabelEl,
		tooltip
	].filter(Boolean));

	/* Legend */
	var legendItems = wanList.map(function(w, wi) {
		return E('span', { 'class': 'mw-legend-item' }, [
			E('span', { 'class': 'mw-pill-dot', 'style': 'background:' + wanColor(wi) }),
			w.name || w.id
		]);
	});
	if (!isRtt && wanList.length >= 2) {
		legendItems.push(E('span', { 'class': 'mw-legend-item' }, [
			E('span', { 'class': 'mw-legend-dash' }),
			_('Aggregate Total')
		]));
	}

	wrap.appendChild(E('div', { 'class': 'mw-chart-grid' }, [
		yAxisEl,
		plotBox,
		E('div', {}),
		xAxisEl
	]));
	wrap.appendChild(E('div', { 'class': 'mw-chart-legend' }, legendItems));
	return wrap;
}

/**
 * Render an SVG donut chart showing live per-WAN traffic share.
 */
function renderDonutChart(segments, centerTitle, centerSub) {
	var size = 152, cx = 76, cy = 76, r = 56, sw = 18;
	var circ = 2 * Math.PI * r;
	var total = 0;
	(segments || []).forEach(function(s) { total += Math.max(0, Number(s.value) || 0); });

	var svg = svgEl('svg', {
		viewBox: '0 0 ' + size + ' ' + size,
		'class': 'mw-svg-donut'
	});

	/* Base track */
	svg.appendChild(svgEl('circle', {
		cx: cx, cy: cy, r: r,
		fill: 'none',
		stroke: 'var(--mw-inset)',
		'stroke-width': sw
	}));

	if (total > 0) {
		var offset = 0;
		segments.forEach(function(seg, idx) {
			var v = Math.max(0, Number(seg.value) || 0);
			if (v <= 0)
				return;
			var frac = v / total;
			var len = frac * circ;
			svg.appendChild(svgEl('circle', {
				cx: cx, cy: cy, r: r,
				fill: 'none',
				stroke: seg.color || wanColor(idx),
				'stroke-width': sw,
				'stroke-dasharray': len.toFixed(2) + ' ' + circ.toFixed(2),
				'stroke-dashoffset': (-offset).toFixed(2),
				transform: 'rotate(-90 ' + cx + ' ' + cy + ')'
			}));
			offset += len;
		});
	}

	svg.appendChild(svgEl('text', {
		x: cx, y: cy - 2,
		'text-anchor': 'middle',
		'class': 'mw-donut-main'
	}, centerTitle || '0 bps'));
	svg.appendChild(svgEl('text', {
		x: cx, y: cy + 16,
		'text-anchor': 'middle',
		'class': 'mw-donut-sub'
	}, centerSub || _('Total Rate')));

	return svg;
}

/**
 * Render a 3-column interactive SVG traffic steering pipeline:
 * [Traffic Sources] ---> [Policy Pools & Smart Session Persistence] ---> [Egress WANs]
 */
function renderFlowPipeline(model, vpState) {
	var st = vpState || {};
	if (!st._widget) {
		var shell = E('div', { 'class': 'mw-topo-shell' });
		var stage = E('div', { 'class': 'mw-topo-stage' });
		var svg = svgEl('svg', { 'class': 'mw-topo-svg' });
		var vpGroup = svgEl('g');
		svg.appendChild(vpGroup);

		var zoomLabel = E('span', { 'class': 'mw-topo-zoom-val' }, '100%');
		var fullBtn;
		var curBounds = { w: 760, h: 120 };
		var dragging = false;
		var dragX = 0, dragY = 0, panStartX = 0, panStartY = 0;

		if (st.zoom == null) st.zoom = 1;
		if (st.panX == null) st.panX = 0;
		if (st.panY == null) st.panY = 0;
		if (st.fullscreen == null) st.fullscreen = false;

		function applyTransform() {
			vpGroup.setAttribute('transform',
				'translate(' + st.panX.toFixed(1) + ',' + st.panY.toFixed(1) + ') scale(' + st.zoom.toFixed(3) + ')');
			zoomLabel.textContent = Math.round(st.zoom * 100) + '%';
		}

		function fitView(forceScale) {
			var rect = stage.getBoundingClientRect();
			var sw = rect.width || 780;
			var sh = rect.height || 230;
			var bw = Math.max(260, curBounds.w);
			var bh = Math.max(68, curBounds.h);
			var padX = 28, padY = 24;
			var z;
			if (forceScale != null) {
				z = forceScale;
			} else {
				z = Math.min(1.08, Math.max(0.45, Math.min((sw - padX * 2) / bw, (sh - padY * 2) / bh)));
			}
			st.zoom = z;
			st.panX = (sw - bw * z) / 2;
			st.panY = (sh - bh * z) / 2;
			applyTransform();
		}

		function zoomBy(factor) {
			var rect = stage.getBoundingClientRect();
			var cx = (rect.width || 780) / 2;
			var cy = (rect.height || 230) / 2;
			var nextZ = Math.min(2.4, Math.max(0.45, st.zoom * factor));
			st.panX = cx - (cx - st.panX) * (nextZ / st.zoom);
			st.panY = cy - (cy - st.panY) * (nextZ / st.zoom);
			st.zoom = nextZ;
			applyTransform();
		}

		function setFullscreen(on) {
			st.fullscreen = !!on;
			if (st.fullscreen) shell.classList.add('is-fullscreen');
			else shell.classList.remove('is-fullscreen');
			if (fullBtn) fullBtn.textContent = st.fullscreen ? _('Exit Fullscreen') : _('Fullscreen');
			if (window.requestAnimationFrame) {
				window.requestAnimationFrame(function() { fitView(); });
			}
		}

		stage.addEventListener('pointerdown', function(ev) {
			if (ev.target && ev.target.closest && ev.target.closest('.mw-topo-tools'))
				return;
			dragging = true;
			st.dragging = true;
			dragX = ev.clientX;
			dragY = ev.clientY;
			panStartX = st.panX;
			panStartY = st.panY;
			stage.classList.add('is-panning');
			if (stage.setPointerCapture) {
				try { stage.setPointerCapture(ev.pointerId); } catch (e) {}
			}
		});
		stage.addEventListener('pointermove', function(ev) {
			if (!dragging) return;
			st.panX = panStartX + (ev.clientX - dragX);
			st.panY = panStartY + (ev.clientY - dragY);
			applyTransform();
		});
		function stopDrag() {
			if (!dragging) return;
			dragging = false;
			st.dragging = false;
			stage.classList.remove('is-panning');
		}
		stage.addEventListener('pointerup', stopDrag);
		stage.addEventListener('pointercancel', stopDrag);
		stage.addEventListener('dblclick', function(ev) {
			if (ev.target && ev.target.closest && ev.target.closest('.mw-topo-tools'))
				return;
			fitView();
		});
		stage.addEventListener('wheel', function(ev) {
			ev.preventDefault();
			var rect = stage.getBoundingClientRect();
			var mx = ev.clientX - rect.left;
			var my = ev.clientY - rect.top;
			var factor = ev.deltaY < 0 ? 1.12 : 0.89;
			var nextZ = Math.min(2.4, Math.max(0.45, st.zoom * factor));
			st.panX = mx - (mx - st.panX) * (nextZ / st.zoom);
			st.panY = my - (my - st.panY) * (nextZ / st.zoom);
			st.zoom = nextZ;
			applyTransform();
		}, { passive: false });

		document.addEventListener('keydown', function(ev) {
			if (ev.key === 'Escape' && st.fullscreen)
				setFullscreen(false);
		});

		fullBtn = E('button', {
			'type': 'button',
			'class': 'mw-topo-btn',
			'click': function() { setFullscreen(!st.fullscreen); }
		}, st.fullscreen ? _('Exit Fullscreen') : _('Fullscreen'));

		var tools = E('div', { 'class': 'mw-topo-tools' }, [
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Zoom Out'), 'click': function() { zoomBy(0.85); } }, '−'),
			zoomLabel,
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Zoom In'), 'click': function() { zoomBy(1.18); } }, '+'),
			E('span', { 'class': 'mw-topo-sep' }),
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'click': function() { fitView(); } }, _('Fit')),
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Reset 1:1'), 'click': function() { fitView(1); } }, '1:1'),
			E('span', { 'class': 'mw-topo-sep' }),
			fullBtn
		]);

		var hint = E('div', { 'class': 'mw-topo-hint' }, _('Drag to pan · Wheel to zoom · Double-click to fit'));

		stage.appendChild(svg);
		stage.appendChild(tools);
		stage.appendChild(hint);
		shell.appendChild(stage);

		st._widget = {
			el: shell,
			update: function(m) {
				var sources = (m && m.sources) || [];
				var pools = (m && m.pools) || [];
				var wans = (m && m.wans) || [];
				var edges = (m && m.edges) || [];

				var rows = Math.max(sources.length, pools.length, wans.length, 1);
				var W = 760;
				var nodeH = 46;
				var gapY = 14;
				var padY = 14;
				var H = Math.max(74, padY * 2 + rows * nodeH + Math.max(0, rows - 1) * gapY);
				curBounds = { w: W, h: H };

				var targetStageH = Math.min(340, Math.max(200, H + 76));
				if (!st.fullscreen)
					stage.style.height = targetStageH + 'px';

				var colX = [16, 276, 536];
				var nodeW = 208;
				function layoutCol(list, x) {
					var totalH = list.length * nodeH + Math.max(0, list.length - 1) * gapY;
					var startY = (H - totalH) / 2;
					var map = {};
					list.forEach(function(item, i) {
						var y = startY + i * (nodeH + gapY);
						map[item.id] = { x: x, y: y, cx: x + nodeW / 2, cy: y + nodeH / 2, item: item };
					});
					return map;
				}

				var srcPos = layoutCol(sources, colX[0]);
				var poolPos = layoutCol(pools, colX[1]);
				var wanPos = layoutCol(wans, colX[2]);
				var allPos = Object.assign({}, srcPos, poolPos, wanPos);

				while (vpGroup.firstChild)
					vpGroup.removeChild(vpGroup.firstChild);

				/* Draw Bézier flow links + subtle animated pulse on active links */
				edges.forEach(function(e) {
					var a = allPos[e.from];
					var b = allPos[e.to];
					if (!a || !b)
						return;
					var x1 = a.x + nodeW;
					var y1 = a.cy;
					var x2 = b.x;
					var y2 = b.cy;
					var mx = (x1 + x2) / 2;
					var d = 'M ' + x1 + ',' + y1 + ' C ' + mx + ',' + y1 + ' ' + mx + ',' + y2 + ' ' + x2 + ',' + y2;
					var width = Math.max(1.5, Math.min(7.5, 1.6 + (Number(e.weight_pct) || 0) * 0.06));
					vpGroup.appendChild(svgEl('path', {
						d: d,
						fill: 'none',
						stroke: e.color || 'var(--mw-accent)',
						'stroke-opacity': e.active ? '0.58' : '0.22',
						'stroke-width': width.toFixed(1),
						'stroke-dasharray': e.dashed ? '5,4' : null
					}));
					if (e.active && !e.dashed) {
						vpGroup.appendChild(svgEl('path', {
							d: d,
							fill: 'none',
							stroke: e.color || 'var(--mw-accent)',
							'stroke-opacity': '0.9',
							'stroke-width': Math.max(1.5, Math.min(3, width * 0.5)).toFixed(1),
							'class': 'mw-topo-flow-dash'
						}));
					}
				});

				function drawNodes(posMap) {
					Object.keys(posMap).forEach(function(k) {
						var p = posMap[k];
						var it = p.item;
						var g = svgEl('g');
						g.appendChild(svgEl('rect', {
							x: p.x, y: p.y, width: nodeW, height: nodeH, rx: 8, ry: 8,
							'class': 'mw-pipe-box' + (it.offline ? ' is-offline' : '')
						}));
						g.appendChild(svgEl('rect', {
							x: p.x, y: p.y, width: 4, height: nodeH, rx: 2, ry: 2,
							fill: it.color || 'var(--mw-accent)'
						}));
						g.appendChild(svgEl('text', {
							x: p.x + 12, y: p.y + 19,
							'class': 'mw-pipe-title'
						}, (it.title || it.id).slice(0, 24)));
						g.appendChild(svgEl('text', {
							x: p.x + 12, y: p.y + 35,
							'class': 'mw-pipe-sub'
						}, (it.sub || '').slice(0, 32)));
						vpGroup.appendChild(g);
					});
				}

				drawNodes(srcPos);
				drawNodes(poolPos);
				drawNodes(wanPos);

				if (!st.hasAutoFit) {
					st.hasAutoFit = true;
					if (window.requestAnimationFrame) {
						window.requestAnimationFrame(function() {
							window.requestAnimationFrame(function() { fitView(); });
						});
					} else {
						fitView();
					}
				} else {
					applyTransform();
				}
			}
		};
	}

	st._widget.update(model);
	return st._widget.el;
}

/**
 * Render an interactive FTTR-style zoomable/draggable 1D-TCN Dilated Causal Convolution Path Graph:
 * X[16x5] -> Causal Conv1d(5->8, k=3, d=1, ReLU) -> Dilated Conv1d(8->8, k=3, d=2, ReLU)
 * -> Global Avg+Max Pool (16-d) -> Linear Head (16->2, Sigmoid) -> 3-Layer CBF Shield -> Weight + Idle L2-SGD.
 */
function renderTcnConvGraph(model, vpState) {
	var st = vpState || {};
	var SEQ_LEN = 16;
	var CH_COLORS = ['var(--v-chart-2, #5e72e4)', 'var(--v-chart-4, #11cdef)', 'var(--v-chart-3, #fb6340)', 'var(--v-chart-5, #8965e0)', 'var(--v-chart-6, #f5365c)'];
	var CH_NAMES = ['RX', 'TX', 'ΔR', 'JT', 'LS'];

	function timeTag(t) {
		var off = (SEQ_LEN - 1) - t;
		return off === 0 ? 't0' : ('t-' + off);
	}

	function simBurstSeq() {
		var seq = [];
		for (var t = 0; t < SEQ_LEN; t++) {
			var ramp = t < 7 ? 0.14 : Math.min(1, 0.18 + (t - 6) * 0.095);
			var spike = t < 10 ? 0.05 : Math.min(0.96, 0.14 + (t - 9) * 0.145);
			var jit = t < 9 ? 0.06 : Math.min(0.84, 0.12 + (t - 8) * 0.105);
			var loss = t >= 13 ? (0.18 + (t - 13) * 0.16) : 0.0;
			seq.push([
				Math.min(1, ramp),
				Math.min(1, ramp * 0.62),
				Math.min(1, spike),
				Math.min(1, jit),
				Math.min(1, loss)
			]);
		}
		return seq;
	}

	function defaultIdleSeq() {
		var seq = [];
		for (var t = 0; t < SEQ_LEN; t++) {
			var wave = 0.08 + 0.04 * Math.sin(t * 0.55);
			seq.push([wave, wave * 0.55, 0.03, 0.03, 0.0]);
		}
		return seq;
	}

	if (!st._widget) {
		var shell = E('div', { 'class': 'mw-topo-shell mw-tcn-shell' });
		var stage = E('div', { 'class': 'mw-topo-stage' });
		var svg = svgEl('svg', { 'class': 'mw-topo-svg' });
		var vpGroup = svgEl('g');
		svg.appendChild(vpGroup);

		var topBar = E('div', { 'class': 'mw-tcn-bar' });
		var focusBadge = E('div', { 'class': 'mw-tcn-focus-badge' });
		var zoomLabel = E('span', { 'class': 'mw-topo-zoom-val' }, '100%');
		var fullBtn;
		var curBounds = { w: 1040, h: 438 };
		var curModel = null;
		var dragging = false;
		var dragX = 0, dragY = 0, panStartX = 0, panStartY = 0;

		if (st.zoom == null) st.zoom = 1;
		if (st.panX == null) st.panX = 0;
		if (st.panY == null) st.panY = 0;
		if (st.fullscreen == null) st.fullscreen = false;
		if (st.focusLayer == null) st.focusLayer = 'h2';
		if (st.focusT == null) st.focusT = SEQ_LEN - 1;
		if (st.simBurst == null) st.simBurst = false;

		function applyTransform() {
			vpGroup.setAttribute('transform',
				'translate(' + st.panX.toFixed(1) + ',' + st.panY.toFixed(1) + ') scale(' + st.zoom.toFixed(3) + ')');
			zoomLabel.textContent = Math.round(st.zoom * 100) + '%';
		}

		function fitView(forceScale) {
			var rect = stage.getBoundingClientRect();
			var sw = rect.width || 960;
			var sh = rect.height || 410;
			var bw = curBounds.w;
			var bh = curBounds.h;
			var padX = 18;
			var padTop = 46;
			var padBot = 32;
			var availW = Math.max(260, sw - padX * 2);
			var availH = Math.max(180, sh - padTop - padBot);
			var z;
			if (forceScale != null) {
				z = forceScale;
			} else {
				z = Math.min(1.12, Math.max(0.42, Math.min(availW / bw, availH / bh)));
			}
			st.zoom = z;
			st.panX = (sw - bw * z) / 2;
			st.panY = padTop + (availH - bh * z) / 2;
			applyTransform();
		}

		function zoomBy(factor) {
			var rect = stage.getBoundingClientRect();
			var cx = (rect.width || 960) / 2;
			var cy = (rect.height || 410) / 2;
			var nextZ = Math.min(2.4, Math.max(0.42, st.zoom * factor));
			st.panX = cx - (cx - st.panX) * (nextZ / st.zoom);
			st.panY = cy - (cy - st.panY) * (nextZ / st.zoom);
			st.zoom = nextZ;
			applyTransform();
		}

		function setFullscreen(on) {
			st.fullscreen = !!on;
			if (st.fullscreen) shell.classList.add('is-fullscreen');
			else shell.classList.remove('is-fullscreen');
			if (fullBtn) fullBtn.textContent = st.fullscreen ? _('Exit Fullscreen') : _('Fullscreen');
			if (window.requestAnimationFrame) {
				window.requestAnimationFrame(function() { fitView(); });
			}
		}

		stage.addEventListener('pointerdown', function(ev) {
			if (ev.target && ev.target.closest &&
				(ev.target.closest('.mw-topo-tools') || ev.target.closest('.mw-tcn-bar') || ev.target.closest('.mw-tcn-node')))
				return;
			dragging = true;
			st.dragging = true;
			dragX = ev.clientX;
			dragY = ev.clientY;
			panStartX = st.panX;
			panStartY = st.panY;
			stage.classList.add('is-panning');
			if (stage.setPointerCapture) {
				try { stage.setPointerCapture(ev.pointerId); } catch (e) {}
			}
		});
		stage.addEventListener('pointermove', function(ev) {
			if (!dragging) return;
			st.panX = panStartX + (ev.clientX - dragX);
			st.panY = panStartY + (ev.clientY - dragY);
			applyTransform();
		});
		function stopDrag() {
			if (!dragging) return;
			dragging = false;
			st.dragging = false;
			stage.classList.remove('is-panning');
		}
		stage.addEventListener('pointerup', stopDrag);
		stage.addEventListener('pointercancel', stopDrag);
		stage.addEventListener('dblclick', function(ev) {
			if (ev.target && ev.target.closest &&
				(ev.target.closest('.mw-topo-tools') || ev.target.closest('.mw-tcn-bar') || ev.target.closest('.mw-tcn-node')))
				return;
			fitView();
		});
		stage.addEventListener('wheel', function(ev) {
			ev.preventDefault();
			var rect = stage.getBoundingClientRect();
			var mx = ev.clientX - rect.left;
			var my = ev.clientY - rect.top;
			var factor = ev.deltaY < 0 ? 1.12 : 0.89;
			var nextZ = Math.min(2.4, Math.max(0.42, st.zoom * factor));
			st.panX = mx - (mx - st.panX) * (nextZ / st.zoom);
			st.panY = my - (my - st.panY) * (nextZ / st.zoom);
			st.zoom = nextZ;
			applyTransform();
		}, { passive: false });

		document.addEventListener('keydown', function(ev) {
			if (ev.key === 'Escape' && st.fullscreen)
				setFullscreen(false);
		});

		fullBtn = E('button', {
			'type': 'button',
			'class': 'mw-topo-btn',
			'click': function() { setFullscreen(!st.fullscreen); }
		}, st.fullscreen ? _('Exit Fullscreen') : _('Fullscreen'));

		var tools = E('div', { 'class': 'mw-topo-tools' }, [
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Zoom Out'), 'click': function() { zoomBy(0.85); } }, '−'),
			zoomLabel,
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Zoom In'), 'click': function() { zoomBy(1.18); } }, '+'),
			E('span', { 'class': 'mw-topo-sep' }),
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'click': function() { fitView(); } }, _('Fit')),
			E('button', { 'type': 'button', 'class': 'mw-topo-btn', 'title': _('Reset 1:1'), 'click': function() { fitView(1); } }, '1:1'),
			E('span', { 'class': 'mw-topo-sep' }),
			fullBtn
		]);

		var hint = E('div', { 'class': 'mw-topo-hint' }, _('Click any node to trace causal cone · Drag to pan · Wheel to zoom'));

		stage.appendChild(svg);
		stage.appendChild(topBar);
		stage.appendChild(tools);
		stage.appendChild(hint);
		stage.appendChild(focusBadge);
		shell.appendChild(stage);

		function redraw(m) {
			curModel = m || {};
			var wans = Array.isArray(curModel.wans) ? curModel.wans : [];
			var selWan = null;
			if (wans.length) {
				if (st.selectedWanId) {
					for (var wi = 0; wi < wans.length; wi++) {
						if (wans[wi].id === st.selectedWanId) {
							selWan = wans[wi];
							break;
						}
					}
				}
				if (!selWan) {
					selWan = wans[0];
					st.selectedWanId = selWan.id;
				}
			}

			var isSim = !!st.simBurst;
			var baseW = selWan ? Math.max(1, Number(selWan.baseWeight) || 10) : 10;
			var seq = isSim ? simBurstSeq()
				: ((selWan && Array.isArray(selWan.seq) && selWan.seq.length === SEQ_LEN) ? selWan.seq : defaultIdleSeq());

			var risk = isSim ? 0.918
				: ((selWan && selWan.risk != null) ? Number(selWan.risk) : 0.097);
			var stab = isSim ? 0.497
				: ((selWan && selWan.stability != null) ? Number(selWan.stability) : 0.959);
			var factor = isSim ? 0.337
				: ((selWan && selWan.factor != null) ? Number(selWan.factor) : 1.158);
			var effW = isSim ? Math.max(1, Math.round(baseW * factor))
				: ((selWan && selWan.effWeight != null) ? Number(selWan.effWeight) : Math.max(1, Math.round(baseW * factor)));
			var wanName = isSim ? _('Simulated Burst (Bufferbloat)')
				: (selWan ? (selWan.name || selWan.id) : _('Pretrained Base (Standby)'));
			var wanCol = isSim ? 'var(--mw-warn)' : (selWan && selWan.color ? selWan.color : 'var(--mw-accent)');

			var paramsCnt = Number(curModel.params) || 362;
			var maeVal = Number(curModel.rollingMae) || 0;
			var maeTrip = Number(curModel.maeTrip) || 0.28;
			var breaker = !isSim && !!curModel.breakerTripped;
			var trainSteps = Number(curModel.trainSteps) || 0;
			var samplesCnt = Number(curModel.samples) || 0;
			var ringCap = Number(curModel.ringCap) || 512;
			var finetuneOn = curModel.finetuneEnabled !== false;

			/* Rebuild top-left interactive selector bar */
			topBar.innerHTML = '';
			if (wans.length) {
				wans.forEach(function(w) {
					var active = (!isSim && selWan && selWan.id === w.id);
					topBar.appendChild(E('button', {
						'type': 'button',
						'class': 'mw-tcn-chip' + (active ? ' is-active' : ''),
						'click': function() {
							st.simBurst = false;
							st.selectedWanId = w.id;
							redraw(curModel);
						}
					}, [
						E('span', { 'class': 'mw-pill-dot', 'style': 'background:' + (w.color || 'var(--mw-accent)') }),
						(w.name || w.id).slice(0, 18)
					]));
				});
			} else {
				topBar.appendChild(E('button', {
					'type': 'button',
					'class': 'mw-tcn-chip' + (!isSim ? ' is-active' : ''),
					'click': function() {
						st.simBurst = false;
						redraw(curModel);
					}
				}, _('Live Baseline')));
			}
			topBar.appendChild(E('span', { 'class': 'mw-topo-sep' }));
			topBar.appendChild(E('button', {
				'type': 'button',
				'class': 'mw-tcn-chip is-sim' + (isSim ? ' is-active' : ''),
				'click': function() {
					st.simBurst = !st.simBurst;
					redraw(curModel);
				}
			}, isSim ? _('Exit Burst Sim') : _('Simulate Burst')));
			if (st.focusLayer !== 'h2' || st.focusT !== SEQ_LEN - 1) {
				topBar.appendChild(E('span', { 'class': 'mw-topo-sep' }));
				topBar.appendChild(E('button', {
					'type': 'button',
					'class': 'mw-tcn-chip',
					'click': function() {
						st.focusLayer = 'h2';
						st.focusT = SEQ_LEN - 1;
						redraw(curModel);
					}
				}, _('Reset t0')));
			}

			/* Compute per-frame energy & argmax peak frame */
			var xEnergy = [];
			var h1Energy = [];
			var h2Energy = [];
			var maxH2 = -1, argmaxT = SEQ_LEN - 1;
			for (var t = 0; t < SEQ_LEN; t++) {
				var fr = seq[t] || [0, 0, 0, 0, 0];
				var e = 0.24 * fr[0] + 0.16 * fr[1] + 0.30 * fr[2] + 0.16 * fr[3] + 0.14 * fr[4];
				xEnergy.push(Math.max(0, Math.min(1, e)));
			}
			for (var t1 = 0; t1 < SEQ_LEN; t1++) {
				var s1 = 0, c1 = 0;
				for (var k1 = 0; k1 < 3; k1++) {
					if (t1 - k1 >= 0) { s1 += xEnergy[t1 - k1]; c1++; }
				}
				h1Energy.push(c1 ? s1 / c1 : 0);
			}
			for (var t2 = 0; t2 < SEQ_LEN; t2++) {
				var s2 = 0, c2 = 0;
				for (var k2 = 0; k2 < 3; k2++) {
					if (t2 - k2 * 2 >= 0) { s2 += h1Energy[t2 - k2 * 2]; c2++; }
				}
				var v2 = c2 ? s2 / c2 : 0;
				h2Energy.push(v2);
				if (v2 >= maxH2) {
					maxH2 = v2;
					argmaxT = t2;
				}
			}

			/* Determine highlighted causal path sets based on focusLayer & focusT */
			var ft = Math.max(0, Math.min(SEQ_LEN - 1, Number(st.focusT)));
			var fl = st.focusLayer || 'h2';
			var hlX = {}, hlH1 = {}, hlH2 = {};
			var hlEdge1 = {}, hlEdge2 = {};
			var rfMin = ft, rfMax = ft;

			if (fl === 'h2') {
				hlH2[ft] = true;
				[0, 2, 4].forEach(function(off2) {
					var u = ft - off2;
					if (u >= 0) {
						hlH1[u] = true;
						hlEdge2[u + ':' + ft] = true;
						[0, 1, 2].forEach(function(off1) {
							var v = u - off1;
							if (v >= 0) {
								hlX[v] = true;
								hlEdge1[v + ':' + u] = true;
								if (v < rfMin) rfMin = v;
							}
						});
					}
				});
			} else if (fl === 'h1') {
				hlH1[ft] = true;
				[0, 1, 2].forEach(function(off1) {
					var v = ft - off1;
					if (v >= 0) {
						hlX[v] = true;
						hlEdge1[v + ':' + ft] = true;
						if (v < rfMin) rfMin = v;
					}
				});
				[0, 2, 4].forEach(function(off2) {
					var d = ft + off2;
					if (d < SEQ_LEN) {
						hlH2[d] = true;
						hlEdge2[ft + ':' + d] = true;
						if (d > rfMax) rfMax = d;
					}
				});
			} else {
				hlX[ft] = true;
				[0, 1, 2].forEach(function(off1) {
					var u = ft + off1;
					if (u < SEQ_LEN) {
						hlH1[u] = true;
						hlEdge1[ft + ':' + u] = true;
						[0, 2, 4].forEach(function(off2) {
							var d = u + off2;
							if (d < SEQ_LEN) {
								hlH2[d] = true;
								hlEdge2[u + ':' + d] = true;
								if (d > rfMax) rfMax = d;
							}
						});
					}
				});
			}

			/* Update bottom-right live focus readout badge */
			var spanFrames = rfMax - rfMin + 1;
			if (fl === 'h2') {
				focusBadge.textContent = _('Receptive Field') + ': H2[' + timeTag(ft) + '] ← X[' +
					timeTag(rfMin) + '..' + timeTag(ft) + '] (' + spanFrames + ' ' + _('frames') + ' · ' + (spanFrames * 2) + 's)';
			} else if (fl === 'h1') {
				focusBadge.textContent = _('Mid-Layer Tap') + ': X[' + timeTag(rfMin) + '..' + timeTag(ft) +
					'] → H1[' + timeTag(ft) + '] → H2[' + timeTag(ft) + '..' + timeTag(rfMax) + ']';
			} else {
				focusBadge.textContent = _('Forward Causal Cone') + ': X[' + timeTag(ft) + '] → H2[' +
					timeTag(ft) + '..' + timeTag(rfMax) + '] (' + _('no past leak') + ')';
			}

			while (vpGroup.firstChild)
				vpGroup.removeChild(vpGroup.firstChild);

			/* Geometry constants */
			var startX = 180, stepX = 34;
			var xAt = function(i) { return startX + i * stepX; };
			var yPoolTop = 24, yPoolH = 50, yPoolBot = yPoolTop + yPoolH;
			var yH2 = 146, yH1 = 244, rNode = 10;
			var yXTop = 322, xBoxW = 24, xBoxH = 36;
			var riskPct = Math.round(risk * 100);
			var stabPct = Math.round(stab * 100);
			var riskCol = riskPct >= 70 ? 'var(--mw-danger)' : (riskPct >= 40 ? 'var(--mw-warn)' : 'var(--mw-good)');

			/* Defs for arrow markers and soft gradients */
			var defs = svgEl('defs');
			function addArrow(id, color) {
				defs.appendChild(svgEl('marker', {
					id: id, viewBox: '0 0 10 10', refX: '8', refY: '5',
					markerWidth: '6', markerHeight: '6', orient: 'auto-start-reverse'
				}, [
					svgEl('path', { d: 'M 0 1.5 L 9 5 L 0 8.5 z', fill: color })
				]));
			}
			addArrow('mw-tcn-arr-acc', 'var(--mw-accent)');
			addArrow('mw-tcn-arr-good', 'var(--mw-good)');
			addArrow('mw-tcn-arr-warn', 'var(--mw-warn)');
			addArrow('mw-tcn-arr-muted', 'var(--mw-muted)');
			vpGroup.appendChild(defs);

			/* Subtle horizontal tier guide rails */
			[98, 194, 292].forEach(function(gy) {
				vpGroup.appendChild(svgEl('line', {
					x1: 12, y1: gy, x2: 706, y2: gy,
					stroke: 'var(--mw-border)', 'stroke-width': '1', 'stroke-dasharray': '3,4', 'stroke-opacity': '0.65'
				}));
			});

			/* Left Architecture Rail Labels */
			function drawRail(y, h, accent, tag, sub1, sub2) {
				var g = svgEl('g');
				g.appendChild(svgEl('rect', { x: 12, y: y, width: 140, height: h, rx: 7, ry: 7, 'class': 'mw-tcn-card' }));
				g.appendChild(svgEl('rect', { x: 12, y: y, width: 3.5, height: h, rx: 2, ry: 2, fill: accent }));
				g.appendChild(svgEl('text', { x: 22, y: y + 16, 'class': 'mw-tcn-rail-tag' }, tag));
				g.appendChild(svgEl('text', { x: 22, y: y + 30, 'class': 'mw-tcn-rail-sub' }, sub1));
				if (sub2)
					g.appendChild(svgEl('text', { x: 22, y: y + 43, 'class': 'mw-tcn-rail-sub' }, sub2));
				vpGroup.appendChild(g);
			}
			drawRail(24, 50, 'var(--mw-good)', 'GLOBAL POOL', 'Avg(8) ⊕ Max(8)', '→ 16-d readout');
			drawRail(120, 52, 'var(--mw-accent)', 'CONV1D L2 · d=2', 'k=3 · 8→8 + ReLU', '200 params (w2+b2)');
			drawRail(218, 52, 'var(--mw-info)', 'CONV1D L1 · d=1', 'k=3 · 5→8 + ReLU', '128 params (w1+b1)');
			drawRail(316, 62, 'var(--v-chart-5, #8965e0)', 'INPUT X[16×5]', '32s window (2s/step)', null);
			/* 5-channel mini legend inside Input rail */
			for (var ci = 0; ci < 5; ci++) {
				var lx = 22 + ci * 25;
				vpGroup.appendChild(svgEl('rect', { x: lx, y: 360, width: 6, height: 6, rx: 1.5, fill: CH_COLORS[ci] }));
				vpGroup.appendChild(svgEl('text', { x: lx + 8, y: 366, 'class': 'mw-tcn-rail-sub', 'style': 'font-size:8px' }, CH_NAMES[ci]));
			}

			/* === EDGES PASS 1: Full background convolutional lattice (X -> H1, H1 -> H2, H2 -> Pool) === */
			var bgEdges = svgEl('g');
			var fgEdges = svgEl('g');

			/* X -> H1 (k=3, d=1) */
			for (var t = 0; t < SEQ_LEN; t++) {
				for (var k = 0; k < 3; k++) {
					var tt = t - k;
					if (tt < 0) continue;
					var x1 = xAt(tt), y1 = yXTop;
					var x2 = xAt(t), y2 = yH1 + rNode;
					var my = (y1 + y2) / 2;
					var d = 'M ' + x1 + ',' + y1 + ' C ' + x1 + ',' + my + ' ' + x2 + ',' + my + ' ' + x2 + ',' + y2;
					var key1 = tt + ':' + t;
					if (hlEdge1[key1]) {
						fgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-info)',
							'stroke-width': '2.2', 'stroke-opacity': '0.52'
						}));
						fgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-info)',
							'stroke-width': '2.0', 'stroke-opacity': '0.95',
							'class': 'mw-tcn-flow-up'
						}));
					} else {
						bgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-border-2)',
							'stroke-width': '1.0', 'stroke-opacity': '0.32'
						}));
					}
				}
			}

			/* H1 -> H2 (k=3, d=2) */
			for (var t = 0; t < SEQ_LEN; t++) {
				for (var k = 0; k < 3; k++) {
					var tt = t - k * 2;
					if (tt < 0) continue;
					var x1 = xAt(tt), y1 = yH1 - rNode;
					var x2 = xAt(t), y2 = yH2 + rNode;
					var my = (y1 + y2) / 2;
					var d = 'M ' + x1 + ',' + y1 + ' C ' + x1 + ',' + my + ' ' + x2 + ',' + my + ' ' + x2 + ',' + y2;
					var key2 = tt + ':' + t;
					if (hlEdge2[key2]) {
						fgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-accent)',
							'stroke-width': '2.5', 'stroke-opacity': '0.55'
						}));
						fgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-accent)',
							'stroke-width': '2.1', 'stroke-opacity': '0.95',
							'class': 'mw-tcn-flow-up'
						}));
					} else {
						bgEdges.appendChild(svgEl('path', {
							d: d, fill: 'none', stroke: 'var(--mw-border-2)',
							'stroke-width': '1.0', 'stroke-opacity': '0.34'
						}));
					}
				}
			}

			/* H2 -> Global AvgPool & Global MaxPool */
			var avgCx = 310, maxCx = 526;
			for (var t = 0; t < SEQ_LEN; t++) {
				var x1 = xAt(t), y1 = yH2 - rNode;
				var my = (y1 + yPoolBot) / 2;
				var dAvg = 'M ' + x1 + ',' + y1 + ' C ' + x1 + ',' + my + ' ' + avgCx + ',' + (my + 8) + ' ' + avgCx + ',' + yPoolBot;
				var isFocusH2 = !!hlH2[t];
				if (isFocusH2) {
					fgEdges.appendChild(svgEl('path', {
						d: dAvg, fill: 'none', stroke: 'var(--mw-accent)',
						'stroke-width': '1.8', 'stroke-opacity': '0.65'
					}));
					fgEdges.appendChild(svgEl('path', {
						d: dAvg, fill: 'none', stroke: 'var(--mw-accent)',
						'stroke-width': '1.6', 'stroke-opacity': '0.92',
						'class': 'mw-tcn-flow-up'
					}));
				} else {
					bgEdges.appendChild(svgEl('path', {
						d: dAvg, fill: 'none', stroke: 'var(--mw-border-2)',
						'stroke-width': '0.9', 'stroke-opacity': '0.26'
					}));
				}

				/* Peak argmax strand to Global MaxPool */
				var dMax = 'M ' + x1 + ',' + y1 + ' C ' + x1 + ',' + my + ' ' + maxCx + ',' + (my + 8) + ' ' + maxCx + ',' + yPoolBot;
				if (t === argmaxT) {
					fgEdges.appendChild(svgEl('path', {
						d: dMax, fill: 'none', stroke: 'var(--mw-good)',
						'stroke-width': '2.2', 'stroke-opacity': '0.62'
					}));
					fgEdges.appendChild(svgEl('path', {
						d: dMax, fill: 'none', stroke: 'var(--mw-good)',
						'stroke-width': '1.9', 'stroke-opacity': '0.95',
						'class': 'mw-tcn-flow-up'
					}));
				} else if (t % 3 === 0) {
					bgEdges.appendChild(svgEl('path', {
						d: dMax, fill: 'none', stroke: 'var(--mw-border-2)',
						'stroke-width': '0.8', 'stroke-opacity': '0.18', 'stroke-dasharray': '2,3'
					}));
				}
			}

			vpGroup.appendChild(bgEdges);
			vpGroup.appendChild(fgEdges);

			/* === NODES: Global Pool (Row 0) === */
			var avgBox = svgEl('g');
			avgBox.appendChild(svgEl('rect', { x: 216, y: yPoolTop, width: 188, height: yPoolH, rx: 8, ry: 8, 'class': 'mw-tcn-card' }));
			avgBox.appendChild(svgEl('rect', { x: 216, y: yPoolTop, width: 188, height: 3, rx: 1.5, fill: 'var(--mw-accent)' }));
			avgBox.appendChild(svgEl('text', { x: 228, y: yPoolTop + 22, 'class': 'mw-tcn-title' }, 'Global AvgPool (8-d)'));
			avgBox.appendChild(svgEl('text', { x: 228, y: yPoolTop + 39, 'class': 'mw-tcn-mono' }, _('Mean over 16 frames · trend')));
			vpGroup.appendChild(avgBox);

			var maxBox = svgEl('g');
			maxBox.appendChild(svgEl('rect', { x: 432, y: yPoolTop, width: 188, height: yPoolH, rx: 8, ry: 8, 'class': 'mw-tcn-card' }));
			maxBox.appendChild(svgEl('rect', { x: 432, y: yPoolTop, width: 188, height: 3, rx: 1.5, fill: 'var(--mw-good)' }));
			maxBox.appendChild(svgEl('text', { x: 444, y: yPoolTop + 22, 'class': 'mw-tcn-title' }, 'Global MaxPool (8-d)'));
			maxBox.appendChild(svgEl('text', { x: 444, y: yPoolTop + 39, 'class': 'mw-tcn-mono' }, _('Peak burst') + ' · argmax @ ' + timeTag(argmaxT)));
			vpGroup.appendChild(maxBox);

			/* Concat circle between AvgPool & MaxPool */
			var busY = yPoolTop + yPoolH / 2;
			vpGroup.appendChild(svgEl('line', { x1: 404, y1: busY, x2: 408, y2: busY, stroke: 'var(--mw-accent)', 'stroke-width': '1.8' }));
			vpGroup.appendChild(svgEl('line', { x1: 428, y1: busY, x2: 432, y2: busY, stroke: 'var(--mw-accent)', 'stroke-width': '1.8' }));
			vpGroup.appendChild(svgEl('circle', {
				cx: 418, cy: busY, r: 10,
				fill: 'var(--mw-surface)', stroke: 'var(--mw-accent)', 'stroke-width': '1.4'
			}));
			vpGroup.appendChild(svgEl('text', {
				x: 418, y: busY + 4, 'text-anchor': 'middle',
				fill: 'var(--mw-accent)', 'font-size': '12', 'font-weight': '700'
			}, '⊕'));

			/* Pool -> Linear Head horizontal bus */
			vpGroup.appendChild(svgEl('line', {
				x1: 620, y1: busY, x2: 734, y2: busY,
				stroke: 'var(--mw-accent)', 'stroke-width': '2.2', 'stroke-opacity': '0.55',
				'marker-end': 'url(#mw-tcn-arr-acc)'
			}));
			vpGroup.appendChild(svgEl('line', {
				x1: 620, y1: busY, x2: 730, y2: busY,
				stroke: 'var(--mw-accent)', 'stroke-width': '2', 'class': 'mw-tcn-flow-up'
			}));
			vpGroup.appendChild(svgEl('rect', {
				x: 654, y: busY - 10, width: 46, height: 20, rx: 10,
				fill: 'var(--mw-surface)', stroke: 'var(--mw-accent)', 'stroke-width': '1'
			}));
			vpGroup.appendChild(svgEl('text', {
				x: 677, y: busY + 3.5, 'text-anchor': 'middle',
				fill: 'var(--mw-accent)', 'font-family': 'var(--mw-mono)', 'font-size': '9.5', 'font-weight': '700'
			}, '16-d'));

			/* === NODES: Layer 2 (H2, d=2) === */
			for (var t = 0; t < SEQ_LEN; t++) {
				(function(idx) {
					var cx = xAt(idx);
					var active = !!hlH2[idx];
					var isPicked = (fl === 'h2' && ft === idx);
					var isPeak = (idx === argmaxT);
					var act = h2Energy[idx];
					var ng = svgEl('g', { 'class': 'mw-tcn-node' });
					if (isPicked) {
						ng.appendChild(svgEl('circle', {
							cx: cx, cy: yH2, r: rNode + 5,
							fill: 'var(--mw-accent-soft)', stroke: 'var(--mw-accent)', 'stroke-width': '1.2', 'stroke-opacity': '0.75'
						}));
					}
					ng.appendChild(svgEl('circle', {
						cx: cx, cy: yH2, r: rNode,
						fill: active ? 'var(--mw-accent)' : 'var(--mw-surface)',
						'fill-opacity': active ? (isPicked ? '0.95' : '0.45') : '1',
						stroke: active ? 'var(--mw-accent)' : (isPeak ? 'var(--mw-good)' : 'var(--mw-border-2)'),
						'stroke-width': (active || isPeak) ? '1.8' : '1.1'
					}));
					ng.appendChild(svgEl('circle', {
						cx: cx, cy: yH2, r: Math.max(2.5, Math.min(6.5, 2.5 + act * 4.5)).toFixed(1),
						fill: isPicked ? 'var(--mw-accent-ink)' : (isPeak ? 'var(--mw-good)' : 'var(--mw-accent)'),
						'fill-opacity': active ? '0.95' : (0.28 + act * 0.65).toFixed(2)
					}));
					if (isPeak) {
						ng.appendChild(svgEl('text', {
							x: cx, y: yH2 - 14, 'text-anchor': 'middle',
							fill: 'var(--mw-good)', 'font-family': 'var(--mw-mono)', 'font-size': '8.5', 'font-weight': '700'
						}, 'MAX'));
					}
					ng.appendChild(svgEl('title', {}, 'H2[' + timeTag(idx) + '] · Conv1d(d=2) · ' + _('Click to inspect causal cone')));
					ng.addEventListener('click', function(ev) {
						ev.stopPropagation();
						st.focusLayer = 'h2';
						st.focusT = idx;
						redraw(curModel);
					});
					vpGroup.appendChild(ng);
				})(t);
			}

			/* === NODES: Layer 1 (H1, d=1) === */
			for (var t = 0; t < SEQ_LEN; t++) {
				(function(idx) {
					var cx = xAt(idx);
					var active = !!hlH1[idx];
					var isPicked = (fl === 'h1' && ft === idx);
					var act = h1Energy[idx];
					var ng = svgEl('g', { 'class': 'mw-tcn-node' });
					if (isPicked) {
						ng.appendChild(svgEl('circle', {
							cx: cx, cy: yH1, r: rNode + 5,
							fill: 'var(--mw-info-soft)', stroke: 'var(--mw-info)', 'stroke-width': '1.2', 'stroke-opacity': '0.8'
						}));
					}
					ng.appendChild(svgEl('circle', {
						cx: cx, cy: yH1, r: rNode,
						fill: active ? 'var(--mw-info)' : 'var(--mw-surface)',
						'fill-opacity': active ? (isPicked ? '0.95' : '0.38') : '1',
						stroke: active ? 'var(--mw-info)' : 'var(--mw-border-2)',
						'stroke-width': active ? '1.8' : '1.1'
					}));
					ng.appendChild(svgEl('circle', {
						cx: cx, cy: yH1, r: Math.max(2.5, Math.min(6.5, 2.5 + act * 4.5)).toFixed(1),
						fill: isPicked ? 'var(--mw-accent-ink)' : 'var(--mw-info)',
						'fill-opacity': active ? '0.95' : (0.25 + act * 0.65).toFixed(2)
					}));
					ng.appendChild(svgEl('title', {}, 'H1[' + timeTag(idx) + '] · Conv1d(d=1) · ' + _('Click to inspect causal cone')));
					ng.addEventListener('click', function(ev) {
						ev.stopPropagation();
						st.focusLayer = 'h1';
						st.focusT = idx;
						redraw(curModel);
					});
					vpGroup.appendChild(ng);
				})(t);
			}

			/* === NODES: Input Feature Tensor X[16x5] (Row 3) === */
			for (var t = 0; t < SEQ_LEN; t++) {
				(function(idx) {
					var cx = xAt(idx);
					var bx = cx - xBoxW / 2;
					var active = !!hlX[idx];
					var isPicked = (fl === 'x' && ft === idx);
					var fr = seq[idx] || [0, 0, 0, 0, 0];
					var ng = svgEl('g', { 'class': 'mw-tcn-node' });
					ng.appendChild(svgEl('rect', {
						x: bx, y: yXTop, width: xBoxW, height: xBoxH, rx: 5, ry: 5,
						fill: 'var(--mw-surface)',
						stroke: isPicked ? 'var(--mw-warn)' : (active ? 'var(--mw-info)' : 'var(--mw-border-2)'),
						'stroke-width': (active || isPicked) ? '1.7' : '1'
					}));
					for (var ch = 0; ch < 5; ch++) {
						var v = Math.max(0, Math.min(1, Number(fr[ch]) || 0));
						var by = yXTop + 4 + ch * 6;
						ng.appendChild(svgEl('rect', {
							x: bx + 3, y: by, width: xBoxW - 6, height: 4, rx: 1.5,
							fill: 'var(--mw-border)', 'fill-opacity': '0.35'
						}));
						ng.appendChild(svgEl('rect', {
							x: bx + 3, y: by, width: Math.max(2, v * (xBoxW - 6)).toFixed(1), height: 4, rx: 1.5,
							fill: CH_COLORS[ch], 'fill-opacity': active ? '0.95' : '0.62'
						}));
					}
					/* Timestep label under box */
					var showLbl = (idx === 0 || idx === SEQ_LEN - 1 || idx % 2 === 1 || active || isPicked);
					if (showLbl) {
						ng.appendChild(svgEl('text', {
							x: cx, y: yXTop + xBoxH + 14, 'text-anchor': 'middle',
							fill: active ? 'var(--mw-text)' : 'var(--mw-muted)',
							'font-family': 'var(--mw-mono)',
							'font-size': active ? '9.5' : '8.5',
							'font-weight': active ? '700' : '400'
						}, timeTag(idx)));
					}
					ng.appendChild(svgEl('title', {},
						'X[' + timeTag(idx) + '] RX=' + Math.round(fr[0] * 100) + '% TX=' + Math.round(fr[1] * 100) +
						'% ΔRTT=' + Math.round(fr[2] * 100) + '% JIT=' + Math.round(fr[3] * 100) + '% LOSS=' + Math.round(fr[4] * 100) + '%'));
					ng.addEventListener('click', function(ev) {
						ev.stopPropagation();
						st.focusLayer = 'x';
						st.focusT = idx;
						redraw(curModel);
					});
					vpGroup.appendChild(ng);
				})(t);
			}

			/* Receptive Field / Causal Span Bracket under X row */
			var brX1 = xAt(rfMin) - 10;
			var brX2 = xAt(rfMax) + 10;
			var brY = 392;
			var brCol = fl === 'x' ? 'var(--mw-warn)' : 'var(--mw-info)';
			vpGroup.appendChild(svgEl('path', {
				d: 'M ' + brX1 + ',' + (brY - 4) + ' L ' + brX1 + ',' + brY + ' L ' + brX2 + ',' + brY + ' L ' + brX2 + ',' + (brY - 4),
				fill: 'none', stroke: brCol, 'stroke-width': '1.4'
			}));
			vpGroup.appendChild(svgEl('text', {
				x: ((brX1 + brX2) / 2).toFixed(1), y: brY + 14, 'text-anchor': 'middle',
				fill: brCol, 'font-family': 'var(--mw-mono)', 'font-size': '9.5', 'font-weight': '700'
			}, (fl === 'x' ? _('Causal Influence') : _('Causal RF')) + ': ' + spanFrames + '×2s = ' + (spanFrames * 2) + 's'));

			/* === RIGHT STAGE: Linear Head -> 3-Layer CBF Shield -> Weight Actuation -> Idle L2-SGD === */
			var rx = 738, rw = 288, rcx = rx + rw / 2;

			/* Card 1: Linear Head (16->2) + Sigmoid */
			var headG = svgEl('g');
			headG.appendChild(svgEl('rect', { x: rx, y: 18, width: rw, height: 96, rx: 10, ry: 10, 'class': 'mw-tcn-card' }));
			headG.appendChild(svgEl('rect', { x: rx, y: 18, width: rw, height: 3.5, rx: 2, fill: 'var(--mw-accent)' }));
			headG.appendChild(svgEl('text', { x: rx + 12, y: 39, 'class': 'mw-tcn-title' }, 'Linear Head (16→2) + σ'));
			headG.appendChild(svgEl('text', { x: rx + rw - 12, y: 39, 'text-anchor': 'end', 'class': 'mw-tcn-mono' }, '34 params'));

			/* Risk meter */
			headG.appendChild(svgEl('rect', { x: rx + 12, y: 50, width: 126, height: 52, rx: 7, 'class': 'mw-tcn-card-inset' }));
			headG.appendChild(svgEl('text', { x: rx + 20, y: 65, 'class': 'mw-tcn-mono' }, 'y0 · ' + _('6s Risk')));
			headG.appendChild(svgEl('text', { x: rx + 130, y: 66, 'text-anchor': 'end', fill: riskCol, 'font-family': 'var(--mw-mono)', 'font-size': '12', 'font-weight': '700' }, riskPct + '%'));
			headG.appendChild(svgEl('rect', { x: rx + 20, y: 78, width: 110, height: 7, rx: 3.5, fill: 'var(--mw-border)', 'fill-opacity': '0.55' }));
			headG.appendChild(svgEl('rect', { x: rx + 20, y: 78, width: Math.max(3, Math.round(riskPct * 1.1)).toFixed(0), height: 7, rx: 3.5, fill: riskCol }));
			headG.appendChild(svgEl('text', { x: rx + 20, y: 96, 'class': 'mw-tcn-mono', 'style': 'font-size:8.5px' }, riskPct >= 70 ? _('High Congestion') : (riskPct >= 40 ? _('Rising Load') : _('Clear Headroom'))));

			/* Stability meter */
			var stabCol = stabPct >= 70 ? 'var(--mw-good)' : (stabPct >= 45 ? 'var(--mw-warn)' : 'var(--mw-danger)');
			headG.appendChild(svgEl('rect', { x: rx + 150, y: 50, width: 126, height: 52, rx: 7, 'class': 'mw-tcn-card-inset' }));
			headG.appendChild(svgEl('text', { x: rx + 158, y: 65, 'class': 'mw-tcn-mono' }, 'y1 · ' + _('Stability')));
			headG.appendChild(svgEl('text', { x: rx + 268, y: 66, 'text-anchor': 'end', fill: stabCol, 'font-family': 'var(--mw-mono)', 'font-size': '12', 'font-weight': '700' }, stabPct + '%'));
			headG.appendChild(svgEl('rect', { x: rx + 158, y: 78, width: 110, height: 7, rx: 3.5, fill: 'var(--mw-border)', 'fill-opacity': '0.55' }));
			headG.appendChild(svgEl('rect', { x: rx + 158, y: 78, width: Math.max(3, Math.round(stabPct * 1.1)).toFixed(0), height: 7, rx: 3.5, fill: stabCol }));
			headG.appendChild(svgEl('text', { x: rx + 158, y: 96, 'class': 'mw-tcn-mono', 'style': 'font-size:8.5px' }, 'sigmoid(wh·p + bh)'));
			vpGroup.appendChild(headG);

			/* Connector Head -> CBF */
			vpGroup.appendChild(svgEl('line', {
				x1: rcx, y1: 114, x2: rcx, y2: 135,
				stroke: breaker ? 'var(--mw-warn)' : 'var(--mw-good)', 'stroke-width': '2',
				'marker-end': breaker ? 'url(#mw-tcn-arr-warn)' : 'url(#mw-tcn-arr-good)'
			}));

			/* Card 2: 3-Layer CBF Safety Shield */
			var cbfCol = breaker ? 'var(--mw-warn)' : 'var(--mw-good)';
			var cbfG = svgEl('g');
			cbfG.appendChild(svgEl('rect', { x: rx, y: 138, width: rw, height: 114, rx: 10, ry: 10, 'class': 'mw-tcn-card' }));
			cbfG.appendChild(svgEl('rect', { x: rx, y: 138, width: rw, height: 3.5, rx: 2, fill: cbfCol }));
			cbfG.appendChild(svgEl('text', { x: rx + 12, y: 159, 'class': 'mw-tcn-title' }, _('3-Layer CBF Safety Shield')));
			cbfG.appendChild(svgEl('text', {
				x: rx + rw - 12, y: 159, 'text-anchor': 'end', fill: cbfCol,
				'font-family': 'var(--mw-mono)', 'font-size': '10', 'font-weight': '700'
			}, breaker ? 'FALLBACK' : 'ACTIVE'));

			function drawCbfRow(ry, leftTxt, rightTxt, rCol) {
				cbfG.appendChild(svgEl('rect', { x: rx + 12, y: ry, width: rw - 24, height: 22, rx: 5, 'class': 'mw-tcn-card-inset' }));
				cbfG.appendChild(svgEl('text', { x: rx + 20, y: ry + 14.5, 'class': 'mw-tcn-mono' }, leftTxt));
				cbfG.appendChild(svgEl('text', {
					x: rx + rw - 20, y: ry + 14.5, 'text-anchor': 'end',
					fill: rCol || 'var(--mw-text)', 'font-family': 'var(--mw-mono)', 'font-size': '10', 'font-weight': '700'
				}, rightTxt));
			}
			drawCbfRow(169, 'L1 · Clamp [0.25x – 1.50x]', '×' + factor.toFixed(2), riskPct >= 70 ? 'var(--mw-warn)' : 'var(--mw-good)');
			drawCbfRow(196, 'L2 · Deadband |Δw| ≥ 10%', _('Anti-Flap'), 'var(--mw-info)');
			drawCbfRow(223, 'L3 · MAE Breaker (< ' + maeTrip.toFixed(2) + ')',
				'MAE ' + maeVal.toFixed(3) + (breaker ? ' TRIP' : ' OK'), breaker ? 'var(--mw-warn)' : 'var(--mw-good)');
			vpGroup.appendChild(cbfG);

			/* Connector CBF -> Actuation */
			vpGroup.appendChild(svgEl('line', {
				x1: rcx, y1: 252, x2: rcx, y2: 271,
				stroke: 'var(--mw-accent)', 'stroke-width': '2',
				'marker-end': 'url(#mw-tcn-arr-acc)'
			}));

			/* Card 3: Effective Weight Actuation */
			var actG = svgEl('g');
			actG.appendChild(svgEl('rect', { x: rx, y: 274, width: rw, height: 62, rx: 10, ry: 10, 'class': 'mw-tcn-card' }));
			actG.appendChild(svgEl('rect', { x: rx, y: 274, width: 4, height: 62, rx: 2, fill: wanCol }));
			actG.appendChild(svgEl('text', { x: rx + 14, y: 295, 'class': 'mw-tcn-title' }, wanName.slice(0, 26)));
			actG.appendChild(svgEl('text', { x: rx + rw - 12, y: 295, 'text-anchor': 'end', 'class': 'mw-tcn-mono' }, 'nft / ip route'));
			actG.appendChild(svgEl('text', { x: rx + 14, y: 320, 'class': 'mw-tcn-val' },
				_('Weight') + ': ' + baseW + ' × ' + factor.toFixed(2) + 'x  →  eff ' + effW));
			vpGroup.appendChild(actG);

			/* Card 4: Idle L2-Anchored SGD Loop */
			var sgdCol = finetuneOn ? 'var(--mw-good)' : 'var(--mw-muted)';
			var sgdG = svgEl('g');
			sgdG.appendChild(svgEl('rect', { x: rx, y: 352, width: rw, height: 68, rx: 10, ry: 10, 'class': 'mw-tcn-card' }));
			sgdG.appendChild(svgEl('rect', { x: rx, y: 352, width: 4, height: 68, rx: 2, fill: sgdCol }));
			sgdG.appendChild(svgEl('text', { x: rx + 14, y: 372, 'class': 'mw-tcn-title' }, _('Idle L2-Anchored SGD')));
			sgdG.appendChild(svgEl('text', {
				x: rx + rw - 12, y: 372, 'text-anchor': 'end', fill: sgdCol,
				'font-family': 'var(--mw-mono)', 'font-size': '9.5', 'font-weight': '700'
			}, finetuneOn ? 'Load < 0.35' : _('Frozen Base')));
			sgdG.appendChild(svgEl('text', { x: rx + 14, y: 391, 'class': 'mw-tcn-mono' },
				'RAM Ring ' + samplesCnt + '/' + ringCap + ' · SGD ' + trainSteps + ' · ' + paramsCnt + 'p (1.4 KB)'));
			sgdG.appendChild(svgEl('text', { x: rx + 14, y: 408, 'class': 'mw-tcn-mono' },
				_('Anchor → BASE_WEIGHTS · Zero Flash Wear')));
			vpGroup.appendChild(sgdG);

			/* Feedback arc from Idle SGD back to Conv1d L2 & L1 */
			var fbD1 = 'M ' + rx + ',386 L 718,386 Q 712,386 712,378 L 712,154 Q 712,146 704,146';
			var fbD2 = 'M 712,252 Q 712,244 704,244';
			vpGroup.appendChild(svgEl('path', {
				d: fbD1, fill: 'none', stroke: sgdCol,
				'stroke-width': '1.5', 'stroke-opacity': finetuneOn ? '0.6' : '0.28',
				'stroke-dasharray': '4,4',
				'marker-end': finetuneOn ? 'url(#mw-tcn-arr-good)' : 'url(#mw-tcn-arr-muted)'
			}));
			vpGroup.appendChild(svgEl('path', {
				d: fbD2, fill: 'none', stroke: sgdCol,
				'stroke-width': '1.5', 'stroke-opacity': finetuneOn ? '0.6' : '0.28',
				'stroke-dasharray': '4,4',
				'marker-end': finetuneOn ? 'url(#mw-tcn-arr-good)' : 'url(#mw-tcn-arr-muted)'
			}));
			if (finetuneOn) {
				vpGroup.appendChild(svgEl('path', {
					d: fbD1, fill: 'none', stroke: 'var(--mw-good)',
					'stroke-width': '1.6', 'stroke-opacity': '0.9', 'class': 'mw-tcn-flow-sgd'
				}));
			}

			if (!st.hasAutoFit) {
				if (window.requestAnimationFrame) {
					window.requestAnimationFrame(function() {
						window.requestAnimationFrame(function() {
							var r = stage.getBoundingClientRect();
							if (r && r.width > 40) {
								st.hasAutoFit = true;
								fitView();
							}
						});
					});
				} else {
					st.hasAutoFit = true;
					fitView();
				}
			} else {
				applyTransform();
			}
		}

		st._widget = {
			el: shell,
			update: redraw
		};
	}

	st._widget.update(model);
	return st._widget.el;
}

return baseclass.extend({
	WAN_PALETTE: WAN_PALETTE,
	wanColor: wanColor,
	fmtRateShort: fmtRateShort,
	renderTimeSeriesChart: renderTimeSeriesChart,
	renderDonutChart: renderDonutChart,
	renderFlowPipeline: renderFlowPipeline,
	renderTcnConvGraph: renderTcnConvGraph
});
