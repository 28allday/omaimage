/* PSD rotates a Pattern Fill tile into a small pixel cache,
 * then repeats that cache using rounded local coordinates. Resampling
 * the infinite repeated pattern gives different seams and edge colours.
 * Colour and coverage use the same resampling, with straight RGBA values
 * rounded between passes. Mip reduction happens before building this cache. */
typedef struct {
  guint8 *pixels;
  int width, height;
  double source_width, source_height, scale;
  double cosine, sine, centre_x, centre_y, anchor_x, anchor_y;
} OmaPsdPatternRotation;

static double oma_psd_pattern_cubic(double distance)
{
  const double x=fabs(distance);
  if(x<1)return (1.25*x-2.25)*x*x+1;
  if(x<2)return ((-.75*x+3.75)*x-6)*x+3;
  return 0;
}

static guint8 oma_psd_pattern_round(double value)
{ return (guint8)floor(CLAMP(value,0,255)+.5); }

static gboolean
oma_psd_pattern_rotation_init(OmaPsdPatternRotation *cache,const guint8 *source,
                              int width,int height,double angle)
{
  if(!isfinite(angle))return FALSE;
  angle=remainder(angle,360);
  if(angle==0)return FALSE;
  const double radians=angle*G_PI/180,ca=cos(radians),sa=sin(radians);
  /* PSD builds the raster stamp at hundredths of a degree, truncating
   * toward zero, but places its repeats using the full descriptor angle.
   * Keep these transforms separate, including the stamp's quarter-turn pivot. */
  const double stamp_angle=trunc(angle*100)/100;
  const double stamp_radians=stamp_angle*G_PI/180;
  const double stamp_c=cos(stamp_radians),stamp_s=sin(stamp_radians);
  const double extent_x=width*fabs(stamp_c)+height*fabs(stamp_s);
  const double extent_y=width*fabs(stamp_s)+height*fabs(stamp_c);
  const int cw=(int)ceil(extent_x),ch=(int)ceil(extent_y);
  /* Rotate by whole quarters first so neither resampling pass divides by
   * a near-zero cosine. At a 45-degree tie choose the quarter toward zero,
   * retaining the sign of the residual angle on both sides of zero. */
  const int quarter_count=(int)ceil((fabs(stamp_angle)-45)/90);
  const int quarters=stamp_angle<0 ? -quarter_count : quarter_count;
  const int turn=(quarters%4+4)%4;
  const int rw=turn%2 ? height : width,rh=turn%2 ? width : height;
  const double residual=(stamp_angle-90*quarters)*G_PI/180;
  const double c=cos(residual),s=sin(residual),left=MIN(0,rh*s);
  guint8 *horizontal=g_try_malloc_n((gsize)cw*rh,4);
  guint8 *rotated=g_try_malloc_n((gsize)cw*ch,4);
  if(!horizontal || !rotated) {g_free(horizontal);g_free(rotated);return FALSE;}
  for(int y=0;y<rh;y++)for(int x=0;x<cw;x++) {
    /* The transformed start and span length use 8 fractional bits. Round
     * them independently: rounding both endpoints changes the length as
     * the start moves, producing two-level errors on high-contrast alpha. */
    const double start=s*(y+.5)-left,end=start+rw*c;
    const double first=floor(start*256+.5)/256,last=first+floor((end-start)*256+.5)/256;
    const double u=(x-first)*rw/(last-first),base=floor(u);
    /* The cubic phase table has 128 entries, selected by truncation. */
    const double fraction=floor((u-base)*128+1e-9)/128;
    double colour[4]={0,0,0,0};
    for(int dx=-1;dx<=2;dx++) {
      const int column=(int)CLAMP(base+dx,0,rw-1);
      int sx=column,sy=y;
      if(turn==1) {sx=width-1-y;sy=column;}
      else if(turn==2) {sx=width-1-column;sy=height-1-y;}
      else if(turn==3) {sx=y;sy=height-1-column;}
      const guint8 *pixel=source+((gsize)sy*width+sx)*4;
      const double weight=oma_psd_pattern_cubic(fraction-dx);
      for(int k=0;k<4;k++)colour[k]+=pixel[k]*weight;
    }
    for(int k=0;k<4;k++)horizontal[((gsize)y*cw+x)*4+k]=oma_psd_pattern_round(colour[k]);
  }
  for(int y=0;y<ch;y++)for(int x=0;x<cw;x++) {
    const double start=-s/c*(x+left+.5-(s<0 ? cw-extent_x : 0))-MIN(0,-rw*s);
    const double end=start+rh/c;
    const double first=floor(start*256+.5)/256,last=first+floor((end-start)*256+.5)/256;
    const double v=(y-first)*rh/(last-first);
    const double base=floor(v),fraction=floor((v-base)*128+1e-9)/128;
    double colour[4]={0,0,0,0};
    for(int dy=-1;dy<=2;dy++) {
      /* Clamp the intermediate row itself, before the horizontal lookup. */
      const int row=(int)CLAMP(base+dy,0,rh-1);
      const guint8 *pixel=horizontal+((gsize)row*cw+x)*4;
      const double weight=oma_psd_pattern_cubic(fraction-dy);
      for(int k=0;k<4;k++)colour[k]+=pixel[k]*weight;
    }
    guint8 *pixel=rotated+((gsize)y*cw+x)*4;
    for(int k=0;k<4;k++)pixel[k]=oma_psd_pattern_round(colour[k]);
  }
  g_free(horizontal);
  *cache=(OmaPsdPatternRotation){rotated,cw,ch,width,height,1,ca,sa,
      (width/2)*ca+(height/2)*sa,-(width/2)*sa+(height/2)*ca,
      floor((extent_x-width%2)/2+.5),floor((extent_y-height%2)/2+.5)};
  /* A quarter turn swaps the pixel-centred odd/even axes. PSD moves
   * the stamp pivot by one pixel on both axes when their parity differs. */
  if(fabs(stamp_angle)==90 && width%2!=height%2) {
    cache->anchor_x--;cache->anchor_y--;
  }
  return TRUE;
}

