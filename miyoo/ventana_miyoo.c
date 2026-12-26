// Couche Miyoo Mini / Mini Plus / Mini Flip : écran, boutons et stylet avec le SDL 1.2 de la console
// (il passe par MI_GFX et tourne l'image lui-même). Remplace ventana_sdl.c, menu.cpp, repeticion.c,
// microfono.c, discord.c et gpu3d_gl.c.
//
// Boutons :  croix, A, B, X, Y, Start, Select = ceux de la DS     L1 / R1 = L / R
//            R2 = échanger les écrans       L2 = mode stylet (croix = déplacer, A = toucher)
//            MENU = menu, jeu en pause (reprendre, états, disposition, écrans, stylet, quitter)   MENU + START = quitter
// Dispositions (MKDS_DISPOSICION=0..3) : 0 un écran + l'autre en médaillon, 1 un seul écran,
//            2 grand + petit côte à côte, 3 les deux empilés
#include "../runtime/compat.h"
#include <SDL/SDL.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "fuente.h"
#include "estado.h"

#define DW 256
#define DH 192

volatile uint16_t g_keyinput = 0x3FF, g_keyxy = 3;
volatile int g_lapiz, g_lapiz_x, g_lapiz_y;
volatile uint16_t g_guion_in = 0x3FF, g_guion_xy = 3;  // script de test (MKDS_GUION, ds.c)

// ---- images : trois tampons ; le jeu écrit, le fil d'affichage prend toujours la plus récente ----
typedef struct { uint32_t px[DW * DH * 2]; } Marco;
static Marco marcos[3];
static int i_escribe = 0, i_listo = 1, i_viendo = 2, nuevo, repinta;  // repinta : la même image, le menu a changé
static pthread_mutex_t m_marcos = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c_marcos = PTHREAD_COND_INITIALIZER;
static uint32_t ultimo[DW * DH * 2];  // pour les captures (tests seulement)
static int oculto, con_capturas;
static uint32_t intermedia[DW * DH * 2];

static SDL_Surface *pantalla;
static volatile int disposicion, principal, modo_lapiz;  // principal : 0 écran du haut, 1 celui du bas
static volatile int cur_x = 128, cur_y = 96, cambio = 3; // cambio : images à effacer entièrement
static uint64_t presentadas, us_presenta, us_copia, us_puce, us_libre, us_pan, sin_ver;  // sin_ver : remplacées avant d'être affichées

