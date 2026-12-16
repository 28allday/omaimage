

gboolean
oma_text_point_read (const char *value, OmaTextPointOrigin *origin)
{
  if (!value || strlen(value)>192) return FALSE;
  OmaTextPointOrigin result={0};
  if (g_str_has_prefix(value,"point2:") || g_str_has_prefix(value,"frame2:") || g_str_has_prefix(value,"affine2:")) {
    result.absolute=TRUE;const char *next=value+(value[0]=='a'?8:7);char *end=NULL;
    result.x=g_ascii_strtod(next,&end);
    if(end==next || *end!=',')return FALSE;
    next=end+1;result.y=g_ascii_strtod(next,&end);
    if(end==next || *end!=',')return FALSE;
    next=end+1;gint64 x=g_ascii_strtoll(next,&end,10);
    if(end==next || *end!=',')return FALSE;
    next=end+1;gint64 y=g_ascii_strtoll(next,&end,10);
    if(end==next || *end || x < -1000000 || x > 1000000 ||
       y < -1000000 || y > 1000000)return FALSE;
    result.base_x=x;result.base_y=y;
  }else if(g_str_has_prefix(value,"point:")) {
    const char *next=value+6;char *end=NULL;
    gint64 x=g_ascii_strtoll(next,&end,10);
    if(end==next || *end!=',')return FALSE;
    next=end+1;gint64 y=g_ascii_strtoll(next,&end,10);
    if(end==next || *end || x < -100000 || x > 100000 ||
       y < -100000 || y > 100000)return FALSE;
    result.x=x;result.y=y;
  }else return FALSE;
  if(!isfinite(result.x) || !isfinite(result.y) ||
     fabs(result.x)>1000000 || fabs(result.y)>1000000)return FALSE;
  *origin=result;return TRUE;
}

gchar *
oma_text_point_write (double x,double y,int base_x,int base_y)
{
  char a[G_ASCII_DTOSTR_BUF_SIZE],b[G_ASCII_DTOSTR_BUF_SIZE];
  return g_strdup_printf("point2:%s,%s,%d,%d",
      g_ascii_dtostr(a,sizeof(a),x),g_ascii_dtostr(b,sizeof(b),y),base_x,base_y);
}

gboolean
oma_text_point_target (const OmaTextPointOrigin *origin,int x,int y,double *tx,double *ty)
{
  *tx=origin->x+(origin->absolute?(double)x-origin->base_x:x);
  *ty=origin->y+(origin->absolute?(double)y-origin->base_y:y);
  return isfinite(*tx) && isfinite(*ty) && fabs(*tx)<=1000000 && fabs(*ty)<=1000000;
}

void
oma_text_point_metrics (PangoLayout *layout,double xscale,double *x,double *y)
{
  PangoRectangle logical;pango_layout_get_extents(layout,NULL,&logical);
  const PangoAlignment alignment=pango_layout_get_alignment(layout);
  *x=alignment==PANGO_ALIGN_RIGHT?logical.width*xscale/PANGO_SCALE:
      alignment==PANGO_ALIGN_CENTER?logical.width*xscale/(2.*PANGO_SCALE):0;
  *y=pango_layout_get_baseline(layout)/(double)PANGO_SCALE+oma_text_leading_offset(layout,0);
}

void
oma_text_point_setup (PangoLayout *layout,const char *value,double xscale)
{
  g_object_set_data(G_OBJECT(layout),"oma-text-point-phase",NULL);
  OmaTextPointOrigin origin;double x,y;
  if(!oma_text_point_read(value,&origin))return;
  oma_text_point_metrics(layout,xscale,&x,&y);
  if(!isfinite(x) || !isfinite(y))return;
  double *phase=g_new(double,2);
  /* Reduce each term first: subtracting a whole line width would discard
   * the low bits of a small fractional source coordinate. */
  phase[0]=(origin.x-floor(origin.x))-(x-floor(x));
  phase[1]=(origin.y-floor(origin.y))-(y-floor(y));
  if(phase[0]<0)phase[0]+=1;
  if(phase[1]<0)phase[1]+=1;
  g_object_set_data_full(G_OBJECT(layout),"oma-text-point-phase",phase,g_free);
}

/* Type anchored at its text origin (PSD path and vertical type): the
 * phase is the origin's own fraction. */
