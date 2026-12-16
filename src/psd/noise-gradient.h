/* Deterministic RGB, HSB and Lab noise ramps.
 * The numeric model was published by Seth A. Robinson in Patchy.
 * https://github.com/SethRobinson/Patchy/blob/main/docs/gradients.md#noise-gradients
 * OmaImage implements the documented algorithm.
 *
 * Upstream documentation license notice:
 * Copyright (c) 2026 Seth A. Robinson
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#pragma once
#include <math.h>
#include <string.h>
#include <glib.h>
#include <json-glib/json-glib.h>

#define OMA_NOISE_GRADIENT_TABLE 4096

typedef struct {
  guint32 seed;
  double roughness, minimum[4], maximum[4];
  gboolean hsb, lab, restricted, transparency;
} OmaNoiseGradient;

static inline JsonObject *oma_noise_field(JsonObject *object,const char *key)
{
  JsonNode *node=object && json_object_has_member(object,"descriptor") ? json_object_get_member(object,"descriptor"):NULL;
  if(!node || !JSON_NODE_HOLDS_ARRAY(node))return NULL;
  JsonArray *fields=json_node_get_array(node);
  for(guint i=0;i<json_array_get_length(fields);i++) {
    JsonNode *entry=json_array_get_element(fields,i);if(!JSON_NODE_HOLDS_OBJECT(entry))continue;
    JsonObject *field=json_node_get_object(entry);
    JsonNode *name=json_object_has_member(field,"key") ? json_object_get_member(field,"key"):NULL;
    if(name && JSON_NODE_HOLDS_VALUE(name) && json_node_get_value_type(name)==G_TYPE_STRING &&
       !g_strcmp0(json_node_get_string(name),key))return field;
  }
  return NULL;
}
static inline JsonNode *oma_noise_value(JsonObject *field)
{return field && json_object_has_member(field,"value") ? json_object_get_member(field,"value"):NULL;}
static inline const char *oma_noise_enum(JsonObject *object,const char *key)
{
  JsonNode *node=oma_noise_value(oma_noise_field(object,key));
  return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node)==G_TYPE_STRING ? json_node_get_string(node):NULL;
}
static inline double oma_noise_number(JsonObject *field,double fallback)
{
  JsonNode *node=oma_noise_value(field);if(!node || !JSON_NODE_HOLDS_VALUE(node))return fallback;
  GType type=json_node_get_value_type(node);
  if(type==G_TYPE_BOOLEAN)return json_node_get_boolean(node);
  return type==G_TYPE_DOUBLE || type==G_TYPE_INT64 ? json_node_get_double(node):fallback;
}
static inline gboolean oma_noise_gradient_parse(const char *text,OmaNoiseGradient *out)
{
  if(!text || !*text || strlen(text)>1024*1024)return FALSE;
  JsonParser *parser=json_parser_new();gboolean ok=FALSE;
  if(!json_parser_load_from_data(parser,text,-1,NULL) || !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)))goto done;
  JsonObject *gradient=oma_noise_field(json_node_get_object(json_parser_get_root(parser)),"Grad");
  const char *model=oma_noise_enum(gradient,"ClrS");
  if(g_strcmp0(oma_noise_enum(gradient,"GrdF"),"ClNs") ||
     (g_strcmp0(model,"RGBC") && g_strcmp0(model,"HSBl") && g_strcmp0(model,"LbCl")))goto done;
  double seed=oma_noise_number(oma_noise_field(gradient,"RndS"),NAN),rough=oma_noise_number(oma_noise_field(gradient,"Smth"),NAN);
  if(!isfinite(seed) || seed<0 || seed>G_MAXINT32 || floor(seed)!=seed || !isfinite(rough) || rough<0 || rough>4096)goto done;
  *out=(OmaNoiseGradient){.seed=(guint32)seed,.roughness=rough,.hsb=!strcmp(model,"HSBl"),.lab=!strcmp(model,"LbCl"),
    .restricted=oma_noise_number(oma_noise_field(gradient,"VctC"),0)!=0,
    .transparency=oma_noise_number(oma_noise_field(gradient,"ShTr"),0)!=0};
  for(guint bound=0;bound<2;bound++) {
    JsonObject *field=oma_noise_field(gradient,bound ? "Mxm ":"Mnm ");
    JsonNode *node=field && json_object_has_member(field,"list") ? json_object_get_member(field,"list"):NULL;
    if(!node || !JSON_NODE_HOLDS_ARRAY(node))goto done;
    JsonArray *values=json_node_get_array(node);if(json_array_get_length(values)!=4)goto done;
    for(guint c=0;c<4;c++) {
      JsonNode *item=json_array_get_element(values,c);
      double v=JSON_NODE_HOLDS_OBJECT(item) ? oma_noise_number(json_node_get_object(item),NAN):NAN;
      if(!isfinite(v) || v<0 || v>100)goto done;
      (bound ? out->maximum:out->minimum)[c]=v/100;
    }
  }
  for(guint c=0;c<4;c++)if(out->maximum[c]<out->minimum[c])goto done;
  ok=TRUE;
done:
  g_object_unref(parser);return ok;
}
static inline double oma_noise_random(guint32 *state)
{*state=((guint64)*state*16807)%2147483647;return *state/2147483647.0;}
/* RGB documents use a fixed legacy Lab conversion for Noise gradients,
 * independent of their ICC profile.
 * The shadow transfer is a calibrated cubic; above 1/8 it is gamma 2.2.
 * Keep the two endpoint constraints exact and the curve monotone. */