int64_t ventana_reloj(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

typedef struct { int x, y, w, h; } Rect;

// La dalle est montée à l'envers et le SDL d'Onion ne la retourne pas : on tourne de 180 degrés
// (MKDS_GIRA=0 : tel quel).
static int gira = 1;

// écran DS -> rectangle, au plus proche voisin. La mémoire de l'écran n'est pas en cache, la relire coûtait
// 36 ms par image : chaque ligne se prépare en RAM, puis se copie autant de fois qu'il faut.
static void pinta(const uint32_t *src, Rect r) {
    static uint16_t mapa[1280];
    static uint32_t linea[1280];
    if (r.w <= 0 || r.w > 1280) return;
    for (int x = 0; x < r.w; x++) mapa[gira ? r.w - 1 - x : x] = (uint16_t)((x * 2 + 1) * DW / (r.w * 2));
    int antes = -1, x0 = gira ? pantalla->w - r.x - r.w : r.x;
    for (int y = 0; y < r.h; y++) {
        int sy = (y * 2 + 1) * DH / (r.h * 2), dy = gira ? pantalla->h - 1 - r.y - y : r.y + y;
        if (sy != antes) {
            const uint32_t *s = src + sy * DW;
            for (int x = 0; x < r.w; x++) linea[x] = s[mapa[x]];
            antes = sy;
        }
        memcpy((uint8_t *)pantalla->pixels + dy * pantalla->pitch + x0 * 4, linea, (size_t)r.w * 4);
    }
}

#include "gfx_miyoo.h"

static void pinta_pantalla(const uint32_t *px, int cual, Rect r) {
    if (gfx.vale && gfx_pinta(cual, r)) return;
    pinta(px + cual * DW * DH, r);
}

static Rect encaja(int x, int y, int w, int h) {  // le plus grand 4:3 centré
    Rect r = {x, y, w, h};
    if (w * 3 > h * 4) r.w = h * 4 / 3; else r.h = w * 3 / 4;
    r.x += (w - r.w) / 2;
    r.y += (h - r.h) / 2;
    return r;
}

static void cruz(Rect r) {  // le curseur du stylet
    int cx = r.x + (cur_x * 2 + 1) * r.w / (DW * 2), cy = r.y + (cur_y * 2 + 1) * r.h / (DH * 2);
    for (int k = -9; k <= 9; k++)
        for (int g = -1; g <= 1; g++) {
            uint32_t c = g_lapiz ? 0xFFFF40 : g ? 0x000000 : 0xFFFFFF;
            int x[2] = {cx + k, cx + g}, y[2] = {cy + g, cy + k};
            for (int j = 0; j < 2; j++)
                if (x[j] >= 0 && x[j] < pantalla->w && y[j] >= 0 && y[j] < pantalla->h) {
                    int px = gira ? pantalla->w - 1 - x[j] : x[j], py = gira ? pantalla->h - 1 - y[j] : y[j];
                    ((uint32_t *)((uint8_t *)pantalla->pixels + py * pantalla->pitch))[px] = c;
                }
        }
}

// ---- accélération automatique (option du menu) ----
// Le kart avance tout seul ; A l'arrête, B freine comme d'habitude. En échange, pas de super départ. Le jeu dit où il en
// est (mêmes adresses que discord.c) :
//   *(0217561C)  0 hors course ; +0 images depuis le GO (0 avant, figé pendant la pause du jeu) ;
//                puis un bloc de 0x8C par kart : +14 course finie, +44 bit 0 = le joueur, +50 place (4 bits)
//   *(021759C0)  la course : +3D1 joueurs humains (0 : la démonstration de l'écran-titre, à ne pas toucher)
static volatile int acel_auto;
#define ACEL_FICHERO "acceleration_auto"
static void acel_pon(int si) {  // gardé d'une partie à l'autre
    acel_auto = si;
    if (!si) { remove(ACEL_FICHERO); return; }
    FILE *f = fopen(ACEL_FICHERO, "w");
    if (f) fclose(f);
}
static uint16_t acelera(uint16_t in) {  // in : boutons de la DS, bit 0 = A, bit 1 = B, 0 = enfoncé
    extern uint8_t g_main[0x400000];
    extern int gx_en_captura(void);
    static uint32_t antes; static int quieto, pulso;
    if (!acel_auto) return in;
    uint32_t k; memcpy(&k, g_main + (0x0217561C & 0x3FFFFF), 4);
    if (k >> 22 != 0x02000000u >> 22 || (k & 0x3FFFFF) > 0x400000 - 8 * 0x8C) return in;
    uint32_t c; memcpy(&c, g_main + (0x021759C0 & 0x3FFFFF), 4);
    if (c >> 22 != 0x02000000u >> 22 || (c & 0x3FFFFF) > 0x400000 - 0x400 || !g_main[(c & 0x3FFFFF) + 0x3D1]) return in;
    int corre = 0;  // le joueur est en course
    for (int i = 0; i < 8 && !corre; i++) {
        const uint8_t *e = g_main + (k & 0x3FFFFF) + i * 0x8C;
        uint32_t fin, f; memcpy(&fin, e + 0x14, 4); memcpy(&f, e + 0x44, 4);
        int puesto = e[0x50] & 15;
        corre = (f & 1) && puesto >= 1 && puesto <= 8 && !fin;
    }
    uint32_t t; memcpy(&t, g_main + (k & 0x3FFFFF), 4);
    quieto = t == antes ? quieto + 1 : 0;
    antes = t;
    if (!corre || t > 60 * 60 * 60) return in;  // (plus d'une heure : la mémoire d'une course déjà finie)
    int a = !(in & 1);
    if (t < 15) {  // compte à rebours : A ne dure que 3 images, assez pour un menu, pas pour un super départ
        if (gx_en_captura()) return in;  // la présentation du circuit
        pulso = a ? pulso + 1 : 0;
        return pulso > 3 || t ? in | 1 : in;
    }
    if (quieto > 8) return in;  // pause du jeu : A y sert à choisir
    return a || !(in & 2) ? in | 1 : in & ~1;
}

// ---- menu -------------------------------------------------------------------
// Le jeu est figé tant qu'il est ouvert (pausa, plus bas).
enum { M_REPRENDRE, M_SAUVER, M_CHARGER, M_DISPOSITION, M_INVERSER, M_STYLET, M_ACCEL, M_QUITTER, M_N };
static volatile int menu_abierto, menu_sel;
#define N_ETATS 9
static volatile int etat_n = 1, pedido;  // pedido : 1 sauver, 2 charger
static char etat_nom[24], aviso[40];     // ce qu'il y a dans l'emplacement ; résultat de la dernière opération

static void etat_ruta(char *r, size_t n) { snprintf(r, n, "etats/etat_%d.bin", etat_n); }
static void etat_mira(void) {
    char r[64]; struct stat s; etat_ruta(r, sizeof r);
    char t[24] = "VIDE";
    if (!stat(r, &s)) { struct tm m; time_t h = s.st_mtime; localtime_r(&h, &m); strftime(t, sizeof t, "%d/%m %H:%M", &m); }
    memcpy(etat_nom, t, sizeof etat_nom);
}

static void punto(int x, int y, uint32_t c) {
    if (x < 0 || y < 0 || x >= pantalla->w || y >= pantalla->h) return;
    if (gira) { x = pantalla->w - 1 - x; y = pantalla->h - 1 - y; }
    ((uint32_t *)((uint8_t *)pantalla->pixels + y * pantalla->pitch))[x] = c;
}
static void caja(int x, int y, int w, int h, uint32_t c) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) punto(x + i, y + j, c);
}
static void texto(int x, int y, const char *t, uint32_t c) {  // police 8x8 doublée
    for (; *t; t++, x += 16) {
        if (*t < 32 || *t > 126) continue;
        for (int j = 0; j < 16; j++)
            for (int i = 0; i < 16; i++) if (kMiyooFont[*t - 32][j / 2] >> (i / 2) & 1) punto(x + i, y + j, c);
    }
}
static void pinta_menu(void) {
    static const char *const disp[4] = {"CARTE INCRUSTEE", "UN SEUL ECRAN", "COTE A COTE", "EMPILES"};
    int w = 560, h = 40 + M_N * 36 + 28, x = (pantalla->w - w) / 2, y = (pantalla->h - h) / 2, sel = menu_sel;
    caja(x, y, w, h, 0x101830);
    for (int k = 0; k < M_N; k++) {
        char l[64];
        switch (k) {
        case M_REPRENDRE: strcpy(l, "REPRENDRE"); break;
        case M_SAUVER: snprintf(l, sizeof l, "SAUVER ETAT  < %d > %s", etat_n, etat_nom); break;
        case M_CHARGER: snprintf(l, sizeof l, "CHARGER ETAT < %d > %s", etat_n, etat_nom); break;
        case M_DISPOSITION: snprintf(l, sizeof l, "ECRANS: < %s >", disp[disposicion]); break;
        case M_INVERSER: strcpy(l, "INVERSER HAUT / BAS (R2)"); break;
        case M_STYLET: snprintf(l, sizeof l, "STYLET (L2): %s", modo_lapiz ? "OUI" : "NON"); break;
        case M_ACCEL: snprintf(l, sizeof l, "ACCELERATION AUTO: %s", acel_auto ? "OUI" : "NON"); break;
        default: strcpy(l, "QUITTER LE JEU");
        }
        if (k == sel) caja(x + 10, y + 20 + k * 36, w - 20, 32, 0xC02020);
        texto(x + 26, y + 28 + k * 36, l, k == sel ? 0xFFFFFF : 0xB0B8D0);
    }
    texto(x + 26, y + 24 + M_N * 36, aviso, 0xFFE060);
}

