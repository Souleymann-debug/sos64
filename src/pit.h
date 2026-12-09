#pragma once
#include <stdint.h>

#define PIT_FREQUENCE 100   /* Tics par seconde (100 Hz = un tic toutes les 10 ms) */

void pit_init(void);
uint64_t pit_ticks(void);          /* Tics depuis le démarrage */
void attendre_ms(uint64_t ms);     /* Dort (hlt) pendant au moins ms millisecondes */
