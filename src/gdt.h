#pragma once
#include <stdint.h>

/*
 * Sélecteurs de segments = position dans la GDT * 8 (+ RPL, le niveau de
 * privilège demandé, dans les 2 bits de poids faible).
 *   Index : 0 = nul, 1 = code noyau, 2 = données noyau,
 *           3 = données utilisateur, 4 = code utilisateur, 5-6 = TSS.
 * L'ordre "données utilisateur AVANT code utilisateur" n'est pas un hasard :
 * c'est ce qu'impose l'instruction SYSRET (appels système rapides), qu'on
 * utilisera bien plus tard. Autant le préparer dès maintenant.
 */
#define SEL_CODE_NOYAU     0x08
#define SEL_DONNEES_NOYAU  0x10
#define SEL_DONNEES_USER   (0x18 | 3)   /* | 3 : RPL = ring 3 */
#define SEL_CODE_USER      (0x20 | 3)
#define SEL_TSS            0x28

/* Numéros des piles IST (Interrupt Stack Table) du TSS, utilisées par l'IDT. */
#define IST_DOUBLE_FAULT   1

void gdt_init(void);
