#pragma once
#include <stdbool.h>

/* Port série COM1 : notre "console de debug". QEMU le redirige vers le terminal. */
bool serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);

/* Active la réception : chaque caractère reçu lève l'IRQ 4 et va dans la file d'entrée. */
void serial_activer_reception(void);
