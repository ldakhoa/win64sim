// SPDX-License-Identifier: GPL-3.0-or-later
// Both providers use the same public name with different implementations.
#ifdef SECOND
int second(void) { return 5; }
int value(void) { return 64; }
#else
int first(void) { return 2; }
int value(void) { return 45; }
#endif
