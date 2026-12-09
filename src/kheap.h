#pragma once
#include <stddef.h>
#include <stdbool.h>

/*
 * Le tas du noyau : l'équivalent de malloc/free, pour des objets de
 * n'importe quelle taille (quelques octets à quelques Mio).
 *
 *   kmalloc -> découpe un morceau dans une zone de mémoire virtuelle
 *   (le tas) qui s'agrandit en demandant des pages au PMM et en les
 *   mappant avec le VMM. Les 3 couches travaillent ensemble.
 */
void kheap_init(void);
void *kmalloc(size_t taille);           /* Adresse alignée sur 16 octets, ou NULL */
void kfree(void *ptr);                  /* kfree(NULL) ne fait rien, comme free() */

/* Parcourt tout le tas et vérifie qu'il est cohérent. Renvoie false (et
 * affiche le problème) si un bloc est corrompu : très utile pour trouver
 * les débordements de tableau. */
bool kheap_verifier(void);
void kheap_stats(void);
