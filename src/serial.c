/*
 * serial.c — Pilote minimal du port série COM1 (UART 16550).
 *
 * Pourquoi le port série en premier ? Parce que c'est le moyen le plus
 * simple et le plus robuste d'afficher du texte : quelques OUT suffisent.
 * QEMU (option -serial stdio) recopie tout ce qu'on y écrit dans le
 * terminal. Quand le framebuffer plantera (et ça arrivera), le port série
 * sera toujours là pour te dire pourquoi.
 */
#include "serial.h"
#include "io.h"
#include "idt.h"
#include "pic.h"
#include "clavier.h"

#define COM1 0x3F8   /* Adresse de base de COM1 dans l'espace des ports. */

/* Registres de l'UART, relatifs à COM1. */
#define REG_DONNEES   0  /* Octet à envoyer / reçu (ou diviseur bas si DLAB=1) */
#define REG_IER       1  /* Activation des interruptions (ou diviseur haut si DLAB=1) */
#define REG_FCR       2  /* Contrôle des FIFO */
#define REG_LCR       3  /* Format de ligne ; le bit 7 = DLAB */
#define REG_MCR       4  /* Contrôle du modem */
#define REG_LSR       5  /* État de la ligne ; bit 5 = "prêt à émettre" */

static bool serial_ok = false;

bool serial_init(void) {
    outb(COM1 + REG_IER, 0x00);   /* Pas d'interruptions : on fait du "polling". */
    outb(COM1 + REG_LCR, 0x80);   /* DLAB=1 pour régler la vitesse. */
    outb(COM1 + REG_DONNEES, 0x03); /* Diviseur = 3 -> 115200 / 3 = 38400 bauds. */
    outb(COM1 + REG_IER, 0x00);   /* Octet haut du diviseur. */
    outb(COM1 + REG_LCR, 0x03);   /* DLAB=0, 8 bits, pas de parité, 1 bit de stop (8N1). */
    outb(COM1 + REG_FCR, 0xC7);   /* FIFO activées et vidées, seuil 14 octets. */
    outb(COM1 + REG_MCR, 0x0B);   /* DTR + RTS + OUT2. */

    /* Auto-test : on passe en mode "boucle locale" et on vérifie qu'on relit
     * bien ce qu'on envoie. Si non, la puce est absente ou défectueuse. */
    outb(COM1 + REG_MCR, 0x1E);
    outb(COM1 + REG_DONNEES, 0xAE);
    if (inb(COM1 + REG_DONNEES) != 0xAE) {
        return false;
    }
    outb(COM1 + REG_MCR, 0x0F);   /* Retour au mode normal. */
    serial_ok = true;
    return true;
}

static void envoyer_octet(uint8_t octet) {
    while ((inb(COM1 + REG_LSR) & 0x20) == 0) { /* Attente active : tampon d'émission vide ? */
    }
    outb(COM1 + REG_DONNEES, octet);
}

void serial_putc(char c) {
    if (!serial_ok) return;
    if (c == '\n') {
        envoyer_octet('\r');                     /* Les terminaux attendent \r\n. */
    } else if (c == '\b') {
        /* Un terminal recule le curseur sur \b mais n'efface rien :
         * on recule, on écrit un espace par-dessus, puis on recule encore. */
        envoyer_octet('\b');
        envoyer_octet(' ');
    }
    envoyer_octet((uint8_t)c);
}

void serial_puts(const char *s) {
    while (*s) serial_putc(*s++);
}

/* IRQ 4 : un caractère est arrivé sur COM1 (tapé dans le terminal). */
static void sur_reception(struct cadre_interruption *c) {
    (void)c;
    while (inb(COM1 + REG_LSR) & 0x01) {           /* Bit 0 : donnée disponible */
        char car = (char)inb(COM1 + REG_DONNEES);
        if (car == '\r') car = '\n';               /* Entrée envoie \r */
        if (car == 0x7F) car = '\b';                /* Retour arrière envoie DEL */
        entree_ajouter(car);
    }
}

void serial_activer_reception(void) {
    if (!serial_ok) return;
    irq_installer(4, sur_reception);
    outb(COM1 + REG_IER, 0x01);   /* Interruption "donnée reçue" ; OUT2 (MCR) déjà actif */
    pic_demasquer(4);
}
