#pragma once
#include <glib.h>
#include <math.h>
#include <string.h>

#define OMA_STYLE_LIGHT_TAG "oma-style-global-light-v1"
#define OMA_STYLE_LIGHT_SIZE 24
static double oma_style_light_angle(double angle)
{
  angle=fmod(angle,360);return angle<0 ? angle+360:angle;
}
static gboolean oma_style_light_encode(guint8 data[OMA_STYLE_LIGHT_SIZE],double angle,double altitude)
{
  if(!isfinite(angle) || !isfinite(altitude) || altitude<0 || altitude>90)return FALSE;
  memcpy(data,"OMAGL001",8);
  const double values[]={oma_style_light_angle(angle),altitude};
  for(int i=0;i<2;i++) {guint64 bits;memcpy(&bits,values+i,8);bits=GUINT64_TO_BE(bits);memcpy(data+8+i*8,&bits,8);}
  return TRUE;
}
static gboolean oma_style_light_decode(const void *data,gsize size,double *angle,double *altitude)
{
  if(!data || size!=OMA_STYLE_LIGHT_SIZE || memcmp(data,"OMAGL001",8))return FALSE;
  double values[2];
  for(int i=0;i<2;i++) {guint64 bits;memcpy(&bits,(const guint8*)data+8+i*8,8);bits=GUINT64_FROM_BE(bits);memcpy(values+i,&bits,8);}
  if(!isfinite(values[0]) || values[0]<0 || values[0]>=360 ||
     !isfinite(values[1]) || values[1]<0 || values[1]>90)return FALSE;
  if(angle)*angle=values[0]>180 ? values[0]-360:values[0];
  if(altitude)*altitude=values[1];return TRUE;
}
