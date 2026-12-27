#include <libavcodec/avcodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(int c,char**v){FILE*f=fopen(v[1],"rb");unsigned char h[32];if(!f||fread(h,1,32,f)!=32)return 1;
 const AVCodec*d=avcodec_find_decoder(AV_CODEC_ID_AV1);AVCodecContext*x=avcodec_alloc_context3(d);AVDictionary*o=0;av_dict_set(&o,"threads",c>2?v[2]:"auto",0);
 if(avcodec_open2(x,d,&o)<0)return 2;AVPacket*p=av_packet_alloc();AVFrame*r=av_frame_alloc();int n=0,w=0,hh=0;double t=now();
 for(int end=0;!end;){unsigned char q[12];if(fread(q,1,12,f)!=12){end=1;avcodec_send_packet(x,0);}else{unsigned s=q[0]|q[1]<<8|q[2]<<16|(unsigned)q[3]<<24;av_new_packet(p,s);if(fread(p->data,1,s,f)!=s)return 3;if(avcodec_send_packet(x,p)<0)return 4;av_packet_unref(p);}
  while(avcodec_receive_frame(x,r)==0){n++;w=r->width;hh=r->height;}}
 t=now()-t;struct rusage u;getrusage(RUSAGE_SELF,&u);double cpu=u.ru_utime.tv_sec+u.ru_utime.tv_usec/1e6+u.ru_stime.tv_sec+u.ru_stime.tv_usec/1e6;
 printf("%s %dx%d frames=%d wall=%.2fs fps=%.0f cpu=%.2fs cores=%.2f threads=%d\n",d->name,w,hh,n,t,n/t,cpu,cpu/t,x->thread_count);return n?0:5;}
