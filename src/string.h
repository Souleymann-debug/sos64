#pragma once
#include <stddef.h>

/* Pas de libc dans un noyau : on écrit nous-mêmes ces fonctions.
 * ATTENTION : même si tu ne les appelles jamais, le COMPILATEUR peut générer
 * des appels à memcpy/memset/memmove/memcmp (copie de structures, mise à
 * zéro d'un tableau...). Elles DOIVENT donc exister, sinon l'édition de
 * liens échoue avec "undefined reference to memset". */
void *memcpy(void *dest, const void *src, size_t n);
void *memset(void *dest, int c, size_t n);
void *memmove(void *dest, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
