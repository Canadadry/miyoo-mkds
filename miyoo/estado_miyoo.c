// Sauvegardes d'état : tout ce qui décrit la partie (mémoire et matériel de la DS, piles des fils du jeu) dans un fichier.
//
// Le jeu est du code natif : sa position est dans des piles C. Elles se relisent telles quelles parce que l'exécutable se
// charge toujours à la même adresse (-no-pie) et que les fibres ont leurs piles à des adresses fixes (fibra_zona).
// Un état ne vaut donc que pour l'exécutable qui l'a fait (identifiant de construction) ; un autre est refusé.
// Les fichiers entiers de l'état (ds.c, memoria.c...) vont dans les sections estado_bss et estado_data (runtime.sh) ;
// les autres inscrivent leurs variables avec estado_apunta().
#include "../runtime/compat.h"
#include <SDL/SDL.h>
#include <fcntl.h>
#include <link.h>
#include <sys/stat.h>
#include "estado.h"

extern uint8_t __start_estado_bss[], __stop_estado_bss[], __start_estado_data[], __stop_estado_data[];
void gx_estado(void), video_estado(void), sonido_estado(void);
void gx_para(void), gx_sigue(void), gx_tras_carga(void), video_espera_montaje(void), video_tras_carga(void);
void ds_conserva(void *b, int pon), ds_tras_carga(void);

#define MAGIA 0x31455344u  // DSE1
#define MAX_TROZOS 128
typedef struct { uint32_t dir, tam; } Trozo;
typedef struct {
    uint32_t magia; uint8_t id[20];
    uint32_t ntrozos, nfijos, nzonas, actual, suma;
    Trozo t[MAX_TROZOS], zonas[MAX_ZONAS];
} Cabecera;
static Cabecera cab, lee;
static uint32_t n;

void estado_apunta(void *p, uint32_t tam) {
    if (n < MAX_TROZOS) cab.t[n++] = (Trozo){(uint32_t)(uintptr_t)p, tam};
}

static int mira_id(struct dl_phdr_info *i, size_t t, void *d) {  // le premier objet est l'exécutable
    (void)t;
    for (int k = 0; k < i->dlpi_phnum; k++) {
        if (i->dlpi_phdr[k].p_type != PT_NOTE) continue;
        const uint8_t *p = (const uint8_t *)(i->dlpi_addr + i->dlpi_phdr[k].p_vaddr), *f = p + i->dlpi_phdr[k].p_memsz;
        while (p + 12 <= f) {
            const uint32_t *h = (const uint32_t *)p;
            const uint8_t *des = p + 12 + ((h[0] + 3) & ~3u);
            if (h[2] == 3 && h[0] == 4 && h[1] >= 20) { memcpy(d, des, 20); return 1; }
            p = des + ((h[1] + 3) & ~3u);
        }
    }
    return 1;
}

static void inventaria(void) {
    n = 0;
    memset(&cab, 0, sizeof cab);
    cab.magia = MAGIA;
    dl_iterate_phdr(mira_id, cab.id);
    estado_apunta(__start_estado_bss, (uint32_t)(__stop_estado_bss - __start_estado_bss));
    estado_apunta(__start_estado_data, (uint32_t)(__stop_estado_data - __start_estado_data));
    gx_estado(); video_estado(); sonido_estado();
    cab.nfijos = n;
}

static uint32_t suma(uint32_t h, const void *p, uint32_t tam) {
    const uint32_t *w = p;
    for (uint32_t k = 0; k < tam / 4; k++) h = (h ^ w[k]) * 16777619u + (h >> 15);
    for (uint32_t k = tam & ~3u; k < tam; k++) h = (h ^ ((const uint8_t *)p)[k]) * 16777619u;
    return h;
}
static int todo(int fd, void *p, uint32_t tam, int escribe) {
    while (tam) {
        ssize_t r = escribe ? write(fd, p, tam) : read(fd, p, tam);
        if (r <= 0) return 0;
        p = (uint8_t *)p + r; tam -= (uint32_t)r;
    }
    return 1;
}

// ---- sur une pile à part : aucune fibre du jeu ne tourne pendant ce temps ----
static uint8_t pila[64 * 1024] __attribute__((aligned(16)));
static const char *ruta;
static int resultado, fd_lee;

static void guarda(void) {
    char tmp[128];
    snprintf(tmp, sizeof tmp, "%s.tmp", ruta);
    inventaria();
    cab.nzonas = (uint32_t)g_nzonas;
    cab.actual = (uint32_t)(uintptr_t)compat_fibra_actual;
    for (int i = 0; i < g_nzonas; i++) {  // de chaque pile, la partie utilisée
        cab.zonas[i] = (Trozo){g_zonas[i].dir, g_zonas[i].tam};
        CompatFibra *f = fibra_de_zona(i);
        uint32_t sp = (uint32_t)(uintptr_t)f->sp;
        estado_apunta(f->sp, g_zonas[i].dir + g_zonas[i].tam - sp);
    }
    cab.ntrozos = n;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) h = suma(h, (void *)(uintptr_t)cab.t[i].dir, cab.t[i].tam);
    cab.suma = h;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644), bien = fd >= 0 && n < MAX_TROZOS;
    if (bien) bien = todo(fd, &cab, sizeof cab, 1);
    for (uint32_t i = 0; i < n && bien; i++) bien = todo(fd, (void *)(uintptr_t)cab.t[i].dir, cab.t[i].tam, 1);
    if (fd >= 0) { if (fsync(fd)) bien = 0; if (close(fd)) bien = 0; }
    if (bien) bien = !rename(tmp, ruta); else unlink(tmp);
    resultado = bien ? ESTADO_GUARDADO : ESTADO_ERROR;
    void *nada;
    fibra_cambia(&nada, compat_fibra_actual->sp);
}

