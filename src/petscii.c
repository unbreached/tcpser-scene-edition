/* Passive preview of the BBS data stream. No terminal escape evaluation. */
#include <string.h>
#include "petscii.h"

static void clear(pet_screen *s) {
  memset(s->text, ' ', PET_CELLS);
  memset(s->attr, s->ink, PET_CELLS);
  s->x = s->y = s->wrap = s->reverse = 0;
}

void pet_reset(pet_screen *s) {
  s->ink = 14;
  s->lower = 0;
  clear(s);
}

static void down(pet_screen *s) {
  if(s->y < PET_ROWS - 1) { s->y++; return; }
  int top = PET_CELLS - PET_COLS;
  memmove(s->text, s->text + PET_COLS, top);
  memmove(s->attr, s->attr + PET_COLS, top);
  memset(s->text + top, ' ', PET_COLS);
  memset(s->attr + top, s->ink, PET_COLS);
}

static void left(pet_screen *s) {
  if(s->wrap) s->wrap = 0;
  else if(s->x) s->x--;
  else if(s->y) { s->y--; s->x = PET_COLS - 1; }
}

static void shift(pet_screen *s, int insert) {
  if(!insert) left(s);
  int pos = s->y * PET_COLS + s->x;
  int n = PET_COLS - 1 - s->x;
  memmove(s->text + pos + insert, s->text + pos + !insert, n);
  memmove(s->attr + pos + insert, s->attr + pos + !insert, n);
  if(!insert) pos += n;
  s->text[pos] = ' ';
  s->attr[pos] = s->ink;
}

void pet_write(pet_screen *s, const unsigned char *data, int len) {
  static const unsigned char colors[] = {
    0x90,0x05,0x1c,0x9f,0x9c,0x1e,0x1f,0x9e,
    0x81,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b
  };
  for(int i = 0; i < len; i++) {
    unsigned char ch = data[i];
    if((ch >= 0x20 && ch < 0x80) || ch >= 0xa0) {
      /* Delay wrapping so a full last row remains visible until more text. */
      if(s->wrap) { down(s); s->x = s->wrap = 0; }
      int pos = s->y * PET_COLS + s->x;
      s->text[pos] = ch;
      s->attr[pos] = s->ink | s->reverse;
      if(s->x == PET_COLS - 1) s->wrap = 1;
      else s->x++;
      continue;
    }
    switch(ch) {
      case 0x93: clear(s); break;
      case 0x13: s->x = s->y = s->wrap = 0; break;
      case 0x0d: case 0x8d: s->x = s->wrap = s->reverse = 0; down(s); break;
      case 0x11: s->wrap = 0; down(s); break;
      case 0x91: s->wrap = 0; if(s->y) s->y--; break;
      case 0x9d: left(s); break;
      case 0x1d:
        if(s->wrap || ++s->x == PET_COLS) { s->x = s->wrap = 0; down(s); }
        break;
      case 0x14: shift(s, 0); break;
      case 0x94: shift(s, 1); break;
      case 0x0e: s->lower = 1; break;
      case 0x8e: s->lower = 0; break;
      case 0x12: s->reverse = 16; break;
      case 0x92: s->reverse = 0; break;
      default:
        for(int j = 0; j < 16; j++) if(ch == colors[j]) { s->ink = j; break; }
    }
  }
}
