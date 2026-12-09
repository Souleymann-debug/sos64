/*
 * pic.c — Le PIC 8259 (Programmable Interrupt Controller).
 *
 * Les périphériques (timer, clavier, port série...) ne parlent pas
 * directement au CPU : ils lèvent une ligne "IRQ" sur le PIC, qui choisit
 * la plus prioritaire et l'envoie au CPU sous forme d'un numéro de vecteur.
 *
 * Un PC a DEUX PIC en cascade : le maître (IRQ 0-7) et l'esclave (IRQ 8-15),
 * branché sur l'IRQ 2 du maître.
 *
 * Problème historique : au démarrage, le maître envoie les IRQ 0-7 sur les
 * vecteurs 8 à 15... qui sont ceux des EXCEPTIONS du CPU (8 = double fault !).
 * Un simple tic du timer ressemblerait à un double fault. Il faut donc
 * "remapper" le PIC : IRQ 0-15 -> vecteurs 32-47.
 *
 * Le PIC 8259 date de 1976. Les machines modernes utilisent l'APIC (Local
 * APIC + I/O APIC), plus puissant (multi-cœurs). Mais le 8259 est bien plus
 * simple pour apprendre, et QEMU comme les vrais PC l'émulent toujours.
 */
#include "pic.h"
#include "io.h"
#include "pmm.h"
#include "vmm.h"
#include "kprintf.h"

#define PIC1_COMMANDE 0x20
#define PIC1_DONNEES  0x21
#define PIC2_COMMANDE 0xA0
#define PIC2_DONNEES  0xA1
#define PIC_EOI       0x20
#define VECTEUR_BASE  32

/* Écrire sur le port 0x80 (inutilisé) prend ~1 µs : une petite pause pour
 * laisser le temps aux vieux PIC de digérer chaque commande. */
static inline void attendre_io(void) { outb(0x80, 0); }

/*
 * PIÈGE : le PIC ne parle pas directement au CPU. Sur tout PC moderne, sa
 * sortie arrive sur l'entrée LINT0 du "Local APIC" (le contrôleur
 * d'interruptions intégré à chaque cœur), configurée en mode "ExtINT"
 * (= "demande le vecteur au vieux PIC"). Or le protocole Limine (base
 * revision 5+) MASQUE LINT0 au démarrage. Sans ce qui suit, le PIC aurait
 * beau envoyer des IRQ, rien n'arriverait au CPU.
 *
 * Le Local APIC se pilote par des registres "mappés en mémoire" (MMIO) :
 * une page physique (en général 0xFEE00000) où chaque adresse est un
 * registre. On la mappe SANS cache (PCD | PWT) : un registre matériel doit
 * être lu et écrit réellement, pas dans une copie en cache.
 */
#define MSR_APIC_BASE  0x1B
#define LAPIC_LVT_LINT0 0x350
#define LVT_EXTINT     (0x7 << 8)   /* Mode de livraison ExtINT ; bit 16 = 0 : démasqué */

static void lapic_relayer_pic(void) {
    uint32_t bas, haut;
    __asm__ volatile ("rdmsr" : "=a"(bas), "=d"(haut) : "c"(MSR_APIC_BASE));
    uint64_t base_phys = (((uint64_t)haut << 32) | bas) & ~0xFFFul;
    uint64_t base_virt = base_phys + hhdm;

    if (vmm_traduire(base_virt) == 0) {
        vmm_map(base_virt, base_phys, PTE_ECRITURE | PTE_NX | PTE_PCD | PTE_PWT);
    }
    volatile uint32_t *lint0 = (volatile uint32_t *)(base_virt + LAPIC_LVT_LINT0);
    *lint0 = LVT_EXTINT;
    kprintf("LAPIC a 0x%lx : LINT0 en mode ExtINT (relais du PIC 8259)\n", base_phys);
}

void pic_init(void) {
    lapic_relayer_pic();

    /* Séquence d'initialisation "ICW1 à ICW4", imposée par la puce. */
    outb(PIC1_COMMANDE, 0x11); attendre_io();  /* ICW1 : début d'init, ICW4 suivra   */
    outb(PIC2_COMMANDE, 0x11); attendre_io();
    outb(PIC1_DONNEES, VECTEUR_BASE); attendre_io();      /* ICW2 : maître -> 32-39 */
    outb(PIC2_DONNEES, VECTEUR_BASE + 8); attendre_io();  /* ICW2 : esclave -> 40-47 */
    outb(PIC1_DONNEES, 0x04); attendre_io();   /* ICW3 : un esclave sur l'IRQ 2 (bit 2) */
    outb(PIC2_DONNEES, 0x02); attendre_io();   /* ICW3 : l'esclave est branché sur 2    */
    outb(PIC1_DONNEES, 0x01); attendre_io();   /* ICW4 : mode 8086                      */
    outb(PIC2_DONNEES, 0x01); attendre_io();

    /* Tout masqué (bit à 1 = IRQ bloquée), sauf l'IRQ 2 qui relie l'esclave.
     * Chaque pilote démasquera ensuite son IRQ. */
    outb(PIC1_DONNEES, 0xFB);
    outb(PIC2_DONNEES, 0xFF);
}

void pic_demasquer(uint8_t irq) {
    uint16_t port = irq < 8 ? PIC1_DONNEES : PIC2_DONNEES;
    outb(port, inb(port) & ~(1 << (irq % 8)));
}

void pic_eoi(uint8_t irq) {
    if (irq >= 8) outb(PIC2_COMMANDE, PIC_EOI);   /* L'esclave, puis... */
    outb(PIC1_COMMANDE, PIC_EOI);                 /* ...toujours le maître */
}

/* Lit l'ISR ("In-Service Register") : quelles IRQ sont réellement en cours. */
static uint8_t lire_isr(uint16_t commande) {
    outb(commande, 0x0B);   /* OCW3 : "la prochaine lecture renverra l'ISR" */
    return inb(commande);
}

bool pic_irq_fantome(uint8_t irq) {
    if (irq == 7 && !(lire_isr(PIC1_COMMANDE) & 0x80)) return true;
    if (irq == 15 && !(lire_isr(PIC2_COMMANDE) & 0x80)) {
        outb(PIC1_COMMANDE, PIC_EOI);   /* Le maître, lui, a bien reçu l'IRQ 2 */
        return true;
    }
    return false;
}
