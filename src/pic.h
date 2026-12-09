#pragma once
#include <stdint.h>
#include <stdbool.h>

void pic_init(void);                 /* Remappe les IRQ sur les vecteurs 32 à 47, tout masqué */
void pic_demasquer(uint8_t irq);     /* Autorise une IRQ */
void pic_eoi(uint8_t irq);           /* Signale la fin du traitement d'une IRQ */
bool pic_irq_fantome(uint8_t irq);   /* Vrai si l'IRQ 7/15 est "fantôme" (à ignorer) */
