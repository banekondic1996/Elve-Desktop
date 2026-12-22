// Chromium-like test client for elve-wl-relay (shm buffers passed as fds, subsurface, object-id churn).
// Run against a headless compositor:
//   weston --backend=headless --renderer=pixman --socket=wl-real --no-config &
//   native/bin/elve-wl-relay --listen elve-wl-t --upstream wl-real --ctl elve-wl-t.ctl --debug --exit-when-idle &
//   WAYLAND_DISPLAY=elve-wl-t ./client 500     # then: printf "region 0,0,300,40\\n" | socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/elve-wl-t.ctl
// Build: wayland-scanner client-header/private-code on xdg-shell.xml, then gcc client.c xdg-shell-protocol.c $(pkg-config --cflags --libs wayland-client)
#define _GNU_SOURCE
#include <wayland-client.h>
#include "xdg-shell-client.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <time.h>
static struct wl_compositor *comp; static struct wl_shm *shm; static struct wl_subcompositor *subc; static struct xdg_wm_base *wm;
static int configured;
static void reg(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v){
  if(!strcmp(i,"wl_compositor")) comp=wl_registry_bind(r,n,&wl_compositor_interface,4);
  else if(!strcmp(i,"wl_shm")) shm=wl_registry_bind(r,n,&wl_shm_interface,1);
  else if(!strcmp(i,"wl_subcompositor")) subc=wl_registry_bind(r,n,&wl_subcompositor_interface,1);
  else if(!strcmp(i,"xdg_wm_base")) wm=wl_registry_bind(r,n,&xdg_wm_base_interface,1);}
static void regrm(void*d,struct wl_registry*r,uint32_t n){}
static const struct wl_registry_listener rl={reg,regrm};
static void ping(void*d,struct xdg_wm_base*b,uint32_t s){xdg_wm_base_pong(b,s);}
static const struct xdg_wm_base_listener wl_={ping};
static void xs_conf(void*d,struct xdg_surface*x,uint32_t s){xdg_surface_ack_configure(x,s);configured=1;}
static const struct xdg_surface_listener xsl={xs_conf};
static void tl_conf(void*d,struct xdg_toplevel*t,int32_t w,int32_t h,struct wl_array*s){}
static void tl_close(void*d,struct xdg_toplevel*t){}
static const struct xdg_toplevel_listener tll={tl_conf,tl_close};
static struct wl_buffer* mkbuf(int w,int h,int fmt){
  int stride=w*4,size=stride*h; int fd=memfd_create("b",0); ftruncate(fd,size);
  void*p=mmap(0,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); memset(p,0,size);
  struct wl_shm_pool*pool=wl_shm_create_pool(shm,fd,size);
  struct wl_buffer*b=wl_shm_pool_create_buffer(pool,0,w,h,stride,fmt);
  wl_shm_pool_destroy(pool); close(fd); return b;}
static void cbdone(void*d,struct wl_callback*c,uint32_t t){wl_callback_destroy(c);}
static const struct wl_callback_listener cbl={cbdone};
int main(int argc,char**argv){
  int iters=argc>1?atoi(argv[1]):600;
  struct wl_display*dpy=wl_display_connect(NULL); if(!dpy){perror("connect");return 1;}
  struct wl_registry*r=wl_display_get_registry(dpy); wl_registry_add_listener(r,&rl,NULL);
  wl_display_roundtrip(dpy);
  if(!comp||!shm||!subc||!wm){fprintf(stderr,"missing globals\n");return 1;}
  xdg_wm_base_add_listener(wm,&wl_,NULL);
  struct wl_surface*s=wl_compositor_create_surface(comp);
  struct xdg_surface*xs=xdg_wm_base_get_xdg_surface(wm,s); xdg_surface_add_listener(xs,&xsl,NULL);
  struct xdg_toplevel*tl=xdg_surface_get_toplevel(xs); xdg_toplevel_add_listener(tl,&tll,NULL);
  xdg_toplevel_set_title(tl,"top"); xdg_toplevel_set_app_id(tl,"test");
  /* Chromium-like opaque region */
  struct wl_region*op=wl_compositor_create_region(comp); wl_region_add(op,0,0,400,300); wl_surface_set_opaque_region(s,op); wl_region_destroy(op);
  wl_surface_commit(s);
  while(!configured) wl_display_roundtrip(dpy);
  struct wl_buffer*b=mkbuf(400,300,0); wl_surface_attach(s,b,0,0); wl_surface_damage(s,0,0,400,300); wl_surface_commit(s);
  struct wl_surface*cs=wl_compositor_create_surface(comp);
  struct wl_subsurface*ss=wl_subcompositor_get_subsurface(subc,cs,s); wl_subsurface_set_position(ss,10,20); wl_subsurface_set_desync(ss);
  struct wl_buffer*b2=mkbuf(100,50,0); wl_surface_attach(cs,b2,0,0); wl_surface_commit(cs); wl_surface_commit(s);
  wl_display_roundtrip(dpy);
  struct timespec ts={0,10*1000*1000};
  for(int i=0;i<iters;i++){
    /* object id churn: regions + frame callbacks, like Chromium */
    for(int k=0;k<5;k++){struct wl_region*g=wl_compositor_create_region(comp); wl_region_add(g,0,0,i%50+1,10); wl_region_destroy(g);}
    struct wl_callback*c=wl_surface_frame(s); wl_callback_add_listener(c,&cbl,NULL);
    struct wl_buffer*nb=mkbuf(400,300,0); wl_surface_attach(s,nb,0,0); wl_surface_damage_buffer(s,0,0,400,300);
    if(i%7==0){struct wl_region*o=wl_compositor_create_region(comp); wl_region_add(o,0,0,400,300); wl_surface_set_opaque_region(s,o); wl_region_destroy(o);}
    wl_surface_commit(s);
    wl_buffer_destroy(nb);
    if(i%10==0) wl_display_roundtrip(dpy); else wl_display_flush(dpy);
    nanosleep(&ts,NULL);
    if(wl_display_get_error(dpy)){fprintf(stderr,"client: display error %d\n",wl_display_get_error(dpy));return 2;}
  }
  wl_display_roundtrip(dpy);
  printf("client ok\n"); return 0;}
