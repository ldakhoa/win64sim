// SPDX-License-Identifier: GPL-3.0-or-later
extern int first(void);
extern int second(void);
int both(void) { return first() + second(); }
// pack.py converts this terminal to a two-level re-export after linking.
int value(void) { return -1; }
