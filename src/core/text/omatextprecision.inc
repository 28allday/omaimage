/* Pango stores positions in 1/1024 pixels. Preserve its shaping and tracking,
 * but recover design-unit precision for the final quarter-pixel sampler. */
GArray *
oma_text_precise_advances (PangoLayout *layout, PangoLayoutRun *run)
{
  const gboolean rounded=pango_context_get_round_glyph_positions(pango_layout_get_context(layout));
  const char *text=pango_layout_get_text(layout);
  const gsize length=strlen(text);
  if (!run->item->analysis.font || run->item->analysis.level%2 ||
      run->glyphs->num_glyphs>MAX_GLYPHS || length>4u*1024u*1024u) return NULL;
  for(GSList *a=run->item->analysis.extra_attrs;a;a=a->next) {
    PangoAttribute *attr=a->data;
    /* Presets serialize the default as font_features="". It changes no
     * shaping and must not change the precision of otherwise identical text. */
    if(attr->klass->type==PANGO_ATTR_FONT_FEATURES &&
        ((PangoAttrFontFeatures*)attr)->features[0])return NULL;
  }
  PangoFont *font=run->item->analysis.font;
  /* Character scale (a diagonal face matrix) widens every design advance.
   * Pattern features (kerning off) would need the same shaping features. */
  double xscale=1;
  if(PANGO_IS_FC_FONT(font)) {
    FcPattern *pattern=pango_fc_font_get_pattern(PANGO_FC_FONT(font));
    FcMatrix *matrix=NULL;FcChar8 *pattern_features=NULL;
    if(FcPatternGetMatrix(pattern,FC_MATRIX,0,&matrix)==FcResultMatch && matrix) {
      if(matrix->xy!=0 || matrix->yx!=0 || !(matrix->xx>0))return NULL;
      xscale=matrix->xx;
    }
    if(FcPatternGetString(pattern,FC_FONT_FEATURES,0,&pattern_features)==FcResultMatch &&
       pattern_features && *pattern_features)return NULL;
  }
  hb_font_t *source=pango_font_get_hb_font(font);
  hb_face_t *face=hb_font_get_face(source);
  const unsigned upem=hb_face_get_upem(face);
  if (!upem || upem>65536)return NULL;
  PangoFontDescription *desc=pango_font_describe_with_absolute_size(font);
  const double size=pango_font_description_get_size(desc)/(double)PANGO_SCALE;
  pango_font_description_free(desc);
  if(!isfinite(size) || size<=0 || size>8192)return NULL;
  hb_font_t *precise=hb_font_create(face);hb_ot_font_set_funcs(precise);
  hb_font_set_scale(precise,upem*1024,upem*1024);
  hb_buffer_t *buffer=hb_buffer_create();
  hb_buffer_add_utf8(buffer,text,length,run->item->offset,run->item->length);
  hb_buffer_guess_segment_properties(buffer);
  double tracking=0,tracking_error=0;
  for(GSList *a=run->item->analysis.extra_attrs;a;a=a->next) {
    PangoAttribute *attr=a->data;
    if(attr->klass->type==PANGO_ATTR_LETTER_SPACING)tracking=((PangoAttrInt*)attr)->value/(double)PANGO_SCALE;
  }
  const double encoded=round(tracking/size*1000.)*size/1000.;
  if(!rounded && fabs(encoded-tracking)<=.5/PANGO_SCALE)tracking_error=encoded-tracking;
  hb_feature_t features[]={{HB_TAG('l','i','g','a'),tracking==0,0,HB_FEATURE_GLOBAL_END},
                           {HB_TAG('c','l','i','g'),tracking==0,0,HB_FEATURE_GLOBAL_END}};
  hb_shape(precise,buffer,features,G_N_ELEMENTS(features));
  unsigned count=0;hb_glyph_info_t *infos=hb_buffer_get_glyph_infos(buffer,&count);
  hb_glyph_position_t *positions=hb_buffer_get_glyph_positions(buffer,NULL);
  PangoGlyphString *raw=pango_glyph_string_new();
  pango_shape_with_flags(text+run->item->offset,run->item->length,text,length,
      &run->item->analysis,raw,rounded?PANGO_SHAPE_ROUND_POSITIONS:PANGO_SHAPE_NONE);
  GArray *advances=NULL;
  if(count==(unsigned)run->glyphs->num_glyphs && count==(unsigned)raw->num_glyphs) {
    advances=g_array_sized_new(FALSE,FALSE,sizeof(double),count);
    for(unsigned i=0;i<count;i++) {
      /* Wrapping replaces a trailing space with an empty glyph. Keep that
       * suppressed advance without discarding precision for the whole line. */
      const gboolean empty=run->glyphs->glyphs[i].glyph==PANGO_GLYPH_EMPTY &&
          run->glyphs->glyphs[i].geometry.width==0 && infos[i].cluster<length &&
          g_unichar_isspace(g_utf8_get_char(text+infos[i].cluster));
      if((infos[i].codepoint!=run->glyphs->glyphs[i].glyph && !empty) || infos[i].codepoint!=raw->glyphs[i].glyph) {
        g_clear_pointer(&advances,g_array_unref);break;
      }
      double exact=positions[i].x_advance*size*xscale/(upem*1024.);
      if(rounded)exact=nearbyint(exact);
      double width=run->glyphs->glyphs[i].geometry.width/(double)PANGO_SCALE+
          exact-raw->glyphs[i].geometry.width/(double)PANGO_SCALE;
      if(empty)width=0;
      if(i+1<count)width+=tracking_error;
      g_array_append_val(advances,width);
    }
  }
  pango_glyph_string_free(raw);hb_buffer_destroy(buffer);hb_font_destroy(precise);
  return advances;
}
