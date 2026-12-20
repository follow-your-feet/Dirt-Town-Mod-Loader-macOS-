// ---- finding a way over the ground (included by autopilot.cpp, before plan()) ----
// A* over a grid of the site's ground with the networks' stretches in it. Without a network a machine finds its own
// way: over firm ground (a road's roadmix, compacted dirt) rather than topsoil or soil just tipped, round slopes
// steeper than a road's and heaps. Where a network is near the way it takes it as far as that is cheaper: a metre on
// a network costs s_net_cost, about 1 on a road, 2 on raw dirt, 4 on topsoil; getting on or off JOIN_COST. A network
// stick near a job's stick is where the way ends (the stretches the player set from there to the stick are driven
// as set), and no way joins a network in the middle of a stretch to be backed up, or at its end.
//
// The ground's top: the column of its cell (as the shovel reads it, examples/shovel/shovel.c), its top layer's
// material byte (low 5 bits: an index into the site's own materials, by name) and its density (+8, low 16 bits, 0
// loose .. 65535 compacted), as the game's own debug dump reads them (0x100b4d9e4 on D2C66119).
#include <time.h>
#include <queue>
#include <vector>

#define AR_N 512             // cells a side at most: 1 km at 2 m, coarser beyond
#define AR_NET 8192          // network points: sticks and points every AR_SAMPLE m along the stretches
#define AR_SAMPLE 6.0f
#define AR_MARGIN 60.0f      // m around the start and the goal the way may swing out, and half their distance
#define AR_MAX_GRADE 0.45f   // rise over run, across a cell or from one to the next: steeper is no way (a cliff)
#define AR_ROAD_GRADE 0.08f  // a road's steepest; steeper costs more, past 0.25 much more
#define AR_MAX_ROUGH 1.0f    // m a bump stands over the ground 1 m each side of it: a step, a heap's edge
                             // ponytail: soft costs below these; the first in-game tries blocked a pit's ruts at 0.3
#define AR_FREE_R 10.0f      // m around the start and the goal: no slope or heap stops it (the heap tipped there)
#define JOIN_R 5.0f          // m from a network point the ground's way gets on or off it
#define JOIN_COST 10.0f      // m: what getting on or off a network is worth
#define STICK_NET 25.0f      // m: a network stick this near a job's stick is where the way ends
#define SOIL_DEFAULT 1.5f    // cost of a metre where the ground's top cannot be read
#define SIDE_MAX 0.3f        // across the way it drives: a slope steeper than this (17 degrees) it could tip on, loaded
#define HALF_W 1.8f          // m: half a hauler's width, and a little
// ponytail: SIDE_MAX a guess for an articulated hauler loaded (a real one: about 20 degrees); tune in the game

// Machines in the way, for route(): set by whoever plans while driving, none for the previews.
struct Obst { float x, z, r; };
static Obst g_obst[96];
static int g_nobst;
static float s_net_cost = 1.0f;   // autopilot.toml network_cost
static int s_auto = 1;            // autopilot.toml auto_route: 0 the networks only, as before

// ---- the ground's top ----
#ifdef AP_SELFTEST
static float (*s_test_soil)(float, float);
static float (*s_test_ground)(float, float);
static float soil(float x, float z, int *known = 0, char *name = 0, float *dens = 0) {
    if (known) *known = s_test_soil != 0;
    if (name) strcpy(name, "test");
    if (dens) *dens = 1;
    return s_test_soil ? s_test_soil(x, z) : SOIL_DEFAULT;
}
static float ap_ground(float x, float z) { return s_test_ground ? s_test_ground(x, z) : ground(x, z, NAN); }
#else
static float ap_ground(float x, float z) { return ground(x, z, NAN); }
#include "../terrain.h"
#define G_MATS ML_GAME_VALUE(0x2f78, 0x2f98, 0x2fd8, 0x2f78)   // site's materials, the name first: {begin, end}; CF5E3BC2 {begin, count}
#define G_MAT_SIZE ML_GAME_VALUE(0x160u, 0x168u, 0x168u, 0x168u)
struct ApColRef { uint64_t id; uint32_t slot; };
struct ApCol { float bottom, unused; uint32_t loose, materials; float layer[4]; };

// What a metre on each material costs, by the names in materials.toml; paved ones: their density does not count.
static const struct { const char *name; float cost; int paved; } SOILS[] = {
    {"asphalt", 0.9f, 1}, {"concrete", 0.9f, 1}, {"roadmix", 1.0f, 0}, {"gravel", 1.1f, 0}, {"quartz_gravel", 1.1f, 0},
    {"rock", 1.2f, 0},    {"dirt", 1.3f, 0},     {"moraine", 1.4f, 0}, {"clay", 1.6f, 0},   {"sand", 1.8f, 0},
    {"snow", 2.5f, 0},    {"topsoil", 3.0f, 0},  {"duff", 3.0f, 0},    {"ice", 4.0f, 0}};
static float g_mat_cost[32];
static int g_mat_paved[32], g_nmat;
static char g_mat_name[32][16];
static uintptr_t g_mat_site;