static inline double oma_noise_lab_gamma(double x)
{
  if(x<=0)return 0;
  if(x>=1)return 1;
  if(x>.125)return pow(x,1/2.2);
  const double t=x*8,a=.072549669,b=.876080900;
  const double c=.38860157044272986-a-b;
  return t*(a+t*(b+t*c));
}
static inline void oma_noise_lab_rgb(const double *v,gfloat *out)
{
  const double fy=(100*v[0]+16)/116;
  double n[3]={fy+(v[1]-.5)*256/500,fy,fy-(v[2]-.5)*256/200};
  for(guint c=0;c<3;c++) {
    const double t=n[c];n[c]=CLAMP(t>6./29 ? t*t*t:3*(6./29)*(6./29)*(t-4./29),0,2);
  }
  const double scale=MAX(1,MAX(n[0],MAX(n[1],n[2])));
  const double x=n[0]/scale*.96422,y=n[1]/scale,z=n[2]/scale*.82521;
  double rgb[3]={1.9624274*x-.6105343*y-.3413404*z,
                -.9787684*x+1.9161415*y+.0334540*z,
                .0286869*x-.1406752*y+1.3487655*z};
  const double lo=MIN(rgb[0],MIN(rgb[1],rgb[2])),hi=MAX(rgb[0],MAX(rgb[1],rgb[2]));
  const double target_lo=CLAMP(lo,0,1),target_hi=CLAMP(hi,0,1);
  for(guint c=0;c<3;c++) {
    const double q=hi>lo ? target_lo+(rgb[c]-lo)/(hi-lo)*(target_hi-target_lo):target_lo;
    out[c]=oma_noise_lab_gamma(q);
  }
}
static inline void oma_noise_gradient_build(const OmaNoiseGradient *noise,gfloat *rgba)
{
  double amplitudes[51][4],phases[51][4],frequencies[51];
  double decay=pow(.2+.7*noise->roughness/4096,.15),gain=1,frequency=.12;
  guint32 state=noise->seed;
  for(guint k=0;k<51;k++) {
    for(guint c=0;c<4;c++)amplitudes[k][c]=gain*(.5-oma_noise_random(&state));
    for(guint c=0;c<4;c++)phases[k][c]=2*G_PI*oma_noise_random(&state);
    frequencies[k]=2*G_PI*frequency;gain*=decay;frequency*=1.18;
  }
  for(guint i=0;i<OMA_NOISE_GRADIENT_TABLE;i++) {
    const double t=(double)i/OMA_NOISE_GRADIENT_TABLE;
    double v[4]={.5,.5,.5,.5};
    for(guint k=0;k<51;k++)for(guint c=0;c<4;c++)v[c]+=amplitudes[k][c]*sin(frequencies[k]*t+phases[k][c]);
    if(noise->restricted) {
      double length=0;for(guint c=0;c<(noise->transparency?4:3);c++)length+=(v[c]-.5)*(v[c]-.5);
      if(length>.25) {const double scale=.5/sqrt(length);for(guint c=0;c<4;c++)v[c]=.5+(v[c]-.5)*scale;}
    }
    for(guint c=0;c<4;c++)v[c]=noise->minimum[c]+CLAMP(v[c],0,1)*(noise->maximum[c]-noise->minimum[c]);
    if(noise->hsb) {
      const double hue=v[0]*6,f=hue-floor(hue),sat=v[1],value=v[2];
      const double p=value*(1-sat),q=value*(1-sat*f),r=value*(1-sat*(1-f));
      const double colors[6][3]={{value,r,p},{q,value,p},{p,value,r},{p,q,value},{r,p,value},{value,p,q}};
      for(guint c=0;c<3;c++)rgba[i*4+c]=colors[(int)floor(hue)%6][c];
    } else if(noise->lab)oma_noise_lab_rgb(v,rgba+i*4);
    else for(guint c=0;c<3;c++)rgba[i*4+c]=v[c];
    rgba[i*4+3]=noise->transparency ? v[3]:1;
  }
}
