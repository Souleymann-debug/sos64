#pragma once
#include <stdint.h>

/*
 * Tâches noyau et ordonnanceur "round-robin" préemptif : chaque tâche
 * tourne au plus un tic du timer (10 ms), puis on passe à la suivante.
 */
typedef void (*fonction_tache)(void *argument);

void taches_init(void);                     /* kmain devient la tâche 0 */
int tache_creer(const char *nom, fonction_tache f, void *argument);
void tache_dormir(uint64_t ms);             /* Rend le CPU pendant ms millisecondes */
void tache_ceder(void);                     /* Rend le CPU tout de suite (yield) */
__attribute__((noreturn)) void tache_terminer(void);
void ordonnanceur_tic(void);                /* Appelé par le timer à chaque tic */

int taches_actives(void);                   /* Nombre de tâches non terminées */
const char *tache_nom(void);                /* Nom de la tâche courante */
void taches_lister(void);
