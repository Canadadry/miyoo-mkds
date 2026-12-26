// Géométrie 3D différée, inclus par runtime/gpu3d.c. Le fil du jeu ne fait plus les calculs (matrices, sommets, lumières :
// un cinquième de son temps au départ d'une course) : il range les ordres de la scène, et le fil de dessin, sur l'autre
// cœur, les exécute avant de peindre. Le jeu ne relit que GXSTAT (niveau des piles), tenu à jour ici ; toute autre
// relecture exécute d'abord ce qui attend.   MKDS_GEO=0 : calculs dans le fil du jeu, comme avant.
#include <pthread.h>
#include <stdlib.h>
#define NSEG 8               // scènes en attente, sautées comprises
#define SEG_MAX (128 * 1024) // mots par scène ; au-delà, le début s'exécute tout de suite
typedef struct {
    int n, hecho, salta, lst;    // mots rangés, mots déjà exécutés
    int vp[4];                   // la fenêtre à la fin de la scène
    uint32_t w[SEG_MAX];
} Seg;
static Seg seg[NSEG];
static unsigned g_h, geo_e;      // scène que le jeu remplit ; première pas encore exécutée (celle-ci sous m_geo)
static pthread_mutex_t m_geo = PTHREAD_MUTEX_INITIALIZER;
static int geo = 1;
static int gs_modo, gs_sp, gs_sp_proj, gs_error;   // ce que montre GXSTAT, au rythme du jeu
static uint32_t paq[136]; static int paq_n, paq_total;  // paquet d'ordres incomplet
static uint16_t np_esp[256];     // paramètres | 256 si l'ordre compte aussi pour le fil du jeu

static void geo_inicia(void) {
    const char *e = getenv("MKDS_GEO");
    geo = !e || atoi(e);
    for (int i = 0; i < 256; i++) np_esp[i] = (uint16_t)(orden_valida[i] ? n_param[i] | ((i >= 0x10 && i <= 0x14) || i == 0x50 ? 256 : 0) : 0);
}

// Scène sautée : seul compte l'état qu'elle laisse. Des couleurs et des coordonnées de texture, on ne calcule que les
// dernières avant un ordre qui peut s'en servir ; des sommets, que la position (les suivants peuvent s'y référer).
static void geo_corre_saltada(const uint32_t *p, const uint32_t *f) {
    const uint32_t *col = NULL, *uv = NULL;
    while (p < f)
        for (uint32_t cs = *p++; cs; cs >>= 8) {
            int c = cs & 255;
            switch (c) {
            case 0x20: col = p++; break;
            case 0x21: p++; break;
            case 0x22: uv = p++; break;
            case 0x23: vx = s16_12(p[0]); vy = s16_12(p[0] >> 16); vz = s16_12(p[1]); p += 2; break;
            case 0x24: vx = s10(p[0], 0, 64); vy = s10(p[0], 10, 64); vz = s10(p[0], 20, 64); p++; break;
            case 0x25: vx = s16_12(p[0]); vy = s16_12(p[0] >> 16); p++; break;
            case 0x26: vx = s16_12(p[0]); vz = s16_12(p[0] >> 16); p++; break;
            case 0x27: vy = s16_12(p[0]); vz = s16_12(p[0] >> 16); p++; break;
            case 0x28: vx += s10(p[0], 0, 4096); vy += s10(p[0], 10, 4096); vz += s10(p[0], 20, 4096); p++; break;
            case 0: case 0x41: break;
            default:
                if (!orden_valida[c]) break;
                if (col) { ejecuta(0x20, col); col = NULL; }
                if (uv) { ejecuta(0x22, uv); uv = NULL; }
                if (c != 0x50) ejecuta(c, p);
                p += n_param[c];
            }
        }
    if (col) ejecuta(0x20, col);
    if (uv) ejecuta(0x22, uv);
}