static void read_materials(void) {
    g_mat_site = g_site, g_nmat = 0;
    uintptr_t b = *(uintptr_t *)(g_site + G_MATS), e = *(uintptr_t *)(g_site + G_MATS + 8);
    if (ml_game_build() == ML_GAME_CF5E3BC2 && e <= 32) e = b + e * G_MAT_SIZE;
    if (!b || (b & 7) || e < b || (e - b) % G_MAT_SIZE || (e - b) / G_MAT_SIZE > 32) {
        ml_log("autopilot: the site's materials not where expected (%#lx..%#lx): ground read as %.1f", (unsigned long)b,
               (unsigned long)e, SOIL_DEFAULT);
        return;
    }
    int n = (int)((e - b) / G_MAT_SIZE);
    for (int i = 0; i < n; i++) {   // libc++ (Apple arm64): a long string's flag in byte 23, else its length there
        const char *s = (const char *)(b + i * G_MAT_SIZE), *p = s;
        size_t len = (unsigned char)s[23];
        if (len & 0x80) p = *(const char **)s, len = *(const size_t *)(s + 8);
        if (!p || len > 15) len = 0;
        memcpy(g_mat_name[i], p, len), g_mat_name[i][len] = 0;
        g_mat_cost[i] = SOIL_DEFAULT, g_mat_paved[i] = 0;
        for (auto &m : SOILS) if (!strcmp(m.name, g_mat_name[i])) g_mat_cost[i] = m.cost, g_mat_paved[i] = m.paved;
    }
    g_nmat = n;
}

// What a metre over the ground's top at x, z costs: its material's cost, loose soil up to 2.2 times that.
static float soil(float x, float z, int *known = 0, char *name = 0, float *dens = 0) {
    if (known) *known = 0;
    if (name) strcpy(name, "?");
    if (!g_site) return SOIL_DEFAULT;
    if (g_mat_site != g_site) read_materials();
    float cs = *(float *)(g_site + G_CELL);
    int w = *(int *)(g_site + G_W), h = *(int *)(g_site + G_H);
    if (!(cs > 0.05f && cs < 4) || w <= 0 || h <= 0) return SOIL_DEFAULT;
    int cx = (int)floorf(x / cs) - *(int *)(g_site + G_X0), cz = (int)floorf(z / cs) - *(int *)(g_site + G_Z0);
    if (cx < 0 || cz < 0 || cx >= w || cz >= h) return SOIL_DEFAULT;
    uint32_t cell = (uint32_t)cx + (uint32_t)w * (uint32_t)cz;
    uintptr_t sl = ml_slide();
    ApColRef r = ((ApColRef(*)(uintptr_t, uint32_t, float))(COL_FIND + sl))(g_site + G_MAP, cell, 1e30f);
    ApCol c;
    if ((int64_t)r.id < 0) c = *((ApCol * (*)(uintptr_t, uint64_t))(COL_GROUND + sl))(g_site + G_MAP, r.id);
    else {   // a stacked column (soil tipped onto the ground): its page
        uint32_t lo = (uint32_t)r.id, q = lo / (uint32_t)w;
        uint32_t block = (q >> 5) * *(uint32_t *)(g_site + G_STRIDE) + ((lo - q * w) >> 5);
        uint64_t pages = *(uint64_t *)(*(uint64_t *)(g_site + G_PTAB) + block * 24ull);
        uint32_t page = *(uint32_t *)(pages + (r.id >> 32) * 4);
        c = *(ApCol *)(*(uint64_t *)(g_site + G_PAGES) + ((uint64_t)page << 15) + r.slot * 32ull);
    }
    int top = 3;
    while (top > 0 && !(c.layer[top] > 0.001f)) top--;
    int m = (c.materials >> (8 * top)) & 0x1f;
    float d = (c.loose & 0xffff) / 65535.0f;
    if (dens) *dens = d;
    if (m >= g_nmat) return SOIL_DEFAULT;
    if (known) *known = 1;
    if (name) strcpy(name, g_mat_name[m]);
    return g_mat_cost[m] * (g_mat_paved[m] ? 1 : 1 + 1.2f * (1 - d));
}
#endif

// How fast the ground lets it go, m/s: full on a road, down to 40 % on topsoil or loose soil. Unread ground: no limit.
// ponytail: from the routing cost alone; tune by hand until the game's rolling resistance per material is read
static float soil_speed(float x, float z) {
    int known;
    float c = soil(x, z, &known);
    return known ? s_max_kmh / 3.6f * clampf(1.25f / c, 0.4f, 1) : 1e9f;
}

