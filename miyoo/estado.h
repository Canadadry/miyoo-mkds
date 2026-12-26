// Sauvegardes d'état (estado_miyoo.c)
#pragma once
#include <stdint.h>
enum { ESTADO_ERROR, ESTADO_GUARDADO, ESTADO_CARGADO, ESTADO_VACIO, ESTADO_OTRA_VERSION };
int estado_guarda(const char *ruta);  // GUARDADO ; ou CARGADO quand on y revient par une lecture
int estado_carga(const char *ruta);   // ne revient que si elle échoue
void estado_apunta(void *p, uint32_t tam);