static uint64_t us_ahora(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

// ---- trois pages d'écran ----
// SDL_Flip attend le rafraîchissement de l'écran : une image prête un peu trop tard perdait un tour entier, et la
// suivante ne pouvait pas commencer. Ici un fil ne fait que cette attente et le dessin continue dans une troisième page.
// MKDS_TRIPLE=0, ou pas assez de mémoire d'écran : SDL_Flip comme avant.
static struct {
    int vale, fd, visible, cola, va;     // cola : page finie, pas encore prise ; va : page en train de passer (-1 : aucune)
    volatile int fin;
    uint8_t *mem; struct fb_var_screeninfo v, antes;
    pthread_mutex_t m; pthread_cond_t c;
} tri = {.fd = -1, .cola = -1, .va = -1, .m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER};

static void *hilo_pasa(void *p) {
    (void)p;
    hilo_apunta(2);
    for (;;) {
        pthread_mutex_lock(&tri.m);
        while (tri.cola < 0) pthread_cond_wait(&tri.c, &tri.m);
        int q = tri.va = tri.cola; tri.cola = -1;
        pthread_mutex_unlock(&tri.m);
        if (tri.fin) return NULL;
        uint64_t t0 = us_ahora();
        tri.v.yoffset = (uint32_t)q * tri.v.yres;
        ioctl(tri.fd, FBIOPAN_DISPLAY, &tri.v);
        us_pan += us_ahora() - t0;
        pthread_mutex_lock(&tri.m);
        tri.visible = q; tri.va = -1;
        pthread_cond_broadcast(&tri.c);
        pthread_mutex_unlock(&tri.m);
    }
}

static void tri_inicia(void) {
    if (getenv("MKDS_TRIPLE") && !atoi(getenv("MKDS_TRIPLE"))) return;
    struct fb_fix_screeninfo f;
    const char *err = "pas de /dev/fb0";
    int fd = open("/dev/fb0", O_RDWR), puesto = 0;
    if (fd < 0) goto no;
    err = "configuration inattendue";
    if (ioctl(fd, FBIOGET_VSCREENINFO, &tri.v) || ioctl(fd, FBIOGET_FSCREENINFO, &f)) goto no;
    tri.antes = tri.v;
    if ((int)tri.v.xres != pantalla->w || (int)tri.v.yres != pantalla->h || tri.v.bits_per_pixel != 32 || f.line_length != pantalla->pitch) goto no;
    err = "mémoire d'écran trop petite";
    size_t n = (size_t)f.line_length * tri.v.yres * 3;
    if (n > f.smem_len) goto no;
    err = "trois pages refusées";
    if (tri.v.yres_virtual < tri.v.yres * 3) {
        tri.v.yres_virtual = tri.v.yres * 3; tri.v.yoffset = 0;
        puesto = 1;
        if (ioctl(fd, FBIOPUT_VSCREENINFO, &tri.v) || ioctl(fd, FBIOGET_VSCREENINFO, &tri.v) ||
            ioctl(fd, FBIOGET_FSCREENINFO, &f) || tri.v.yres_virtual < tri.v.yres * 3 || (int)tri.v.yres != pantalla->h ||
            f.line_length != pantalla->pitch) goto no;
    }
    tri.mem = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (tri.mem == MAP_FAILED) goto no;
    memset(tri.mem, 0, n);
    tri.fd = fd; tri.visible = (int)(tri.v.yoffset / tri.v.yres);
    pthread_t t;
    if (pthread_create(&t, NULL, hilo_pasa, NULL)) goto no;
    tri.vale = 1;
    fprintf(stderr, "[ventana] trois pages d'écran\n");
    return;
no:
    if (puesto) ioctl(fd, FBIOPUT_VSCREENINFO, &tri.antes);
    if (fd >= 0) close(fd);
    fprintf(stderr, "[ventana] deux pages d'écran (%s)\n", err);
}

static void tri_elige(void) {  // la page libre où dessiner ; attend s'il n'y en a pas
    pthread_mutex_lock(&tri.m);
    while (tri.cola >= 0) pthread_cond_wait(&tri.c, &tri.m);  // une seule image d'avance : pas de retard en plus
    int q = 0;
    while (q == tri.visible || q == tri.va) q++;
    pthread_mutex_unlock(&tri.m);
    pantalla->pixels = tri.mem + (size_t)q * pantalla->pitch * pantalla->h;
}
static void tri_pasa(void) {
    pthread_mutex_lock(&tri.m);
    tri.cola = (int)(((uint8_t *)pantalla->pixels - tri.mem) / ((size_t)pantalla->pitch * pantalla->h));
    pthread_cond_broadcast(&tri.c);
    pthread_mutex_unlock(&tri.m);
}

static void presenta(const uint32_t *px) {
    uint64_t t0 = us_ahora(), t1;
    if (tri.vale) tri_elige();
    us_libre += (t1 = us_ahora()) - t0;
    int W = pantalla->w, H = pantalla->h;
    int pr = modo_lapiz ? 1 : principal;  // on ne touche que l'écran du bas : il passe devant
    int a = pr, b = !pr;
    Rect ra, rb = {0, 0, 0, 0};
    switch (disposicion) {
    case 2: rb = (Rect){W - DW, H - DH, DW, DH}; ra = encaja(0, 0, W - DW, H); break;
    case 3: ra = encaja(0, 0, W, H / 2); rb = encaja(0, H / 2, W, H / 2);
            a = 0; b = 1; break;
    default: ra = encaja(0, 0, W, H);
    }
    if (SDL_MUSTLOCK(pantalla)) SDL_LockSurface(pantalla);
    if (cambio) { memset(pantalla->pixels, 0, (size_t)pantalla->pitch * H); cambio--; }
    if (gfx.vale) memcpy(gfx.src, px, DW * DH * 2 * 4);
    us_copia += (t0 = us_ahora()) - t1;
    pinta_pantalla(px, a, ra);
    if (disposicion == 0 && !modo_lapiz) rb = (Rect){ra.x + ra.w - DW * 3 / 4 - 8, ra.y + ra.h - DH * 3 / 4 - 8, DW * 3 / 4, DH * 3 / 4};
    if (rb.w) pinta_pantalla(px, b, rb);
    if (modo_lapiz) cruz(disposicion == 3 ? rb : ra);
    if (menu_abierto) pinta_menu();
    if (SDL_MUSTLOCK(pantalla)) SDL_UnlockSurface(pantalla);
    us_puce += (t1 = us_ahora()) - t0;
    if (tri.vale) { tri_pasa(); return; }
    SDL_Flip(pantalla);
    us_pan += us_ahora() - t1;
}

static void *hilo_pinta(void *p) {
    (void)p;
    hilo_apunta(2);
    tri_inicia();
    if (tri.vale) tri_elige();
    gfx_inicia();
    for (;;) {
        pthread_mutex_lock(&m_marcos);
        while (!nuevo && !repinta) pthread_cond_wait(&c_marcos, &m_marcos);
        if (nuevo) { int t = i_viendo; i_viendo = i_listo; i_listo = t; }
        nuevo = repinta = 0;
        pthread_mutex_unlock(&m_marcos);
        int64_t t0 = ventana_reloj();
        presenta(marcos[i_viendo].px);
        LARGE_INTEGER f; QueryPerformanceFrequency(&f);
        us_presenta += (uint64_t)((ventana_reloj() - t0) * 1000000 / f.QuadPart);
        presentadas++;
        static const char *foto; static int mirado;  // tests : MKDS_PANTALLA="x%05d.bmp", l'écran agrandi
        if (!mirado) { foto = getenv("MKDS_PANTALLA"); mirado = 1; }
        if (foto && (presentadas % 300 == 0 || menu_abierto)) {
            char n[256]; snprintf(n, sizeof n, foto, (int)presentadas);
            SDL_SaveBMP(pantalla, n);
        }
    }
    return NULL;
}

// Un processus qui se termine sur la page 2 du framebuffer laisse le menu de la console dessiner dans une
// page qu'on ne voit pas : on revient à la page 1 (même précaution que miyoo64).
static void restaura_fb(void) {
    tri.fin = 1;
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) return;
    struct fb_var_screeninfo v;
    if (!ioctl(fd, FBIOGET_VSCREENINFO, &v) && v.yoffset) { v.yoffset = 0; ioctl(fd, FBIOPAN_DISPLAY, &v); }
    if (tri.vale) { tri.antes.yoffset = 0; ioctl(fd, FBIOPUT_VSCREENINFO, &tri.antes); }
    close(fd);
}
static void al_terminar(int s) { (void)s; restaura_fb(); _exit(0); }