// ---- the search ----
struct ArNe { int to; unsigned char g; float len; };   // a network edge: g as a Link's, for this direction
static float ar_cost[AR_N * AR_N];                     // per metre in a cell: NAN not yet worked out, INFINITY no way
static float ar_y[AR_N * AR_N];                        // its middle's height
static unsigned char ar_why[AR_N * AR_N];              // why no way: 1 off the map, 2 too steep, 3 too rough, 4 a machine
static float ar_gx[AR_N * AR_N], ar_gz[AR_N * AR_N];   // the ground's rise per metre in x and z
static int ar_near[AR_N * AR_N];                       // a network point within JOIN_R it gets on at, -1 none
static float ar_g[AR_N * AR_N + AR_NET];
static int ar_from[AR_N * AR_N + AR_NET];
static unsigned char ar_rev[AR_N * AR_N + AR_NET], ar_done[AR_N * AR_N + AR_NET];
static float nv_x[AR_NET], nv_z[AR_NET];
static int nv_node[AR_NET], nv_join[AR_NET], ne_start[AR_NET + 1], g_nv;
static ArNe ne[2 * (MAX_LINKS + AR_NET)];
static float ar_x0, ar_z0, ar_cs, ar_sx, ar_sz, ar_tx, ar_tz;
static int ar_w, ar_h;
#define NV0 (AR_N * AR_N)    // a network point's vertex: NV0 + its index

static float vx(int v) { return v >= NV0 ? nv_x[v - NV0] : ar_x0 + (v % ar_w + 0.5f) * ar_cs; }
static float vz(int v) { return v >= NV0 ? nv_z[v - NV0] : ar_z0 + (v / ar_w + 0.5f) * ar_cs; }
static int cell_of(float x, float z) {
    int cx = (int)floorf((x - ar_x0) / ar_cs), cz = (int)floorf((z - ar_z0) / ar_cs);
    return cx < 0 || cz < 0 || cx >= ar_w || cz >= ar_h ? -1 : cx + cz * ar_w;
}

static bool in_obst(float x, float z) {
    // planned 1.5 m wider than driving brakes for (machine_ahead()): the grid's corners cut, it never brakes on its way round
    for (int i = 0; i < g_nobst; i++) if (dxz(x, z, g_obst[i].x, g_obst[i].z) < g_obst[i].r + HALF_W + 1.5f) return true;
    return false;
}
static bool free_at(float x, float z) { return dxz(x, z, ar_sx, ar_sz) < AR_FREE_R || dxz(x, z, ar_tx, ar_tz) < AR_FREE_R; }
static bool clear_line(float ax, float az, float bx, float bz) {   // no machine on the straight from a to b
    float l = dxz(ax, az, bx, bz);
    for (float u = 0; u <= l; u += 1) {
        float f = l > 0 ? u / l : 0, x = ax + (bx - ax) * f, z = az + (bz - az) * f;
        if (in_obst(x, z) && !free_at(x, z)) return false;
    }
    return true;
}

// A metre's cost in cell c: the ground's top, its slope across the cell, a bump in it.
static float cell_cost(int c) {
    if (c < 0) return INFINITY;
    if (!isnan(ar_cost[c])) return ar_cost[c];
    float x = vx(c), z = vz(c), q = fmaxf(ar_cs * 0.5f, 1.0f);
    float h0 = ap_ground(x, z), e = ap_ground(x + q, z), w = ap_ground(x - q, z), n = ap_ground(x, z + q), s = ap_ground(x, z - q);
    float cost = INFINITY;
    ar_y[c] = h0, ar_why[c] = 1;
    if (isfinite(h0 + e + w + n + s)) {
        ar_gx[c] = (e - w) / (2 * q), ar_gz[c] = (n - s) / (2 * q);
        float grade = hypotf(e - w, n - s) / (2 * q), rough = fmaxf(fabsf(e + w - 2 * h0), fabsf(n + s - 2 * h0)) / 2;
        float sg = fmaxf(0, grade - 0.25f), sr = fmaxf(0, rough - 0.3f);
        cost = soil(x, z), ar_why[c] = 0;
        if (free_at(x, z)) {}
        else if (grade > AR_MAX_GRADE) cost = INFINITY, ar_why[c] = 2;
        else if (rough > AR_MAX_ROUGH) cost = INFINITY, ar_why[c] = 3;
        else if (in_obst(x, z)) cost = INFINITY, ar_why[c] = 4;
        else cost *= (1 + 8 * fmaxf(0, grade - AR_ROAD_GRADE) + 60 * sg * sg) * (1 + 2 * rough + 20 * sr * sr);
    }
    return ar_cost[c] = cost;
}

