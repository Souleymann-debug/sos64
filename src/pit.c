/*
 * pit.c — Le PIT 8253/8254 (Programmable Interval Timer).
 *
 * Un compteur cadencé à 1 193 182 Hz (une fréquence héritée de la télévision
 * NTSC des années 70 !). On lui donne un diviseur : il décrémente à cette
 * fréquence et lève l'IRQ 0 à chaque fois qu'il atteint 0.
 *   1 193 182 / 11 932 ≈ 100 Hz.
 *
 * C'est le "cœur" du système : plus tard, c'est ce tic qui permettra au
 * noyau de reprendre la main pour changer de tâche (multitâche préemptif).
 */
#include "pit.h"
#include "io.h"
#include "idt.h"
#include "pic.h"
#include "tache.h"

#define PIT_HORLOGE  1193182
#define PIT_CANAL0   0x40
#define PIT_COMMANDE 0x43

/* volatile : modifié par l'interruption, "dans le dos" du code normal. */
static volatile uint64_t ticks = 0;

static void sur_tic(struct cadre_interruption *c) {
    (void)c;
    ticks++;
    ordonnanceur_tic();   /* Préemption : peut-être une autre tâche au retour ! */
}

void pit_init(void) {
    uint16_t diviseur = PIT_HORLOGE / PIT_FREQUENCE;
    /* 0x36 = canal 0, accès octet bas puis octet haut, mode 3 (signal carré). */
    outb(PIT_COMMANDE, 0x36);
    outb(PIT_CANAL0, diviseur & 0xFF);
    outb(PIT_CANAL0, diviseur >> 8);
    irq_installer(0, sur_tic);
    pic_demasquer(0);
}

uint64_t pit_ticks(void) {
    return ticks;
}

void attendre_ms(uint64_t ms) {
    uint64_t fin = ticks + (ms * PIT_FREQUENCE + 999) / 1000;
    while (ticks < fin) {
        __asm__ volatile ("hlt");   /* Dort jusqu'à la prochaine interruption */
    }
}
