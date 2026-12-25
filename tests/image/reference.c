/* What libpng makes of a PNG, as eight bit RGBA with nothing done about gamma. */
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
int main(int n,char**v){ FILE*f=fopen(v[1],"rb"); png_structp p=png_create_read_struct(PNG_LIBPNG_VER_STRING,0,0,0); png_infop i=png_create_info_struct(p);
 if(setjmp(png_jmpbuf(p))){ return 1; } png_init_io(p,f); png_read_info(p,i); png_set_expand(p); png_set_scale_16(p); png_set_gray_to_rgb(p); png_set_add_alpha(p,255,PNG_FILLER_AFTER); png_set_interlace_handling(p); png_read_update_info(p,i);
 unsigned w=png_get_image_width(p,i),h=png_get_image_height(p,i); size_t s=png_get_rowbytes(p,i); png_bytep d=malloc(s*h),*r=malloc(h*sizeof*r); for(unsigned y=0;y<h;y++)r[y]=d+y*s; png_read_image(p,r); png_read_end(p,0); fwrite(d,1,s*h,stdout); fprintf(stderr,"%ux%u",w,h); return 0; }
