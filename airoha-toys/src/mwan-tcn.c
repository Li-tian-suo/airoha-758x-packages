/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * airoha-mwan-tcn — Zero-dependency pure C11 1D-TCN congestion forecaster
 * with pretrained 362-param (1.4 KB) base weights, idle-time L2-anchored SGD
 * fine-tuning, and 3-layer CBF safety shield for Airoha Multi-WAN v2.2.
 */
#define _GNU_SOURCE

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TCN_SEQ_LEN      16
#define TCN_IN_CH        5
#define TCN_H1_CH        8
#define TCN_H2_CH        8
#define TCN_KERNEL       3
#define TCN_OUT_CH       2
#define TCN_RING_CAP     512
#define TCN_STATE_MAGIC  0x54434E31U
#define TCN_STATE_VER    1U
#define TCN_PARAM_COUNT  (TCN_H1_CH * TCN_IN_CH * TCN_KERNEL + TCN_H1_CH + \
                          TCN_H2_CH * TCN_H1_CH * TCN_KERNEL + TCN_H2_CH + \
                          TCN_OUT_CH * (TCN_H2_CH * 2) + TCN_OUT_CH)

#define CBF_MIN_FACTOR   0.25f
#define CBF_MAX_FACTOR   1.50f
#define CBF_MAE_TRIP     0.28f
#define CBF_MIN_OBS      20U
#define DEFAULT_STATE    "/var/run/airoha-multiwan/tcn_state.bin"

typedef struct {
	float w1[TCN_H1_CH * TCN_IN_CH * TCN_KERNEL]; /* 120 */
	float b1[TCN_H1_CH];                           /*   8 */
	float w2[TCN_H2_CH * TCN_H1_CH * TCN_KERNEL]; /* 192 */
	float b2[TCN_H2_CH];                           /*   8 */
	float wh[TCN_OUT_CH * (TCN_H2_CH * 2)];        /*  32 */
	float bh[TCN_OUT_CH];                          /*   2 */
} MwanTcnWeights;

typedef struct {
	float x[TCN_SEQ_LEN][TCN_IN_CH];
	float y[TCN_OUT_CH];
} MwanTcnSample;

typedef struct {
	uint32_t magic;
	uint32_t version;
	MwanTcnWeights w;
	uint32_t ring_head;
	uint32_t ring_count;
	uint64_t inferences;
	uint64_t train_steps;
	uint32_t mae_count;
	uint32_t breaker_tripped;
	float rolling_mae;
	int64_t last_train_ts;
	MwanTcnSample ring[TCN_RING_CAP];
} MwanTcnState;

typedef struct {
	float h1[TCN_SEQ_LEN][TCN_H1_CH];
	float h2[TCN_SEQ_LEN][TCN_H2_CH];
	float pool[TCN_H2_CH * 2];
	int argmax[TCN_H2_CH];
	float y[TCN_OUT_CH];
} MwanTcnCache;

typedef struct {
	float risk;
	float stability;
	float factor;
	int eff_weight;
	int formula_fallback;
} MwanTcnPred;

