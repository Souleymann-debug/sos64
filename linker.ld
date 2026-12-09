/*
 * linker.ld — Script de l'éditeur de liens.
 *
 * Il décide OÙ chaque morceau du noyau vivra en mémoire virtuelle, et avec
 * quelles permissions. Limine lit ensuite les en-têtes "PHDRS" de l'ELF
 * pour mapper chaque segment avec les bons droits (lecture/écriture/exécution).
 */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(kmain)

/* Un segment par type de permissions. FLAGS : 4 = lecture, 2 = écriture, 1 = exécution. */
PHDRS
{
    limine_requests PT_LOAD FLAGS(0x06); /* R W  : Limine y écrit ses réponses */
    text            PT_LOAD FLAGS(0x05); /* R X  : le code */
    rodata          PT_LOAD FLAGS(0x04); /* R    : constantes, chaînes */
    data            PT_LOAD FLAGS(0x06); /* R W  : variables globales */
}

SECTIONS
{
    /* Les 2 derniers Gio de l'espace d'adresses 64 bits ("higher half").
     * Le protocole Limine l'exige, et c'est ce qui permet -mcmodel=kernel :
     * toutes les adresses du noyau tiennent dans un entier signé de 32 bits,
     * ce qui donne un code plus compact. */
    . = 0xffffffff80000000;

    .limine_requests : {
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
    } :limine_requests

    /* Chaque segment commence sur une nouvelle page (4 Kio), sinon on ne
     * pourrait pas leur donner des permissions différentes. */
    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .text : {
        *(.text .text.*)
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .rodata : {
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    .data : {
        *(.data .data.*)
    } :data

    /* .bss (variables globales initialisées à zéro) EN DERNIER dans :data,
     * sinon tous ces zéros seraient écrits dans le fichier. Limine se charge
     * de mettre cette zone à zéro au chargement. */
    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /* Sections inutiles pour nous (infos de déroulement de pile C++, notes). */
    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
    }
}
