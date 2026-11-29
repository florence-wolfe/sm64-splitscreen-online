/* Debug text output through the IS-Viewer 64 port, which Ares prints to the terminal it was started
 * from and the SummerCart64 can forward over USB. */
#pragma once

/* Supports %u, %d, %x (unsigned hex) and %s. Lines longer than 128 bytes are cut off. */
void isv_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