static void geo_corre(Seg *s) {  // sous m_geo
    const uint32_t *p = s->w + s->hecho, *f = s->w + s->n;
    salta = s->salta; geo_lista = s->lst;
    if (salta) geo_corre_saltada(p, f);
    else while (p < f)
        for (uint32_t cs = *p++; cs; cs >>= 8) {
            int c = cs & 255;
            if (!orden_valida[c]) continue;
            if (c != 0x50) ejecuta(c, p);
            p += n_param[c];
        }
    s->hecho = s->n;
    s->vp[0] = vp_x1; s->vp[1] = vp_y1; s->vp[2] = vp_x2; s->vp[3] = vp_y2;
}
static void geo_hasta(unsigned k) {  // exécute les scènes fermées jusqu'à k comprise, dans l'ordre
    pthread_mutex_lock(&m_geo);
    while ((int)(k - geo_e) >= 0) { geo_corre(&seg[geo_e % NSEG]); geo_e++; }
    pthread_mutex_unlock(&m_geo);
}
static void geo_todo(void) {  // fil du jeu : tout, même la scène en cours
    if (!geo) return;
    geo_hasta(g_h - 1);
    Seg *s = &seg[g_h % NSEG];
    pthread_mutex_lock(&m_geo);
    s->lst = lista; s->salta = salta_j;
    geo_corre(s);
    s->n = s->hecho = 0;
    pthread_mutex_unlock(&m_geo);
}
static unsigned geo_cierra(int era) {  // fin de scène ; rend son numéro
    unsigned k = g_h;
    Seg *s = &seg[k % NSEG];
    s->lst = lista; s->salta = era;
    pthread_mutex_lock(&m_geo);
    int llena = k + 1 - geo_e >= NSEG;
    pthread_mutex_unlock(&m_geo);
    if (llena) geo_hasta(k + 1 - NSEG);
    g_h = k + 1;
    s = &seg[g_h % NSEG];
    s->n = s->hecho = 0;
    return k;
}

static void geo_especial(uint32_t cs, const uint32_t *p) {
    for (; cs; cs >>= 8) {
        int c = cs & 255;
        switch (np_esp[c] & 256 ? c : 0) {
        case 0x10: gs_modo = p[0] & 3; break;
        case 0x11:
            if (gs_modo == 0) gs_sp_proj = 1;
            else if (gs_modo != 3) { if (gs_sp >= 31) gs_error = 1; else gs_sp++; }
            break;
        case 0x12:
            if (gs_modo == 0) gs_sp_proj = 0;
            else if (gs_modo != 3) {
                int n = (int)(p[0] & 63);
                gs_sp -= n & 32 ? n - 64 : n;
                if (gs_sp < 0) { gs_sp = 0; gs_error = 1; }
                if (gs_sp > 31) { gs_sp = 31; gs_error = 1; }
            }
            break;
        case 0x13: if (gs_modo != 0 && gs_modo != 3 && (p[0] & 31) == 31) gs_error = 1; break;
        case 0x50: swap_pendiente = 1; swap_param = p[0] & 3; break;
        }
        p += np_esp[c] & 255;
    }
}
static inline void geo_guarda(const uint32_t *p, int n, int especial) {  // un paquet entier
    Seg *s = &seg[g_h % NSEG];
    if (s->n + n > SEG_MAX) geo_todo();
    uint32_t *d = s->w + s->n;
    for (int i = 0; i < n; i++) d[i] = p[i];
    s->n += n;
    if (especial) geo_especial(p[0], p + 1);
}
static void geo_lote(const uint32_t *p, uint32_t n) {
    while (n) {
        if (!paq_n) {
            uint32_t v = *p;
            if (!v) { p++; n--; continue; }
            unsigned t = np_esp[v & 255] + np_esp[v >> 8 & 255] + np_esp[v >> 16 & 255] + np_esp[v >> 24];
            uint32_t k = (t & 255) + 1;
            if (k <= n) { geo_guarda(p, (int)k, (int)(t >> 8)); p += k; n -= k; continue; }
            paq_total = (int)k;
        }
        while (n && paq_n < paq_total) { paq[paq_n++] = *p++; n--; }
        if (paq_n == paq_total) { geo_guarda(paq, paq_n, 1); paq_n = 0; }
    }
}
static void geo_orden(int cmd, const uint32_t *p) {  // écrit dans son propre registre
    uint32_t q[33]; int n = n_param[cmd];
    q[0] = (uint32_t)cmd;
    for (int i = 0; i < n; i++) q[i + 1] = p[i];
    geo_guarda(q, n + 1, np_esp[cmd] >> 8);
}