// The networks as points and edges: every stick, and points every AR_SAMPLE m along each stretch.
static void build_net(void) {
    static int deg[AR_NET];
    static struct { int a, b; unsigned char g[2]; float len; } e[MAX_LINKS + AR_NET];
    int ne_n = 0;
    g_nv = 0;
    for (int i = 0; i < nn && g_nv < AR_NET; i++) nv_x[g_nv] = nodes[i].x, nv_z[g_nv] = nodes[i].z, nv_node[g_nv] = i, nv_join[g_nv++] = 1;
    for (int i = 0; i < nl; i++) {
        const Link &l = links[i];
        if (l.a >= g_nv || l.b >= g_nv) continue;
        const Node &a = nodes[l.a], &b = nodes[l.b];
        float len = dxz(a.x, a.z, b.x, b.z);
        int m = (int)(len / AR_SAMPLE), back = l.g[0] == 2 || l.g[1] == 2;
        if (g_nv + m > AR_NET) m = 0;   // ponytail: past AR_NET points a stretch is joined at its ends only
        if (l.g[0] == 2) nv_join[l.b] = 0;   // the end of a stretch to be backed up: no getting on there
        if (l.g[1] == 2) nv_join[l.a] = 0;
        int prev = l.a;
        for (int k = 1; k <= m + 1; k++) {
            int cur = l.b;
            if (k <= m) {
                float f = (float)k / (m + 1);
                cur = g_nv, nv_x[g_nv] = a.x + (b.x - a.x) * f, nv_z[g_nv] = a.z + (b.z - a.z) * f, nv_node[g_nv] = -1;
                nv_join[g_nv++] = !back;
            }
            e[ne_n++] = {prev, cur, {l.g[0], l.g[1]}, len / (m + 1)};
            prev = cur;
        }
    }
    memset(deg, 0, sizeof(int) * g_nv);
    for (int i = 0; i < ne_n; i++) deg[e[i].a]++, deg[e[i].b]++;
    ne_start[0] = 0;
    for (int v = 0; v < g_nv; v++) ne_start[v + 1] = ne_start[v] + deg[v], deg[v] = ne_start[v];
    for (int i = 0; i < ne_n; i++) ne[deg[e[i].a]++] = {e[i].b, e[i].g[0], e[i].len}, ne[deg[e[i].b]++] = {e[i].a, e[i].g[1], e[i].len};
}

// Whether the straight from a to b costs no more than cost (and has no cell without a way).
static bool line_ok(float ax, float az, float bx, float bz, float cost) {
    float l = dxz(ax, az, bx, bz), sum = 0;
    int n = (int)ceilf(l / (ar_cs * 0.5f));
    for (int k = 0; k < n; k++) {
        float f = (k + 0.5f) / n;
        sum += cell_cost(cell_of(ax + (bx - ax) * f, az + (bz - az) * f)) * l / n;
        if (!(sum <= cost * 1.05f + 1)) return false;
    }
    return true;
}

