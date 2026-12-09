#pragma once
#include "limine.h"

/* Informations fournies par Limine au démarrage, conservées pour le shell.
 * (Elles vivent en mémoire "bootloader récupérable", qu'on ne réutilise pas.) */
extern struct limine_memmap_response *info_carte_memoire;
extern struct limine_bootloader_info_response *info_bootloader;
extern struct limine_framebuffer *info_framebuffer;