/* Pretrained base weights (converged offline on multi-WAN congestion & bufferbloat trajectories). */
static const MwanTcnWeights BASE_WEIGHTS = {
	.w1 = {
		-0.526818f,  0.260196f,  0.056955f,  0.029990f,  0.081208f, -0.494685f,  0.336472f, -0.191787f,
		-0.225292f,  0.495825f, -0.374459f, -0.180714f, -0.009250f, -0.099281f, -0.227043f, -0.315008f,
		-0.017349f,  0.004643f,  0.012945f, -0.529999f,  0.168836f, -0.281414f, -0.216982f,  0.311131f,
		-0.068269f,  0.010628f, -0.083528f, -0.012307f, -0.117287f,  0.635042f,  0.378746f,  0.040196f,
		-0.060782f,  0.360529f,  0.301219f, -0.064964f,  0.394867f, -0.188825f,  0.299506f,  0.166323f,
		-0.032494f, -0.138366f,  0.551120f, -0.076321f, -0.383391f, -0.004169f, -0.270457f,  0.029838f,
		 0.145779f, -0.249284f,  0.211635f,  0.478644f,  0.331565f,  0.180968f, -0.074120f,  0.818244f,
		 0.350517f,  0.245084f,  0.296185f,  0.074275f,  0.177418f, -0.010319f,  0.049281f, -0.265296f,
		 0.606525f,  0.329937f,  0.127415f,  0.087664f,  0.330274f, -0.077992f, -0.505274f,  0.017346f,
		 0.127596f, -0.410015f, -0.156649f,  0.223854f, -0.193582f,  0.140097f,  0.003407f,  0.010010f,
		-0.175144f,  0.329925f, -0.315806f, -0.075307f,  0.211774f, -0.342714f,  0.459521f, -0.197100f,
		-0.354222f,  0.072800f,  0.480652f,  0.487594f,  0.260937f,  0.303062f,  0.717878f,  0.393363f,
		 0.396312f,  0.318227f,  0.149356f,  0.492294f,  0.597123f,  0.149914f, -0.299515f,  0.158228f,
		 0.046309f, -0.082734f, -0.038895f,  0.144339f,  0.078113f,  0.700616f,  0.485274f,  0.374732f,
		 0.257645f,  0.190891f, -0.205609f,  0.103111f, -0.473047f,  0.484061f, -0.131566f, -0.502314f
	},
	.b1 = {
		 0.031354f, -0.053937f, -0.043389f,  0.003201f,  0.523875f, -0.071714f,  0.133187f, -0.085437f
	},
	.w2 = {
		 0.198645f,  0.213701f,  0.106926f, -0.279643f,  0.341716f, -0.182968f,  0.367615f,  0.082228f,
		-0.214905f,  0.061977f,  0.061561f,  0.141997f, -0.062675f,  0.092347f,  0.164821f,  0.010915f,
		 0.123017f, -0.203894f, -0.249238f,  0.042960f, -0.494951f,  0.053271f,  0.057015f, -0.224949f,
		 0.010080f, -0.130853f, -0.280516f, -0.061462f,  0.213240f,  0.057938f, -0.061681f, -0.606509f,
		-0.132712f, -0.321529f,  0.130485f, -0.118477f,  0.325045f,  0.246023f,  0.438734f, -0.063959f,
		-0.058306f, -0.176681f,  0.016893f,  0.010123f,  0.315772f,  0.012329f,  0.093803f,  0.205376f,
		 0.130391f, -0.104679f,  0.058698f,  0.269654f, -0.028861f, -0.183420f, -0.038108f, -0.391519f,
		 0.201238f, -0.044997f,  0.117698f, -0.113805f, -0.242335f, -0.178329f, -0.142980f,  0.158453f,
		 0.385825f, -0.048228f, -0.260752f, -0.133486f,  0.403922f, -0.193542f,  0.088351f, -0.146332f,
		-0.187649f,  0.130294f,  0.123088f,  0.019176f,  0.027200f,  0.195601f, -0.038511f, -0.180338f,
		 0.088206f, -0.271326f, -0.180271f,  0.165254f,  0.451901f,  0.125092f,  0.138597f, -0.218793f,
		 0.023863f, -0.218711f,  0.455188f,  0.199571f, -0.021930f,  0.804996f,  0.323555f, -0.003437f,
		 0.059810f, -0.329387f,  0.131822f,  0.106686f, -0.109284f,  0.030472f, -0.438984f, -0.023919f,
		-0.053657f, -0.372137f,  0.221150f, -0.108008f,  0.047533f,  0.151938f, -0.212828f,  0.430616f,
		 0.291079f,  0.247667f, -0.168414f,  0.153479f,  0.393409f, -0.153056f, -0.061706f,  0.145723f,
		 0.070867f, -0.014920f, -0.398512f,  0.162168f, -0.389972f, -0.099883f, -0.479743f,  0.013589f,
		 0.239950f,  0.156866f,  0.054399f,  0.127428f,  0.263467f,  0.417477f,  0.285924f,  0.187459f,
		-0.109803f,  0.236424f, -0.797759f,  0.170500f,  0.805768f, -0.282482f,  0.353847f, -0.144769f,
		 0.390791f,  0.035132f,  0.360527f, -0.258933f,  0.365506f,  0.209835f,  0.368050f, -0.013238f,
		 0.196487f,  0.621652f,  0.562317f, -0.283560f, -0.017158f, -0.055907f,  0.076950f,  0.284973f,
		 0.397591f,  0.255226f,  0.378179f,  0.260745f,  0.081845f,  0.047352f, -0.009372f,  0.124544f,
		 0.270211f, -0.116485f,  0.052483f,  0.183099f,  0.134252f,  0.187821f, -0.355943f,  0.159243f,
		 0.319804f,  0.018516f, -0.007863f, -0.073908f,  0.228222f, -0.242387f,  0.066553f,  0.168488f,
		 0.203564f, -0.042173f,  0.092494f, -0.179611f, -0.472845f, -0.233834f,  0.186789f, -0.211993f
	},
	.b2 = {
		-0.051403f,  0.522187f, -0.082858f, -0.013929f,  0.287047f,  0.418096f, -0.287069f,  0.200892f
	},
	.wh = {
		 0.354474f, -0.385091f,  0.150501f, -0.250314f, -0.184532f, -0.543764f,  0.427085f, -0.345559f,
		 0.291978f, -0.022049f,  0.223235f,  0.862571f, -0.541148f, -0.910459f,  0.341050f, -0.130335f,
		-0.014290f,  0.564110f, -0.462384f,  0.127108f,  0.292410f,  0.183842f, -0.560967f,  0.087178f,
		-0.098044f,  0.735495f,  0.027578f,  0.252358f,  0.203981f,  0.639807f, -0.995604f,  0.250676f
	},
	.bh = {
		-0.397201f,  0.432271f
	}
};