void ventana_inicia(void) {
    extern void perfil_inicia(void);
    perfil_inicia();
    oculto = getenv("MKDS_OCULTO") != NULL;
    con_capturas = getenv("MKDS_CAPTURA") != NULL;
    acel_auto = access(ACEL_FICHERO, F_OK) == 0;
    if (getenv("MKDS_ACELERA")) acel_auto = atoi(getenv("MKDS_ACELERA"));
    const char *d = getenv("MKDS_DISPOSICION");
    if (d) disposicion = atoi(d) & 3;
    if (oculto) return;
    const char *gi = getenv("MKDS_GIRA");
    if (gi) gira = atoi(gi);
    int w = 640, h = 480, fd = open("/dev/fb0", O_RDONLY);
    if (fd >= 0) {
        struct fb_var_screeninfo v;
        if (!ioctl(fd, FBIOGET_VSCREENINFO, &v) && v.xres >= 640 && v.yres >= 480) { w = (int)v.xres; h = (int)v.yres; }
        close(fd);
    }
    const char *pn = getenv("MKDS_PANEL");  // tests : "752x560"
    if (pn) sscanf(pn, "%dx%d", &w, &h);
    if (SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "[ventana] SDL : %s\n", SDL_GetError()); exit(1); }
    SDL_ShowCursor(SDL_DISABLE);
    pantalla = SDL_SetVideoMode(w, h, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!pantalla) pantalla = SDL_SetVideoMode(640, 480, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    if (!pantalla) { fprintf(stderr, "[ventana] pas d'écran : %s\n", SDL_GetError()); exit(1); }
    fprintf(stderr, "[ventana] %dx%d, %d bpp, pitch %d\n", pantalla->w, pantalla->h, pantalla->format->BitsPerPixel, pantalla->pitch);
    atexit(restaura_fb);
    signal(SIGTERM, al_terminar);
    pthread_t t;
    pthread_create(&t, NULL, hilo_pinta, NULL);
}

