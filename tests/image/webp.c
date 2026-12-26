/* What libwebp makes of a WebP, as eight bit RGBA: the first picture, if it moves. */
#include <webp/decode.h>
#include <webp/demux.h>
#include <stdio.h>
#include <stdlib.h>
int main(int n,char**v){ static uint8_t s[1<<20]; FILE*f=fopen(v[n-1],"rb"); size_t z=fread(s,1,sizeof s,f); int w,h; WebPBitstreamFeatures b; if(WebPGetFeatures(s,z,&b)!=VP8_STATUS_OK) return 1;
 if(b.has_animation){ WebPAnimDecoderOptions o; WebPAnimDecoderOptionsInit(&o); WebPData d={s,z}; WebPAnimDecoder*a=WebPAnimDecoderNew(&d,&o); uint8_t*p; int t; if(!a||!WebPAnimDecoderGetNext(a,&p,&t)) return 1; w=b.width; h=b.height; fwrite(p,4,(size_t)w*h,stdout); }
 else { uint8_t*p=WebPDecodeRGBA(s,z,&w,&h); if(!p) return 1; fwrite(p,4,(size_t)w*h,stdout); } fprintf(stderr,"%dx%d",w,h); return 0; }
