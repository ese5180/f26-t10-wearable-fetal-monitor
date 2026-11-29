#include "doppler_decode.h"
static int digit(unsigned v)
{
 static const uint8_t map[] = {0xfa,0x0a,0xbc,0x9e,0x4e,0xd6,0xf6,0x8a,0xfe,0xde};
 v &= 0xfe;
 if (!v) return -2; /* blank */
 for (int i=0;i<10;i++) if (v==map[i]) return i;
 return -1;
}
bool doppler_feed(struct doppler_decoder *d, bool gap, unsigned bit, uint8_t *bpm)
{
 if (gap) { d->bits=0; d->word=0; d->next=9; }
 if (!d->next) return false;
 d->word=(d->word<<1)|(bit&1);
 if (++d->bits != 13) return false;
 unsigned w=d->word, a=(w>>4)&63, n=w&15;
 d->bits=0; d->word=0;
 if ((w>>10)!=5 || a!=d->next) { d->next=0; return false; }
 d->ram[a-9]=((n&1)<<3)|((n&2)<<1)|((n&4)>>1)|((n&8)>>3);
 if (++d->next!=24) return false;
 d->next=0;
 unsigned value=0; bool seen=false, valid=true;
 for (int i=4;i>=0;i-=2) {
  int x=digit(d->ram[i]|(d->ram[i+1]<<4));
  if (x==-2 && !seen) continue;
  if (x<0) { valid=false; break; }
  seen=true; value=value*10+x;
 }
 *bpm=valid && seen && value<=255 ? value : 0;
 return true;
}