/* Pattern Fill uses the reference editor’s Automatic resize before rotating the cache.
 * The two axes share the filter footprint (the less reduced axis), but keep
 * their own sample positions. Each pass stores straight, rounded bytes. */
static guint8 *
oma_psd_pattern_resize(const guint8 *source,int width,int height,int nw,int nh)
{
  const double ratio=width==1 ? (double)nh/height : height==1 ? (double)nw/width :
      MAX((double)nw/width,(double)nh/height);
  const double blur=ratio<1 ? 1.05/ratio : 1.15;
  const double a=ratio<1 ? -1-1.6*(1-ratio) : -.625;
  guint8 *horizontal=g_try_malloc_n((gsize)nw*height,4);
  guint8 *out=g_try_malloc_n((gsize)nw*nh,4);
  if(!horizontal || !out) {g_free(horizontal);g_free(out);return NULL;}
  for(int axis=0;axis<2;axis++) {
    const int before=axis ? height : width,after=axis ? nh : nw;
    const int lines=axis ? nw : height;
    for(int j=0;j<after;j++) {
      const double u=floor(CLAMP((j+.5)*before/after-.5,0,before-1)*128+.5)/128;
      const int first=(int)ceil(u-2*blur),last=(int)floor(u+2*blur);
      double weights[32],sum=0;
      /* Mip reduction keeps the residual scale above one half. */
      if(last-first+1>32) {g_free(horizontal);g_free(out);return NULL;}
      for(int i=first;i<=last;i++) {
        const double x=fabs((u-i)/blur);
        double weight=x<1 ? ((a+2)*x-(a+3))*x*x+1 :
            x<2 ? ((a*x-5*a)*x+8*a)*x-4*a : 0;
        weights[i-first]=weight;sum+=weight;
      }
      /* Signed coefficients with 14 fractional bits truncate toward zero. Put the discarded
       * remainder into the largest coefficient so constant colours retain
       * unit gain. Floating coefficients differ at half-byte alpha values. */
      int fixed[32],total=0,largest=0;
      for(int i=first;i<=last;i++) {
        const int j=i-first;
        fixed[j]=(int)(weights[j]/sum*16384);total+=fixed[j];
        if(weights[j]>weights[largest])largest=j;
      }
      fixed[largest]+=16384-total;
      for(int line=0;line<lines;line++)for(int k=0;k<4;k++) {
        gint64 value=0;
        for(int i=first;i<=last;i++) {
          const int sample=CLAMP(i,0,before-1);
          const guint8 *pixel=axis ? horizontal+((gsize)sample*nw+line)*4 :
              source+((gsize)line*width+sample)*4;
          value+=(gint64)pixel[k]*fixed[i-first];
        }
        guint8 *pixel=axis ? out+((gsize)j*nw+line)*4 : horizontal+((gsize)line*nw+j)*4;
        pixel[k]=(guint8)(CLAMP(value+8192,0,255*16384)/16384);
      }
    }
  }
  g_free(horizontal);return out;
}