static inline float clampf(float v, float lo, float hi) {
	if (!isfinite(v))
		return lo;
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline float sigmoidf_safe(float z) {
	if (z > 20.0f)
		return 1.0f;
	if (z < -20.0f)
		return 0.0f;
	return 1.0f / (1.0f + expf(-z));
}

static void tcn_state_init(MwanTcnState *st) {
	memset(st, 0, sizeof(*st));
	st->magic = TCN_STATE_MAGIC;
	st->version = TCN_STATE_VER;
	st->w = BASE_WEIGHTS;
}

static int tcn_weights_finite(const MwanTcnWeights *w) {
	const float *p = (const float *)w;
	size_t n = sizeof(*w) / sizeof(float);
	for (size_t i = 0; i < n; i++) {
		if (!isfinite(p[i]) || fabsf(p[i]) > 20.0f)
			return 0;
	}
	return 1;
}

static int tcn_state_load(MwanTcnState *st, const char *path) {
	tcn_state_init(st);
	if (!path || !path[0])
		return 0;
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return 0;
	size_t n = fread(st, 1, sizeof(*st), fp);
	fclose(fp);
	if (n != sizeof(*st) || st->magic != TCN_STATE_MAGIC || st->version != TCN_STATE_VER ||
	    st->ring_head >= TCN_RING_CAP || st->ring_count > TCN_RING_CAP || !tcn_weights_finite(&st->w)) {
		tcn_state_init(st);
		return 0;
	}
	return 1;
}

static int tcn_state_save(const MwanTcnState *st, const char *path) {
	if (!path || !path[0])
		return 0;
	char tmp[512];
	int wn = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (wn <= 0 || (size_t)wn >= sizeof(tmp))
		return -1;
	FILE *fp = fopen(tmp, "wb");
	if (!fp)
		return -1;
	size_t n = fwrite(st, 1, sizeof(*st), fp);
	int rc = fclose(fp);
	if (n != sizeof(*st) || rc != 0) {
		remove(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		remove(tmp);
		return -1;
	}
	return 0;
}

static void tcn_forward(const MwanTcnWeights *w, const float x[TCN_SEQ_LEN][TCN_IN_CH], MwanTcnCache *c) {
	/* Layer 1: Causal Conv1d(5 -> 8, k=3, dilation=1) + ReLU */
	for (int t = 0; t < TCN_SEQ_LEN; t++) {
		for (int oc = 0; oc < TCN_H1_CH; oc++) {
			float s = w->b1[oc];
			for (int k = 0; k < TCN_KERNEL; k++) {
				int tt = t - k;
				if (tt >= 0) {
					for (int ic = 0; ic < TCN_IN_CH; ic++)
						s += w->w1[(oc * TCN_IN_CH + ic) * TCN_KERNEL + k] * x[tt][ic];
				}
			}
			c->h1[t][oc] = s > 0.0f ? s : 0.0f;
		}
	}

	/* Layer 2: Causal Dilated Conv1d(8 -> 8, k=3, dilation=2) + ReLU */
	for (int t = 0; t < TCN_SEQ_LEN; t++) {
		for (int oc = 0; oc < TCN_H2_CH; oc++) {
			float s = w->b2[oc];
			for (int k = 0; k < TCN_KERNEL; k++) {
				int tt = t - k * 2;
				if (tt >= 0) {
					for (int ic = 0; ic < TCN_H1_CH; ic++)
						s += w->w2[(oc * TCN_H1_CH + ic) * TCN_KERNEL + k] * c->h1[tt][ic];
				}
			}
			c->h2[t][oc] = s > 0.0f ? s : 0.0f;
		}
	}

	/* Global Avg + Max Pool -> 16-dim feature */
	for (int ch = 0; ch < TCN_H2_CH; ch++) {
		float sum = 0.0f;
		float mx = -1e9f;
		int mi = 0;
		for (int t = 0; t < TCN_SEQ_LEN; t++) {
			float v = c->h2[t][ch];
			sum += v;
			if (v > mx) {
				mx = v;
				mi = t;
			}
		}
		c->pool[ch] = sum / (float)TCN_SEQ_LEN;
		c->pool[TCN_H2_CH + ch] = mx;
		c->argmax[ch] = mi;
	}

	/* Linear Head (16 -> 2) + Sigmoid */
	for (int o = 0; o < TCN_OUT_CH; o++) {
		float s = w->bh[o];
		for (int i = 0; i < TCN_H2_CH * 2; i++)
			s += w->wh[o * (TCN_H2_CH * 2) + i] * c->pool[i];
		c->y[o] = sigmoidf_safe(s);
	}
}

static void tcn_sgd_step(MwanTcnWeights *w, const MwanTcnSample *smp, float lr, float l2_anchor) {
	MwanTcnCache c;
	tcn_forward(w, smp->x, &c);

	float dy[TCN_OUT_CH];
	for (int o = 0; o < TCN_OUT_CH; o++) {
		float err = c.y[o] - smp->y[o];
		dy[o] = clampf(err * c.y[o] * (1.0f - c.y[o]), -1.0f, 1.0f);
	}

	float dpool[TCN_H2_CH * 2];
	memset(dpool, 0, sizeof(dpool));
	for (int o = 0; o < TCN_OUT_CH; o++) {
		float g_bh = dy[o] + l2_anchor * (w->bh[o] - BASE_WEIGHTS.bh[o]);
		w->bh[o] -= lr * clampf(g_bh, -1.0f, 1.0f);
		for (int i = 0; i < TCN_H2_CH * 2; i++) {
			int idx = o * (TCN_H2_CH * 2) + i;
			dpool[i] += w->wh[idx] * dy[o];
			float g = dy[o] * c.pool[i] + l2_anchor * (w->wh[idx] - BASE_WEIGHTS.wh[idx]);
			w->wh[idx] -= lr * clampf(g, -1.0f, 1.0f);
		}
	}

	float dh2[TCN_SEQ_LEN][TCN_H2_CH];
	for (int ch = 0; ch < TCN_H2_CH; ch++) {
		float gavg = dpool[ch] / (float)TCN_SEQ_LEN;
		for (int t = 0; t < TCN_SEQ_LEN; t++)
			dh2[t][ch] = gavg;
		dh2[c.argmax[ch]][ch] += dpool[TCN_H2_CH + ch];
		for (int t = 0; t < TCN_SEQ_LEN; t++) {
			if (c.h2[t][ch] <= 0.0f)
				dh2[t][ch] = 0.0f;
		}
	}

	float dh1[TCN_SEQ_LEN][TCN_H1_CH];
	memset(dh1, 0, sizeof(dh1));
	for (int t = 0; t < TCN_SEQ_LEN; t++) {
		for (int oc = 0; oc < TCN_H2_CH; oc++) {
			float g = dh2[t][oc];
			if (g == 0.0f)
				continue;
			float gb = g + l2_anchor * (w->b2[oc] - BASE_WEIGHTS.b2[oc]);
			w->b2[oc] -= lr * clampf(gb, -1.0f, 1.0f);
			for (int k = 0; k < TCN_KERNEL; k++) {
				int tt = t - k * 2;
				if (tt >= 0) {
					for (int ic = 0; ic < TCN_H1_CH; ic++) {
						int idx = (oc * TCN_H1_CH + ic) * TCN_KERNEL + k;
						dh1[tt][ic] += w->w2[idx] * g;
						float gw = g * c.h1[tt][ic] + l2_anchor * (w->w2[idx] - BASE_WEIGHTS.w2[idx]);
						w->w2[idx] -= lr * clampf(gw, -1.0f, 1.0f);
					}
				}
			}
		}
	}

	for (int t = 0; t < TCN_SEQ_LEN; t++) {
		for (int oc = 0; oc < TCN_H1_CH; oc++) {
			if (c.h1[t][oc] <= 0.0f)
				continue;
			float g = dh1[t][oc];
			if (g == 0.0f)
				continue;
			float gb = g + l2_anchor * (w->b1[oc] - BASE_WEIGHTS.b1[oc]);
			w->b1[oc] -= lr * clampf(gb, -1.0f, 1.0f);
			for (int k = 0; k < TCN_KERNEL; k++) {
				int tt = t - k;
				if (tt >= 0) {
					for (int ic = 0; ic < TCN_IN_CH; ic++) {
						int idx = (oc * TCN_IN_CH + ic) * TCN_KERNEL + k;
						float gw = g * smp->x[tt][ic] + l2_anchor * (w->w1[idx] - BASE_WEIGHTS.w1[idx]);
						w->w1[idx] -= lr * clampf(gw, -1.0f, 1.0f);
					}
				}
			}
		}
	}
}

static void tcn_observe_sample(MwanTcnState *st, const float x[TCN_SEQ_LEN][TCN_IN_CH], float lbl_cong, float lbl_stab) {
	MwanTcnCache c;
	tcn_forward(&st->w, x, &c);
	float err = 0.5f * (fabsf(c.y[0] - lbl_cong) + fabsf(c.y[1] - lbl_stab));
	if (st->mae_count == 0)
		st->rolling_mae = err;
	else
		st->rolling_mae = 0.85f * st->rolling_mae + 0.15f * err;
	if (st->mae_count < 1000000U)
		st->mae_count++;

	if (st->mae_count >= CBF_MIN_OBS && st->rolling_mae > CBF_MAE_TRIP)
		st->breaker_tripped = 1;
	else if (st->breaker_tripped && st->rolling_mae < (CBF_MAE_TRIP * 0.65f))
		st->breaker_tripped = 0;

	MwanTcnSample *slot = &st->ring[st->ring_head];
	memcpy(slot->x, x, sizeof(slot->x));
	slot->y[0] = clampf(lbl_cong, 0.0f, 1.0f);
	slot->y[1] = clampf(lbl_stab, 0.0f, 1.0f);
	st->ring_head = (st->ring_head + 1U) % TCN_RING_CAP;
	if (st->ring_count < TCN_RING_CAP)
		st->ring_count++;
}

static int tcn_idle_finetune(MwanTcnState *st, int steps, float lr, float l2_anchor) {
	if (st->ring_count < 32U || steps <= 0)
		return 0;
	MwanTcnWeights backup = st->w;
	uint32_t seed = (uint32_t)(st->inferences ^ (st->train_steps * 2654435761U) ^ 0x9E3779B9U);
	for (int s = 0; s < steps; s++) {
		seed = seed * 1664525U + 1013904223U;
		uint32_t idx = seed % st->ring_count;
		tcn_sgd_step(&st->w, &st->ring[idx], lr, l2_anchor);
	}
	if (!tcn_weights_finite(&st->w)) {
		st->w = backup;
		return 0;
	}
	st->train_steps += (uint64_t)steps;
	st->last_train_ts = (int64_t)time(NULL);
	return steps;
}

static MwanTcnPred tcn_predict_wan(MwanTcnState *st, const float x[TCN_SEQ_LEN][TCN_IN_CH], int base_weight) {
	MwanTcnCache c;
	tcn_forward(&st->w, x, &c);
	st->inferences++;

	MwanTcnPred out;
	out.risk = clampf(c.y[0], 0.0f, 1.0f);
	out.stability = clampf(c.y[1], 0.0f, 1.0f);
	out.formula_fallback = st->breaker_tripped ? 1 : 0;

	float raw_factor;
	if (!st->breaker_tripped) {
		float pressure = 0.70f * out.risk + 0.30f * (1.0f - out.stability);
		raw_factor = 1.25f - 1.15f * pressure;
	} else {
		/* CBF Circuit Breaker fallback: pure deterministic delta_rtt & loss formula */
		float drtt = x[TCN_SEQ_LEN - 1][2];
		float loss = x[TCN_SEQ_LEN - 1][4];
		raw_factor = 1.0f - 0.50f * drtt - 0.50f * loss;
	}

	out.factor = clampf(raw_factor, CBF_MIN_FACTOR, CBF_MAX_FACTOR);
	int bw = base_weight < 1 ? 1 : (base_weight > 100 ? 100 : base_weight);
	int ew = (int)lroundf((float)bw * out.factor);
	if (ew < 1)
		ew = 1;
	if (ew > 100)
		ew = 100;
	out.eff_weight = ew;
	return out;
}

#define PROBE_MAX_WANS 16

typedef struct {
	char id[32];
	char dev[IFNAMSIZ];
	char src_ip[64];
	uint32_t mark;
} MwanTcpProbeWan;

typedef struct {
	char id[32];
	int ok;
	double rtt_ms;
	char err[32];
} MwanTcpProbeRes;

static double mono_ms_now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void close_rst(int fd) {
	if (fd < 0)
		return;
	struct linger lg;
	lg.l_onoff = 1;
	lg.l_linger = 0;
	(void)setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
	close(fd);
}

/*
 * Concurrent non-blocking multi-WAN TCP handshake RTT prober.
 * Measures real SYN -> SYN-ACK latency across up to PROBE_MAX_WANS interfaces in
 * parallel via SO_BINDTODEVICE / SO_MARK / source IP bind + poll().
 */
static int mwan_probe_tcp_multi(const char *dst_ip, int port, int timeout_ms,
                                const MwanTcpProbeWan *wans, int n_wans,
                                MwanTcpProbeRes *out) {
	struct in_addr dst_addr;
	if (!dst_ip || inet_pton(AF_INET, dst_ip, &dst_addr) != 1 || port < 1 || port > 65535)
		return -1;
	if (n_wans < 1)
		return 0;
	if (n_wans > PROBE_MAX_WANS)
		n_wans = PROBE_MAX_WANS;
	if (timeout_ms < 50)
		timeout_ms = 50;
	if (timeout_ms > 5000)
		timeout_ms = 5000;

	int fds[PROBE_MAX_WANS];
	double t0[PROBE_MAX_WANS];
	int active = 0;

	struct sockaddr_in dsa;
	memset(&dsa, 0, sizeof(dsa));
	dsa.sin_family = AF_INET;
	dsa.sin_port = htons((uint16_t)port);
	dsa.sin_addr = dst_addr;

	for (int i = 0; i < n_wans; i++) {
		fds[i] = -1;
		t0[i] = 0.0;
		memset(&out[i], 0, sizeof(out[i]));
		snprintf(out[i].id, sizeof(out[i].id), "%.*s", (int)(sizeof(out[i].id) - 1), wans[i].id);
		out[i].ok = 0;
		out[i].rtt_ms = -1.0;

		int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd < 0) {
			snprintf(out[i].err, sizeof(out[i].err), "socket");
			continue;
		}
		if (wans[i].dev[0] != '\0') {
			if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, wans[i].dev,
			               (socklen_t)(strlen(wans[i].dev) + 1)) != 0) {
				snprintf(out[i].err, sizeof(out[i].err), "binddev");
				close(fd);
				continue;
			}
		}
		if (wans[i].mark != 0U) {
			uint32_t mk = wans[i].mark;
			if (setsockopt(fd, SOL_SOCKET, SO_MARK, &mk, sizeof(mk)) != 0) {
				snprintf(out[i].err, sizeof(out[i].err), "mark");
				close(fd);
				continue;
			}
		}
		if (wans[i].src_ip[0] != '\0') {
			struct sockaddr_in ssa;
			memset(&ssa, 0, sizeof(ssa));
			ssa.sin_family = AF_INET;
			ssa.sin_port = 0;
			if (inet_pton(AF_INET, wans[i].src_ip, &ssa.sin_addr) == 1) {
				if (bind(fd, (struct sockaddr *)&ssa, sizeof(ssa)) != 0) {
					snprintf(out[i].err, sizeof(out[i].err), "bindip");
					close(fd);
					continue;
				}
			}
		}

		t0[i] = mono_ms_now();
		int rc = connect(fd, (struct sockaddr *)&dsa, sizeof(dsa));
		if (rc == 0) {
			out[i].ok = 1;
			out[i].rtt_ms = mono_ms_now() - t0[i];
			if (out[i].rtt_ms < 0.05)
				out[i].rtt_ms = 0.1;
			close_rst(fd);
		} else if (errno == EINPROGRESS) {
			fds[i] = fd;
			active++;
		} else {
			snprintf(out[i].err, sizeof(out[i].err), "%s",
			         errno == ECONNREFUSED ? "refused" : "connect");
			close(fd);
		}
	}

	double deadline = mono_ms_now() + (double)timeout_ms;
	while (active > 0) {
		double rem = deadline - mono_ms_now();
		if (rem <= 0.0)
			break;

		struct pollfd pfds[PROBE_MAX_WANS];
		int idx_map[PROBE_MAX_WANS];
		int nfds = 0;
		for (int i = 0; i < n_wans; i++) {
			if (fds[i] >= 0) {
				pfds[nfds].fd = fds[i];
				pfds[nfds].events = POLLOUT;
				pfds[nfds].revents = 0;
				idx_map[nfds] = i;
				nfds++;
			}
		}
		int prc = poll(pfds, (nfds_t)nfds, (int)(rem + 1.0));
		if (prc < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (prc == 0)
			break;

		double now = mono_ms_now();
		for (int k = 0; k < nfds; k++) {
			if (pfds[k].revents == 0)
				continue;
			int i = idx_map[k];
			int so_err = 0;
			socklen_t slen = sizeof(so_err);
			if (getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
				out[i].ok = 1;
				out[i].rtt_ms = now - t0[i];
				if (out[i].rtt_ms < 0.05)
					out[i].rtt_ms = 0.1;
			} else {
				snprintf(out[i].err, sizeof(out[i].err), "%s",
				         so_err == ECONNREFUSED ? "refused" :
				         (so_err == ENETUNREACH ? "unreach" : "error"));
			}
			close_rst(fds[i]);
			fds[i] = -1;
			active--;
		}
	}

	for (int i = 0; i < n_wans; i++) {
		if (fds[i] >= 0) {
			snprintf(out[i].err, sizeof(out[i].err), "timeout");
			close_rst(fds[i]);
			fds[i] = -1;
		}
	}
	return n_wans;
}