// The way from x, z to the point tx, tz near a job's stick: into W (the points, as network sticks: turn where the
// gear changes) and wr (each point's gear: 1 the stretch to it backed up). Its point count, 0 none found.
static int route(float x, float z, float tx, float tz, Node *W, int *wr, int max) {
    double t0 = (double)clock() / CLOCKS_PER_SEC;
    ar_sx = x, ar_sz = z;
    int goal_node = nearest_node(tx, tz, STICK_NET);
    build_net();
    if (goal_node >= 0) tx = nodes[goal_node].x, tz = nodes[goal_node].z;
    ar_tx = tx, ar_tz = tz;
    float mg = AR_MARGIN + 0.5f * dxz(x, z, tx, tz);   // a detour (a road round a hill) half as long again at most
    float x0 = fminf(x, tx) - mg, z0 = fminf(z, tz) - mg, x1 = fmaxf(x, tx) + mg, z1 = fmaxf(z, tz) + mg;
    ar_cs = fmaxf(2.0f, fmaxf(x1 - x0, z1 - z0) / AR_N), ar_x0 = x0, ar_z0 = z0;
    ar_w = (int)ceilf((x1 - x0) / ar_cs), ar_h = (int)ceilf((z1 - z0) / ar_cs);
    if (ar_w > AR_N) ar_w = AR_N;
    if (ar_h > AR_N) ar_h = AR_N;
    int nc = ar_w * ar_h;
    for (int c = 0; c < nc; c++) ar_cost[c] = NAN, ar_near[c] = -1, ar_g[c] = INFINITY, ar_done[c] = 0;
    for (int k = 0; k < g_nv; k++) ar_g[NV0 + k] = INFINITY, ar_done[NV0 + k] = 0;
    int jr = (int)ceilf(JOIN_R / ar_cs);
    for (int k = 0; k < g_nv; k++) {   // the cells it gets on the network from: the nearest point within JOIN_R
        int c = cell_of(nv_x[k], nv_z[k]);
        if (c < 0 || !nv_join[k]) continue;
        for (int dz = -jr; dz <= jr; dz++)
            for (int dx = -jr; dx <= jr; dx++) {
                int cx = c % ar_w + dx, cz = c / ar_w + dz, cc = cx + cz * ar_w;
                if (cx < 0 || cz < 0 || cx >= ar_w || cz >= ar_h) continue;
                float d = dxz(vx(cc), vz(cc), nv_x[k], nv_z[k]);
                if (d <= JOIN_R && (ar_near[cc] < 0 || d < dxz(vx(cc), vz(cc), nv_x[ar_near[cc]], nv_z[ar_near[cc]]))) ar_near[cc] = k;
            }
    }
    int src = cell_of(x, z), dst = goal_node >= 0 ? NV0 + goal_node : cell_of(tx, tz);
    if (src < 0 || dst < 0) return 0;
    float hmin = fminf(s_net_cost, 0.9f);
    typedef std::pair<float, int> Q;
    std::priority_queue<Q, std::vector<Q>, std::greater<Q>> pq;
    auto relax = [&](int u, int v, float c, int rev) {
        if (ar_rev[u] != rev) c += 20;   // a stop to change gear (as dijkstra())
        float g = ar_g[u] + c;
        if (g < ar_g[v]) ar_g[v] = g, ar_from[v] = u, ar_rev[v] = rev, pq.push({g + hmin * dxz(vx(v), vz(v), tx, tz), v});
    };
    ar_g[src] = 0, ar_rev[src] = 0, ar_from[src] = -1, pq.push({0, src});
    int entry = entry_node(x, z, 0);   // the network stick it would have taken before: always a way onto it
    int looked = 0, steps = 0, tilts = 0, near_c = src;
    while (!pq.empty() && !ar_done[dst]) {
        int u = pq.top().second;
        pq.pop();
        if (ar_done[u]) continue;
        ar_done[u] = 1, looked++;
        float ux = vx(u), uz = vz(u);
        if (u < NV0 && dxz(ux, uz, tx, tz) < dxz(vx(near_c), vz(near_c), tx, tz)) near_c = u;
        if (u < NV0) {
            float cu = cell_cost(u);
            int cx = u % ar_w, cz = u / ar_w;
            for (int dz = -1; dz <= 1; dz++)
                for (int dx = -1; dx <= 1; dx++) {
                    if ((!dx && !dz) || cx + dx < 0 || cz + dz < 0 || cx + dx >= ar_w || cz + dz >= ar_h) continue;
                    int v = u + dx + dz * ar_w;
                    float cv = cell_cost(v), l = ar_cs * (dx && dz ? 1.4142f : 1);
                    if (!isfinite(cv) || !isfinite(cu)) continue;
                    if (fabsf(ar_y[v] - ar_y[u]) > AR_MAX_GRADE * l && !free_at(vx(v), vz(v)) && !free_at(ux, uz)) {
                        steps++;   // a cliff between the two
                        continue;
                    }
                    // across the way: the slope sideways, where it could tip
                    float side = fabsf(((ar_gx[u] + ar_gx[v]) * -dz + (ar_gz[u] + ar_gz[v]) * dx) / 2) / (dx && dz ? 1.4142f : 1);
                    int fr = free_at(vx(v), vz(v)) || free_at(ux, uz);
                    if (side > SIDE_MAX && !fr) {
                        tilts++;
                        continue;
                    }
                    relax(u, v, l * (cu + cv) / 2 * (fr ? 1 : 1 + 12 * fmaxf(0, side - 0.1f)), 0);
                }
            if (ar_near[u] >= 0 && isfinite(cu)) relax(u, NV0 + ar_near[u], dxz(ux, uz, nv_x[ar_near[u]], nv_z[ar_near[u]]) * cu + JOIN_COST, 0);
            if (u == src && entry >= 0 && clear_line(ux, uz, nodes[entry].x, nodes[entry].z)) relax(u, NV0 + entry, dxz(ux, uz, nodes[entry].x, nodes[entry].z) * SOIL_DEFAULT, 0);
        } else {
            int k = u - NV0;
            for (int i = ne_start[k]; i < ne_start[k + 1]; i++) {
                const ArNe &e = ne[i];
                if (!e.g || (in_obst(nv_x[e.to], nv_z[e.to]) && !free_at(nv_x[e.to], nv_z[e.to]))) continue;
                int rev = e.g == 2 || (e.g == 3 && ar_rev[u]);
                relax(u, NV0 + e.to, e.len * s_net_cost * (rev ? 3 : 1), rev);
            }
            int c = cell_of(ux, uz);
            if (c >= 0 && nv_join[k])   // off the network onto the ground
                for (int dz = -jr; dz <= jr; dz++)
                    for (int dx = -jr; dx <= jr; dx++) {
                        int cx = c % ar_w + dx, cz = c / ar_w + dz, v = cx + cz * ar_w;
                        if (cx < 0 || cz < 0 || cx >= ar_w || cz >= ar_h) continue;
                        float d = dxz(vx(v), vz(v), ux, uz), cv = cell_cost(v);
                        if (d <= JOIN_R && isfinite(cv)) relax(u, v, d * cv + JOIN_COST, 0);
                    }
        }
    }
    if (!ar_done[dst]) {   // why: the cells it could not go on to, and how near it came
        int why[5] = {0};
        for (int c = 0; c < nc; c++) if (!isnan(ar_cost[c]) && !isfinite(ar_cost[c])) why[ar_why[c]]++;
        ml_log("autopilot: no way over the ground from %.0f,%.0f to %.0f,%.0f (%d cells of %.1f m looked at; nearest %.0f,%.0f, "
               "%.0f m short; cells too steep %d, too rough %d, off the map %d, machines %d; cliffs between cells %d, too steep sideways %d)", x, z, tx, tz, looked,
               ar_cs, vx(near_c), vz(near_c), dxz(vx(near_c), vz(near_c), tx, tz), why[2], why[3], why[1], why[4], steps, tilts);
        return 0;
    }
    // the way back from the goal; then straights over the ground where they cost no more, corners rounded
    static int seq[AR_N * 8];
    int n = 0;
    for (int v = dst; v >= 0 && n < (int)(sizeof seq / sizeof *seq); v = ar_from[v]) seq[n++] = v;
    for (int i = 0; i < n / 2; i++) { int t = seq[i]; seq[i] = seq[n - 1 - i]; seq[n - 1 - i] = t; }
    static float px[AR_N * 8], pz[AR_N * 8];
    static int pr[AR_N * 8], pn[AR_N * 8], pv[AR_N * 8];   // gear; the network stick (-1 none); on a network
    int m = 0;
    for (int a = 0; a < n;) {
        int v = seq[a];
        px[m] = a == 0 ? x : vx(v), pz[m] = a == 0 ? z : vz(v), pr[m] = ar_rev[v], pn[m] = v >= NV0 ? nv_node[v - NV0] : -1, pv[m] = v >= NV0;
        if (a == n - 1 && v < NV0) px[m] = tx, pz[m] = tz;
        m++;
        int j = a + 1;
        if (v < NV0 || a == 0)   // on over the ground: past every ground point the straight can skip
            while (j < n - 1 && seq[j] < NV0 && line_ok(px[m - 1], pz[m - 1], vx(seq[j + 1]), vz(seq[j + 1]), ar_g[seq[j + 1]] - ar_g[v]))
                j++;
        a = j;
    }
    int out = 0;
    float on_net = 0, total = 0;
    for (int i = 0; i < m && out < max; i++) {
        if (i) {
            float l = dxz(px[i - 1], pz[i - 1], px[i], pz[i]);
            total += l;
            if (pv[i] && pv[i - 1]) on_net += l;
        }
        bool corner = i > 0 && i + 1 < m && !pv[i] && pr[i] == pr[i + 1] && pr[i] == pr[i - 1];
        if (corner) {   // the corner as a curve (a quadratic Bezier) of radius s_turn_r where the straights allow
            float ax = px[i] - px[i - 1], az = pz[i] - pz[i - 1], bx = px[i + 1] - px[i], bz = pz[i + 1] - pz[i];
            float la = hypotf(ax, az), lb = hypotf(bx, bz);
            float th = la > 0.1f && lb > 0.1f ? acosf(clampf((ax * bx + az * bz) / (la * lb), -1, 1)) : 0;
            if (th > 0.1f && th < 2.8f) {
                float t = fminf(s_turn_r * tanf(th / 2), 0.45f * fminf(la, lb));
                float x1 = px[i] - ax / la * t, z1 = pz[i] - az / la * t, x2 = px[i] + bx / lb * t, z2 = pz[i] + bz / lb * t;
                int k = (int)fmaxf(2, ceilf(t * th / 2));
                for (int q = 0; q <= k && out < max; q++) {
                    float f = (float)q / k, g = 1 - f;
                    W[out] = {g * g * x1 + 2 * g * f * px[i] + f * f * x2, 0, g * g * z1 + 2 * g * f * pz[i] + f * f * z2, -1, 0};
                    wr[out++] = pr[i];
                }
                continue;
            }
        }
        W[out] = {px[i], 0, pz[i], -1, pn[i] >= 0 ? nodes[pn[i]].turn : 0};
        wr[out++] = pr[i];
    }
    char nm[16] = "?";
    float dens = 0, steep = 0;
    soil(x, z, 0, nm, &dens);
    for (int i = 0; i + 1 < out; i++)   // the steepest it drives, every 2 m
        for (float u = 0, l = dxz(W[i].x, W[i].z, W[i + 1].x, W[i + 1].z); u + 2 <= l; u += 2) {
            float f0 = u / l, f1 = (u + 2) / l;
            float y0 = ap_ground(W[i].x + (W[i + 1].x - W[i].x) * f0, W[i].z + (W[i + 1].z - W[i].z) * f0);
            float y1 = ap_ground(W[i].x + (W[i + 1].x - W[i].x) * f1, W[i].z + (W[i + 1].z - W[i].z) * f1);
            if (isfinite(y0 + y1)) steep = fmaxf(steep, fabsf(y1 - y0) / 2);
        }
    ml_log("autopilot: way over the ground %.0f m (%.0f on networks), %d points, %d cells of %.1f m looked at, %.0f ms; "
           "steepest %.0f %%; ground at the start: %s, density %.2f", total, on_net, out, looked, ar_cs,
           ((double)clock() / CLOCKS_PER_SEC - t0) * 1000, steep * 100, nm, dens);
    return out;
}

