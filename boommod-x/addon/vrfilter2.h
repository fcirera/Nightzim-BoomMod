// ---------------------------------------------------------------- VR: pose da cabeca estavel (v32)
// Substitui head_filter/pos_filter da v31. Mudancas:
//  1. a camera lida do jogo so vale se tiver a "assinatura" do olho (comprimentos e descentro da projecao); capturas de outras
//     passadas (sombra, pod, espelho, olho trocado) sao descartadas na hora, sem depender do salto de angulo
//  2. a rotacao do Lua e extrapolada (velocidade angular dos ultimos ticks, com o relogio da simulacao), e a cabeca e guardada
//     relativa a essa base: aceitar/rejeitar capturas nao faz mais o desenho pular pelo atraso do tick do Lua
//  3. descartadas muitas capturas seguidas, mantem a ultima pose da cabeca (nao volta para "so o Lua", que fazia a explosao
//     seguir a camera); a extrapolacao da velocidade da cabeca decai
//  4. a posicao do Lua e extrapolada pelo relogio da simulacao (cam.t) e nao pelo instante em que o add-on percebeu o tick
//  5. a segunda vista do mesmo quadro serve de testemunha: se concorda com a vista ja aceita do outro olho, vale
// Precisa de: struct Cam {p,x,y,z,t}, struct VP3 {A,B,C,nearv,ok}, vlen3(), qpc_s(), GetTickCount(), logf().
struct Sig { bool ok = false; float len[3] = {1, 1, 1}, offB = 0, offC = 0; };
struct HeadSt { bool ok = false; float c[3][3] = {}, vel[3][3] = {}, len[3] = {1, 1, 1}; double tq = 0; Sig sig, cand; int ncand = 0; bool acc_now = false; double tacc = 0; float wc[3][3] = {}; };
static HeadSt g_head[2];
// ---- rotacao e posicao do Lua com o relogio da simulacao
struct LuaTrk
{
	bool ok = false; double t = 0, tprev = 0, wall = 0, wallprev = 0, lag = 0, p[3] = {}, pprev[3] = {}, v[3] = {};
	double M[3][3] = {}, Mp[3][3] = {}, w[3] = {};	// base (frente, cima, direita) no tick atual e no anterior; w = velocidade angular (rad/s, mundo)
};
static LuaTrk g_lt;
struct TickRing { double t[24], p[24][3]; int n = 0, head = 0; void clear() { n = 0; head = 0; } void push(double tt, const double *pp) { t[head] = tt; memcpy(p[head], pp, 24); head = (head + 1) % 24; if (n < 24) n++; } };
static TickRing g_ring;
static void lt_mul_t(const double A[3][3], const double B[3][3], double C[3][3])	// C = A * B^T (linhas = eixos)
{
	for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) C[i][j] = A[i][0] * B[j][0] + A[i][1] * B[j][1] + A[i][2] * B[j][2];
}
static void lt_update(const Cam &raw, double wall)
{
	LuaTrk &L = g_lt;
	const double *bx[3] = {raw.x, raw.y, raw.z};
	if (!L.ok)
	{
		L.ok = true; g_ring.clear(); g_ring.push(raw.t, raw.p); L.t = L.tprev = raw.t; L.wall = L.wallprev = wall; L.lag = wall - raw.t;
		memcpy(L.p, raw.p, 24); memcpy(L.pprev, raw.p, 24);
		for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) L.M[i][j] = L.Mp[i][j] = bx[i][j];
		return;
	}
	bool tick = raw.t != L.t;
	if (!tick) { for (int i = 0; i < 3; i++) if (raw.p[i] != L.p[i]) tick = true; }
	if (!tick) return;
	double ds = raw.t - L.t, dw = wall - L.wall;
	bool bad = !(ds > 1e-4 && ds < 0.25);
	if (bad)
	{	// relogio da simulacao parou, voltou ou saltou (pausa, teletransporte, carga): recomeca sem velocidade
		g_ring.clear(); g_ring.push(raw.t, raw.p); L.tprev = L.t = raw.t; L.wallprev = L.wall = wall; L.lag = wall - raw.t;
		memcpy(L.p, raw.p, 24); memcpy(L.pprev, raw.p, 24); memset(L.v, 0, sizeof L.v); memset(L.w, 0, sizeof L.w);
		for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) L.M[i][j] = L.Mp[i][j] = bx[i][j];
		return;
	}
	g_ring.push(raw.t, raw.p);
	// velocidade linear
	for (int i = 0; i < 3; i++) L.v[i] = (raw.p[i] - L.p[i]) / ds;
	memcpy(L.pprev, L.p, 24); memcpy(L.p, raw.p, 24);
	// velocidade angular: rotacao que leva a base anterior na atual
	memcpy(L.Mp, L.M, sizeof L.M);
	for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) L.M[i][j] = bx[i][j];
	double D[3][3]; lt_mul_t(L.M, L.Mp, D);	// D[i][j] = eixo_i(atual) . eixo_j(anterior)
	// rotacao Q com Q * eixo_j(anterior) = eixo_j(atual): como linhas sao eixos, usamos o vetor de rotacao pela parte antissimetrica
	double tr = D[0][0] + D[1][1] + D[2][2];
	double cs = std::max(-1.0, std::min(1.0, (tr - 1.0) * 0.5));
	double ang = acos(cs);
	double ax[3] = {0, 0, 0};
	// eixo no referencial do mundo: v = sum_i (eixo_atual_i x eixo_anterior_i) (proporcional a sen(ang) * eixo)
	for (int i = 0; i < 3; i++)
	{
		const double *a = L.Mp[i], *b = L.M[i];
		ax[0] += a[1] * b[2] - a[2] * b[1]; ax[1] += a[2] * b[0] - a[0] * b[2]; ax[2] += a[0] * b[1] - a[1] * b[0];
	}
	double al = sqrt(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
	if (al > 1e-12 && ang > 1e-9) for (int k = 0; k < 3; k++) L.w[k] = ax[k] / al * ang / ds; else memset(L.w, 0, sizeof L.w);
	L.tprev = L.t; L.t = raw.t; L.wallprev = L.wall; L.wall = wall;
	double lag = wall - raw.t;
	L.lag = std::min(L.lag + 2e-4 * dw, lag);	// menor atraso visto = instante em que o tick nasceu (deriva lenta para o relogio nao travar)
}
// tempo (s) desde o tick do Lua pelo relogio da simulacao, limitado; some devagar se o tick demora (pausa)
static double lt_age(double wall)
{
	LuaTrk &L = g_lt;
	double now_sim = wall - L.lag, ex = now_sim - L.t;
	if (ex < 0) ex = 0;
	double idle = wall - L.wall;	// ha quanto tempo nao chega tick
	double fade = idle < 0.10 ? 1.0 : (idle > 0.20 ? 0.0 : 1.0 - (idle - 0.10) / 0.10);
	return std::min(ex, 0.12) * fade;
}
static void rot_axis(const double *v, double a, const double *x, double *o)	// Rodrigues: gira x em torno do eixo unitario v por a
{
	double c = cos(a), s = sin(a), d = v[0] * x[0] + v[1] * x[1] + v[2] * x[2];
	double cr[3] = {v[1] * x[2] - v[2] * x[1], v[2] * x[0] - v[0] * x[2], v[0] * x[1] - v[1] * x[0]};
	for (int k = 0; k < 3; k++) o[k] = x[k] * c + cr[k] * s + v[k] * d * (1 - c);
}
static void lt_basis(double wall, double B[3][3])	// base do Lua (frente, cima, direita) extrapolada ate agora
{
	LuaTrk &L = g_lt; double ex = lt_age(wall);
	double wl = sqrt(L.w[0] * L.w[0] + L.w[1] * L.w[1] + L.w[2] * L.w[2]);
	for (int i = 0; i < 3; i++)
	{
		if (wl > 1e-9 && ex > 0) { double u[3] = {L.w[0] / wl, L.w[1] / wl, L.w[2] / wl}; rot_axis(u, wl * ex, L.M[i], B[i]); }
		else for (int k = 0; k < 3; k++) B[i][k] = L.M[i][k];
	}
}
static int g_dbg_acc = 0, g_dbg_sig = 0, g_dbg_brw = 0; static float g_dbg_ang = 0.f;
static FILE *g_rec = nullptr; static int g_rec_n = 0; static int g_rec_chk = 0;
static bool rec_on() { if (!g_rec_chk) { g_rec_chk = 1; extern std::string g_dir_ref(); std::string d = g_dir_ref(); if (GetFileAttributesA((d + "vrcsv.txt").c_str()) != INVALID_FILE_ATTRIBUTES) { g_rec = fopen((d + "vr_head.csv").c_str(), "w"); if (g_rec) fprintf(g_rec, "k,tn,a,b,c,d,e,f,g,h,i,j,k2,l,m,n,o,p,q,r,s,t,u\n"); } } return g_rec != nullptr; }
static void head_filter_impl(int idx, const Cam &lua, VP3 &vp)
{
	(void)lua;
	if (idx < 0 || idx > 1) return;
	HeadSt &H = g_head[idx], &O = g_head[1 - idx];
	double tn = qpc_s();
	double Lbd[3][3]; lt_basis(tn, Lbd);
	float Lb[3][3]; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) Lb[i][j] = (float)Lbd[i][j];
	float *V[3] = {vp.A, vp.B, vp.C};
	float c[3][3], ln[3];
	for (int i = 0; i < 3; i++)
	{
		ln[i] = vlen3(V[i]);
		for (int j = 0; j < 3; j++) c[i][j] = V[i][0] * Lb[j][0] + V[i][1] * Lb[j][1] + V[i][2] * Lb[j][2];
	}
	H.acc_now = false;
	// ---- assinatura do olho: comprimentos (meio campo, plano) e descentro da projecao
	Sig s; bool plaus = ln[0] > 1e-6f && ln[1] > 0.2f && ln[2] > 0.2f && ln[1] < 6.f && ln[2] < 6.f;
	if (plaus)
	{
		s.len[0] = ln[0]; s.len[1] = ln[1]; s.len[2] = ln[2];
		s.offB = (V[0][0] * V[1][0] + V[0][1] * V[1][1] + V[0][2] * V[1][2]) / ln[1];
		s.offC = (V[0][0] * V[2][0] + V[0][1] * V[2][1] + V[0][2] * V[2][2]) / ln[2];
		float ob = (V[1][0] * V[2][0] + V[1][1] * V[2][1] + V[1][2] * V[2][2]) / (ln[1] * ln[2]);
		if (fabsf(ob) > 0.08f) plaus = false;	// direita e cima tem de ser perpendiculares
		s.ok = true;
	}
	auto sigmatch = [](const Sig &a, const Sig &b) {
		for (int i = 0; i < 3; i++) if (fabsf(a.len[i] - b.len[i]) > 0.03f * b.len[i] + 0.005f) return false;
		return fabsf(a.offB - b.offB) <= 0.03f && fabsf(a.offC - b.offC) <= 0.03f; };
	bool sig_ok = plaus;
	if (plaus && H.sig.ok && !sigmatch(s, H.sig))
	{
		sig_ok = false;
		// uma assinatura nova e repetida por ~1 s e outra vista legitima (outro FOV/zoom): aprende
		if (H.cand.ok && sigmatch(s, H.cand)) { if (++H.ncand >= 900 && (!O.sig.ok || O.sig.offB * s.offB < 0.f)) { H.sig = s; H.ncand = 0; sig_ok = true; } } else { H.cand = s; H.ncand = 1; }
	}
	else if (plaus) H.ncand = 0;
	bool accept = sig_ok; double dt = tn - H.tq; float ang = 0.f;
	// angulo maximo entre as tres linhas (frente, direita, cima) de duas poses: pega tambem eixos girados em torno da frente
	auto rows_ang = [](const float a[3][3], const float b[3][3]) {
		float m = 0.f;
		for (int i = 0; i < 3; i++)
		{
			float la = vlen3(a[i]), lb = vlen3(b[i]); if (la < 1e-6f || lb < 1e-6f) return 180.f;
			float d = (a[i][0] * b[i][0] + a[i][1] * b[i][1] + a[i][2] * b[i][2]) / (la * lb);
			m = std::max(m, acosf(std::max(-1.f, std::min(1.f, d))) * 57.29578f);
		}
		return m; };
	g_dbg_sig = sig_ok; g_dbg_ang = 0.f; g_dbg_brw = 0;
	if (accept && H.ok)
	{
		float pr[3][3]; double ex = std::min(dt, 0.15);
		for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) pr[i][j] = H.c[i][j] + H.vel[i][j] * (float)ex;
		ang = rows_ang(c, pr); g_dbg_ang = ang;
		float lim = (float)std::min(60.0, 4.0 + 400.0 * dt);
		if (ang > lim && dt < 1.5)
		{	// testemunha: o outro olho aceitou neste quadro uma pose que concorda com esta
			bool ok2 = false;
			if (O.ok && O.acc_now && tn - O.tacc < 0.012) ok2 = rows_ang(c, O.wc) < 3.f;
			if (!ok2) accept = false;
		}
	}
	static DWORD tl = 0; static int nrej = 0;
	g_dbg_acc = accept;
	if (accept)
	{
		if (!H.sig.ok && s.ok && (!O.sig.ok || O.sig.offB * s.offB < 0.f || fabsf(O.sig.offB - s.offB) > 0.2f)) H.sig = s;
		if (H.ok && dt > 1e-4 && dt < 0.1)
			for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { float nv = (c[i][j] - H.c[i][j]) / (float)dt; nv = std::max(-12.f, std::min(12.f, nv)); H.vel[i][j] = 0.5f * H.vel[i][j] + 0.5f * nv; }
		else memset(H.vel, 0, sizeof H.vel);
		memcpy(H.c, c, sizeof c); for (int i = 0; i < 3; i++) H.len[i] = ln[i]; H.tq = tn; H.ok = true;
		H.acc_now = true; H.tacc = tn; memcpy(H.wc, c, sizeof c);
		return;
	}
	nrej++;
	if (!H.ok) return;	// nunca houve captura boa: deixa a camera como veio
	float o[3][3];
	bool borrowed = false;
	if (O.ok && O.sig.ok && H.sig.ok && tn - O.tacc < 0.15)
	{	// os dois olhos tem a mesma orientacao (so o descentro muda): empresta a pose do outro olho
		float ex = (float)std::min(tn - O.tacc, 0.1);
		float cb[3], cc[3], ca[3];
		for (int j = 0; j < 3; j++) { cb[j] = O.wc[1][j] + O.vel[1][j] * ex; cc[j] = O.wc[2][j] + O.vel[2][j] * ex; ca[j] = O.wc[0][j] + O.vel[0][j] * ex; }
		float lb = vlen3(cb), lc = vlen3(cc);
		if (lb > 1e-6f && lc > 1e-6f)
		{
			float dB = H.sig.offB - O.sig.offB, dC = H.sig.offC - O.sig.offC;
			for (int j = 0; j < 3; j++) { o[0][j] = ca[j] + dB * cb[j] / lb + dC * cc[j] / lc; o[1][j] = cb[j] * H.len[1] / lb; o[2][j] = cc[j] * H.len[2] / lc; }
			float la = vlen3(o[0]); if (la > 1e-6f) for (int j = 0; j < 3; j++) o[0][j] *= H.len[0] / la;
			borrowed = true; g_dbg_brw = 1;
		}
	}
	if (!borrowed)
	{
		// mantem a ultima pose da cabeca relativa ao Lua; a velocidade so empurra um pouco e decai (nao ha mais volta para "so o Lua")
		const float tau = 0.08f; float ex = (float)std::min(dt, 0.3);
		float k = tau * (1.f - expf(-ex / tau));
		for (int i = 0; i < 3; i++)
		{
			for (int j = 0; j < 3; j++) o[i][j] = H.c[i][j] + H.vel[i][j] * k;
			float l = vlen3(o[i]); if (l > 1e-6f) for (int j = 0; j < 3; j++) o[i][j] *= H.len[i] / l;
		}
	}
	for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) V[i][k] = o[i][0] * Lb[0][k] + o[i][1] * Lb[1][k] + o[i][2] * Lb[2][k];
	if (GetTickCount() - tl > 5000) { tl = GetTickCount(); logf("VR: captura da camera do olho %d descartada (%s, %.0f graus, idade %.0f ms); mantendo a ultima pose da cabeca (%d vezes)", idx, sig_ok ? "salto" : "outra vista", ang, dt * 1000.0, nrej); nrej = 0; }
}
static void head_filter(int idx, const Cam &lua, VP3 &vp)
{
	bool rec = rec_on(); float in[9] = {};
	if (rec) { memcpy(in, vp.A, 12); memcpy(in + 3, vp.B, 12); memcpy(in + 6, vp.C, 12); }
	g_dbg_acc = 0; g_dbg_sig = 0; g_dbg_brw = 0; g_dbg_ang = 0.f;
	head_filter_impl(idx, lua, vp);
	if (rec)
	{
		LuaTrk &L = g_lt;
		fprintf(g_rec, "H,%.6f,%d,%d,%d,%d,%.3f,%.4f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n", qpc_s(), idx, g_dbg_acc, g_dbg_sig, g_dbg_brw, g_dbg_ang, qpc_s() - L.wall,
			in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8], vp.A[0], vp.A[1], vp.A[2], vp.B[0], vp.B[1]);
		fprintf(g_rec, "h,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n", vp.B[2], vp.C[0], vp.C[1], vp.C[2], lua.x[0], lua.x[1], lua.x[2], lua.y[0], lua.y[1], lua.y[2], lua.z[0], lua.z[1], lua.z[2], 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
		if (++g_rec_n % 200 == 0) fflush(g_rec);
	}
}
static void pos_filter(Cam &cam)
{
	double tn = qpc_s();
	double rp[3] = {cam.p[0], cam.p[1], cam.p[2]}, rt = cam.t;
	lt_update(cam, tn);
	LuaTrk &L = g_lt;
	double ex = lt_age(tn);
	{	// posicao: reta por minimos quadrados nos ticks dos ultimos 150 ms (a velocidade dos 2 ultimos ticks e ruidosa: erro p99 de 30 a 50 m medido em jogo)
		const double WIN = 0.15; double sx = 0, sxx = 0, sy[3] = {0, 0, 0}, sxy[3] = {0, 0, 0}; int cnt = 0;
		for (int k = 0; k < g_ring.n; k++)
		{
			int ix = (g_ring.head - 1 - k + 48) % 24; double x = g_ring.t[ix] - L.t;
			if (x < -WIN) break;
			sx += x; sxx += x * x; cnt++;
			for (int c = 0; c < 3; c++) { double y = g_ring.p[ix][c] - L.p[c]; sy[c] += y; sxy[c] += x * y; }
		}
		double den = cnt * sxx - sx * sx; bool okfit = cnt >= 3 && fabs(den) > 1e-9;
		for (int c = 0; c < 3; c++)
		{
			if (okfit) { double b = (cnt * sxy[c] - sx * sy[c]) / den, a = (sy[c] - b * sx) / cnt; L.v[c] = b; cam.p[c] = L.p[c] + a + b * ex; }
			else cam.p[c] = L.p[c] + L.v[c] * ex;
		}
	}
	if (rec_on())
	{
		fprintf(g_rec, "P,%.6f,%.4f,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.4f,%.3f,%.3f,%.3f,%.4f,%.4f,%.4f\n", tn, rt, ex, rp[0], rp[1], rp[2], cam.p[0], cam.p[1], cam.p[2], L.lag, L.v[0], L.v[1], L.v[2], L.w[0], L.w[1], L.w[2]);
	}
}