void ventana_muestra_en(const uint32_t *arriba, const uint32_t *abajo, int64_t ts) {
    (void)ts;
    if (con_capturas) { memcpy(ultimo, arriba, DW * DH * 4); memcpy(ultimo + DW * DH, abajo, DW * DH * 4); }
    if (oculto) return;
    uint32_t *m = marcos[i_escribe].px;  // seul l'appelant touche à ce tampon
    memcpy(m, arriba, DW * DH * 4);
    memcpy(m + DW * DH, abajo, DW * DH * 4);
    pthread_mutex_lock(&m_marcos);
    int t = i_escribe; i_escribe = i_listo; i_listo = t;
    sin_ver += (uint64_t)nuevo;
    nuevo = 1;
    pthread_cond_signal(&c_marcos);
    pthread_mutex_unlock(&m_marcos);
}
void ventana_muestra(const uint32_t *arriba, const uint32_t *abajo) { ventana_muestra_en(arriba, abajo, 0); }
// images intermédiaires (plus de 60 i/s) : jamais sur la Miyoo
uint32_t *ventana_reserva_intermedia(void) { return intermedia; }
void ventana_publica_intermedia(int64_t ts) { (void)ts; }

// ---- boutons ----------------------------------------------------------------
static uint16_t tec_in = 0x3FF, tec_xy = 3;
static int menu_pulsado, menu_usado;

// une touche quand le menu est ouvert ; 1 : elle est pour le menu
static int tecla_menu(int k) {
    int d = 0;
    switch (k) {
    case SDLK_UP: menu_sel = (menu_sel + M_N - 1) % M_N; return 1;
    case SDLK_DOWN: menu_sel = (menu_sel + 1) % M_N; return 1;
    case SDLK_LEFT: d = 3; break;
    case SDLK_RIGHT: d = 1; break;
    case SDLK_LCTRL: menu_abierto = 0; cambio = 3; return 1;  // B
    case SDLK_SPACE: case SDLK_RETURN: break;                 // A, Start
    default: return 0;
    }
    if (menu_sel == M_SAUVER || menu_sel == M_CHARGER) {
        if (d) { etat_n = (etat_n - 1 + (d == 1 ? 1 : N_ETATS - 1)) % N_ETATS + 1; aviso[0] = 0; etat_mira(); }
        else pedido = menu_sel == M_SAUVER ? 1 : 2;
        return 1;
    }
    if (menu_sel == M_DISPOSITION) { disposicion = (disposicion + (d ? d : 1)) & 3; cambio = 3; return 1; }
    if (menu_sel == M_ACCEL) {
        acel_pon(!acel_auto);
        strcpy(aviso, acel_auto ? "A = ARRET, PAS DE SUPER DEPART" : "");
        return 1;
    }
    if (d) return 1;
    if (menu_sel == M_QUITTER) { fprintf(stderr, "[ventana] menu : quitter\n"); exit(0); }
    if (menu_sel == M_INVERSER) principal = !principal;
    if (menu_sel == M_STYLET) modo_lapiz = !modo_lapiz;
    menu_abierto = 0; cambio = 3;
    return 1;
}