static void carga(void) {  // fichier déjà vérifié en entier
    uint8_t conserva[64];
    ds_conserva(conserva, 0);
    lseek(fd_lee, sizeof lee, SEEK_SET);
    for (uint32_t i = 0; i < lee.nzonas; i++) if (i >= (uint32_t)g_nzonas) fibra_zona(lee.zonas[i].tam);
    g_nzonas = (int)lee.nzonas;
    for (uint32_t i = 0; i < lee.ntrozos; i++)
        if (!todo(fd_lee, (void *)(uintptr_t)lee.t[i].dir, lee.t[i].tam, 0)) {
            fprintf(stderr, "[estado] lecture interrompue\n");
            _exit(9);  // la partie est à moitié remplacée : impossible de continuer
        }
    close(fd_lee);
    ds_conserva(conserva, 1);
    compat_fibra_actual = (CompatFibra *)(uintptr_t)lee.actual;
    ds_tras_carga(); video_tras_carga(); gx_tras_carga();
    resultado = ESTADO_CARGADO;
    void *nada;
    fibra_cambia(&nada, compat_fibra_actual->sp);
}

static int comprueba(void) {
    fd_lee = open(ruta, O_RDONLY);
    if (fd_lee < 0) return ESTADO_VACIO;
    int r = ESTADO_ERROR;
    inventaria();
    if (!todo(fd_lee, &lee, sizeof lee, 0) || lee.magia != MAGIA) goto no;
    r = ESTADO_OTRA_VERSION;
    if (memcmp(lee.id, cab.id, 20) || lee.nfijos != cab.nfijos || memcmp(lee.t, cab.t, cab.nfijos * sizeof(Trozo))) goto no;
    r = ESTADO_ERROR;
    if (lee.ntrozos > MAX_TROZOS || lee.nzonas > MAX_ZONAS || lee.ntrozos != lee.nfijos + lee.nzonas) goto no;
    for (int i = 0; i < g_nzonas && i < (int)lee.nzonas; i++)
        if (lee.zonas[i].dir != g_zonas[i].dir || lee.zonas[i].tam != g_zonas[i].tam) goto no;
    uint32_t h = 2166136261u;
    static uint8_t b[32768];
    for (uint32_t i = 0; i < lee.ntrozos; i++)
        for (uint32_t q = lee.t[i].tam; q;) {
            uint32_t k = q > sizeof b ? sizeof b : q;
            if (!todo(fd_lee, b, k, 0)) goto no;
            h = suma(h, b, k); q -= k;
        }
    if (h != lee.suma) goto no;
    return ESTADO_CARGADO;
no:
    close(fd_lee);
    return r;
}

static void copia_partida(void) {  // un état ancien remet aussi l'ancienne sauvegarde du jeu : on garde celle d'avant
    int a = open("partida.sav", O_RDONLY), b;
    if (a < 0) return;
    if ((b = open("partida.sav.avant_etat", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) {
        uint8_t t[4096]; ssize_t k;
        while ((k = read(a, t, sizeof t)) > 0) if (write(b, t, (size_t)k) != k) break;
        close(b);
    }
    close(a);
}

// Depuis le fil du jeu, à l'arrêt. Après une lecture, on « revient » de l'appel qui avait fait la sauvegarde.
static int opera(const char *r, void (*f)(void)) {
    static char copia[64];  // r está en una pila que la lectura va a cambiar
    snprintf(copia, sizeof copia, "%s", r);
    ruta = copia;
    if (g_zonas_mal) return ESTADO_ERROR;
    int audio = SDL_WasInit(SDL_INIT_AUDIO) != 0;
    if (audio) SDL_LockAudio();
    gx_para();
    video_espera_montaje();
    resultado = ESTADO_CARGADO;
    if (f == carga && (resultado = comprueba()) == ESTADO_CARGADO) copia_partida();
    if (resultado == ESTADO_CARGADO) fibra_cambia(&compat_fibra_actual->sp, fibra_prepara(pila, sizeof pila, f));
    gx_sigue();
    if (SDL_WasInit(SDL_INIT_AUDIO)) SDL_UnlockAudio();
    fprintf(stderr, "[estado] %s : %d\n", ruta, resultado);
    return resultado;
}
int estado_guarda(const char *r) { return opera(r, guarda); }
int estado_carga(const char *r) { return opera(r, carga); }