static gboolean
oma_psd_pattern_rotation_scaled(OmaPsdPatternRotation *cache,const guint8 *source,
                               int width,int height,double angle,double scale)
{
  if(scale==1)return oma_psd_pattern_rotation_init(cache,source,width,height,angle);
  if(!isfinite(scale) || scale<=0 || !isfinite(angle) || remainder(angle,360)==0)return FALSE;
  const double dw=floor(width*scale);
  const double dh=ceil((height/2)*scale)+ceil((height-height/2)*scale);
  /* Bound both intermediate buffers and the rotated cache before allocating. */
  if(dw<1 || dh<1 || dw+dh>8192 || dw*height>16777216)return FALSE;
  const int nw=(int)dw,nh=(int)dh;
  guint8 *small=oma_psd_pattern_resize(source,width,height,nw,nh);
  if(!small)return FALSE;
  gboolean ok=oma_psd_pattern_rotation_init(cache,small,nw,nh,angle);
  g_free(small);
  if(ok) {
    cache->source_width=width;cache->source_height=height;cache->scale=scale;
    /* Compose the centre translation, scale and rotation in that order. */
    cache->centre_x=fma(cache->cosine,(width/2)*scale,cache->sine*((height/2)*scale));
    cache->centre_y=fma(-cache->sine,(width/2)*scale,cache->cosine*((height/2)*scale));
    cache->anchor_x+=ceil((width/2)*scale)-nw/2;
    cache->anchor_y+=ceil((height/2)*scale)-nh/2;
  }
  return ok;
}

static double oma_psd_pattern_tile_origin(double coordinate,double period)
{
  /* Wrap negative coordinates into the positive tile interval before
   * locating the stamp. Adding the period is significant at the origin:
   * sub-ulp negative residues of quarter/diagonal rotations round to the
   * tile edge. floor(coordinate/period) alone selects a neighbouring tile
   * and leaves isolated high-contrast seams, even on exact quarter turns. */
  if(coordinate<0)return (floor((coordinate+period)/period)-1)*period;
  return floor(coordinate/period)*period;
}

static const guint8 *
oma_psd_pattern_rotation_pixel(const OmaPsdPatternRotation *cache,double x,double y,
                               double phase_x,double phase_y)
{
  const double ca=cache->cosine,sa=cache->sine,scale=cache->scale;
  /* Invert the complete scaled matrix before selecting the source repeat.
   * Dividing the rotation coefficients by scale is algebraically equivalent,
   * but changes boundary rounding. Select and sample in the same source space. */
  const double a=ca*scale,b=sa*scale,det=a*a+b*b;
  const double c=a/det,s=b/det;
  /* The inverse translation uses cofactors before division too. Apply it
   * before wrapping; combining it with a repeat offset changes half ties. */
  const double px=fma(-b,phase_y,a*phase_x)/det;
  const double py=fma(b,phase_x,a*phase_y)/det;
  const double u=fma(c,x,-s*y)-px,v=fma(s,x,c*y)-py;
  const double tx=oma_psd_pattern_tile_origin(u,cache->source_width);
  const double ty=oma_psd_pattern_tile_origin(v,cache->source_height);
  const double du=u-tx,dv=v-ty;
  /* Rotate about the original source centre, retaining the complete affine
   * translation before rounding. Moving the integral centre outside this
   * sum is algebraically equivalent but changes half-pixel boundary ties. */
  const double hx=floor(cache->source_width/2),hy=floor(cache->source_height/2);
  const double local_x=fma(ca*scale,du,sa*scale*dv)+(hx-cache->centre_x);
  const double local_y=fma(-sa*scale,du,ca*scale*dv)+(hy-cache->centre_y);
  /* Convert the rounded source-centred coordinate into a cache index. */
  const int ix=(int)CLAMP(floor(local_x+.5)+cache->anchor_x-hx,0,cache->width-1);
  const int iy=(int)CLAMP(floor(local_y+.5)+cache->anchor_y-hy,0,cache->height-1);
  return cache->pixels+((gsize)iy*cache->width+ix)*4;
}