static void tecla(int k, int pulsada) {
    if (menu_abierto && !menu_pulsado && pulsada && tecla_menu(k)) return;
    int bit = -1, xy = -1;
    switch (k) {
    case SDLK_SPACE: bit = 0; break;      // A
    case SDLK_LCTRL: bit = 1; break;      // B
    case SDLK_RCTRL: bit = 2; break;      // Select
    case SDLK_RETURN: bit = 3; break;     // Start
    case SDLK_RIGHT: bit = 4; break;
    case SDLK_LEFT: bit = 5; break;
    case SDLK_UP: bit = 6; break;
    case SDLK_DOWN: bit = 7; break;
    case SDLK_t: bit = 8; break;          // R1
    case SDLK_e: bit = 9; break;          // L1
    case SDLK_LSHIFT: xy = 0; break;      // X
    case SDLK_LALT: xy = 1; break;        // Y
    case SDLK_BACKSPACE: if (pulsada) { principal = !principal; cambio = 3; } return;     // R2
    case SDLK_TAB: if (pulsada) { modo_lapiz = !modo_lapiz; cambio = 3; } return;         // L2
    case SDLK_ESCAPE:                                                                      // MENU
        if (pulsada) menu_usado = 0;
        else if (menu_pulsado && !menu_usado) { menu_abierto = !menu_abierto; menu_sel = 0; cambio = 3; aviso[0] = 0; etat_mira(); }
        menu_pulsado = pulsada;
        return;
    }
    if (menu_pulsado && pulsada) {
        menu_usado = 1;
        if (bit == 3) { fprintf(stderr, "[ventana] MENU + START : fin\n"); exit(0); }
    }
    if (bit >= 0) tec_in = (uint16_t)(pulsada ? tec_in & ~(1u << bit) : tec_in | 1u << bit);
    if (xy >= 0) tec_xy = (uint16_t)(pulsada ? tec_xy & ~(1u << xy) : tec_xy | 1u << xy);
}

static void repinta_ya(void) {
    pthread_mutex_lock(&m_marcos);
    repinta = 1;
    pthread_cond_signal(&c_marcos);
    pthread_mutex_unlock(&m_marcos);
}

// Sauver ou charger. Après une lecture, on revient ici depuis la sauvegarde qui a fait l'état : rien des variables
// locales d'avant l'appel ne compte ensuite.
static void opera_etat(int que) {
    char r[64];
    mkdir("etats", 0755);
    etat_ruta(r, sizeof r);
    int q = que == 1 ? estado_guarda(r) : estado_carga(r);
    static const char *const t[] = {[ESTADO_ERROR] = "ECHEC (CARTE PLEINE OU FICHIER ABIME)", [ESTADO_GUARDADO] = "ETAT SAUVE",
                                    [ESTADO_CARGADO] = "", [ESTADO_VACIO] = "EMPLACEMENT VIDE",
                                    [ESTADO_OTRA_VERSION] = "ETAT D'UNE AUTRE VERSION DU JEU"};
    snprintf(aviso, sizeof aviso, "%s", t[q]);
    etat_mira();
    if (q == ESTADO_CARGADO) {
        menu_abierto = 0; cambio = 3;
        tec_in = 0x3FF; tec_xy = 3;
    }
}

// Menu ouvert : le fil du jeu reste ici, le temps de la DS et le son sont arrêtés.
static void pausa(void) {
    extern void ds_pausa(int);
    extern volatile uint32_t g_actividad;
    ds_pausa(1);
    while (menu_abierto) {
        SDL_Event e;
        int algo = 0;
        while (menu_abierto && !pedido && SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) exit(0);
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) { tecla(e.key.keysym.sym, e.type == SDL_KEYDOWN); algo = 1; }
        }
        if (pedido) {
            int q = pedido;
            pedido = 0;
            strcpy(aviso, q == 1 ? "SAUVEGARDE..." : "CHARGEMENT...");
            repinta_ya();
            Sleep(120);  // que le message ait le temps de s'afficher
            opera_etat(q);
            algo = 1;
        }
        if (algo || cambio) repinta_ya();
        g_actividad++;  // pour le chien de garde
        Sleep(20);
    }
    ds_pausa(0);
}