#ifndef MWAN_TCN_NO_MAIN
static float read_loadavg_1m(void) {
	FILE *fp = fopen("/proc/loadavg", "r");
	if (!fp)
		return 0.0f;
	float l1 = 0.0f;
	if (fscanf(fp, "%f", &l1) != 1)
		l1 = 0.0f;
	fclose(fp);
	return l1;
}

static void print_json_str(const char *s) {
	putchar('"');
	for (const char *p = s; *p; p++) {
		if (*p == '"' || *p == '\\')
			putchar('\\');
		if ((unsigned char)*p >= 0x20)
			putchar(*p);
	}
	putchar('"');
}

int main(int argc, char **argv) {
	const char *cmd = (argc > 1) ? argv[1] : "infer";
	const char *state_path = DEFAULT_STATE;
	int do_train = 0;
	float max_load = 0.35f;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--state") == 0 && i + 1 < argc) {
			state_path = argv[++i];
		} else if (strcmp(argv[i], "--train") == 0) {
			do_train = 1;
		} else if (strcmp(argv[i], "--max-load") == 0 && i + 1 < argc) {
			max_load = strtof(argv[++i], NULL);
		}
	}

	if (strcmp(cmd, "probe-tcp") == 0) {
		const char *dst_ip = "";
		int port = 443;
		int timeout_ms = 900;
		MwanTcpProbeWan wans[PROBE_MAX_WANS];
		MwanTcpProbeRes res[PROBE_MAX_WANS];
		int n_wans = 0;

		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) {
				dst_ip = argv[++i];
			} else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
				port = atoi(argv[++i]);
			} else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
				timeout_ms = atoi(argv[++i]);
			} else if (strcmp(argv[i], "--wan") == 0 && i + 1 < argc && n_wans < PROBE_MAX_WANS) {
				/* Format: <id>:<dev>:<src_ip>:<mark_hex> */
				char buf[160];
				snprintf(buf, sizeof(buf), "%s", argv[++i]);
				MwanTcpProbeWan *w = &wans[n_wans];
				memset(w, 0, sizeof(*w));
				char *p1 = strchr(buf, ':');
				char *p2 = p1 ? strchr(p1 + 1, ':') : NULL;
				char *p3 = p2 ? strchr(p2 + 1, ':') : NULL;
				if (p1) *p1 = '\0';
				if (p2) *p2 = '\0';
				if (p3) *p3 = '\0';
				snprintf(w->id, sizeof(w->id), "%.*s", (int)(sizeof(w->id) - 1), buf);
				if (p1) snprintf(w->dev, sizeof(w->dev), "%.*s", (int)(sizeof(w->dev) - 1), p1 + 1);
				if (p2) snprintf(w->src_ip, sizeof(w->src_ip), "%.*s", (int)(sizeof(w->src_ip) - 1), p2 + 1);
				if (p3 && p3[1] != '\0') w->mark = (uint32_t)strtoul(p3 + 1, NULL, 0);
				if (w->id[0] != '\0')
					n_wans++;
			}
		}

		int cnt = mwan_probe_tcp_multi(dst_ip, port, timeout_ms, wans, n_wans, res);
		if (cnt < 0) {
			printf("{\"ok\":false,\"error\":\"invalid_args\"}\n");
			return 1;
		}
		printf("{\"ok\":true,\"ip\":");
		print_json_str(dst_ip);
		printf(",\"port\":%d,\"results\":[", port);
		for (int i = 0; i < cnt; i++) {
			if (i > 0)
				putchar(',');
			printf("{\"id\":");
			print_json_str(res[i].id);
			if (res[i].ok) {
				printf(",\"ok\":true,\"rtt_ms\":%.1f}", res[i].rtt_ms);
			} else {
				printf(",\"ok\":false,\"err\":");
				print_json_str(res[i].err[0] ? res[i].err : "error");
				putchar('}');
			}
		}
		printf("]}\n");
		return 0;
	}

	MwanTcnState *st = calloc(1, sizeof(*st));
	if (!st) {
		fprintf(stderr, "OOM\n");
		return 1;
	}

	if (strcmp(cmd, "reset") == 0) {
		tcn_state_init(st);
		int rc = tcn_state_save(st, state_path);
		printf("{\"ok\":%s,\"action\":\"reset\",\"params\":%d}\n", rc == 0 ? "true" : "false", TCN_PARAM_COUNT);
		free(st);
		return rc == 0 ? 0 : 1;
	}

	if (strcmp(cmd, "selftest") == 0) {
		tcn_state_init(st);
		float idle_x[TCN_SEQ_LEN][TCN_IN_CH];
		float cong_x[TCN_SEQ_LEN][TCN_IN_CH];
		for (int t = 0; t < TCN_SEQ_LEN; t++) {
			idle_x[t][0] = 0.05f; idle_x[t][1] = 0.02f; idle_x[t][2] = 0.01f; idle_x[t][3] = 0.01f; idle_x[t][4] = 0.0f;
			cong_x[t][0] = clampf(0.20f + 0.05f * (float)t, 0.0f, 1.0f);
			cong_x[t][1] = clampf(0.20f + 0.05f * (float)t, 0.0f, 1.0f);
			cong_x[t][2] = clampf(0.05f + 0.05f * (float)t, 0.0f, 1.0f);
			cong_x[t][3] = clampf(0.05f + 0.03f * (float)t, 0.0f, 1.0f);
			cong_x[t][4] = t > 10 ? 0.02f * (float)(t - 10) : 0.0f;
		}
		struct timespec ts0, ts1;
		clock_gettime(CLOCK_MONOTONIC, &ts0);
		MwanTcnPred p_idle = tcn_predict_wan(st, idle_x, 10);
		MwanTcnPred p_cong = tcn_predict_wan(st, cong_x, 10);
		clock_gettime(CLOCK_MONOTONIC, &ts1);
		double us = (double)(ts1.tv_sec - ts0.tv_sec) * 1e6 + (double)(ts1.tv_nsec - ts0.tv_nsec) / 1e3;
		int ok = (p_idle.risk < 0.25f && p_cong.risk > 0.75f && p_idle.factor > p_cong.factor);
		printf("{\"ok\":%s,\"params\":%d,\"weights_bytes\":%zu,\"state_kb\":%zu,\"infer_2wan_us\":%.1f,"
		       "\"idle\":{\"risk\":%.3f,\"stab\":%.3f,\"factor\":%.3f,\"eff_w\":%d},"
		       "\"cong\":{\"risk\":%.3f,\"stab\":%.3f,\"factor\":%.3f,\"eff_w\":%d}}\n",
		       ok ? "true" : "false", TCN_PARAM_COUNT, sizeof(MwanTcnWeights), sizeof(MwanTcnState) / 1024U, us,
		       p_idle.risk, p_idle.stability, p_idle.factor, p_idle.eff_weight,
		       p_cong.risk, p_cong.stability, p_cong.factor, p_cong.eff_weight);
		free(st);
		return ok ? 0 : 1;
	}

	tcn_state_load(st, state_path);

	/* Parse stdin TSV protocol:
	 *   WAN <id> <base_w> <has_lbl> <lbl_cong> <lbl_stab> <seq_len>
	 *   <rx> <tx> <drtt> <jit> <loss>   (seq_len lines)
	 */
	typedef struct {
		char id[32];
		MwanTcnPred pred;
	} WanOut;
	WanOut outs[32];
	int n_outs = 0;

	char line[256];
	while (fgets(line, sizeof(line), stdin)) {
		char wid[32];
		int base_w = 1, has_lbl = 0, seq_len = 0;
		float lbl_c = 0.0f, lbl_s = 1.0f;
		if (sscanf(line, "WAN %31s %d %d %f %f %d", wid, &base_w, &has_lbl, &lbl_c, &lbl_s, &seq_len) != 6)
			continue;
		if (seq_len < 1)
			seq_len = 1;
		if (seq_len > TCN_SEQ_LEN)
			seq_len = TCN_SEQ_LEN;

		float raw[TCN_SEQ_LEN][TCN_IN_CH];
		int got = 0;
		for (int i = 0; i < seq_len; i++) {
			if (!fgets(line, sizeof(line), stdin))
				break;
			float f0 = 0, f1 = 0, f2 = 0, f3 = 0, f4 = 0;
			if (sscanf(line, "%f %f %f %f %f", &f0, &f1, &f2, &f3, &f4) >= 5) {
				raw[got][0] = clampf(f0, 0.0f, 1.0f);
				raw[got][1] = clampf(f1, 0.0f, 1.0f);
				raw[got][2] = clampf(f2, 0.0f, 1.0f);
				raw[got][3] = clampf(f3, 0.0f, 1.0f);
				raw[got][4] = clampf(f4, 0.0f, 1.0f);
				got++;
			}
		}
		if (got <= 0)
			continue;

		float seq[TCN_SEQ_LEN][TCN_IN_CH];
		int pad = TCN_SEQ_LEN - got;
		for (int t = 0; t < pad; t++)
			memcpy(seq[t], raw[0], sizeof(raw[0]));
		for (int t = 0; t < got; t++)
			memcpy(seq[pad + t], raw[t], sizeof(raw[0]));

		if (has_lbl)
			tcn_observe_sample(st, seq, clampf(lbl_c, 0.0f, 1.0f), clampf(lbl_s, 0.0f, 1.0f));

		if (n_outs < 32) {
			snprintf(outs[n_outs].id, sizeof(outs[n_outs].id), "%s", wid);
			outs[n_outs].pred = tcn_predict_wan(st, seq, base_w);
			n_outs++;
		}
	}

	float load1 = read_loadavg_1m();
	int trained_now = 0;
	if (do_train && load1 <= max_load && st->ring_count >= 32U)
		trained_now = tcn_idle_finetune(st, 12, 0.004f, 0.02f);

	tcn_state_save(st, state_path);

	printf("{\"ok\":true,\"params\":%d,\"weights_bytes\":%zu,\"state_kb\":%zu,"
	       "\"inferences\":%llu,\"train_steps\":%llu,\"samples\":%u,"
	       "\"rolling_mae\":%.4f,\"breaker_tripped\":%s,\"load1\":%.2f,\"trained_now\":%d,\"wans\":{",
	       TCN_PARAM_COUNT, sizeof(MwanTcnWeights), sizeof(MwanTcnState) / 1024U,
	       (unsigned long long)st->inferences, (unsigned long long)st->train_steps, st->ring_count,
	       st->rolling_mae, st->breaker_tripped ? "true" : "false", load1, trained_now);
	for (int i = 0; i < n_outs; i++) {
		if (i > 0)
			putchar(',');
		print_json_str(outs[i].id);
		printf(":{\"risk\":%.3f,\"stability\":%.3f,\"factor\":%.3f,\"eff_weight\":%d,\"formula_fallback\":%s}",
		       outs[i].pred.risk, outs[i].pred.stability, outs[i].pred.factor,
		       outs[i].pred.eff_weight, outs[i].pred.formula_fallback ? "true" : "false");
	}
	printf("}}\n");

	free(st);
	return 0;
}
#endif
