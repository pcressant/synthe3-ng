#include "engine.h"
#include "dsp.h"
#include <stdio.h>
#include <stdlib.h>
int main(int argc,char**argv){FILE*f=fopen(argv[1],"rb");unsigned char d[300];size_t size=fread(d,1,300,f);
s3_init();s3_dsp_init();
int rate=d[0]%16,pitch=d[1]%16,range=(int)(d[2]%201)-100;char t[241];size_t L=0;
for(size_t i=4;i<size&&L<240;i++)if(d[i])t[L++]=d[i];t[L]=0;
printf("rate %d pitch %d range %d len %zu\n",rate,pitch,range,L);
const int16_t*p;size_t n;int r=s3_render_modulated(t,rate,pitch,range,NULL,&p,&n);printf("status %d samples %zu\n",r,n);
size_t prev=0;for(size_t o=0;o<=L;o++){size_t s=s3_sample_at(o);if(s>n||s<prev)printf("BAD offset %zu sample %zu prev %zu n %zu\n",o,s,prev,n);prev=s;}
r=s3_render(t,rate,pitch,NULL,&p,&n);printf("plain status %d samples %zu\n",r,n);}