void
oma_text_point_setup_origin (PangoLayout *layout,const char *value)
{
  g_object_set_data(G_OBJECT(layout),"oma-text-point-phase",NULL);
  OmaTextPointOrigin origin;
  if(!oma_text_point_read(value,&origin))return;
  double *phase=g_new(double,2);
  phase[0]=origin.x-floor(origin.x);phase[1]=origin.y-floor(origin.y);
  g_object_set_data_full(G_OBJECT(layout),"oma-text-point-phase",phase,g_free);
}

void
oma_text_point_phase (PangoLayout *layout,double *x,double *y)
{
  const double *phase=g_object_get_data(G_OBJECT(layout),"oma-text-point-phase");
  if(x)*x=phase?phase[0]:0;
  if(y)*y=phase?phase[1]:0;
}

void
oma_text_point_extents (PangoLayout *layout,PangoRectangle *rect)
{
  double x,y;oma_text_point_phase(layout,&x,&y);
  if(!x && !y)return;
  const double left=floor(rect->x+x),top=floor(rect->y+y);
  const double width=ceil(rect->x+(double)rect->width+x)-left;
  const double height=ceil(rect->y+(double)rect->height+y)-top;
  if(left<G_MININT || left>G_MAXINT || top<G_MININT || top>G_MAXINT ||
     width<0 || width>G_MAXINT || height<0 || height>G_MAXINT)return;
  rect->width=width;rect->height=height;
  rect->x=left;rect->y=top;
}

gchar *
oma_text_affine_write (double x,double y,int base_x,int base_y)
{
  gchar *point=oma_text_point_write(x,y,base_x,base_y);
  gchar *affine=g_strconcat("affine2:",point+7,NULL);g_free(point);return affine;
}

gboolean
oma_text_affine_origin (const char *value,OmaTextPointOrigin *origin)
{
  return value && g_str_has_prefix(value,"affine2:") && oma_text_point_read(value,origin);
}

gboolean
oma_text_affine_matrix (const cairo_matrix_t *m)
{
  return isfinite(m->xx) && isfinite(m->xy) && isfinite(m->yx) && isfinite(m->yy) &&
      fabs(m->xx)<=10000 && fabs(m->xy)<=10000 && fabs(m->yx)<=10000 && fabs(m->yy)<=10000 &&
      m->xx*m->yy-m->xy*m->yx!=0;
}

gboolean
oma_text_affine_layout (PangoLayout *layout,const char *value,gboolean fixed,
                        const cairo_matrix_t *matrix,int *x,int *y,int *width,int *height)
{
  OmaTextPointOrigin origin;
  if(!oma_text_affine_origin(value,&origin) || !oma_text_affine_matrix(matrix) ||
     *width<1 || *height<1)return FALSE;
  double ax=0,ay=0;
  if(!fixed)oma_text_point_metrics(layout,1,&ax,&ay);
  cairo_matrix_transform_distance(matrix,&ax,&ay);
  double phase[2]={(origin.x-floor(origin.x))-(ax-floor(ax)),
                   (origin.y-floor(origin.y))-(ay-floor(ay))};
  for(int i=0;i<2;i++)if(phase[i]<0)phase[i]+=1;
  double left=G_MAXDOUBLE,top=G_MAXDOUBLE,right=-G_MAXDOUBLE,bottom=-G_MAXDOUBLE;
  for(int i=0;i<4;i++) {
    double px=-(double)*x+(i&1?*width:0),py=-(double)*y+(i&2?*height:0);
    cairo_matrix_transform_distance(matrix,&px,&py);px+=phase[0];py+=phase[1];
    left=MIN(left,px);right=MAX(right,px);top=MIN(top,py);bottom=MAX(bottom,py);
  }
  left=floor(left);top=floor(top);right=ceil(right);bottom=ceil(bottom);
  const double w=right-left,h=bottom-top;
  if(!isfinite(left) || !isfinite(top) || !isfinite(w) || !isfinite(h) ||
     fabs(left)>1000000 || fabs(top)>1000000 || w<1 || h<1 ||
     w>100000 || h>100000 || w*h>64u*1024u*1024u)return FALSE;
  double *saved=g_new(double,2);memcpy(saved,phase,sizeof phase);
  g_object_set_data_full(G_OBJECT(layout),"oma-text-point-phase",saved,g_free);
  *x=-(int)left;*y=-(int)top;*width=w;*height=h;return TRUE;
}
