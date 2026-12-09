#pragma once

/* printf du noyau : écrit À LA FOIS sur le port série et sur l'écran.
 * Formats gérés : %s %c %d %i %u %x %p %% et le préfixe 'l' (%lu, %lx, %ld).
 * Pas de largeur ni de précision (%08x) : c'est un bon exercice à ajouter ! */
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void kputs(const char *s);
