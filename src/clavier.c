/*
 * clavier.c — Pilote du clavier PS/2 (IRQ 1) et file d'entrée.
 *
 * Quand on appuie sur une touche, le contrôleur clavier (i8042) lève
 * l'IRQ 1 et met un "scancode" sur le port 0x60. Un scancode identifie
 * une TOUCHE PHYSIQUE, pas un caractère : la touche en haut à gauche des
 * lettres envoie 0x10 que le clavier soit QWERTY ("q") ou AZERTY ("a").
 * C'est au noyau de traduire selon la disposition : ici, AZERTY français.
 *
 *   appui sur une touche   -> scancode         (ex. 0x10)
 *   relâchement            -> scancode | 0x80  (ex. 0x90)
 *   touches "étendues"     -> préfixe 0xE0 puis scancode (flèches, AltGr...)
 *
 * (C'est le "jeu 1" de scancodes, que le contrôleur fournit par défaut.)
 */
#include <stdint.h>
#include "clavier.h"
#include "io.h"
#include "idt.h"
#include "pic.h"

/* ---------------------------------------------------------------------
 * File circulaire (ring buffer) entre l'interruption et le code normal.
 *
 * Règle d'or : un gestionnaire d'interruption doit être COURT. Il ne
 * dessine rien à l'écran (kmain est peut-être en train d'y écrire !) : il
 * dépose le caractère dans la file, et kmain l'affichera plus tard.
 *
 * Un seul producteur (l'interruption) écrit "tete", un seul consommateur
 * (kmain) écrit "queue" : sur un seul cœur, pas besoin de verrou.
 * --------------------------------------------------------------------- */
#define TAILLE_FILE 256
static volatile char file[TAILLE_FILE];
static volatile uint32_t tete = 0, queue = 0;

void entree_ajouter(char c) {
    uint32_t suivante = (tete + 1) % TAILLE_FILE;
    if (suivante == queue) return;   /* File pleine : on perd le caractère */
    file[tete] = c;
    tete = suivante;
}

bool entree_vide(void) {
    return queue == tete;
}

bool entree_lire(char *c) {
    if (queue == tete) return false;
    *c = file[queue];
    queue = (queue + 1) % TAILLE_FILE;
    return true;
}

/* ---------------------------------------------------------------------
 * Tables AZERTY (scancode -> caractère). 0 = pas de caractère.
 * La police du noyau ne contient que l'ASCII : é, è, ç, à, ù sont
 * remplacés par leur lettre sans accent, et ², °, £, µ, § sont ignorés.
 * --------------------------------------------------------------------- */
static const char azerty[128] = {
    [0x02] = '&', [0x03] = 'e', [0x04] = '"', [0x05] = '\'', [0x06] = '(',
    [0x07] = '-', [0x08] = 'e', [0x09] = '_', [0x0A] = 'c', [0x0B] = 'a',
    [0x0C] = ')', [0x0D] = '=', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'a', [0x11] = 'z', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '^', [0x1B] = '$', [0x1C] = '\n',
    [0x1E] = 'q', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = 'm',
    [0x28] = 'u', [0x2B] = '*',
    [0x2C] = 'w', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n', [0x32] = ',', [0x33] = ';', [0x34] = ':', [0x35] = '!',
    [0x37] = '*', [0x39] = ' ', [0x56] = '<',
};

static const char azerty_maj[128] = {
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
    [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
    [0x0D] = '+', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'A', [0x11] = 'Z', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1C] = '\n',
    [0x1E] = 'Q', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = 'M',
    [0x28] = '%',
    [0x2C] = 'W', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
    [0x31] = 'N', [0x32] = '?', [0x33] = '.', [0x34] = '/',
    [0x37] = '*', [0x39] = ' ', [0x56] = '>',
};

#define SC_MAJ_GAUCHE  0x2A
#define SC_MAJ_DROITE  0x36
#define SC_VERR_MAJ    0x3A
#define SC_ETENDU      0xE0

static bool maj_enfoncee = false, verr_maj = false, etendu = false;

static void sur_clavier(struct cadre_interruption *c) {
    (void)c;
    uint8_t sc = inb(0x60);   /* Lire le port 0x60 est OBLIGATOIRE, sinon plus d'IRQ */

    if (sc == SC_ETENDU) { etendu = true; return; }
    if (etendu) { etendu = false; return; }   /* Flèches, AltGr... : pas encore gérés */

    bool relache = sc & 0x80;
    uint8_t touche = sc & 0x7F;

    if (touche == SC_MAJ_GAUCHE || touche == SC_MAJ_DROITE) {
        maj_enfoncee = !relache;
        return;
    }
    if (relache) return;
    if (touche == SC_VERR_MAJ) { verr_maj = !verr_maj; return; }

    /* Verr. Maj n'agit que sur les lettres (comme sur un vrai PC). */
    char normal = azerty[touche];
    bool lettre = normal >= 'a' && normal <= 'z';
    bool majuscule = maj_enfoncee ^ (verr_maj && lettre);
    char car = majuscule ? azerty_maj[touche] : normal;
    if (car != 0) entree_ajouter(car);
}

void clavier_init(void) {
    while (inb(0x64) & 1) inb(0x60);   /* Vide les touches en attente du démarrage */
    irq_installer(1, sur_clavier);
    pic_demasquer(1);
}
