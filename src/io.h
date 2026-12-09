/*
 * io.h — Accès aux ports d'entrée/sortie (E/S) du x86.
 *
 * Sur x86, certains périphériques "historiques" (port série, PIC, PIT,
 * clavier PS/2...) ne sont pas accessibles via la mémoire mais via un
 * espace d'adresses séparé de 65536 "ports". On y accède uniquement avec
 * les instructions assembleur IN et OUT : le C ne sait pas le faire seul,
 * d'où ces petites fonctions en assembleur en ligne (inline asm).
 */
#pragma once
#include <stdint.h>

/* Écrit un octet sur un port. "a" = registre AL, "Nd" = DX ou constante 8 bits. */
static inline void outb(uint16_t port, uint8_t valeur) {
    __asm__ volatile ("outb %0, %1" : : "a"(valeur), "Nd"(port) : "memory");
}

/* Écrit un mot de 16 bits sur un port. */
static inline void outw(uint16_t port, uint16_t valeur) {
    __asm__ volatile ("outw %0, %1" : : "a"(valeur), "Nd"(port) : "memory");
}

/* Lit un octet depuis un port. */
static inline uint8_t inb(uint16_t port) {
    uint8_t valeur;
    __asm__ volatile ("inb %1, %0" : "=a"(valeur) : "Nd"(port) : "memory");
    return valeur;
}
