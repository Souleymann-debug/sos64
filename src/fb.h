#pragma once
#include <stdint.h>
#include "limine.h"

/* Console texte dessinée pixel par pixel dans le framebuffer fourni par Limine. */
void fb_init(struct limine_framebuffer *fb);
void fb_putc(char c);
void fb_set_couleur(uint8_t r, uint8_t g, uint8_t b);
void fb_effacer(void);   /* Efface l'écran et remet le curseur en haut à gauche */