// Whether a turn plan() joins the way with (Reeds-Shepp) keeps to cells the last route() found a way over: no
// cliff, hillside it tips on, or machine. Always, when plan() did not use route().
static int ar_live;
static bool rs_ok(const Rs &p) {
    if (!ar_live) return true;
    bool ok = true;
    rs_walk(p, 1, [&](float x, float z, float, int) {
        int c = ok ? cell_of(x, z) : -1;
        if (c >= 0 && !isfinite(cell_cost(c))) ok = false;
    });
    return ok;
}

// ---- driving safely: slopes it could tip on, machines in the way ----

// The slope sideways to heading hx, hz (a unit vector) at x, z: over 2 m each way, a heap's edge not a slope.
static float side_slope(float x, float z, float hx, float hz) {
    float e = ap_ground(x + 2, z), w = ap_ground(x - 2, z), n = ap_ground(x, z + 2), s = ap_ground(x, z - 2);
    if (!isfinite(e + w + n + s)) return 0;
    return fabsf((e - w) / 4 * -hz + (n - s) / 4 * hx);
}

// The first point of a planned way, past its first 5 m, where it would stand on a slope steeper sideways than
// SIDE_MAX (a turn round on a hillside): its index, -1 none.
static int way_tips(const Way *p, int n) {
    float s = 0;
    for (int k = 1; k < n; k++) {
        float l = dxz(p[k - 1].x, p[k - 1].z, p[k].x, p[k].z);
        s += l;
        if (s < 5 || l < 0.05f) continue;
        if (side_slope(p[k].x, p[k].z, (p[k].x - p[k - 1].x) / l, (p[k].z - p[k - 1].z) / l) > SIDE_MAX) return k;
    }
    return -1;
}

