/* Decode an EngineData PostScript literal before interpreting its UTF-16.
 * Escapes apply to bytes, not code units: an escaped parenthesis/backslash
 * otherwise shifts every following UTF-16 pair. Unknown binary literals are
 * returned with a NULL string; retained original PSD records remain intact. */
static gboolean oma_psd_text_literal(const guint8 *input,gsize size,gsize *position,
                                     gchar **value,GError **error)
{
  *value=NULL;
  if (*position>=size || input[*position]!='(')return FALSE;
  GByteArray *bytes=g_byte_array_new();guint depth=1;gsize p=*position+1;
  while (p<size && depth) {
    guint8 c=input[p++];
    if (c=='\\') {
      if (p==size)break;
      c=input[p++];
      if (c=='\n')continue;
      if (c=='\r') {if(p<size && input[p]=='\n')p++;continue;}
      if (c>='0' && c<='7') {
        guint n=c-'0';
        for (guint i=1;i<3 && p<size && input[p]>='0' && input[p]<='7';i++)n=n*8+input[p++]-'0';
        c=(guint8)n;
      } else if (c=='n')c='\n';
      else if (c=='r')c='\r';
      else if (c=='t')c='\t';
      else if (c=='b')c='\b';
      else if (c=='f')c='\f';
    } else if (c=='(') {
      if (++depth>128)break;
    } else if (c==')') {
      if (!--depth)break;
    }
    if (bytes->len>=64u*1024u*1024u)break;
    g_byte_array_append(bytes,&c,1);
  }
  if (depth) {
    g_byte_array_unref(bytes);
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid or oversized PSD text literal");
    return FALSE;
  }
  *position=p;
  if (!bytes->len)*value=g_strdup("");
  else if (bytes->len>=2 && ((bytes->data[0]==0xfe && bytes->data[1]==0xff) ||
                            (bytes->data[0]==0xff && bytes->data[1]==0xfe))) {
    GError *conversion=NULL;gsize written=0;
    *value=g_convert((const char*)bytes->data+2,bytes->len-2,"UTF-8",
        bytes->data[0]==0xfe?"UTF-16BE":"UTF-16LE",NULL,&written,&conversion);
    g_clear_error(&conversion);
    if (*value && memchr(*value,0,written))g_clear_pointer(value,g_free);
  } else if (!memchr(bytes->data,0,bytes->len) && g_utf8_validate((const char*)bytes->data,bytes->len,NULL))
    *value=g_strndup((const char*)bytes->data,bytes->len);
  g_byte_array_unref(bytes);return TRUE;
}