// Tests sans écran : MKDS_PRUEBA_ETAT="s600 p700 c900" : à la VBlank 600 sauver, à la 700 une pause de 4 s, à la 900 charger ;
// m650 : copier la mémoire du jeu dans mem_00650.bin
static void prueba_etat(void) {
    static uint32_t van;  // hors de l'état : une lecture ne le recule pas
    static const char *g; static int mirado;
    if (!mirado) { g = getenv("MKDS_PRUEBA_ETAT"); mirado = 1; }
    if (!g) return;
    van++;
    for (const char *p = g; *p; p++) {
        if (*p == ' ') continue;
        char que = *p++;
        uint32_t f = (uint32_t)strtoul(p, (char **)&p, 10);
        if (f == van) {
            extern void ds_pausa(int);
            extern volatile uint32_t g_actividad;
            fprintf(stderr, "[prueba] %c en %u\n", que, van);
            if (que == 'k') {  // el menú de verdad, con teclas: sauver, emplacement 2, y encore 1, charger
                static const int t[] = {SDLK_ESCAPE, SDLK_DOWN, SDLK_SPACE, SDLK_RIGHT, SDLK_LEFT, SDLK_DOWN, SDLK_SPACE};
                for (unsigned i = 0; i < sizeof t / sizeof *t; i++)
                    for (int b = 1; b >= 0; b--) {
                        SDL_Event e; memset(&e, 0, sizeof e);
                        e.type = b ? SDL_KEYDOWN : SDL_KEYUP; e.key.keysym.sym = t[i];
                        SDL_PushEvent(&e);
                    }
                return;
            }
            if (que == 'l') {  // accélération automatique : ouvrir le menu, changer l'option, le dessiner dans menu.bmp, le fermer
                static const int t[] = {SDLK_ESCAPE, SDLK_DOWN, SDLK_DOWN, SDLK_DOWN, SDLK_DOWN, SDLK_DOWN, SDLK_DOWN, SDLK_SPACE};
                fprintf(stderr, "[prueba] option au départ : %d\n", acel_auto);
                for (unsigned i = 0; i < sizeof t / sizeof *t; i++) { tecla(t[i], 1); tecla(t[i], 0); }
                SDL_Surface *antes = pantalla, *h = SDL_CreateRGBSurface(SDL_SWSURFACE, 752, 560, 32, 0xFF0000, 0xFF00, 0xFF, 0);
                int g0 = gira;
                if (h) { pantalla = h; gira = 0; pinta_menu(); SDL_SaveBMP(h, "menu.bmp"); pantalla = antes; gira = g0; SDL_FreeSurface(h); }
                tecla(SDLK_LCTRL, 1); tecla(SDLK_LCTRL, 0);
                fprintf(stderr, "[prueba] option à la fin : %d, menu ouvert : %d\n", acel_auto, menu_abierto);
                return;
            }
            if (que == 'm') {  // la memoria del juego, para buscar dónde guarda algo
                extern uint8_t g_main[0x400000];
                char n[32]; snprintf(n, sizeof n, "mem_%05u.bin", van);
                FILE *h = fopen(n, "wb");
                if (h) { fwrite(g_main, 1, 0x400000, h); fclose(h); }
                return;
            }
            ds_pausa(1);
            if (que == 'p') for (int i = 0; i < 40; i++) { Sleep(100); g_actividad++; }
            else {
                int64_t t = ventana_reloj();
                opera_etat(que == 's' ? 1 : 2);
                if (que == 's') fprintf(stderr, "[prueba] %d ms\n", (int)((ventana_reloj() - t) / 1000000));
            }
            ds_pausa(0);
            return;
        }
        if (!*p) break;
    }
}

// Tests : MKDS_PRUEBA_CARRERA, des boutons calés sur le chrono de la course (images depuis le GO).
// s : A tenu avant le GO ; a : A tenu de 300 à 480 ; b : B tenu de 600 à 660 ; p : pause du jeu à 700, puis A 150 images après
static uint16_t prueba_carrera(uint16_t in) {
    static const char *q; static int mirado, van;
    if (!mirado) { q = getenv("MKDS_PRUEBA_CARRERA"); mirado = 1; }
    if (!q) return in;
    extern uint8_t g_main[0x400000];
    extern int gx_en_captura(void);
    uint32_t k, t = 0; memcpy(&k, g_main + (0x0217561C & 0x3FFFFF), 4);
    uint32_t c; memcpy(&c, g_main + (0x021759C0 & 0x3FFFFF), 4);
    if (k >> 22 != 8 || c >> 22 != 8 || !g_main[(c & 0x3FFFFF) + 0x3D1]) return in;
    memcpy(&t, g_main + (k & 0x3FFFFF), 4);
    if (t > 60 * 60 * 60) return in;
    if (strchr(q, 's') && !t && !gx_en_captura()) in &= ~1;
    if (strchr(q, 'a') && t >= 300 && t < 480) in &= ~1;
    if (strchr(q, 'b') && t >= 600 && t < 660) in &= ~2;
    if (strchr(q, 'p') && t >= 700) {
        van++;
        if (van < 6) in &= ~8;
        if (van >= 150 && van < 156) in &= ~1;
        if (van == 6 || van == 150 || van == 200) fprintf(stderr, "[carrera] t %u, %d images après la pause\n", t, van);
    }
    return in;
}