// The site's machines and people other than self as circles: a hauler (its position the front's middle) three
// along its length, a walker a small one, others one 3 m round. None within ignore_r of ignore_x, z (the excavator
// at the load stick, haulers there: taken() waits for those). Their number in o.
static int machines_around(uintptr_t self, float ignore_x, float ignore_z, float ignore_r, Obst *o, int max) {
    size_t n = 0;
    uintptr_t *b = g_site ? ml_machines(g_site, &n) : 0;
    int k = 0;
    for (size_t i = 0; b && i < n && k + 3 <= max; i++) {
        if (!b[i] || b[i] == self) continue;
        Pose p = pose(b[i]);
        float yaw = ml_yaw(b[i]), fx = sinf(yaw), fz = cosf(yaw), x = (float)p.x, z = (float)p.z;
        Obst c[3];
        int nc = 0;
        if (ml_is_walker(b[i])) c[nc++] = {x, z, 0.6f};
        else if (payload_t(b[i]) >= 0) for (float o_ : {1.0f, -2.5f, -6.0f}) c[nc++] = {x + fx * o_, z + fz * o_, 2.0f};
        else c[nc++] = {x, z, 3.0f};
        for (int q = 0; q < nc; q++) if (dxz(c[q].x, c[q].z, ignore_x, ignore_z) >= ignore_r) o[k++] = c[q];
    }
    return k;
}

// How far along d's way ahead of x, z (from point d.i on) the first machine in the way is: where its circle comes
// within HALF_W of the way. 1e9 none within 60 m. One beside it now (the excavator it leaves) does not count.
static float machine_ahead(const Drive &d, float x, float z, const Obst *o, int no) {
    float best = 1e9f;
    for (int q = 0; q < no; q++) {
        if (dxz(x, z, o[q].x, o[q].z) < o[q].r + HALF_W + 1) continue;
        float s_ = 0, px_ = x, pz_ = z;
        for (int k = d.i; k < d.np && s_ < 60 && s_ < best; k++) {
            float l = dxz(px_, pz_, d.path[k].x, d.path[k].z);
            for (float u = 0; u < l; u += 1) {
                float f = u / l, wx = px_ + (d.path[k].x - px_) * f, wz = pz_ + (d.path[k].z - pz_) * f;
                if (dxz(wx, wz, o[q].x, o[q].z) < o[q].r + HALF_W) { best = fminf(best, s_ + u); break; }
            }
            s_ += l, px_ = d.path[k].x, pz_ = d.path[k].z;
        }
    }
    return best;
}

