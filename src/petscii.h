#ifndef PETSCII_H
#define PETSCII_H

#define PET_COLS 40
#define PET_ROWS 25
#define PET_CELLS (PET_COLS * PET_ROWS)

/* PETSCII bytes and C64 palette indices (bit 4 = reverse video). */
typedef struct {
  unsigned char text[PET_CELLS], attr[PET_CELLS];
  int x, y, ink, reverse, lower, wrap;
} pet_screen;

void pet_reset(pet_screen *s);
void pet_write(pet_screen *s, const unsigned char *data, int len);

#endif
