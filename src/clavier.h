#pragma once
#include <stdbool.h>

/*
 * Entrée texte du noyau. Deux sources alimentent la même file d'attente :
 *   - le clavier PS/2 (ce que tu tapes dans la FENÊTRE QEMU) ;
 *   - le port série COM1 (ce que tu tapes dans le TERMINAL, avec -serial stdio).
 */
void clavier_init(void);
void entree_ajouter(char c);   /* Appelé par les gestionnaires d'interruption */
bool entree_lire(char *c);     /* Faux si la file est vide */
bool entree_vide(void);
