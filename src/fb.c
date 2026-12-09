/*
 * fb.c — Console texte minimale sur le framebuffer.
 *
 * Un framebuffer, c'est juste une zone de mémoire où chaque pixel de
 * l'écran est un entier (ici 32 bits). Écrire à la bonne adresse = allumer
 * le pixel. Il n'y a PAS de "mode texte" en UEFI : pour afficher une
 * lettre, on la dessine nous-mêmes à partir d'une police bitmap.
 *
 * Limitation volontaire : on ne gère que les framebuffers 32 bits/pixel
 * (le cas de QEMU et de presque toutes les machines UEFI modernes).
 */
#include <stddef.h>
#include "fb.h"
#include "font8x8.h"
#include "string.h"

#define ECHELLE 2                    /* Police 8x8 agrandie x2 -> 16x16, plus lisible. */
#define LARGEUR_CAR (8 * ECHELLE)
#define HAUTEUR_CAR (8 * ECHELLE)

static struct limine_framebuffer *ecran = NULL;
static size_t colonne = 0, ligne = 0;   /* Position du curseur, en caractères. */
static size_t nb_colonnes = 0, nb_lignes = 0;
static uint32_t couleur_texte = 0, couleur_fond = 0;

/* Convertit une couleur RGB 8 bits en pixel, selon le format annoncé par Limine.
 * On ne suppose PAS que l'ordre est RGB ou BGR : Limine nous donne les
 * décalages (shift) de chaque composante, on s'en sert. */
static uint32_t pixel(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)r << ecran->red_mask_shift)
         | ((uint32_t)g << ecran->green_mask_shift)
         | ((uint32_t)b << ecran->blue_mask_shift);
}

static inline void mettre_pixel(size_t x, size_t y, uint32_t couleur) {
    /* pitch = nombre d'OCTETS par ligne (peut être > largeur * 4 !). */
    volatile uint32_t *p = (volatile uint32_t *)((uint8_t *)ecran->address + y * ecran->pitch);
    p[x] = couleur;
}

static void dessiner_car(char c, size_t col, size_t lig) {
    const unsigned char *glyphe = font8x8_basic[(unsigned char)c & 0x7F];
    size_t x0 = col * LARGEUR_CAR, y0 = lig * HAUTEUR_CAR;
    for (size_t gy = 0; gy < 8; gy++) {
        for (size_t gx = 0; gx < 8; gx++) {
            /* Bit de poids faible = pixel le plus à gauche dans cette police. */
            uint32_t coul = (glyphe[gy] >> gx) & 1 ? couleur_texte : couleur_fond;
            for (size_t dy = 0; dy < ECHELLE; dy++)
                for (size_t dx = 0; dx < ECHELLE; dx++)
                    mettre_pixel(x0 + gx * ECHELLE + dx, y0 + gy * ECHELLE + dy, coul);
        }
    }
}

/* Fait remonter tout l'écran d'une ligne de texte. */
static void defiler(void) {
    uint8_t *base = (uint8_t *)ecran->address;
    size_t octets_par_ligne_texte = ecran->pitch * HAUTEUR_CAR;
    memmove(base, base + octets_par_ligne_texte, octets_par_ligne_texte * (nb_lignes - 1));
    for (size_t c = 0; c < nb_colonnes; c++) dessiner_car(' ', c, nb_lignes - 1);
}

void fb_set_couleur(uint8_t r, uint8_t g, uint8_t b) {
    if (ecran) couleur_texte = pixel(r, g, b);
}

void fb_init(struct limine_framebuffer *fb) {
    if (fb->memory_model != LIMINE_FRAMEBUFFER_RGB || fb->bpp != 32) {
        return; /* Format non géré : on reste silencieux, le port série prend le relais. */
    }
    ecran = fb;
    nb_colonnes = fb->width / LARGEUR_CAR;
    nb_lignes = fb->height / HAUTEUR_CAR;
    couleur_fond = pixel(0x10, 0x10, 0x30);   /* Bleu nuit. */
    couleur_texte = pixel(0xE0, 0xE0, 0xE0);  /* Gris clair. */
    for (size_t y = 0; y < fb->height; y++)
        for (size_t x = 0; x < fb->width; x++)
            mettre_pixel(x, y, couleur_fond);
}

void fb_putc(char c) {
    if (!ecran) return;
    if (c == '\n') {
        colonne = 0;
        ligne++;
    } else if (c == '\b') {
        /* Retour arrière : on recule d'une case et on l'efface. */
        if (colonne > 0) colonne--;
        else if (ligne > 0) { ligne--; colonne = nb_colonnes - 1; }
        dessiner_car(' ', colonne, ligne);
    } else {
        dessiner_car(c, colonne, ligne);
        if (++colonne >= nb_colonnes) { colonne = 0; ligne++; }
    }
    if (ligne >= nb_lignes) {
        defiler();
        ligne = nb_lignes - 1;
    }
}

void fb_effacer(void) {
    if (!ecran) return;
    for (size_t y = 0; y < ecran->height; y++)
        for (size_t x = 0; x < ecran->width; x++)
            mettre_pixel(x, y, couleur_fond);
    colonne = 0;
    ligne = 0;
}