void ventana_mensajes(void) {  // une fois par image du jeu
    if (!oculto) {
        SDL_Event e;
        while (!menu_abierto && SDL_PollEvent(&e)) {  // con el menú abierto las lee pausa()
            if (e.type == SDL_QUIT) exit(0);
            if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) tecla(e.key.keysym.sym, e.type == SDL_KEYDOWN);
        }
    }
    prueba_etat();
    if (menu_abierto) pausa();
    uint16_t in = tec_in;
    static int tocaba;
    if (modo_lapiz) {
        static int n;  // accélère quand on garde la croix enfoncée
        int dx = !(in & 16) - !(in & 32), dy = !(in & 128) - !(in & 64);
        n = dx || dy ? n + 1 : 0;
        int v = n > 20 ? 4 : n > 8 ? 2 : 1;
        cur_x += dx * v; cur_y += dy * v;
        if (cur_x < 0) cur_x = 0;
        if (cur_x > DW - 1) cur_x = DW - 1;
        if (cur_y < 0) cur_y = 0;
        if (cur_y > DH - 1) cur_y = DH - 1;
        g_lapiz_x = cur_x; g_lapiz_y = cur_y;
        g_lapiz = tocaba = !(in & 1);
        in |= 0xF1;  // croix et A : pour le stylet, pas pour le jeu
    } else if (tocaba) g_lapiz = tocaba = 0;
    g_keyinput = acelera(prueba_carrera(in & g_guion_in));
    static int traza = -1; static uint16_t vista = 0x3FF;  // tests : MKDS_TRAZA_ACEL=1, ce que le jeu voit du bouton A
    if (traza < 0) traza = getenv("MKDS_TRAZA_ACEL") != NULL;
    if (traza && (vista ^ g_keyinput) & 1) {
        extern uint8_t g_main[0x400000];
        uint32_t k, t = 0; memcpy(&k, g_main + (0x0217561C & 0x3FFFFF), 4);
        if (k) memcpy(&t, g_main + (k & 0x3FFFFF), 4);
        fprintf(stderr, "[acel] A %s, course %s, t %u\n", g_keyinput & 1 ? "lâché" : "enfoncé", k ? "oui" : "non", t);
    }
    vista = g_keyinput;
    g_keyxy = tec_xy & g_guion_xy;
}

void ventana_titulo_fps(int fps, int fps3d) {  // chaque seconde
    static int log = -1;
    if (log < 0) log = getenv("MKDS_FPS_LOG") != NULL;
    uint64_t n = presentadas, us = us_presenta;
    static uint64_t n0, us0;
    if (log) fprintf(stderr, "[fps] jeu %d, 3D %d, écran %d (%.1f ms par image)\n", fps, fps3d, (int)(n - n0),
                     n > n0 ? (double)(us - us0) / 1000.0 / (double)(n - n0) : 0.0);
    if (log) {
        extern volatile uint32_t g_mont_cpu, g_mont_real, g_mont_n;
        static uint32_t c, r, k; uint32_t c2 = g_mont_cpu, r2 = g_mont_real, k2 = g_mont_n;
        if (k2 != k) fprintf(stderr, "[montage] %u images, %.1f ms dont %.1f de calcul\n", k2 - k, (r2 - r) / 1000.0 / (k2 - k), (c2 - c) / 1000.0 / (k2 - k));
        c = c2; r = r2; k = k2;
    }
    if (log && n > n0) {  // où passe le temps de l'affichage, en ms par image
        extern volatile int g_fotos_saltadas;
        static uint64_t a[5]; static int f0;
        uint64_t b[5] = {us_libre, us_copia, us_puce, us_pan, sin_ver}; int fs = g_fotos_saltadas;
        double d = 1000.0 * (double)(n - n0);
        fprintf(stderr, "[écran] page %.1f, copie %.1f, puce %.1f, bascule %.1f ; %d jamais vues, %d non assemblées\n", (double)(b[0] - a[0]) / d,
                (double)(b[1] - a[1]) / d, (double)(b[2] - a[2]) / d, (double)(b[3] - a[3]) / d, (int)(b[4] - a[4]), fs - f0);
        memcpy(a, b, sizeof a); f0 = fs;
    }
    n0 = n; us0 = us;
}

void ventana_guarda_bmp(const char *ruta) {
    FILE *f = fopen(ruta, "wb");
    if (!f) return;
    uint8_t cab[54] = {'B', 'M'};
    uint32_t v[] = {54 + sizeof ultimo, 0, 54, 40, DW, (uint32_t)-(DH * 2), 1 | 32 << 16};  // hauteur négative : de haut en bas
    memcpy(cab + 2, v, sizeof v);
    fwrite(cab, 1, 54, f);
    fwrite(ultimo, 1, sizeof ultimo, f);
    fclose(f);
}

void ventana_usa_hilo_principal(int si) { (void)si; }
void ventana_hilo_principal(void) { for (;;) pause(); }

// ---- ce que la Miyoo n'a pas ------------------------------------------------
int gl3d_pinta(const void *l, int n, int t, const uint8_t *io, int w, uint16_t *c, uint8_t *a, int an, int al) {
    (void)l; (void)n; (void)t; (void)io; (void)w; (void)c; (void)a; (void)an; (void)al;
    return 0;  // pas de GPU : gpu3d.c dessine avec le processeur
}
volatile int g_suavizado;
void repe_audio(const int16_t *m, int n) { (void)m; (void)n; }  // les replays prenaient 177 Mo
void mic_pon(int si, int g) { (void)si; (void)g; }
void mic_pc_abre(void) {}
void mic_pc_cierra(void) {}
int16_t mic_pc_muestra(void) { return 0; }
void discord_inicia(void) {}
void discord_pon(int si) { (void)si; }
void discord_ver(int c, int v, int p) { (void)c; (void)v; (void)p; }
