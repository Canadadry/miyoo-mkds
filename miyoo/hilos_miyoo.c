// Répartition des fils sur les deux cœurs. Le noyau de la console les entasse volontiers sur le même : le fil du jeu,
// toujours occupé, attendait un cœur un tiers du temps pendant que l'autre restait à moitié libre.
//   MKDS_HILOS=0  rien (le noyau décide)       1  jeu sur le cœur 1, les autres sur le 0
//              2  jeu fixé sur le cœur 1, les autres libres mais moins prioritaires
//              4  comme 2, assemblage et écran (courts, attendus) avant le dessin 3D     5  idem, mais sur le cœur 0
//              3  comme 1, mais une bande de la 3D peut aussi aller sur le cœur 1     9  essai : change toutes les 5 s
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#define DEFECTO 4
static int tid[16], papel[16], n;  // papel : 0 jeu, 1 assemblage 2D, 2 écran, 3 bande 0, 4 bande 1, 5 préparation 3D

static void aplica(int modo) {
    for (int i = 0; i < n && i < 16; i++) {
        int p = papel[i], cpus = 3, nice = p ? 5 : 0;
        if (modo == 1) { cpus = p ? 1 : 2; nice = 0; }
        if (modo == 2) { cpus = p ? 3 : 2; nice = p ? 10 : -5; }
        if (modo == 3) { cpus = p == 4 ? 3 : p ? 1 : 2; nice = p == 4 ? 5 : 0; }
        if (modo == 4 || modo == 5) {
            int corto = p == 1 || p == 2;
            cpus = !p ? 2 : corto && modo == 5 ? 1 : 3; nice = !p ? -5 : corto ? 0 : 10;
        }
        cpu_set_t s; CPU_ZERO(&s);
        for (int k = 0; k < 2; k++) if (cpus >> k & 1) CPU_SET(k, &s);
        sched_setaffinity(tid[i], sizeof s, &s);
        setpriority(PRIO_PROCESS, (id_t)tid[i], nice);
    }
}
static int modo_env(void) {
    static int m = -1;
    if (m < 0) m = getenv("MKDS_HILOS") ? atoi(getenv("MKDS_HILOS")) : DEFECTO;
    return m;
}
void hilo_apunta(int p) {  // chaque fil s'inscrit en démarrant
    int i = __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED);
    if (i >= 16) return;
    tid[i] = (int)syscall(SYS_gettid); papel[i] = p;
    if (modo_env() != 9) aplica(modo_env());
}
void hilos_segundo(int escenas) {  // une fois par seconde, depuis le fil du jeu
    static int s, suma[4], veces[4];
    if (modo_env() != 9) return;
    int m = s / 5 % 4;
    if (s % 5) { suma[m] += escenas; veces[m]++; }  // la première seconde de chaque mode ne compte pas
    if (++s % 5 == 0) aplica(s / 5 % 4);
    if (s % 20 == 0) {
        fprintf(stderr, "[hilos]");
        for (int k = 0; k < 4; k++) { fprintf(stderr, " modo %d: %.1f", k, veces[k] ? (double)suma[k] / veces[k] : 0); suma[k] = veces[k] = 0; }
        fprintf(stderr, "\n");
    }
}