#ifdef AP_SELFTEST
// A hill between the start and the goal: the way goes round it; topsoil on the straight line: round that too; a
// network beside the way: taken.
static float t_hill(float x, float z) { return 20 * expf(-(powf(x - 100, 2) + powf(z - 100, 2)) / (2 * 15 * 15)); }
static float t_topsoil(float x, float z) { return fabsf(x - 100) < 8 && z > 60 && z < 140 ? 4.4f : 1.9f; }
// A plateau 10 m up from z 100, a cliff at its edge but a ramp at x 150..160 (z 70..100, a third); with s_ramp 0
// no ramp: the plateau out of reach.
static int s_ramp = 1;
static float t_cliff(float x, float z) {
    if (s_ramp && x >= 150 && x <= 160) return clampf((z - 70) / 30, 0, 1) * 10;
    return z >= 100 ? 10.0f : 0.0f;
}
static float t_ruts(float x, float) { return 0.15f * sinf(x * 3); }   // ruts and ripples 0.3 m deep, 2 m apart
static void autopath_check(void) {
    static Node W[MAX_NODES];
    static int wr[MAX_NODES];
    int nn0 = nn, nl0 = nl;
    nn = nl = 0;
    auto widest = [&](int n) {   // how far off the straight line z = x it swings out
        float m = 0;
        for (int i = 0; i < n; i++) m = fmaxf(m, fabsf(W[i].x - W[i].z) / 1.4142f);
        return m;
    };
    auto dear_m = [&](int n, float (*f)(float, float)) {   // metres it drives over ground dearer than 2
        float m = 0;
        for (int i = 0; i + 1 < n; i++) {
            float l = dxz(W[i].x, W[i].z, W[i + 1].x, W[i + 1].z);
            for (int k = 0; k < 20; k++) {
                float u = (k + 0.5f) / 20;
                m += f(W[i].x + (W[i + 1].x - W[i].x) * u, W[i].z + (W[i + 1].z - W[i].z) * u) > 2 ? l / 20 : 0;
            }
        }
        return m;
    };
    auto flat = [](float, float) { return 0.0f; };
    s_test_ground = flat, s_test_soil = 0;
    int n = route(40, 40, 160, 160, W, wr, MAX_NODES);
    printf("route, flat: %d points, %.1f m off the line\n", n, widest(n));
    assert(n >= 2 && n <= 4 && widest(n) < 1);
    s_test_ground = t_hill;
    n = route(40, 40, 160, 160, W, wr, MAX_NODES);
    float hill = 1e9f;
    for (int i = 0; i + 1 < n; i++)
        for (int k = 0; k < 10; k++) {
            float u = k / 10.0f, gx = W[i].x + (W[i + 1].x - W[i].x) * u, gz = W[i].z + (W[i + 1].z - W[i].z) * u;
            hill = fminf(hill, dxz(gx, gz, 100, 100));
        }
    printf("route round a hill: %d points, nearest the top %.1f m\n", n, hill);
    assert(n >= 3 && hill > 15);
    s_test_ground = flat, s_test_soil = t_topsoil;
    n = route(100, 40, 100, 160, W, wr, MAX_NODES);
    printf("route past topsoil: %d points, %.1f m on it\n", n, dear_m(n, t_topsoil));
    assert(n >= 3 && dear_m(n, t_topsoil) < 3);
    // a network 12 m beside the straight line: taken (2.5 m of it worth 1, raw ground 1.9)
    s_test_soil = [](float, float) { return 1.9f; };
    for (int k = 0; k < 7; k++) nodes[nn++] = {112, 0, 40.0f + 20 * k, 0, 0};
    for (int k = 0; k < 6; k++) join(k, k + 1);
    n = route(100, 30, 100, 170, W, wr, MAX_NODES);
    int on = 0;
    for (int i = 0; i < n; i++) on += fabsf(W[i].x - 112) < 0.1f;
    printf("route beside a network: %d points, %d on it\n", n, on);
    assert(on >= 5);
    // the network's last stretch to be backed up only: not got onto at its end
    links[5].g[0] = 2;
    n = route(100, 30, 112, 165, W, wr, MAX_NODES);
    int backed = 0;
    for (int i = 0; i < n; i++) backed += wr[i];
    printf("route to a backed stretch: %d points, %d backed\n", n, backed);
    assert(backed >= 1 && wr[n - 1]);
    nn = nl = 0, s_test_soil = 0;
    auto steepest = [&](int n) {
        float m = 0;
        for (int i = 0; i + 1 < n; i++)
            for (float u = 0, l = dxz(W[i].x, W[i].z, W[i + 1].x, W[i + 1].z); u + 1 <= l; u += 1) {
                float f0 = u / l, f1 = (u + 1) / l;
                m = fmaxf(m, fabsf(ap_ground(W[i].x + (W[i + 1].x - W[i].x) * f1, W[i].z + (W[i + 1].z - W[i].z) * f1) -
                                   ap_ground(W[i].x + (W[i + 1].x - W[i].x) * f0, W[i].z + (W[i + 1].z - W[i].z) * f0)));
            }
        return m;
    };
    s_test_ground = t_cliff;
    n = route(60, 40, 60, 160, W, wr, MAX_NODES);
    printf("route up a cliff with a ramp beside: %d points, steepest %.2f\n", n, steepest(n));
    assert(n >= 3 && steepest(n) < 0.45f);
    s_ramp = 0;
    n = route(60, 40, 60, 160, W, wr, MAX_NODES);
    printf("route up a cliff, no ramp: %s\n", n ? "a way" : "no way");
    assert(n == 0);
    s_ramp = 1, s_test_ground = t_ruts;
    n = route(40, 40, 160, 160, W, wr, MAX_NODES);
    printf("route over ruts: %d points, %.1f m off the line\n", n, widest(n));
    assert(n >= 2 && widest(n) < 3);
    // a hillside (rise 0.44 in x): along z, or diagonally, it would tip (sideways 0.44, 0.31): no way
    s_test_ground = [](float x, float) { return 0.44f * x; };
    n = route(100, 40, 100, 160, W, wr, MAX_NODES);
    printf("route along a hillside: %s\n", n ? "a way" : "no way");
    assert(n == 0);
    static Way hw[3] = {{100, 0, 0, 0}, {100, 10, 0, 0}, {100, 20, 0, 0}}, uw[3] = {{0, 0, 0, 0}, {10, 0, 0, 0}, {20, 0, 0, 0}};
    printf("a way along it tips at point %d, one up it at %d\n", way_tips(hw, 3), way_tips(uw, 3));
    assert(way_tips(hw, 3) == 1 && way_tips(uw, 3) < 0);
    s_test_soil = 0, s_test_ground = 0, nn = nn0, nl = nl0;
}
#endif
