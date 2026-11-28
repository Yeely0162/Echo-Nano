#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <strings.h>
#include <unistd.h>

#include "echo_imu.h"
#include "panel_geom.h"
#include "lvgl_port.h"
#include "lvgl_ui.h"
#include "board_data.h"
#include "dashboard_data.h"
#include "core/module.h"
#include "core/provider.h"
#include "local_settings.h"
#include "providers/weather_provider.h"
#include "ui/core/ui_runtime.h"
#include "ui/screen/screen_model.h"
#include "paths.h"

#define MAX_WIDGETS 24
#define CFG ECHO_CFG_PATH
#define SYS_CFG ECHO_SYS_CFG_PATH
#define TPLDIR ECHO_TPL_DIR
#define STATE ECHO_STATE_DIR

typedef struct { char id[40]; int x,y,w,h; } Widget;
typedef struct { uint8_t command, length, data[4]; uint16_t delay_ms; } PanelInitCommand;
static const PanelInitCommand panel_init_commands[]={
#include "nv3007_init.inc"
};
typedef struct {
    char spi[128], gpiochip[128], dc_name[32], rst_name[32], bl_name[32];
    char dc_chip[128], rst_chip[128], bl_chip[128], te_chip[128];
    int dc_offset, rst_offset, bl_offset, te_offset, te_enabled;
    int speed, rotation, interval, brightness, enabled;
    int dark_mode, flip_vertical;
    char mode[32], active[64], video[512], page[32], module[40];
} Config;

static uint16_t fb[W*H];
static int spi_fd=-1, gpio_fd[4]={-1,-1,-1,-1};
static int run=1;
/* TE monitor.  ACTIVE waits every refresh; DEGRADED skips most refreshes and
 * probes periodically so a late or reconnected TE line can recover without
 * paying a 40 ms timeout on every frame. */
enum { TE_STATE_OFF=0, TE_STATE_ACTIVE=1, TE_STATE_DEGRADED=2 };
static int te_state=TE_STATE_OFF;
static unsigned long te_events=0, te_misses=0, te_fallback_frames=0, te_recoveries=0;
static uint64_t te_last_edge_ms=0, te_last_interval_ms=0;
static uint64_t te_min_interval_ms=UINT64_MAX, te_max_interval_ms=0;
static uint64_t te_last_event_ns=0, te_interval_sum_ms=0;
static unsigned long te_intervals=0;
static int te_probe_countdown=0, te_edges_since_write=0, te_active_logged=0;
static uint16_t p_bg=0x0000,p_panel=0x0000,p_accent=0x07FF,p_text=0xFFFF,p_muted=0x7BEF,p_border=0x2104;
static const uint16_t C_GREEN=0x07E0, C_RED=0xF800;

static void on_signal(int s) { (void)s; run=0; }
static void trim(char *s) {
    size_t n=strlen(s); while(n && (s[n-1]=='\n'||s[n-1]=='\r'||s[n-1]==' '||s[n-1]=='\t')) s[--n]=0;
    char *p=s; while(*p==' '||*p=='\t') p++; if(p!=s) memmove(s,p,strlen(p)+1);
}
static void conf_defaults(Config *c) {
    memset(c,0,sizeof(*c)); strcpy(c->spi,"auto"); strcpy(c->gpiochip,"auto");
    strcpy(c->dc_name,"PL3"); strcpy(c->rst_name,"PD0"); strcpy(c->bl_name,"PL2");
    strcpy(c->dc_chip,"auto"); strcpy(c->rst_chip,"auto"); strcpy(c->bl_chip,"auto"); strcpy(c->te_chip,"auto");
    c->dc_offset=c->rst_offset=c->bl_offset=c->te_offset=-1;
    strcpy(c->mode,"lvgl"); strcpy(c->active,"system"); strcpy(c->page,"dashboard");
    c->module[0]=0; c->speed=16000000;
    c->rotation=0; c->interval=0; c->brightness=1; c->enabled=1;
    c->dark_mode=1; c->flip_vertical=0;
}
static int read_config(Config *c) {
    conf_defaults(c); FILE *f=fopen(CFG,"r"); if(!f) return -1;
    fclose(f);
    const char *files[]={SYS_CFG,CFG};
    for(int fi=0;fi<2;fi++) { f=fopen(files[fi],"r"); if(!f) continue; char line[1024]; while(fgets(line,sizeof(line),f)) {
        trim(line); if(!line[0]||line[0]=='#') continue;
        char *eq=strchr(line,'='); if(!eq) continue; *eq++=0; trim(line); trim(eq);
        if(!strcmp(line,"spi_device")) snprintf(c->spi,sizeof(c->spi),"%s",eq);
        else if(!strcmp(line,"gpiochip")) snprintf(c->gpiochip,sizeof(c->gpiochip),"%s",eq);
        else if(!strcmp(line,"dc_line")) snprintf(c->dc_name,sizeof(c->dc_name),"%s",eq);
        else if(!strcmp(line,"reset_line")) snprintf(c->rst_name,sizeof(c->rst_name),"%s",eq);
        else if(!strcmp(line,"backlight_line")) snprintf(c->bl_name,sizeof(c->bl_name),"%s",eq);
        else if(!strcmp(line,"dc_gpiochip")) snprintf(c->dc_chip,sizeof(c->dc_chip),"%s",eq);
        else if(!strcmp(line,"reset_gpiochip")) snprintf(c->rst_chip,sizeof(c->rst_chip),"%s",eq);
        else if(!strcmp(line,"backlight_gpiochip")) snprintf(c->bl_chip,sizeof(c->bl_chip),"%s",eq);
        else if(!strcmp(line,"te_gpiochip")) snprintf(c->te_chip,sizeof(c->te_chip),"%s",eq);
        else if(!strcmp(line,"dc_offset")) c->dc_offset=atoi(eq);
        else if(!strcmp(line,"reset_offset")) c->rst_offset=atoi(eq);
        else if(!strcmp(line,"backlight_offset")) c->bl_offset=atoi(eq);
        else if(!strcmp(line,"te_offset")) c->te_offset=atoi(eq);
        else if(!strcmp(line,"te_enabled")) c->te_enabled=strcmp(eq,"0")!=0 && strcmp(eq,"no")!=0;
        else if(!strcmp(line,"dark_mode")) c->dark_mode=strcmp(eq,"0")!=0 && strcmp(eq,"no")!=0;
        else if(!strcmp(line,"flip_vertical")) c->flip_vertical=strcmp(eq,"0")!=0 && strcmp(eq,"no")!=0;
        else if(!strcmp(line,"spi_speed_hz")) c->speed=atoi(eq);
        else if(!strcmp(line,"rotation")) c->rotation=atoi(eq);
        else if(!strcmp(line,"carousel_seconds")) c->interval=atoi(eq);
        else if(!strcmp(line,"brightness")) c->brightness=atoi(eq)!=0;
        else if(!strcmp(line,"enabled")) c->enabled=strcmp(eq,"0")!=0 && strcmp(eq,"no")!=0;
        else if(!strcmp(line,"mode")) snprintf(c->mode,sizeof(c->mode),"%s",eq);
        else if(!strcmp(line,"active_template")) snprintf(c->active,sizeof(c->active),"%s",eq);
        else if(!strcmp(line,"page")) snprintf(c->page,sizeof(c->page),"%s",eq);
        else if(!strcmp(line,"module")) snprintf(c->module,sizeof(c->module),"%s",eq);
        else if(!strcmp(line,"video_file")) snprintf(c->video,sizeof(c->video),"%s",eq);
    } fclose(f); }
    return 0;
}
static int write_state(const char *key,const char *value) {
    Config c; read_config(&c); char tmp[256]; snprintf(tmp,sizeof(tmp),"%s/config.conf.tmp",STATE);
    FILE *in=fopen(CFG,"r"), *out=fopen(tmp,"w"); if(!out) { if(in) fclose(in); return -1; }
    int found=0; char line[1024];
    if(in) while(fgets(line,sizeof(line),in)) {
        char copy[1024]; snprintf(copy,sizeof(copy),"%s",line); trim(copy);
        char *eq=strchr(copy,'='); if(eq) { *eq=0; if(!strcmp(copy,key)) { fprintf(out,"%s=%s\n",key,value); found=1; continue; } }
        fputs(line,out);
    }
    if(in) fclose(in);
    if(!found) fprintf(out,"%s=%s\n",key,value);
    fclose(out);
    if(rename(tmp,CFG)) { unlink(tmp); return -1; } return 0;
}
/* ------------------------------------------------------------ rotation */
/* The panel angle is applied while composing each frame (panel_compose) and
 * the controller is re-initialised when it changes.  A state of "ok" is only
 * written after a frame at that angle finished transferring, so callers never
 * see a confirmation before the panel has actually been drawn. */
static int rot_wait=-1;

static long long realtime_ms(void) {
    struct timespec t; clock_gettime(CLOCK_REALTIME,&t);
    return (long long)t.tv_sec*1000 + t.tv_nsec/1000000;
}

/* "rotation" is the angle the panel is actually configured at; "requested"
 * is the angle a caller asked for.  They differ only for a refused request,
 * so a reader can never mistake a rejected angle for the accepted one. */
static void write_rotation_state(const char *state,int rotation,int requested,
                                 const char *message) {
    char tmp[256]; snprintf(tmp,sizeof(tmp),"%s.tmp.%ld",ECHO_ROTATION_STATE_PATH,(long)getpid());
    FILE *f=fopen(tmp,"w"); if(!f) return;
    fprintf(f,"state=%s\nrotation=%d\nrequested=%d\nmessage=%s\nupdated_ms=%lld\n",
            state,rotation,requested,message?message:"",realtime_ms());
    fclose(f);
    if(rename(tmp,ECHO_ROTATION_STATE_PATH)) unlink(tmp);
}

/* A request marker asks for an angle even when the stored value already
 * matches; a plain config write would otherwise be a no-op and could never
 * produce a fresh confirmation. */
static int take_rotation_request(void) {
    FILE *f=fopen(ECHO_ROTATION_REQ_PATH,"r");
    if(!f) return -1;
    int v=-1;
    if(fscanf(f,"%d",&v)!=1) v=-1;
    fclose(f);
    if(v!=0&&v!=180) {
        /* A request is written with rename() so a reader cannot normally see
         * a half-written file.  If one does appear (a manual writer, or a
         * crash mid-write) leave it for a few seconds instead of throwing the
         * caller's request away on the first read; only discard a marker that
         * stays malformed. */
        struct stat st;
        if(stat(ECHO_ROTATION_REQ_PATH,&st)==0&&time(NULL)-st.st_mtime>5)
            unlink(ECHO_ROTATION_REQ_PATH);
        return -1;
    }
    unlink(ECHO_ROTATION_REQ_PATH);
    return v;
}

/* Runtime-only renderer marker, so `echodashctl status` can report an
 * automatic LVGL-to-legacy fallback instead of silently hiding it. */
static void write_renderer_state(const char *fmt,...) {
    char text[192]; va_list ap; va_start(ap,fmt);
    vsnprintf(text,sizeof(text),fmt,ap); va_end(ap);
    char tmp[256]; snprintf(tmp,sizeof(tmp),"%s.tmp",ECHO_RENDERER_STATE_PATH);
    FILE *f=fopen(tmp,"w"); if(!f) return;
    fprintf(f,"%s\n",text); fclose(f);
    if(rename(tmp,ECHO_RENDERER_STATE_PATH)) unlink(tmp);
}
static void read_renderer_state(char *out,size_t n) {
    out[0]=0; FILE *f=fopen(ECHO_RENDERER_STATE_PATH,"r"); if(!f) return;
    if(fgets(out,(int)n,f)) { trim(out); } fclose(f);
}
static uint64_t monotonic_ms(void);
/* Snapshot for `echodashctl te`; never read by the renderer. */
static void write_te_state(void) {
    const char *name=te_state==TE_STATE_ACTIVE?"active":
                     te_state==TE_STATE_DEGRADED?"degraded":"off";
    char tmp[256]; snprintf(tmp,sizeof(tmp),"%s.tmp",ECHO_TE_STATE_PATH);
    FILE *f=fopen(tmp,"w"); if(!f) return;
    fprintf(f,"state=%s edges=%lu misses=%lu fallback_frames=%lu recoveries=%lu "
              "interval_ms=%llu mean_interval_ms=%llu min_interval_ms=%llu max_interval_ms=%llu "
              "last_edge_ms=%llu updated_ms=%llu\n",
            name,te_events,te_misses,te_fallback_frames,te_recoveries,
            (unsigned long long)te_last_interval_ms,
            (unsigned long long)(te_intervals?te_interval_sum_ms/te_intervals:0),
            (unsigned long long)(te_min_interval_ms==UINT64_MAX?0:te_min_interval_ms),
            (unsigned long long)te_max_interval_ms,
            (unsigned long long)te_last_edge_ms,
            (unsigned long long)monotonic_ms());
    fclose(f);
    if(rename(tmp,ECHO_TE_STATE_PATH)) unlink(tmp);
}

static int spi_find(void) {
    Config c; read_config(&c); if(strcmp(c.spi,"auto")) return open(c.spi,O_RDWR|O_CLOEXEC);
    DIR *d=opendir("/dev"); if(!d) return -1; struct dirent *e; char found[128]=""; int count=0;
    while((e=readdir(d))) { size_t n=strlen(e->d_name); if(n>2&&!strncmp(e->d_name,"spidev",6)&&e->d_name[n-2]=='.'&&e->d_name[n-1]=='0') { if(count++==0) snprintf(found,sizeof(found),"/dev/%s",e->d_name); } }
    closedir(d); if(count!=1) { fprintf(stderr,"SPI discovery: found %d chip-select-0 /dev/spidev* devices; set spi_device explicitly when this is not exactly one.\n",count); errno=ENODEV; return -1; }
    return open(found,O_RDWR|O_CLOEXEC);
}
static int line_info_by_name(const char *wanted,char *chip_path,size_t cap,unsigned *offset) {
    Config c; read_config(&c); int explicit_chip=strcmp(c.gpiochip,"auto")!=0;
    for(int ci=0;ci<32;ci++) {
        char path[128]; if(explicit_chip) { if(ci) break; snprintf(path,sizeof(path),"%s",c.gpiochip); }
        else snprintf(path,sizeof(path),"/dev/gpiochip%d",ci);
        int fd=open(path,O_RDONLY|O_CLOEXEC); if(fd<0) { if(explicit_chip) return -1; continue; }
        struct gpiochip_info info; memset(&info,0,sizeof(info));
        if(ioctl(fd,GPIO_GET_CHIPINFO_IOCTL,&info)<0) { close(fd); continue; }
        for(unsigned i=0;i<info.lines;i++) {
            struct gpio_v2_line_info li; memset(&li,0,sizeof(li)); li.offset=i;
            if(ioctl(fd,GPIO_V2_GET_LINEINFO_IOCTL,&li)<0) continue;
            if(!strcmp(li.name,wanted)) { snprintf(chip_path,cap,"%s",path); *offset=i; close(fd); return 0; }
        }
        close(fd);
    }
    errno=ENOENT; return -1;
}
static int request_gpio(const char *name,int initial) {
    char path[128]; unsigned offset; if(line_info_by_name(name,path,sizeof(path),&offset)<0) return -1;
    int chip=open(path,O_RDONLY|O_CLOEXEC); if(chip<0) return -1;
    struct gpio_v2_line_request req; memset(&req,0,sizeof(req)); req.offsets[0]=offset; req.num_lines=1;
    snprintf(req.consumer,sizeof(req.consumer),"echo-nano-display"); req.config.flags=GPIO_V2_LINE_FLAG_OUTPUT;
    req.config.num_attrs=1; req.config.attrs[0].attr.id=GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
    req.config.attrs[0].attr.values=initial?1:0; req.config.attrs[0].mask=1;
    int rc=ioctl(chip,GPIO_V2_GET_LINE_IOCTL,&req); close(chip); return rc<0?-1:req.fd;
}
static int request_gpio_at(const char *chip_path,int offset,int initial,int input_event) {
    if(!chip_path||!strcmp(chip_path,"auto")||offset<0) return -1;
    int chip=open(chip_path,O_RDONLY|O_CLOEXEC); if(chip<0) return -1;
    struct gpio_v2_line_request req; memset(&req,0,sizeof(req)); req.offsets[0]=(unsigned)offset; req.num_lines=1;
    snprintf(req.consumer,sizeof(req.consumer),"echo-nano-display");
    req.config.flags=input_event?(GPIO_V2_LINE_FLAG_INPUT|GPIO_V2_LINE_FLAG_EDGE_RISING):GPIO_V2_LINE_FLAG_OUTPUT;
    /* TE fires far faster than the 5 Hz UI refresh; a deeper FIFO keeps a
     * whole idle interval buffered instead of overflowing. */
    if(input_event) req.event_buffer_size=256;
    if(!input_event) { req.config.num_attrs=1; req.config.attrs[0].attr.id=GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES; req.config.attrs[0].attr.values=initial?1:0; req.config.attrs[0].mask=1; }
    int rc=ioctl(chip,GPIO_V2_GET_LINE_IOCTL,&req); close(chip); return rc<0?-1:req.fd;
}
static int gpio_set(int fd,int v) { if(fd<0) return -1; struct gpio_v2_line_values x={.bits=v?1:0,.mask=1}; return ioctl(fd,GPIO_V2_LINE_SET_VALUES_IOCTL,&x); }
static int spi_transfer(const void *buf,size_t n,int keep_cs) {
    if(spi_fd<0) return -1;
    Config c; read_config(&c); const uint8_t *p=buf; size_t left=n;
    while(left) {
        size_t z=left>4096?4096:left;
        struct spi_ioc_transfer tr; memset(&tr,0,sizeof(tr));
        tr.tx_buf=(uintptr_t)p; tr.len=z; tr.speed_hz=c.speed; tr.bits_per_word=8;
        /* Each <=4 KiB ioctl must keep the panel selected until the final
         * chunk, or ST7789P3 terminates RAMWR and the remaining pixels become
         * malformed transactions (visible as vertical bars/stripes). */
        tr.cs_change=(left>z||keep_cs)?1:0;
        if(ioctl(spi_fd,SPI_IOC_MESSAGE(1),&tr)<0) { fprintf(stderr,"SPI transfer failed (chunk %zu bytes, %zu remain): %s\n",z,left,strerror(errno)); return -1; }
        p+=z; left-=z;
    }
    return 0;
}
static int panel_cmd(uint8_t cmd,const uint8_t *data,size_t n) {
    uint8_t b=cmd; if(gpio_set(gpio_fd[0],0)<0||spi_transfer(&b,1,n>0)<0) return -1;
    if(n) { if(gpio_set(gpio_fd[0],1)<0||spi_transfer(data,n,0)<0) return -1; } return 0;
}
static void msleep(unsigned ms) { struct timespec t={ms/1000,(long)(ms%1000)*1000000}; nanosleep(&t,NULL); }
static uint64_t monotonic_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000u+(uint64_t)t.tv_nsec/1000000u; }
static int panel_init(void) {
    if(gpio_set(gpio_fd[1],0)<0) return -1;
    msleep(100); if(gpio_set(gpio_fd[1],1)<0) return -1; msleep(100);
    for(size_t i=0;i<sizeof(panel_init_commands)/sizeof(panel_init_commands[0]);i++) {
        const PanelInitCommand *p=&panel_init_commands[i];
        if(p->command==0x11) {
            /* Match LovyanGFX's NV3007 RGB565, RGB-order, rotation-0 setup. */
            uint8_t colmod=0x55, madctl=0x00;
            Config c; read_config(&c);
            /* Keep controller scan/addressing identical to the verified 0-degree setup.
             * The 180-degree option is applied to framebuffer pixels in panel_flush(). */
            if(panel_cmd(0x3A,&colmod,1)<0||panel_cmd(0x36,&madctl,1)<0) return -1;
        }
        if(panel_cmd(p->command,p->length?p->data:NULL,p->length)<0) return -1;
        if(p->delay_ms) msleep(p->delay_ms);
    }
    return 0;
}
/* Wait for one rising TE edge before the first SPI transfer of a refresh.
 * The 40 ms timeout is the verified fallback; it is never treated as a fix.
 * After three consecutive misses the monitor drops to a cheap probe cadence
 * (one 40 ms wait every 30 refreshes) instead of disabling TE permanently. */
static void panel_wait_te(void) {
    Config tecfg; read_config(&tecfg);
    if(!tecfg.te_enabled||gpio_fd[3]<0) { te_state=TE_STATE_OFF; return; }
    if(te_state==TE_STATE_OFF) {
        te_state=TE_STATE_ACTIVE;
        write_te_state();
    }
    if(te_state==TE_STATE_DEGRADED) {
        if(te_probe_countdown>0) { te_probe_countdown--; return; }
        te_probe_countdown=30;
    }

    struct pollfd pfd={.fd=gpio_fd[3],.events=POLLIN};
    int pr=poll(&pfd,1,40);
    if(pr>0) {
        int got=0, drained=0;
        for(;;) {
            struct gpio_v2_line_event ev;
            ssize_t nr=read(gpio_fd[3],&ev,sizeof(ev));
            if(nr<0&&errno==ENOBUFS) {
                /* The kernel drops events when its FIFO overflows.  An
                 * overflow is itself proof that TE edges keep arriving; the
                 * failed read has flushed the FIFO. */
                te_last_edge_ms=monotonic_ms();
                te_events++;
                drained=1;
                got=1;
                break;
            }
            if(nr!=(ssize_t)sizeof(ev)) break;
            if(ev.id!=GPIO_V2_LINE_EVENT_RISING_EDGE) continue;
            uint64_t now=monotonic_ms();
            /* Use the kernel event timestamp for the period: edges that were
             * buffered while the UI was idle are still a contiguous pulse
             * train, whereas the read time would collapse them into 0 ms. */
            if(te_last_event_ns) {
                uint64_t gap=(ev.timestamp_ns-te_last_event_ns)/1000000ULL;
                te_last_interval_ms=gap;
                te_interval_sum_ms+=gap; te_intervals++;
                if(gap<te_min_interval_ms) te_min_interval_ms=gap;
                if(gap>te_max_interval_ms) te_max_interval_ms=gap;
            }
            te_last_event_ns=ev.timestamp_ns;
            te_last_edge_ms=now;
            te_events++;
            drained++;
            got=1;
        }
        if(got) {
            te_misses=0; te_edges_since_write += drained > 0 ? drained : 1;
            if(te_state!=TE_STATE_ACTIVE) {
                te_state=TE_STATE_ACTIVE;
                te_recoveries++;
                te_active_logged=1;
                fprintf(stderr,"NV3007 TE sync recovered; resuming tear-synchronised refresh.\n");
                write_te_state();
            } else if(!te_active_logged) {
                te_active_logged=1;
                fprintf(stderr,"NV3007 TE sync active.");
                if(te_last_interval_ms) fprintf(stderr," interval=%llums",(unsigned long long)te_last_interval_ms);
                fprintf(stderr,"\n");
                write_te_state();
            } else if(te_edges_since_write>=300) {
                te_edges_since_write=0; write_te_state();
            }
        }
    } else if(pr==0) {
        te_misses++; te_fallback_frames++;
        if(te_state==TE_STATE_ACTIVE&&te_misses>=3) {
            te_state=TE_STATE_DEGRADED; te_probe_countdown=30;
            fprintf(stderr,"No NV3007 TE edge after three refreshes; using the 40 ms fallback and probing every 30 refreshes.\n");
            write_te_state();
        }
    }
}
/* Write one logical RGB565 area to the panel.  panel_compose() maps the area
 * into the verified GRAM window (including the X offset and 180-degree pixel
 * reversal); this function only handles TE sync, the RAM address commands and
 * the big-endian wire conversion.  Shared by the legacy renderer and LVGL. */
static int panel_flush_area(int x,int y,int w,int h,const uint16_t *src,int sync_te) {
    if(w<=0||h<=0) return 0;
    size_t count=(size_t)w*(size_t)h;
    uint16_t *px=malloc(count*sizeof(uint16_t));
    uint8_t *bytes=malloc(count*2);
    if(!px||!bytes) { free(px); free(bytes); return -1; }
    Config c; read_config(&c);
    int wx,wy; panel_compose(c.rotation,w,h,x,y,src,&wx,&wy,px);
    for(size_t i=0;i<count;i++) { bytes[i*2]=(uint8_t)(px[i]>>8); bytes[i*2+1]=(uint8_t)px[i]; }
    if(sync_te) panel_wait_te();
    int wx1=wx+w-1, wy1=wy+h-1;
    uint8_t col[]={(uint8_t)(wx>>8),(uint8_t)wx,(uint8_t)(wx1>>8),(uint8_t)wx1};
    uint8_t row[]={(uint8_t)(wy>>8),(uint8_t)wy,(uint8_t)(wy1>>8),(uint8_t)wy1};
    int r=-1;
    if(panel_cmd(0x2A,col,4)==0&&panel_cmd(0x2B,row,4)==0&&panel_cmd(0x2C,NULL,0)==0) {
        gpio_set(gpio_fd[0],1);
        r=spi_transfer(bytes,count*2,0);
    }
    /* A completed frame is the confirmation the panel shows this angle. */
    if(r==0&&rot_wait==c.rotation) {
        write_rotation_state("ok",c.rotation,c.rotation,"");
        fprintf(stderr,"Panel rotation %d confirmed by a completed frame.\n",c.rotation);
        rot_wait=-1;
    }
    free(px); free(bytes); return r;
}
static int panel_flush(void) { return panel_flush_area(0,0,W,H,fb,1); }
static int hw_flush_area(int x,int y,int w,int h,const uint16_t *pixels,int sync_te,void *ctx) {
    (void)ctx;
    int r=panel_flush_area(x,y,w,h,pixels,sync_te);
    static int reported=0;
    if(r==0&&!reported) { fprintf(stderr,"LVGL: first %dx%d RGB565 area transferred.\n",w,h); reported=1; }
    return r;
}

static void pixel(int x,int y,uint16_t c) { if(x>=0&&x<W&&y>=0&&y<H) fb[y*W+x]=c; }
static void rect(int x,int y,int w,int h,uint16_t c) { if(w<0||h<0) return; for(int j=y;j<y+h;j++) for(int i=x;i<x+w;i++) pixel(i,j,c); }
static void border(int x,int y,int w,int h,uint16_t c) { rect(x,y,w,1,c); rect(x,y+h-1,w,1,c); rect(x,y,1,h,c); rect(x+w-1,y,1,h,c); }
static const uint8_t font[36][7]={
 {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
 {2,6,10,18,31,2,2},{31,16,16,30,1,1,30},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},
 {14,17,17,14,17,17,14},{14,17,17,15,1,2,12},
 {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{28,18,17,17,17,18,28},
 {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},
 {14,4,4,4,4,4,14},{7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
 {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
 {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
 {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
 {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
};
static void glyph(int x,int y,char ch,uint16_t c,int scale) {
    int idx=-1; if(ch>='0'&&ch<='9') idx=ch-'0'; else if(ch>='A'&&ch<='Z') idx=10+ch-'A'; else if(ch>='a'&&ch<='z') idx=10+ch-'a';
    if(idx>=0) { for(int r=0;r<7;r++) for(int b=0;b<5;b++) if(font[idx][r]&(1<<(4-b))) rect(x+b*scale,y+r*scale,scale,scale,c); return; }
    if(ch=='.') rect(x+2*scale,y+6*scale,scale,scale,c); else if(ch==':') {rect(x+2*scale,y+2*scale,scale,scale,c);rect(x+2*scale,y+5*scale,scale,scale,c);}
    else if(ch=='-') rect(x+1*scale,y+3*scale,3*scale,scale,c); else if(ch=='%') {rect(x,y,scale,scale,c);rect(x+4*scale,y+6*scale,scale,scale,c);for(int k=0;k<5;k++)pixel(x+(4-k)*scale,y+k*scale,c);}
    else if(ch=='/') for(int k=0;k<7;k++) rect(x+(4-k*4/7)*scale,y+k*scale,scale,scale,c);
    else if(ch==' ') return; else border(x,y,5*scale,7*scale,c);
}
static void text(int x,int y,const char *s,uint16_t c,int scale) { while(*s) { glyph(x,y,*s++,c,scale); x+=6*scale; } }
static void center_text(int y,const char *s,uint16_t c,int scale) { text((W-(int)strlen(s)*6*scale)/2,y,s,c,scale); }
static void imu_info(char *out,size_t n) {
    const char *axes[]={"x","y","z"}; double values[3]; int ok=0; DIR *d=opendir("/sys/bus/iio/devices"); struct dirent *e;
    while(d&&(e=readdir(d))) if(!strncmp(e->d_name,"iio:device",10)) {
        char base[512],p[1024],name[64]=""; snprintf(base,sizeof(base),"/sys/bus/iio/devices/%s",e->d_name);
        snprintf(p,sizeof(p),"%s/name",base); FILE *f=fopen(p,"r"); if(f) { if(fgets(name,sizeof(name),f)) trim(name); fclose(f); }
        if(strcasecmp(name,"mpu6500")&&strcasecmp(name,"mpu-6500")) continue;
        int found=1; for(int i=0;i<3;i++) { snprintf(p,sizeof(p),"%s/in_anglvel_%s_raw",base,axes[i]); f=fopen(p,"r"); if(!f) { snprintf(p,sizeof(p),"%s/in_accel_%s_raw",base,axes[i]); f=fopen(p,"r"); } if(!f||fscanf(f,"%lf",&values[i])!=1) found=0; if(f) fclose(f); }
        if(found) { ok=1; break; }
    }
    if(d) closedir(d);
    if(ok) snprintf(out,n,"X%.0f Y%.0f Z%.0f",values[0],values[1],values[2]); else snprintf(out,n,"N/A");
}
static int load_widgets(const char *name,Widget *w,int max) {
    char path[512]; snprintf(path,sizeof(path),"%s/%s.layout",TPLDIR,name); FILE *f=fopen(path,"r"); if(!f) return 0; int count=0; char l[256];
    while(count<max&&fgets(l,sizeof(l),f)) { trim(l); if(!l[0]||l[0]=='#') continue; Widget x; memset(&x,0,sizeof(x)); if(sscanf(l,"%39s %d %d %d %d",x.id,&x.x,&x.y,&x.w,&x.h)==5) w[count++]=x; }
    fclose(f); return count;
}
static void bar(int x,int y,int w,int h,int pct) { border(x,y,w,h,p_muted); int fill=(w-2)*pct/100; if(fill>0) rect(x+1,y+1,fill,h-2,pct>85?C_RED:C_GREEN); }
static void draw_widget(const Widget *a,double cpu) {
    int x=a->x,y=a->y,w=a->w,h=a->h; if(w<8||h<8) return;
    rect(x,y,w,h,p_panel); border(x,y,w,h,p_border); rect(x+1,y+2,2,h-4,p_accent);
    if(!strcmp(a->id,"cpu")) { char val[32]; if(cpu<0) strcpy(val,"--"); else snprintf(val,sizeof(val),"%.0f%%",cpu); text(x+7,y+7,"CPU",p_accent,1); text(x+7,y+23,val,p_text,2); if(cpu>=0) bar(x+7,y+h-10,w-14,5,(int)cpu); }
    else if(!strcmp(a->id,"ram")) { char v[64]; int p; board_mem_usage(v,sizeof(v),&p); snprintf(v,sizeof(v),"%d%%",p); text(x+7,y+7,"RAM",p_accent,1); text(x+7,y+23,v,p_text,2); bar(x+7,y+h-10,w-14,5,p); }
    else if(!strcmp(a->id,"battery")) {
        BatteryData b; board_battery_read(&b); char line[64];
        text(x+7,y+5,"BATTERY",p_accent,1);
        if(b.capacity>=0) snprintf(line,sizeof(line),"%d%%",b.capacity); else strcpy(line,"--%");
        text(x+7,y+16,line,p_text,2);
        const char *source=!strcmp(b.supply,"DC INPUT")?"DC":"BATTERY";
        const char *state=!strcasecmp(b.status,"Charging")?"CHARGING":!strcasecmp(b.status,"Full")?"FULL":!strcasecmp(b.status,"Discharging")?"DISCHG":"IDLE";
        snprintf(line,sizeof(line),"POWER %s %s",source,state); text(x+7,y+34,line,p_accent,1);
        if(b.voltage_uv>=0&&b.temp_tenths>=0) snprintf(line,sizeof(line),"%.3fV %.1fC",b.voltage_uv/1000000.0,b.temp_tenths/10.0);
        else strcpy(line,"VOLT/TEMP N/A");
        text(x+7,y+47,line,p_text,1);
        if(b.charge_uah>=0&&b.full_uah>0) snprintf(line,sizeof(line),"%lld/%lldMAH",b.charge_uah/1000,b.full_uah/1000);
        else strcpy(line,"CHARGE N/A");
        text(x+7,y+60,line,p_text,1);
        if(b.design_uah>0&&b.full_uah>=0) snprintf(line,sizeof(line),"SOH %d%% %.8s",(int)(b.full_uah*100/b.design_uah),b.health);
        else snprintf(line,sizeof(line),"HEALTH %.20s",b.health);
        text(x+7,y+73,line,p_text,1);
        if(b.cycle_count>=0) snprintf(line,sizeof(line),"CYCLES %d",b.cycle_count); else strcpy(line,"CYCLES N/A");
        text(x+7,y+86,line,p_text,1);
        if(b.tte_seconds>0) snprintf(line,sizeof(line),"LEFT %lldH %02lldM",b.tte_seconds/3600,(b.tte_seconds%3600)/60);
        else strcpy(line,"LEFT --");
        text(x+7,y+99,line,p_muted,1);
    }
    else if(!strcmp(a->id,"imu")) { char v[96]; imu_info(v,sizeof(v)); text(x+7,y+8,"MPU6500  /  XYZ",p_accent,1); text(x+7,y+27,v,p_text,1); }
    else if(!strcmp(a->id,"clock")) { time_t t=time(NULL); struct tm *tm=localtime(&t); char v[32]; if(tm) strftime(v,sizeof(v),"%H:%M",tm); else strcpy(v,"--:--"); text(x+7,y+8,"LOCAL TIME",p_accent,1); text(x+7,y+25,v,p_text,2); }
    else if(!strncmp(a->id,"module:",7)) { char p[512],line[100]; snprintf(p,sizeof(p),"%s/modules/%s.txt",STATE,a->id+7); FILE *f=fopen(p,"r"); text(x+7,y+8,a->id+7,p_accent,1); if(f&&fgets(line,sizeof(line),f)) { trim(line); text(x+7,y+25,line,p_text,1); } else text(x+7,y+25,"NO DATA",p_muted,1); if(f) fclose(f); }
}
static void draw_dashboard(const char *name) {
    Config c; read_config(&c);
    if(c.dark_mode) { p_bg=0x0000;p_panel=0x0000;p_accent=0x07FF;p_text=0xFFFF;p_muted=0x9CD3;p_border=0x3186; }
    else { p_bg=0xFFFF;p_panel=0xFFFF;p_accent=0x001F;p_text=0x0000;p_muted=0x4208;p_border=0xA514; }
    for(int i=0;i<W*H;i++) fb[i]=p_bg;
    rect(0,0,W,32,p_panel); rect(0,31,W,1,p_border); center_text(8,"ECHO NANO",p_accent,2);
    char title[64]; for(size_t i=0;i<strlen(name)&&i<sizeof(title)-1;i++) title[i]=(name[i]>='a'&&name[i]<='z')?name[i]-32:name[i]; title[strlen(name)<63?strlen(name):63]=0;
    center_text(39,title,p_muted,1); Widget ws[MAX_WIDGETS]; int n=load_widgets(name,ws,MAX_WIDGETS); double cpu=board_cpu_load();
    for(int i=0;i<n;i++) draw_widget(&ws[i],cpu);
    time_t t=time(NULL); struct tm *tm=localtime(&t); char v[32]; if(tm) strftime(v,sizeof(v),"%H:%M",tm); else strcpy(v,"--:--"); center_text(H-27,v,p_muted,2);
}
static void draw_test_pattern(void) {
    const uint16_t colors[]={0xF800,0x07E0,0x001F,0xFFFF,0x0000,0xFFE0,0x07FF};
    for(int y=0;y<H;y++) { uint16_t c=colors[(y*7)/H]; for(int x=0;x<W;x++) fb[y*W+x]=c; }
}
static int set_panel(int on) { if(on) { if(panel_init()<0) return -1; Config c; read_config(&c); gpio_set(gpio_fd[2],c.brightness?1:0); } else { panel_cmd(0x28,NULL,0); gpio_set(gpio_fd[2],0); } return 0; }
static int display_open(Config *c) {
    spi_fd=spi_find(); if(spi_fd<0) { perror("open SPI"); return -1; }
    uint8_t mode=SPI_MODE_0,bits=8; if(ioctl(spi_fd,SPI_IOC_WR_MODE,&mode)<0||ioctl(spi_fd,SPI_IOC_WR_BITS_PER_WORD,&bits)<0||ioctl(spi_fd,SPI_IOC_WR_MAX_SPEED_HZ,&c->speed)<0) { perror("configure SPI"); return -1; }
    gpio_fd[0]=c->dc_offset>=0?request_gpio_at(c->dc_chip,c->dc_offset,0,0):request_gpio(c->dc_name,0);
    gpio_fd[1]=c->rst_offset>=0?request_gpio_at(c->rst_chip,c->rst_offset,1,0):request_gpio(c->rst_name,1);
    gpio_fd[2]=c->bl_offset>=0?request_gpio_at(c->bl_chip,c->bl_offset,0,0):request_gpio(c->bl_name,0);
    if(gpio_fd[0]<0||gpio_fd[1]<0||gpio_fd[2]<0) { fprintf(stderr,"GPIO request failed (DC=%s:%d reset=%s:%d backlight=%s:%d). Check gpiochip permissions/pinctrl.\n",c->dc_chip,c->dc_offset,c->rst_chip,c->rst_offset,c->bl_chip,c->bl_offset); return -1; }
    gpio_fd[3]=c->te_enabled?request_gpio_at(c->te_chip,c->te_offset,0,1):-1;
    if(c->te_enabled&&gpio_fd[3]<0) fprintf(stderr,"TE input unavailable at %s offset %d; continuing unsynchronized.\n",c->te_chip,c->te_offset);
    if(gpio_fd[3]>=0) { int fl=fcntl(gpio_fd[3],F_GETFL,0); if(fl>=0) fcntl(gpio_fd[3],F_SETFL,fl|O_NONBLOCK); }
    return 0;
}
static int play_video(const char *path,int rotation) {
    int pipefd[2]; if(pipe(pipefd)<0) return -1; pid_t pid=fork(); if(pid<0) {close(pipefd[0]);close(pipefd[1]);return -1;}
    if(pid==0) { dup2(pipefd[1],STDOUT_FILENO); close(pipefd[0]); close(pipefd[1]); int ow=W,oh=H; (void)rotation; char vf[128],rate[16]; snprintf(vf,sizeof(vf),"scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2",ow,oh,ow,oh); snprintf(rate,sizeof(rate),"8"); execlp("ffmpeg","ffmpeg","-nostdin","-loglevel","error","-stream_loop","-1","-i",path,"-an","-vf",vf,"-r",rate,"-f","rawvideo","-pix_fmt","rgb565le","pipe:1",(char*)NULL); _exit(127); }
    close(pipefd[1]); FILE *f=fdopen(pipefd[0],"rb"); if(!f) {kill(pid,SIGTERM);close(pipefd[0]);return -1;}
    uint16_t frame[W*H]; while(run&&fread(frame,sizeof(frame),1,f)==1) { Config c; read_config(&c); if(!c.enabled||strcmp(c.mode,"video")) break; memcpy(fb,frame,sizeof(frame)); panel_flush(); }
    fclose(f); kill(pid,SIGTERM); waitpid(pid,NULL,0); return 0;
}
static int name_compare(const void *a,const void *b) { return strcmp((const char *)a,(const char *)b); }
/* Advance to the next template in lexicographic order, wrapping at the end. */
static void advance_template(char *current,size_t n) {
    DIR *d=opendir(TPLDIR); if(!d) return;
    struct dirent *e; char names[32][64]; int count=0;
    while((e=readdir(d))&&count<32) {
        size_t len=strlen(e->d_name);
        if(len>7&&!strcmp(e->d_name+len-7,".layout")) {
            snprintf(names[count],64,"%.*s",(int)(len-7),e->d_name);
            count++;
        }
    }
    closedir(d);
    if(!count) return;
    qsort(names,count,sizeof(names[0]),name_compare);
    int ix=-1;
    for(int i=0;i<count;i++) if(!strcmp(names[i],current)) ix=i;
    snprintf(current,n,"%s",names[(ix+1)%count]);
}
static EchoLocalSettings s_local;
static time_t s_local_mtime;
static int s_local_loaded;
static const EchoLocalSettings *local_settings(void)
{
    struct stat st;
    time_t mtime = stat(ECHO_SETTINGS_PATH, &st) == 0 ? st.st_mtime : 0;
    if (!s_local_loaded || mtime != s_local_mtime) {
        echo_local_settings_load(&s_local);
        s_local_mtime = mtime;
        s_local_loaded = 1;
    }
    return &s_local;
}

static void daemon_main(void) {
    signal(SIGTERM,on_signal); signal(SIGINT,on_signal); signal(SIGHUP,on_signal);
    Config c; if(read_config(&c)<0) { fprintf(stderr,"Missing %s\n",CFG); return; }
    /* A configured default page is what the device returns to after a
     * restart; `echodashctl page` still changes the live page and is
     * recorded in the same key, so the two never disagree. */
    const EchoLocalSettings *ls = local_settings();
    if (ls->default_page[0] && strcmp(ls->default_page, c.page)) {
        if (write_state("page", ls->default_page) == 0)
            read_config(&c);
        else
            fprintf(stderr, "Cannot apply default page %s\n",
                    ls->default_page);
    }
    if(display_open(&c)<0) return;
    unlink(ECHO_TE_STATE_PATH);
    /* The stored angle is effective from the first frame; report it as
     * pending until that frame has actually completed. */
    rot_wait=c.rotation;
    write_rotation_state("pending",c.rotation,c.rotation,"");
    char last_template[64]="",current_template[64]="",requested_template[64]=""; int last_enabled=-1,last_rotation=c.rotation; time_t last_change=0;
    /* 0 = not tried, 1 = LVGL running, -1 = init failed (fall back to legacy) */
    int lvgl_state=0, lvgl_drawn=0, lvgl_theme=-1;
    char last_lvgl_template[64]="",last_mode[32]="",last_page[32]="",last_module[40]="";
    uint64_t last_ui=0;
    while(run) {
        read_config(&c);
        /* A rotation request always gets a fresh confirmation, including for
         * the angle that is already stored. */
        int rot_req=take_rotation_request();
        if(rot_req>=0) {
            write_state("rotation",rot_req?"180":"0");
            read_config(&c);
        }
        if(c.rotation!=last_rotation||rot_req>=0) {
            int prev=last_rotation, rejected=0;
            last_rotation=c.rotation;
            rot_wait=c.rotation;
            write_rotation_state("pending",c.rotation,c.rotation,"");
            if(c.enabled&&strcmp(c.mode,"off")) {
                if(panel_init()<0) {
                    write_rotation_state("error",prev,c.rotation,"panel re-initialisation failed");
                    rot_wait=-1; rejected=1;
                    fprintf(stderr,"Unable to apply %d-degree panel rotation: %s\n",c.rotation,strerror(errno));
                } else fprintf(stderr,"Panel rotation set to %d degrees.\n",c.rotation);
            } else {
                write_rotation_state("error",prev,c.rotation,"the display is switched off");
                rot_wait=-1; rejected=1;
            }
            /* A refused angle must not stay in the config: the stored value
             * has to describe what the panel can actually draw. */
            if(rejected) {
                if(prev!=c.rotation) write_state("rotation",prev?"180":"0");
                last_rotation=prev;
                c.rotation=prev;
            }
            if(lvgl_state>0) lvgl_port_invalidate();
            last_template[0]=0;
            lvgl_drawn=0;
        }
        if(strcmp(last_mode,c.mode)) {
            snprintf(last_mode,sizeof(last_mode),"%s",c.mode);
            if(!strcmp(c.mode,"template")) write_renderer_state("legacy");
            else if(!strcmp(c.mode,"lvgl")) write_renderer_state("lvgl");
            else write_renderer_state("mode=%s",c.mode);
        }
        if(strcmp(c.mode,"lvgl")) lvgl_drawn=0;
        if(strcmp(requested_template,c.active)) { snprintf(requested_template,sizeof(requested_template),"%s",c.active); snprintf(current_template,sizeof(current_template),"%s",c.active); last_change=time(NULL); }
        if(!c.enabled||!strcmp(c.mode,"off")) { if(last_enabled!=0) set_panel(0); last_enabled=0; sleep(1); continue; }
        if(last_enabled!=1) { set_panel(1); last_enabled=1; if(lvgl_state>0) lvgl_port_invalidate(); }
        if(!strcmp(c.mode,"video")&&c.video[0]) { play_video(c.video,c.rotation); sleep(1); continue; }
        if(!strcmp(c.mode,"test")) { draw_test_pattern(); if(panel_flush()<0) fprintf(stderr,"Panel color-test frame failed: %s\n",strerror(errno)); sleep(1); continue; }
        if(!strcmp(c.mode,"lvgl")) {
            if(lvgl_state==0) {
                lvgl_ui_set_template_dir(TPLDIR);
                if(lvgl_port_init(hw_flush_area,NULL)==0) {
                    lvgl_state=1;
                    echo_provider_start_all();
                    echo_module_start_all();
                    if(dashboard_data_start()<0) fprintf(stderr,"LVGL dashboard data sampler failed to start; cards will remain empty.\n");
                    dashboard_data_set_module(c.module);
                    ui_runtime_init();
                    ui_runtime_show(c.page[0]?c.page:"dashboard");
                    write_renderer_state("lvgl");
                    fprintf(stderr,"LVGL display port initialised; rendering %dx%d RGB565.\n",W,H);
                } else {
                    lvgl_state=-1;
                    write_renderer_state("legacy-fallback: LVGL display port init failed (%s)",strerror(errno));
                    fprintf(stderr,"LVGL display port init failed; using the legacy renderer.\n");
                }
            }
            if(lvgl_state>0) {
                if(c.interval>0&&time(NULL)-last_change>=c.interval) { advance_template(current_template,sizeof(current_template)); last_change=time(NULL); }
                if(c.dark_mode!=lvgl_theme) { ui_runtime_set_theme(c.dark_mode); lvgl_theme=c.dark_mode; fprintf(stderr,"LVGL theme: %s\n",c.dark_mode?"dark":"light"); }
                if(strcmp(last_page,c.page)) {
                    if(ui_runtime_show(c.page)<0) { fprintf(stderr,"UI page '%s' unknown; using dashboard.\n",c.page); ui_runtime_show("dashboard"); }
                    else fprintf(stderr,"UI page: %s\n",c.page);
                    snprintf(last_page,sizeof(last_page),"%s",c.page);
                    lvgl_drawn=0;
                }
                if(strcmp(last_lvgl_template,current_template)) {
                    lvgl_ui_reload(current_template);
                    snprintf(last_lvgl_template,sizeof(last_lvgl_template),"%s",current_template);
                    lvgl_drawn=0;
                    fprintf(stderr,"LVGL template: %s\n",current_template);
                }
                if(strcmp(last_module,c.module)) {
                    dashboard_data_set_module(c.module);
                    snprintf(last_module,sizeof(last_module),"%s",c.module);
                    fprintf(stderr,"UI module: %s\n",c.module[0]?c.module:"(none)");
                }
                if(!lvgl_drawn) { lvgl_port_invalidate(); lvgl_drawn=1; }
                uint64_t now=monotonic_ms();
                /* Run the UI pass every 100 ms so a page's own 300 ms throttle
                 * lands on 300 ms, not on the next 200 ms poll (which made the
                 * IMU page update at ~2.4 Hz instead of the specified ~3.3 Hz).
                 * The per-page throttle still decides how often the widgets are
                 * actually touched. */
                if(now-last_ui>=100) {
                    DashboardSnapshot snapshot; dashboard_data_snapshot(&snapshot);
                    ui_runtime_update(&snapshot);
                    EchoUiInfo info; memset(&info,0,sizeof(info));
                    info.dark_mode=c.dark_mode; info.rotation=c.rotation;
                    const EchoLocalSettings *ls=local_settings();
                    info.refresh_seconds=ls->refresh_seconds;
                    snprintf(info.default_page,sizeof(info.default_page),"%s",ls->default_page);
                    snprintf(info.time_format,sizeof(info.time_format),"%s",ls->time_format);
                    snprintf(info.date_format,sizeof(info.date_format),"%s",ls->date_format);
                    snprintf(info.units,sizeof(info.units),"%s",ls->units);
                    snprintf(info.page,sizeof(info.page),"%s",c.page);
                    snprintf(info.renderer,sizeof(info.renderer),"LVGL");
                    { const char *ver=ECHO_APP_VERSION; size_t vn=strlen(ver);
                      if(vn>=sizeof(info.version)) vn=sizeof(info.version)-1;
                      memcpy(info.version,ver,vn); info.version[vn]=0; }
#if defined(__aarch64__)
                    snprintf(info.build,sizeof(info.build),"aarch64");
#else
                    snprintf(info.build,sizeof(info.build),"x86_64");
#endif
                    snprintf(info.module_name,sizeof(info.module_name),"%s",c.module);
                    struct sysinfo si;
                    if(sysinfo(&si)==0) info.uptime_s=(uint64_t)si.uptime;
                    info.imu_cal_gyro=snapshot.imu_cal_gyro;
                    info.imu_cal_accel=snapshot.imu_cal_accel;
                    info.imu_rate_hz=snapshot.imu_rate_hz;
                    snprintf(info.net_state,sizeof(info.net_state),"%s",snapshot.net.state);
                    snprintf(info.net_ifname,sizeof(info.net_ifname),"%s",snapshot.net.ifname);
                    snprintf(info.net_ssid,sizeof(info.net_ssid),"%s",snapshot.net.ssid);
                    snprintf(info.net_ip,sizeof(info.net_ip),"%s",snapshot.net.ip);
                    snprintf(info.weather_place,sizeof(info.weather_place),"%s",snapshot.weather.place);
                    snprintf(info.weather_state,sizeof(info.weather_state),"%s",snapshot.weather.state);
                    snprintf(info.weather_temp,sizeof(info.weather_temp),"%s",snapshot.weather.temperature);
                    snprintf(info.weather_updated,sizeof(info.weather_updated),"%s",snapshot.weather.updated);
                    snprintf(info.weather_mode,sizeof(info.weather_mode),"%s",snapshot.weather.mode);
                    int mc=echo_module_count(); if(mc>ECHO_UI_MAX_MODULES) mc=ECHO_UI_MAX_MODULES;
                    info.module_count=mc;
                    for(int mi=0;mi<mc;mi++) {
                        EchoModule *mm=echo_module_at(mi); if(!mm) continue;
                        snprintf(info.modules[mi].id,sizeof(info.modules[mi].id),"%s",mm->id);
                        snprintf(info.modules[mi].name,sizeof(info.modules[mi].name),"%s",mm->name);
                        snprintf(info.modules[mi].version,sizeof(info.modules[mi].version),"%s",mm->version?mm->version:"");
                        snprintf(info.modules[mi].icon,sizeof(info.modules[mi].icon),"%s",mm->icon?mm->icon:"");
                        snprintf(info.modules[mi].description,sizeof(info.modules[mi].description),"%s",mm->description?mm->description:"");
                        snprintf(info.modules[mi].ui_page,sizeof(info.modules[mi].ui_page),"%s",mm->ui_page?mm->ui_page:"");
                        info.modules[mi].state=mm->state;
                    }
                    ui_runtime_set_info(&info);
                    last_ui=now;
                }
                uint32_t idle=lvgl_port_timer_handler();
                if(idle>50) idle=50;
                msleep(idle?idle:5);
                last_template[0]=0;
                continue;
            }
        }
        if(c.interval>0&&time(NULL)-last_change>=c.interval) { advance_template(current_template,sizeof(current_template)); last_change=time(NULL); }
        if(strcmp(last_template,current_template)||time(NULL)%2==0) { draw_dashboard(current_template); if(panel_flush()<0) fprintf(stderr,"Panel dashboard frame failed: %s\n",strerror(errno)); else { static int reported=0; if(!reported) { fprintf(stderr,"Panel initialized; first %dx%d RGB565 frame transferred.\n",W,H); reported=1; } } snprintf(last_template,sizeof(last_template),"%s",current_template); }
        sleep(1);
    }
    dashboard_data_stop();
    echo_module_stop_all();
    echo_provider_stop_all();
    ui_runtime_destroy();
    set_panel(0); for(int i=0;i<4;i++) if(gpio_fd[i]>=0) close(gpio_fd[i]); if(spi_fd>=0) close(spi_fd);
}

static void status_cmd(void) {
    Config c; read_config(&c); printf("Echo Nano NV3007 Display\n  resolution: %dx%d (GRAM %d columns, X offset %d)\n  mode: %s\n  enabled: %s\n  template: %s\n  SPI: %s (%d Hz)\n  GPIO: DC=%s:%d reset=%s:%d backlight=%s:%d\n  TE: %s (%s:%d)\n  rotation: %d degrees\n  page: %s\n  module: %s\n",W,H,GRAM_WIDTH,X_OFFSET,c.mode,c.enabled?"yes":"no",c.active,c.spi,c.speed,c.dc_chip,c.dc_offset,c.rst_chip,c.rst_offset,c.bl_chip,c.bl_offset,c.te_enabled?"enabled":"disabled",c.te_chip,c.te_offset,c.rotation,c.page,c.module[0]?c.module:"(none)");
    DIR *d=opendir("/dev"); int count=0,cs0=0; if(d) { struct dirent *e; while((e=readdir(d))) if(!strncmp(e->d_name,"spidev",6)) {printf("  available: /dev/%s\n",e->d_name); count++; size_t n=strlen(e->d_name); if(n>2&&e->d_name[n-2]=='.'&&e->d_name[n-1]=='0')cs0++;} closedir(d); }
    printf("  spidev count: %d total, %d chip-select-0 (auto requires exactly one CS0 device)\n",count,cs0);
    const char *names[]={c.dc_name,c.rst_name,c.bl_name}; for(int i=0;i<3;i++) { char p[128]; unsigned o; if(line_info_by_name(names[i],p,sizeof(p),&o)==0) printf("  GPIO %-4s: named at %s offset %u\n",names[i],p,o); else printf("  GPIO %-4s: name absent; configured chip/offset above\n",names[i]); }
    char b[64]; board_battery_summary(b,sizeof(b)); printf("  UPS battery: %s\n",b); char imu[96]; imu_info(imu,sizeof(imu)); printf("  IMU IIO raw: %s\n",imu);
    char rs[192]=""; read_renderer_state(rs,sizeof(rs)); printf("  renderer runtime: %s\n",rs[0]?rs:"unknown (service not running)");
    char ts[256]=""; FILE *tf=fopen(ECHO_TE_STATE_PATH,"r"); if(tf) { if(fgets(ts,sizeof(ts),tf)) trim(ts); fclose(tf); } printf("  TE runtime: %s\n",ts[0]?ts:"unavailable (service not running)");
    char is[192]=""; FILE *sf=fopen(ECHO_IMU_STATE_PATH,"r"); if(sf) { if(fgets(is,sizeof(is),sf)) trim(is); fclose(sf); } printf("  IMU daemon state: %s\n",is[0]?is:"unavailable");
}
/* Exercises the same sampler thread used by the LVGL dashboard and prints one
 * coherent snapshot.  Useful for headless acceptance checks on the board. */
static void sample_cmd(void) {
    echo_provider_start_all();
    if(dashboard_data_start()<0) { echo_provider_stop_all(); return; }
    Config c; read_config(&c); Widget ws[MAX_WIDGETS]; int n=load_widgets(c.active,ws,MAX_WIDGETS);
    for(int i=0;i<n;i++) if(!strncmp(ws[i].id,"module:",7)) { dashboard_data_set_module(ws[i].id+7); break; }
    sleep(3);
    DashboardSnapshot s; dashboard_data_snapshot(&s);
    printf("Dashboard snapshot\n  seq: %llu\n  clock: %s\n  date: %s (%s, %d-%02d-%02d)\n  CPU: %s (%.1f%%)\n  RAM: %s (%.1f%%, %s/%s)\n",
           (unsigned long long)s.seq,s.clock_hm,s.date,s.weekday,
           s.date_year,s.date_month,s.date_day,
           s.cpu_valid?"valid":"N/A",s.cpu_percent,
           s.ram_valid?"valid":"N/A",(double)s.ram_percent,s.ram_used,s.ram_total);
    if(s.battery_valid) printf("  battery: %d%% %s %s %.3fV %.1fC\n",s.battery.capacity,s.battery.status,s.battery.supply,s.battery.voltage_uv/1000000.0,s.battery.temp_tenths/10.0);
    else printf("  battery: N/A\n");
    if(s.imu_valid) printf("  IMU: valid pose=%s accel=(%.2f %.2f %.2f) m/s2 gyro=(%.3f %.3f %.3f) rad/s temp=%.1fC roll=%.1f pitch=%.1f yaw=%.1f reads=%llu failed=%llu\n",
           s.pose_valid?"yes":"no",s.accel_mps2[0],s.accel_mps2[1],s.accel_mps2[2],
           s.gyro_rps[0],s.gyro_rps[1],s.gyro_rps[2],s.temperature_c,
           s.roll_deg,s.pitch_deg,s.yaw_deg,
           (unsigned long long)s.imu_reads_ok,(unsigned long long)s.imu_reads_failed);
    else printf("  IMU: N/A (%s) reads=%llu failed=%llu\n",s.imu_status,(unsigned long long)s.imu_reads_ok,(unsigned long long)s.imu_reads_failed);
    if(s.module_valid) printf("  module %s: %s\n",s.module_name,s.module_text);
    char sig[32] = "n/a";
    if(s.net.signal_pct>=0) snprintf(sig,sizeof(sig),"%d%% (nm)",s.net.signal_pct);
    else if(s.net.signal_dbm>-32768) snprintf(sig,sizeof(sig),"%d dBm",s.net.signal_dbm);
    printf("  network: %s if=%s ssid=%s ip=%s gw=%s dns=%s signal=%s rx=%s tx=%s up=%llus\n",
           s.net.state,s.net.ifname,s.net.ssid,s.net.ip,s.net.gateway,s.net.dns,
           sig,s.net.rx_rate,s.net.tx_rate,
           (unsigned long long)s.net.uptime_s);
    printf("  weather: %s %s %s %s hum=%s wind=%s updated=%s%s%s\n",
           s.weather.state,s.weather.place,s.weather.temperature,
           s.weather.description,s.weather.humidity,s.weather.wind,
           s.weather.updated,s.weather.error[0]?" error=":"",s.weather.error);
    printf("  calendar: %s count=%d errors=%d updated=%s\n",
           s.calendar.present?"present":"missing",s.calendar.count,
           s.calendar.errors,s.calendar.updated);
    for(int i=0;i<s.calendar.count;i++)
        printf("    %s %s\n",s.calendar.when[i],s.calendar.title[i]);
    printf("  todo: %s count=%d open=%d errors=%d stale=%s updated=%s\n",
           s.todo.present?"present":"missing",s.todo.count,s.todo.open,
           s.todo.errors,s.todo.stale?"yes":"no",s.todo.updated);
    for(int i=0;i<s.todo.count && i<ECHO_TODO_MAX;i++)
        printf("    [%c] %s\n",s.todo.done[i]?'x':' ',s.todo.text[i]);
    printf("  log: %s window=%d errors=%d te=%s misses=%llu note=%s\n",
           s.log_info.valid?"valid":"unavailable",s.log_info.window,
           s.log_info.errors,s.log_info.te_valid?"valid":"unavailable",
           (unsigned long long)s.log_info.te_misses,s.log_info.note);
    for(int i=0;i<s.log_info.lines;i++)
        printf("    %s\n",s.log_info.line[i]);
    dashboard_data_stop();
    echo_provider_stop_all();
}
static void battery_cmd(void) {
    BatteryData b; board_battery_read(&b);
    printf("BQ27220 battery (%s %s)\n  present: %s\n  source: %s\n  status: %s\n  capacity: %d%% (%s)\n  health: %s\n  voltage: %.3f V\n  temperature: %.1f C\n  charge now/full/design: %lld / %lld / %lld mAh\n  cycle count: %d\n  current now/average: %lld / %lld uA\n  average power: %lld uW\n",b.manufacturer,b.model,b.present?"yes":"no",b.supply,b.status,b.capacity,b.capacity_level,b.health,b.voltage_uv/1000000.0,b.temp_tenths/10.0,b.charge_uah/1000,b.full_uah/1000,b.design_uah/1000,b.cycle_count,b.current_ua,b.current_avg_ua,b.power_avg_uw);
    printf("  time to empty: "); if(b.tte_seconds>0) printf("%lld seconds\n",b.tte_seconds); else puts("unavailable");
    printf("  time to full: "); if(b.ttf_seconds>0) printf("%lld seconds\n",b.ttf_seconds); else puts("unavailable");
    if(b.design_uah>0&&b.full_uah>=0) printf("  estimated state of health: %d%%\n",(int)(b.full_uah*100/b.design_uah));
}
static void templates_cmd(void) { DIR *d=opendir(TPLDIR); if(!d) {puts("No templates installed");return;} struct dirent *e; puts("Templates:"); while((e=readdir(d))) {size_t n=strlen(e->d_name);if(n>7&&!strcmp(e->d_name+n-7,".layout")) printf("  %.*s\n",(int)n-7,e->d_name);}closedir(d); }
static int save_layout(const char *name,Widget *w,int n) { char p[128],tmp[160]; if(snprintf(p,sizeof(p),"%s/%s.layout",TPLDIR,name)>=(int)sizeof(p))return -1;snprintf(tmp,sizeof(tmp),"%s.tmp",p);FILE *f=fopen(tmp,"w");if(!f)return -1;for(int i=0;i<n;i++)fprintf(f,"%s %d %d %d %d\n",w[i].id,w[i].x,w[i].y,w[i].w,w[i].h);fclose(f);return rename(tmp,p); }
static int valid_template(const char *s) { if(!s||!*s||strlen(s)>48) return 0; for(;*s;s++) if(!((*s>='a'&&*s<='z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_')) return 0; return 1; }
static int valid_widget(const char *s) { return !strcmp(s,"cpu")||!strcmp(s,"ram")||!strcmp(s,"battery")||!strcmp(s,"imu")||!strcmp(s,"clock")||(!strncmp(s,"module:",7)&&valid_template(s+7)); }
static int create_template(const char *name) {
    if(!valid_template(name)) { fprintf(stderr,"Template names may use lowercase letters, digits, _ and -.\n"); return -1; }
    char p[512]; snprintf(p,sizeof(p),"%s/%s.layout",TPLDIR,name); if(access(p,F_OK)==0) { fprintf(stderr,"Template already exists: %s\n",name); return -1; }
    Widget w[MAX_WIDGETS]; int n=load_widgets("minimal",w,MAX_WIDGETS); return save_layout(name,w,n);
}
static int add_widget(const char *name,const char *id,int x,int y,int width,int height) {
    if(!valid_template(name)||!valid_widget(id)||width<8||height<8||x<0||y<0||x>=W||y>=H) return -1;
    if(x+width>W)width=W-x;
    if(y+height>H)height=H-y;
    Widget w[MAX_WIDGETS]; int n=load_widgets(name,w,MAX_WIDGETS); if(n>=MAX_WIDGETS) return -1;
    snprintf(w[n].id,sizeof(w[n].id),"%s",id); w[n].x=x;w[n].y=y;w[n].w=width;w[n].h=height;return save_layout(name,w,n+1);
}
static int remove_widget(const char *name,int index) {
    if(!valid_template(name))return -1;
    Widget w[MAX_WIDGETS];int n=load_widgets(name,w,MAX_WIDGETS);if(index<1||index>n)return -1;
    for(int i=index-1;i<n-1;i++)w[i]=w[i+1];
    return save_layout(name,w,n-1);
}
static void draw_editor(Widget *w,int n,int selected) {
    printf("\033[2J\033[H"); puts("Echo Nano layout editor  |  142 x 428 px"); puts("Mouse drag or arrows: move  Tab: select  Enter: save  q: exit");
    puts("Canvas: 35 x 27 cells (4 x 16 panel pixels)"); char canvas[27][36];for(int y=0;y<27;y++){memset(canvas[y],'.',35);canvas[y][35]=0;}
    for(int i=0;i<n;i++){int x0=w[i].x/4,y0=w[i].y/16,x1=(w[i].x+w[i].w)/4,y1=(w[i].y+w[i].h)/16;for(int y=y0;y<=y1&&y<27;y++)for(int x=x0;x<=x1&&x<35;x++)if(x>=0&&y>=0)canvas[y][x]=(i==selected)?'#':'+';}
    for(int y=0;y<27;y++) printf("%s\n",canvas[y]);
    printf("Selected %d/%d: %s x=%d y=%d w=%d h=%d\n",selected+1,n,w[selected].id,w[selected].x,w[selected].y,w[selected].w,w[selected].h);
}
static void clamp_widget(Widget *w) {
    if(w->x<0)w->x=0;
    if(w->y<0)w->y=0;
    if(w->x+w->w>W)w->x=W-w->w;
    if(w->y+w->h>H)w->y=H-w->h;
}
static void editor_cmd(const char *name) {
    Widget w[MAX_WIDGETS]; int n=load_widgets(name,w,MAX_WIDGETS); if(!n){puts("No widgets in this template");return;} int sel=0,drag=0,dx=0,dy=0; struct termios oldt,newt; int raw=0; if(isatty(STDIN_FILENO)&&tcgetattr(STDIN_FILENO,&oldt)==0){newt=oldt;newt.c_lflag&=(tcflag_t)~(ICANON|ECHO);newt.c_cc[VMIN]=1;newt.c_cc[VTIME]=0;if(tcsetattr(STDIN_FILENO,TCSANOW,&newt)==0)raw=1;} if(raw)printf("\033[?1002h\033[?1006h"); draw_editor(w,n,sel);
    while(1) { int c=getchar(); if(c=='q'||c=='Q') break; if(c==9) {sel=(sel+1)%n;}
        else if(c==27) { int a=getchar(),b=getchar(); if(a=='['&&b=='A')w[sel].y--; else if(a=='['&&b=='B')w[sel].y++; else if(a=='['&&b=='C')w[sel].x++; else if(a=='['&&b=='D')w[sel].x--; else if(a=='['&&b=='<') { char seq[64]; int i=0,term=0; while(i<(int)sizeof(seq)-1) { int z=getchar(); if(z==EOF)break; if(z=='M'||z=='m'){term=z;break;} seq[i++]=(char)z; } seq[i]=0; int btn=0,mx=0,my=0; if(term&&sscanf(seq,"%d;%d;%d",&btn,&mx,&my)==3) { int px=(mx-1)*4,py=(my-4)*16; if(term=='m')drag=0; else if(btn&32) { if(drag) {w[sel].x=px-dx;w[sel].y=py-dy;} } else if((btn&3)==0&&my>=4&&my<22) { int hit=-1; for(int k=n-1;k>=0;k--) if(px>=w[k].x&&px<w[k].x+w[k].w&&py>=w[k].y&&py<w[k].y+w[k].h){hit=k;break;} if(hit>=0) {sel=hit;dx=px-w[sel].x;dy=py-w[sel].y;drag=1;} } } } }
        else if(c=='\n'||c=='\r') { if(save_layout(name,w,n)==0) puts("Saved."); else perror("save layout"); }
        else if(c=='H')w[sel].x-=8; else if(c=='L')w[sel].x+=8; else if(c=='K')w[sel].y-=8; else if(c=='J')w[sel].y+=8;
        else if(c=='h')w[sel].x--; else if(c=='l')w[sel].x++; else if(c=='k')w[sel].y--; else if(c=='j')w[sel].y++;
        clamp_widget(&w[sel]);
        draw_editor(w,n,sel);
    }
    if(raw) { printf("\033[?1002l\033[?1006l"); tcsetattr(STDIN_FILENO,TCSANOW,&oldt); }
}
/* ---- IMU calibration and status ---------------------------------------- */
static int imu_cli_lock(int verbose) {
    int fd=open(ECHO_IMU_LOCK_PATH,O_RDWR|O_CREAT|O_CLOEXEC,0664);
    if(fd<0) { if(verbose) fprintf(stderr,"Cannot open IMU lock %s: %s\n",ECHO_IMU_LOCK_PATH,strerror(errno)); return -1; }
    if(flock(fd,LOCK_EX|LOCK_NB)<0) {
        if(verbose) fprintf(stderr,"IMU is in use by the dashboard or another calibration.\n"
                                   "Stop echo-nano-display first: sudo systemctl stop echo-nano-display\n");
        close(fd); errno=EBUSY; return -1;
    }
    return fd;
}
static void imu_cli_unlock(int fd) { if(fd>=0) { flock(fd,LOCK_UN); close(fd); } }
static int imu_progress(const char *message,void *user) {
    int tty=*(int*)user;
    if(strstr(message,"press Enter")) {
        printf("\n%s\n",message); fflush(stdout);
        int c; do { c=getchar(); } while(c!='\n'&&c!=EOF);
        return c==EOF?-1:0;
    }
    if(tty) { printf("\r%-72.72s",message); fflush(stdout); }
    else printf("%s\n",message);
    return 0;
}
static void imu_status_cmd(void) {
    int iio_found = 0;
    for (int i = 0; i < 10 && !iio_found; i++) {
        char np[80]; snprintf(np, sizeof(np),
                              "/sys/bus/iio/devices/iio:device%d/name", i);
        FILE *nf = fopen(np, "r");
        if (!nf) continue;
        char nm[32] = "";
        if (fscanf(nf, "%31s", nm) == 1 && !strcmp(nm, "mpu6500"))
            iio_found = 1;
        fclose(nf);
    }
    printf("Echo Nano IMU\n  device: %s\n  calibration: %s\n",
           iio_found ? "IIO mpu6500 (kernel driver, preferred)"
                     : ECHO_IMU_DEFAULT_I2C_DEVICE " address 0x68 (userspace i2c-dev)",
           ECHO_IMU_CAL_PATH);
    struct stat st;
    if(stat(ECHO_IMU_CAL_PATH,&st)==0)
        printf("  calibration file: present, %lld bytes, modified %s",
               (long long)st.st_size,ctime(&st.st_mtime));
    else
        printf("  calibration file: absent (%s)\n",strerror(errno));

    EchoImu probe; memset(&probe,0,sizeof(probe));
    if(echo_imu_load_calibration(&probe,ECHO_IMU_CAL_PATH)==0) {
        printf("  calibration valid: gyro=%s accel=%s%s\n",
               probe.cal.gyro_valid?"yes":"no",probe.cal.accel_valid?"yes":"no",
               probe.cal.accel_six_position?" (six-position)":" (static level)");
        printf("  gyro bias: %.4f %.4f %.4f rad/s\n",
               probe.cal.gyro_bias_rps[0],probe.cal.gyro_bias_rps[1],probe.cal.gyro_bias_rps[2]);
        printf("  accel bias/scale: %.4f %.4f %.4f / %.5f %.5f %.5f\n",
               probe.cal.accel_bias_mps2[0],probe.cal.accel_bias_mps2[1],probe.cal.accel_bias_mps2[2],
               probe.cal.accel_scale[0],probe.cal.accel_scale[1],probe.cal.accel_scale[2]);
        printf("  samples: gyro=%u accel=%u\n",
               probe.cal.gyro_samples,probe.cal.accel_samples);
    } else if(errno==ENOENT) {
        printf("  calibration valid: no (run: echodashctl imu calibrate)\n");
    } else {
        printf("  calibration valid: NO - %s\n",echo_imu_last_error(&probe));
    }

    char state[192]=""; FILE *f=fopen(ECHO_IMU_STATE_PATH,"r");
    if(f) { if(fgets(state,sizeof(state),f)) trim(state); fclose(f); }
    printf("  daemon state: %s\n",state[0]?state:"unavailable (daemon not running)");

    int lock=imu_cli_lock(0);
    if(lock>=0) {
        EchoImu imu; EchoImuConfig cfg;
        echo_imu_default_config(&cfg); cfg.calibration_path=ECHO_IMU_CAL_PATH;
        if(echo_imu_init(&imu,&cfg)==0) {
            EchoImuStatus s; if(echo_imu_get_status(&imu,&s)==0)
                printf("  live: WHO_AM_I=0x%02X state=%s rate=%u Hz\n",
                       s.who_am_i,echo_imu_state_name(s.state),(unsigned)s.sample_rate_hz);
            echo_imu_deinit(&imu);
        } else printf("  live: unavailable - %s\n",echo_imu_last_error(&imu));
        imu_cli_unlock(lock);
    }
    char renderer[192]=""; read_renderer_state(renderer,sizeof(renderer));
    printf("  renderer: %s\n",renderer[0]?renderer:"unknown (service not running)");
}
static int imu_calibrate_cmd(const char *mode,unsigned seconds) {
    unsigned flags; const char *instructions;
    if(!mode||!strcmp(mode,"all")) { flags=ECHO_IMU_CAL_GYRO|ECHO_IMU_CAL_ACCEL;
        instructions="Keep the board still and level on one face for the whole run.\n"
                     "This is gyro bias + static-level accelerometer calibration, not six-position."; }
    else if(!strcmp(mode,"gyro")) { flags=ECHO_IMU_CAL_GYRO;
        instructions="Keep the board still; gyro bias needs no special orientation."; }
    else if(!strcmp(mode,"accel")) { flags=ECHO_IMU_CAL_ACCEL;
        instructions="Keep the board still and level on one face; gravity reference is 1 g."; }
    else if(!strcmp(mode,"six")) { flags=ECHO_IMU_CAL_ACCEL_SIX;
        instructions="Six-position calibration: you will be prompted for +X,-X,+Y,-Y,+Z,-Z up."; }
    else { fprintf(stderr,"Unknown calibration mode '%s' (gyro, accel, all, six)\n",mode); return 2; }
    if((flags&ECHO_IMU_CAL_ACCEL_SIX)&&!isatty(STDIN_FILENO)) {
        fprintf(stderr,"Six-position calibration needs an interactive terminal.\n"); return 2;
    }
    if(seconds==0) seconds=(flags&ECHO_IMU_CAL_ACCEL_SIX)?2:3;
    if(seconds<1) seconds=1;
    if(seconds>60) seconds=60;

    int lock=imu_cli_lock(1); if(lock<0) return 1;
    EchoImu imu; EchoImuConfig cfg; echo_imu_default_config(&cfg); cfg.calibration_path=ECHO_IMU_CAL_PATH;
    if(echo_imu_init(&imu,&cfg)<0) {
        fprintf(stderr,"IMU open failed: %s\n",echo_imu_last_error(&imu));
        imu_cli_unlock(lock); return 1;
    }
    printf("IMU calibration: %s (%u s)\n%s\n",mode,seconds,instructions); fflush(stdout);
    int tty=isatty(STDOUT_FILENO);
    if(echo_imu_calibrate(&imu,flags,seconds*1000,imu_progress,&tty)<0) {
        if(tty) putchar('\n');
        fprintf(stderr,"Calibration failed: %s\n",echo_imu_last_error(&imu));
        echo_imu_deinit(&imu); imu_cli_unlock(lock); return 1;
    }
    if(tty) putchar('\n');
    printf("Result: gyro=%s accel=%s%s\n",
           imu.cal.gyro_valid?"yes":"no",imu.cal.accel_valid?"yes":"no",
           imu.cal.accel_six_position?" (six-position)":" (static level)");
    if(echo_imu_save_calibration(&imu,ECHO_IMU_CAL_PATH)<0) {
        fprintf(stderr,"Cannot save calibration to %s: %s\n",ECHO_IMU_CAL_PATH,strerror(errno));
        echo_imu_deinit(&imu); imu_cli_unlock(lock); return 1;
    }
    if(echo_imu_load_calibration(&imu,ECHO_IMU_CAL_PATH)<0) {
        fprintf(stderr,"Saved file did not reload cleanly: %s\n",echo_imu_last_error(&imu));
        echo_imu_deinit(&imu); imu_cli_unlock(lock); return 1;
    }
    EchoImuStatus s;
    if(echo_imu_get_status(&imu,&s)==0&&(flags&ECHO_IMU_CAL_GYRO)&&!s.calibration.gyro_valid) {
        fprintf(stderr,"Reload verification failed: gyro calibration missing\n");
        echo_imu_deinit(&imu); imu_cli_unlock(lock); return 1;
    }
    printf("Saved and reloaded: %s\n",ECHO_IMU_CAL_PATH);
    echo_imu_deinit(&imu); imu_cli_unlock(lock); return 0;
}
static int imu_reset_cmd(void) {
    int lock=imu_cli_lock(1); if(lock<0) return 1;
    char backup[256]; time_t now=time(NULL);
    snprintf(backup,sizeof(backup),"%s.bak.%ld",ECHO_IMU_CAL_PATH,(long)now);
    if(rename(ECHO_IMU_CAL_PATH,backup)==0) printf("Calibration moved to %s\n",backup);
    else if(errno==ENOENT) printf("No calibration file to reset.\n");
    else { fprintf(stderr,"Cannot reset %s: %s\n",ECHO_IMU_CAL_PATH,strerror(errno)); imu_cli_unlock(lock); return 1; }
    unlink(ECHO_IMU_STATE_PATH);
    imu_cli_unlock(lock); return 0;
}
static void te_cmd(void) {
    Config c; read_config(&c);
    printf("Echo Nano NV3007 TE\n  configured: %s at %s offset %d\n",
           c.te_enabled?"enabled":"disabled",c.te_chip,c.te_offset);
    char path[128]; unsigned off=0;
    if(line_info_by_name("PE13",path,sizeof(path),&off)==0)
        printf("  gpio name:  PE13 at %s offset %u\n",path,off);
    else
        printf("  gpio name:  PE13 not found by name; using configured chip/offset\n");

    char state[256]=""; FILE *f=fopen(ECHO_TE_STATE_PATH,"r");
    if(f) { if(fgets(state,sizeof(state),f)) trim(state); fclose(f); }
    printf("  daemon:     %s\n",state[0]?state:"unavailable (service not running)");

    f=fopen("/sys/kernel/debug/gpio","r");
    if(f) {
        char line[512]; int found=0;
        while(fgets(line,sizeof(line),f)) {
            if(strstr(line,"gpio-141")||strstr(line,"echo-nano-display")) {
                trim(line); printf("  kernel:     %s\n",line); found=1;
            }
        }
        fclose(f);
        if(!found) printf("  kernel:     no gpio-141/echo-nano-display line (need root?)\n");
    } else {
        printf("  kernel:     /sys/kernel/debug/gpio unreadable (%s)\n",strerror(errno));
    }

    f=fopen("/proc/interrupts","r");
    if(f) {
        char line[512]; int found=0;
        while(fgets(line,sizeof(line),f)) {
            if(strstr(line,"echo-nano-display")) { trim(line); printf("  interrupt:  %s\n",line); found=1; }
        }
        fclose(f);
        if(!found) printf("  interrupt:  no echo-nano-display IRQ line\n");
    }
    printf("  note: TE edges are counted in te.state; the standalone\n"
           "        tests/te_probe tool performs register/level experiments\n"
           "        with the service stopped.\n");
}
static int copy_bytes(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in)
        return -1;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", dst, (long)getpid());
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    char buf[4096];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = 0;
            break;
        }
    }
    if (ferror(in))
        ok = 0;
    fclose(in);
    if (fflush(out) != 0)
        ok = 0;
    if (fclose(out) != 0)
        ok = 0;
    if (!ok) {
        unlink(tmp);
        return -1;
    }
    chmod(tmp, 0644);
    if (rename(tmp, dst) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static void read_screen_status(char *state, size_t sn, uint64_t *hash,
                               char *message, size_t mn)
{
    state[0] = 0;
    message[0] = 0;
    if (hash)
        *hash = 0;
    FILE *f = fopen(ECHO_SCREEN_STATUS_PATH, "r");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        trim(line);
        if (!strncmp(line, "state=", 6))
            snprintf(state, sn, "%s", line + 6);
        else if (!strncmp(line, "hash=", 5) && hash)
            *hash = strtoull(line + 5, NULL, 16);
        else if (!strncmp(line, "message=", 8))
            snprintf(message, mn, "%s", line + 8);
    }
    fclose(f);
}

static int write_screen_status(const char *state, uint64_t hash,
                               const char *name, const char *message)
{
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_SCREEN_STATUS_PATH,
             (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    fprintf(f, "state=%s\nhash=%016llx\nname=%s\nfile=%s\ntime=%lld\n",
            state, (unsigned long long)hash, name ? name : "",
            ECHO_SCREEN_ACTIVE_PATH, (long long)time(NULL));
    if (message)
        fprintf(f, "message=%s\n", message);
    fclose(f);
    if (rename(tmp, ECHO_SCREEN_STATUS_PATH) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* One screen transaction at a time, across every process that can reach the
 * state directory (Studio, echodashctl, deploy scripts).  A POSIX record lock
 * is released by the kernel when the holder exits, so a crashed apply can
 * never leave a permanent lock behind. */
static int screen_txn_lock(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/screen-apply.lock", ECHO_STATE_DIR);
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0)
        return -1;
    /* The directory is setgid echo-nano-display; make the lock group-writable
     * so the package user and the desktop user can both take it. */
    (void)fchmod(fd, 0660);
    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLKW, &fl) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void screen_txn_unlock(int fd)
{
    if (fd >= 0)
        close(fd);
}

static int screen_apply_cmd(const char *source)
{
    char err[256] = "";
    ScreenDoc doc;
    if (screen_doc_load(source, &doc, err, sizeof(err)) < 0) {
        fprintf(stderr, "APPLY_RESULT=error\nInvalid screen: %s\n", err);
        return 1;
    }
    mkdir(ECHO_STATE_DIR, 0755);
    mkdir(ECHO_SCREEN_DIR, 0755);
    uint64_t hash = 0;
    if (screen_file_hash(source, &hash, err, sizeof(err)) < 0) {
        fprintf(stderr, "APPLY_RESULT=error\n%s\n", err);
        return 1;
    }
    int lock_fd = screen_txn_lock();
    if (lock_fd < 0) {
        fprintf(stderr, "APPLY_RESULT=error\nCannot take the screen "
                        "transaction lock (%s)\n", strerror(errno));
        return 1;
    }
    char prev[256];
    snprintf(prev, sizeof(prev), "%s.prev", ECHO_SCREEN_ACTIVE_PATH);
    int had_prev = access(ECHO_SCREEN_ACTIVE_PATH, F_OK) == 0;
    if (had_prev &&
        copy_bytes(ECHO_SCREEN_ACTIVE_PATH, prev) < 0) {
        screen_txn_unlock(lock_fd);
        fprintf(stderr, "APPLY_RESULT=error\nCannot back up the current screen\n");
        return 1;
    }
    write_screen_status("pending", hash, doc.name, NULL);
    if (copy_bytes(source, ECHO_SCREEN_ACTIVE_PATH) < 0) {
        screen_txn_unlock(lock_fd);
        fprintf(stderr, "APPLY_RESULT=error\nCannot install %s: %s\n", source,
                strerror(errno));
        write_screen_status("error", hash, doc.name, "install failed");
        return 1;
    }
    write_state("page", "dashboard");
    write_state("mode", "lvgl");
    write_state("renderer", "lvgl");
    write_state("enabled", "yes");
    printf("APPLY_STATE=pending\nSCREEN=%s\nHASH=%016llx\n", doc.name,
           (unsigned long long)hash);
    fflush(stdout);

    char state[32], msg[192];
    uint64_t got = 0;
    for (int i = 0; i < 150; i++) {
        usleep(100000);
        read_screen_status(state, sizeof(state), &got, msg, sizeof(msg));
        if (got != hash)
            continue;
        if (!strcmp(state, "ok")) {
            printf("APPLY_RESULT=ok\nSCREEN=%s\nHASH=%016llx\nWIDGETS=%d\n",
                   doc.name, (unsigned long long)hash, doc.count);
            screen_txn_unlock(lock_fd);
            return 0;
        }
        if (!strcmp(state, "error")) {
            fprintf(stderr, "Apply rejected: %s\n",
                    msg[0] ? msg : "the display daemon rejected the document");
            screen_txn_unlock(lock_fd);
            return 1;
        }
    }
    /* Only roll back the file this transaction installed.  If the active
     * screen changed while we waited, a newer request owns it and must not be
     * clobbered by a late failure. */
    uint64_t current = 0;
    int still_ours =
        screen_file_hash(ECHO_SCREEN_ACTIVE_PATH, &current, NULL, 0) == 0 &&
        current == hash;
    if (still_ours) {
        if (had_prev)
            copy_bytes(prev, ECHO_SCREEN_ACTIVE_PATH);
        else
            unlink(ECHO_SCREEN_ACTIVE_PATH);
        write_screen_status("error", hash, doc.name,
                            "display daemon did not confirm in time; previous "
                            "screen restored");
        fprintf(stderr, "APPLY_RESULT=error\nNo confirmation from the display "
                        "daemon within 15 s; previous screen restored.\n");
    } else {
        fprintf(stderr, "APPLY_RESULT=error\nNo confirmation for this "
                        "transaction; a newer screen is already active, so "
                        "nothing was restored.\n");
    }
    screen_txn_unlock(lock_fd);
    return 1;
}

static void screen_status_cmd(void)
{
    char state[32], msg[192];
    uint64_t hash = 0;
    read_screen_status(state, sizeof(state), &hash, msg, sizeof(msg));
    ScreenDoc doc;
    char err[192] = "";
    int ok = screen_doc_load(ECHO_SCREEN_ACTIVE_PATH, &doc, err, sizeof(err)) == 0;
    printf("Echo Nano screen\n  file:   %s\n  state:  %s\n  hash:   %016llx\n",
           ECHO_SCREEN_ACTIVE_PATH, state[0] ? state : "unknown",
           (unsigned long long)hash);
    if (ok)
        printf("  screen: %s (rev %d, %d widgets)\n", doc.name, doc.rev,
               doc.count);
    else
        printf("  screen: unreadable (%s)\n", err);
    if (msg[0])
        printf("  detail: %s\n", msg);
}

static int screen_revert_cmd(void)
{
    char prev[256];
    snprintf(prev, sizeof(prev), "%s.prev", ECHO_SCREEN_ACTIVE_PATH);
    if (access(prev, F_OK) != 0) {
        fprintf(stderr, "No previous screen to restore.\n");
        return 1;
    }
    ScreenDoc doc;
    char err[192] = "";
    if (screen_doc_load(prev, &doc, err, sizeof(err)) < 0) {
        fprintf(stderr, "Previous screen is invalid: %s\n", err);
        return 1;
    }
    int lock_fd = screen_txn_lock();
    if (lock_fd < 0) {
        fprintf(stderr, "Cannot take the screen transaction lock.\n");
        return 1;
    }
    uint64_t hash = 0;
    screen_file_hash(prev, &hash, err, sizeof(err));
    write_screen_status("pending", hash, doc.name, NULL);
    if (copy_bytes(prev, ECHO_SCREEN_ACTIVE_PATH) < 0) {
        screen_txn_unlock(lock_fd);
        fprintf(stderr, "Restore failed.\n");
        return 1;
    }
    write_state("page", "dashboard");
    printf("Reverted to %s (%016llx)\n", doc.name, (unsigned long long)hash);
    screen_txn_unlock(lock_fd);
    return 0;
}

/* Machine-readable protocol information for Studio: which document format
 * and transaction API this daemon speaks, plus the last apply result.  A
 * version mismatch must be visible to the caller, never guessed. */
#define ECHO_SCREEN_API_VERSION 1
static void screen_info_cmd(void)
{
    char state[32], msg[192];
    uint64_t hash = 0;
    read_screen_status(state, sizeof(state), &hash, msg, sizeof(msg));
    ScreenDoc doc;
    char err[192] = "";
    int ok = screen_doc_load(ECHO_SCREEN_ACTIVE_PATH, &doc, err, sizeof(err)) == 0;
    printf("SCREEN_INFO=1\n"
           "API=%d\n"
           "FORMAT=%d\n"
           "STATE=%s\n"
           "HASH=%016llx\n"
           "NAME=%s\n"
           "WIDGETS=%d\n"
           "TIME=%lld\n"
           "MESSAGE=%s\n",
           ECHO_SCREEN_API_VERSION, SCREEN_MODEL_VERSION,
           state[0] ? state : "unknown", (unsigned long long)hash,
           ok ? doc.name : "", ok ? doc.count : 0, (long long)time(NULL),
           msg);
    if (!ok)
        printf("ERROR=%s\n", err);
}

/* ---------------------------------------------------------- rotation CLI */
static int read_rotation_state(int *rotation,int *requested,char *state,size_t sn,
                               char *msg,size_t mn,long long *updated) {
    *rotation=-1; if(requested) *requested=-1; state[0]=0; msg[0]=0; if(updated) *updated=0;
    FILE *f=fopen(ECHO_ROTATION_STATE_PATH,"r"); if(!f) return -1;
    char line[256];
    while(fgets(line,sizeof(line),f)) {
        trim(line);
        if(!strncmp(line,"rotation=",9)) *rotation=atoi(line+9);
        else if(!strncmp(line,"requested=",10)&&requested) *requested=atoi(line+10);
        else if(!strncmp(line,"state=",6)) snprintf(state,sn,"%s",line+6);
        else if(!strncmp(line,"message=",8)) snprintf(msg,mn,"%s",line+8);
        else if(!strncmp(line,"updated_ms=",11)&&updated) *updated=atoll(line+11);
    }
    fclose(f);
    return 0;
}

static void rotation_status_cmd(void) {
    int rotation=-1,requested=-1; char state[32]="",msg[192]=""; long long updated=0;
    if(read_rotation_state(&rotation,&requested,state,sizeof(state),msg,sizeof(msg),&updated)<0) {
        Config c; read_config(&c);
        printf("ROTATION=1\nstate=unknown\nrotation=%d\nrequested=%d\n"
               "message=no rotation state yet; the display service has not drawn a frame\n"
               "updated_ms=0\n",c.rotation,c.rotation);
        return;
    }
    if(requested<0) requested=rotation;
    printf("ROTATION=1\nstate=%s\nrotation=%d\nrequested=%d\nmessage=%s\nupdated_ms=%lld\n",
           state,rotation,requested,msg,updated);
}

/* Asks the daemon for an angle and waits for the frame-completed confirmation.
 * A caller that cannot get one treats the rotation as failed; the stored
 * config is not a substitute for the panel actually showing the new angle. */
static int rotate_request_cmd(int want) {
    /* Publish the request atomically.  The daemon polls this file every loop;
     * a plain fopen("w") would let it read the empty file between truncation
     * and the write, losing the request and leaving the caller to time out. */
    long long start=realtime_ms();
    char tmp[256];
    snprintf(tmp,sizeof(tmp),"%s.tmp.%ld",ECHO_ROTATION_REQ_PATH,(long)getpid());
    FILE *f=fopen(tmp,"w");
    if(!f) {
        fprintf(stderr,"ROTATE_RESULT=error\nCannot write %s: %s\n",
                tmp,strerror(errno));
        return 1;
    }
    fprintf(f,"%d\n",want);
    if(fclose(f)!=0||rename(tmp,ECHO_ROTATION_REQ_PATH)!=0) {
        int err=errno; unlink(tmp);
        fprintf(stderr,"ROTATE_RESULT=error\nCannot publish %s: %s\n",
                ECHO_ROTATION_REQ_PATH,strerror(err));
        return 1;
    }
    for(int i=0;i<120;i++) {
        usleep(100000);
        int rotation=-1,requested=-1; char state[32]="",msg[192]=""; long long updated=0;
        if(read_rotation_state(&rotation,&requested,state,sizeof(state),msg,sizeof(msg),&updated)<0)
            continue;
        if(requested<0) requested=rotation;
        if(requested!=want||updated<start) continue;
        if(!strcmp(state,"ok")) {
            printf("ROTATE_RESULT=ok\nrotation=%d\n",want);
            return 0;
        }
        if(!strcmp(state,"error")) {
            fprintf(stderr,"ROTATE_RESULT=error\n%s\n",
                    msg[0]?msg:"the display daemon refused the rotation");
            return 1;
        }
    }
    unlink(ECHO_ROTATION_REQ_PATH);
    fprintf(stderr,"ROTATE_RESULT=error\nThe display daemon did not confirm the "
                   "rotation within 12 s; the panel angle is unchanged.\n");
    return 1;
}

static void weather_status_cmd(void)
{
    FILE *f = fopen(ECHO_WEATHER_STATE_PATH, "r");
    if (!f) {
        printf("WEATHER=1\nSTATE=UNKNOWN\nERROR=no weather state yet; "
               "the display service has not fetched weather\n");
        return;
    }
    printf("WEATHER=1\n");
    char line[256];
    while (fgets(line, sizeof(line), f))
        fputs(line, stdout);
    fclose(f);
}

/* weather.conf is shared by the CLI, Studio and the provider.  Every write
 * is a full rewrite of the known keys plus any unknown lines preserved from
 * the previous file, chmod 0640 before the atomic rename, and the token is
 * never printed. */
typedef struct {
    char provider[16];
    char token[96];
    char mode[8];
    char coord[8];
    double lat, lon;
    int have_coords;
    char place[40];
    char extra[1024];
} WeatherCliConfig;

static void weather_cfg_defaults(WeatherCliConfig *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->provider, sizeof(c->provider), "open-meteo");
    snprintf(c->mode, sizeof(c->mode), "auto");
    snprintf(c->coord, sizeof(c->coord), "auto");
}

static void cli_trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' ||
                 s[n - 1] == '\t'))
        s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t')
        i++;
    if (i)
        memmove(s, s + i, strlen(s + i) + 1);
}

static int cli_token_valid(const char *t)
{
    size_t n = strlen(t);
    if (n < 8 || n > 64)
        return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)t[i];
        if (!(isalnum(ch) || ch == '-' || ch == '_'))
            return 0;
    }
    return 1;
}

static void weather_cfg_load(WeatherCliConfig *c)
{
    weather_cfg_defaults(c);
    FILE *f = fopen(ECHO_WEATHER_CFG_PATH, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char copy[256];
        snprintf(copy, sizeof(copy), "%s", line);
        cli_trim(copy);
        if (!copy[0] || copy[0] == '#')
            continue;
        char key[32] = "", *eq = strchr(copy, '=');
        if (eq) {
            *eq = 0;
            cli_trim(copy);
            snprintf(key, sizeof(key), "%s", copy);
            cli_trim(eq + 1);
        }
        if (!strcmp(key, "provider")) {
            snprintf(c->provider, sizeof(c->provider), "%.15s", eq + 1);
        } else if (!strcmp(key, "token")) {
            if (cli_token_valid(eq + 1))
                snprintf(c->token, sizeof(c->token), "%s", eq + 1);
        } else if (!strcmp(key, "mode")) {
            snprintf(c->mode, sizeof(c->mode), "%s",
                     !strcmp(eq + 1, "manual") ? "manual" : "auto");
        } else if (!strcmp(key, "coord")) {
            if (!strcmp(eq + 1, "wgs84") || !strcmp(eq + 1, "gcj02"))
                snprintf(c->coord, sizeof(c->coord), "%s", eq + 1);
        } else if (!strcmp(key, "latitude")) {
            c->lat = atof(eq + 1);
            c->have_coords = 1;
        } else if (!strcmp(key, "longitude")) {
            c->lon = atof(eq + 1);
            c->have_coords = 1;
        } else if (!strcmp(key, "place")) {
            snprintf(c->place, sizeof(c->place), "%.39s", eq + 1);
        } else if (eq) {
            size_t used = strlen(c->extra);
            snprintf(c->extra + used, sizeof(c->extra) - used, "%s\n", copy);
        }
    }
    fclose(f);
}

static int weather_cfg_save(const WeatherCliConfig *c)
{
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_WEATHER_CFG_PATH,
             (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0640);
    if (fd < 0) {
        fprintf(stderr, "Cannot write %s: %s\n", ECHO_WEATHER_CFG_PATH,
                strerror(errno));
        return -1;
    }
    FILE *f = fdopen(fd, "w");
    if (!f) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    fprintf(f, "provider=%s\n", c->provider);
    fprintf(f, "mode=%s\n", c->mode);
    fprintf(f, "coord=%s\n", c->coord);
    if (c->have_coords)
        fprintf(f, "latitude=%.4f\nlongitude=%.4f\n", c->lat, c->lon);
    if (c->place[0])
        fprintf(f, "place=%s\n", c->place);
    if (c->token[0])
        fprintf(f, "token=%s\n", c->token);
    if (c->extra[0])
        fputs(c->extra, f);
    fflush(f);
    fchmod(fd, 0640);
    fclose(f);
    /* The daemon runs as `echonano` in group `echo-nano-display`.  When the
     * CLI is invoked through sudo these can be applied; otherwise the
     * existing ownership of the state directory decides. */
    if (geteuid() == 0) {
        struct passwd *pw = getpwnam("echonano");
        struct group *gr = getgrnam("echo-nano-display");
        if (chown(tmp, pw ? pw->pw_uid : (uid_t)-1,
                  gr ? gr->gr_gid : (gid_t)-1) != 0) {
            /* Not fatal: the 0640 mode still protects the token. */
        }
    }
    if (rename(tmp, ECHO_WEATHER_CFG_PATH) != 0) {
        unlink(tmp);
        fprintf(stderr, "Cannot replace %s: %s\n", ECHO_WEATHER_CFG_PATH,
                strerror(errno));
        return -1;
    }
    return 0;
}

static void weather_request_refresh(void)
{
    FILE *f = fopen(ECHO_WEATHER_REFRESH_PATH, "w");
    if (f)
        fclose(f);
}

/* A token can be handed over on stdin by Studio so it never appears in the
 * process list.  "-" selects stdin explicitly; a missing argument does too. */
static int weather_read_token(char *out, size_t n)
{
    out[0] = 0;
    if (!fgets(out, (int)n, stdin))
        return -1;
    cli_trim(out);
    return out[0] ? 0 : -1;
}

static int weather_cmd(int argc, char **argv)
{
    const char *sub = argc > 2 ? argv[2] : "status";
    if (!strcmp(sub, "status")) {
        weather_status_cmd();
        return 0;
    }
    if (!strcmp(sub, "refresh")) {
        weather_request_refresh();
        printf("Weather refresh requested.\n");
        return 0;
    }
    if (!strcmp(sub, "auto")) {
        WeatherCliConfig cfg;
        weather_cfg_load(&cfg);
        snprintf(cfg.mode, sizeof(cfg.mode), "auto");
        if (weather_cfg_save(&cfg) != 0)
            return 1;
        weather_request_refresh();
        printf("Weather location: automatic (public address).\n");
        return 0;
    }
    if (!strcmp(sub, "set") && argc >= 5) {
        char *end = NULL;
        double lat = strtod(argv[3], &end);
        if (end == argv[3] || *end || lat < -90 || lat > 90) {
            fprintf(stderr, "Invalid latitude: %s\n", argv[3]);
            return 2;
        }
        double lon = strtod(argv[4], &end);
        if (end == argv[4] || *end || lon < -180 || lon > 180) {
            fprintf(stderr, "Invalid longitude: %s\n", argv[4]);
            return 2;
        }
        char place[40] = "";
        if (argc > 5) {
            size_t used = 0;
            for (int i = 5; i < argc && used + 2 < sizeof(place); i++) {
                int w = snprintf(place + used, sizeof(place) - used, "%s%s",
                                 used ? " " : "", argv[i]);
                if (w > 0)
                    used += (size_t)w;
            }
        }
        WeatherCliConfig cfg;
        weather_cfg_load(&cfg);
        snprintf(cfg.mode, sizeof(cfg.mode), "manual");
        cfg.lat = lat;
        cfg.lon = lon;
        cfg.have_coords = 1;
        snprintf(cfg.place, sizeof(cfg.place), "%s", place);
        if (weather_cfg_save(&cfg) != 0)
            return 1;
        weather_request_refresh();
        printf("Weather location: manual %.4f, %.4f%s%s\n", lat, lon,
               place[0] ? " " : "", place);
        return 0;
    }
    if (!strcmp(sub, "token")) {
        WeatherCliConfig cfg;
        weather_cfg_load(&cfg);
        if (argc > 3 && !strcmp(argv[3], "clear")) {
            cfg.token[0] = 0;
            if (weather_cfg_save(&cfg) != 0)
                return 1;
            weather_request_refresh();
            printf("Weather token cleared; state is now UNCONFIGURED.\n");
            return 0;
        }
        char token[96] = "";
        if (argc > 3 && strcmp(argv[3], "-") != 0) {
            snprintf(token, sizeof(token), "%s", argv[3]);
        } else if (weather_read_token(token, sizeof(token)) != 0) {
            fprintf(stderr, "No token read from stdin.\n");
            return 2;
        }
        if (!cli_token_valid(token)) {
            fprintf(stderr, "Invalid token: expected 8-64 letters, digits, "
                            "'-' or '_'.\n");
            return 2;
        }
        snprintf(cfg.token, sizeof(cfg.token), "%s", token);
        int rc = weather_cfg_save(&cfg);
        memset(token, 0, sizeof(token));
        if (rc != 0)
            return 1;
        weather_request_refresh();
        printf("Weather token saved (%zu characters, stored 0640).\n",
               strlen(cfg.token));
        return 0;
    }
    if (!strcmp(sub, "provider")) {
        WeatherCliConfig cfg;
        weather_cfg_load(&cfg);
        if (argc > 3) {
            /* "caiyun" is accepted as a legacy alias so an older Studio or
             * script does not fail, but the provider stored is Open-Meteo. */
            if (strcmp(argv[3], "caiyun") != 0 &&
                strcmp(argv[3], "open-meteo") != 0) {
                fprintf(stderr, "Unsupported provider: %s (Open-Meteo only)\n",
                        argv[3]);
                return 2;
            }
            snprintf(cfg.provider, sizeof(cfg.provider), "open-meteo");
            if (weather_cfg_save(&cfg) != 0)
                return 1;
        }
        printf("Weather provider: %s\n", cfg.provider);
        return 0;
    }
    if (!strcmp(sub, "coord")) {
        WeatherCliConfig cfg;
        weather_cfg_load(&cfg);
        if (argc > 3) {
            if (strcmp(argv[3], "auto") && strcmp(argv[3], "wgs84") &&
                strcmp(argv[3], "gcj02")) {
                fprintf(stderr, "Coordinate mode must be auto, wgs84 or "
                                "gcj02.\n");
                return 2;
            }
            snprintf(cfg.coord, sizeof(cfg.coord), "%s", argv[3]);
            if (weather_cfg_save(&cfg) != 0)
                return 1;
            weather_request_refresh();
        }
        printf("Weather coordinate mode: %s\n", cfg.coord);
        return 0;
    }
    if (!strcmp(sub, "test")) {
        char result[192] = "";
        int rc = echo_weather_provider_test(result, sizeof(result));
        printf("WEATHER_TEST=%s\n%s\n", rc == 0 ? "ok" : "error", result);
        return rc == 0 ? 0 : 1;
    }
    fprintf(stderr, "Usage: echodashctl weather "
                    "[status|refresh|auto|set LAT LON [PLACE]|"
                    "token [VALUE|-|clear]|provider [open-meteo]|"
                    "coord [auto|wgs84|gcj02]|test]\n");
    return 2;
}

/* ------------------------------------------------------------- settings */
/* Local presentation preferences are a separate file so a malformed value
 * can never break the hardware configuration parser.  Values are validated
 * here, written atomically, and re-read by the sampler and weather provider
 * on their next pass. */
static int settings_valid(const char *key, const char *value)
{
    if (!strcmp(key, "refresh_seconds")) {
        char *end = NULL;
        long v = strtol(value, &end, 10);
        return end != value && *end == 0 && v >= 60 && v <= 86400;
    }
    if (!strcmp(key, "default_page")) {
        size_t n = strlen(value);
        if (n > 31)
            return 0;
        for (size_t i = 0; i < n; i++) {
            char ch = value[i];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                  ch == '_' || ch == '-'))
                return 0;
        }
        return 1;
    }
    if (!strcmp(key, "time_format"))
        return !strcmp(value, "24h") || !strcmp(value, "12h");
    if (!strcmp(key, "date_format"))
        return !strcmp(value, "ymd") || !strcmp(value, "dmy") ||
               !strcmp(value, "mdy");
    if (!strcmp(key, "units"))
        return !strcmp(value, "metric") || !strcmp(value, "imperial");
    return 0;
}

static int settings_write(const char *key, const char *value)
{
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_SETTINGS_PATH,
             (long)getpid());
    FILE *in = fopen(ECHO_SETTINGS_PATH, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) {
        if (in)
            fclose(in);
        fprintf(stderr, "Cannot write %s: %s\n", ECHO_SETTINGS_PATH,
                strerror(errno));
        return -1;
    }
    int found = 0;
    char line[256];
    if (in) {
        while (fgets(line, sizeof(line), in)) {
            char copy[256];
            snprintf(copy, sizeof(copy), "%s", line);
            trim(copy);
            char *eq = strchr(copy, '=');
            if (eq) {
                *eq = 0;
                trim(copy);
                if (!strcmp(copy, key)) {
                    fprintf(out, "%s=%s\n", key, value);
                    found = 1;
                    continue;
                }
            }
            fputs(line, out);
        }
        fclose(in);
    }
    if (!found)
        fprintf(out, "%s=%s\n", key, value);
    if (fclose(out) != 0 || rename(tmp, ECHO_SETTINGS_PATH) != 0) {
        unlink(tmp);
        fprintf(stderr, "Cannot replace %s: %s\n", ECHO_SETTINGS_PATH,
                strerror(errno));
        return -1;
    }
    return 0;
}

static void settings_print(void)
{
    EchoLocalSettings s;
    echo_local_settings_load(&s);
    printf("refresh_seconds=%d\n", s.refresh_seconds);
    printf("default_page=%s\n", s.default_page);
    printf("time_format=%s\n", s.time_format);
    printf("date_format=%s\n", s.date_format);
    printf("units=%s\n", s.units);
    printf("path=%s\n", ECHO_SETTINGS_PATH);
}

static int settings_cmd(int argc, char **argv)
{
    const char *sub = argc > 2 ? argv[2] : "get";
    if (!strcmp(sub, "get") || !strcmp(sub, "status")) {
        settings_print();
        return 0;
    }
    if (!strcmp(sub, "set") && argc >= 5) {
        if (!settings_valid(argv[3], argv[4])) {
            fprintf(stderr, "Invalid %s value: %s\n", argv[3], argv[4]);
            return 2;
        }
        if (settings_write(argv[3], argv[4]) != 0)
            return 1;
        printf("%s=%s\n", argv[3], argv[4]);
        return 0;
    }
    fprintf(stderr, "Usage: echodashctl settings [get|set KEY VALUE]\n"
                    "Keys: refresh_seconds (60-86400), default_page, "
                    "time_format (24h|12h), date_format (ymd|dmy|mdy), "
                    "units (metric|imperial)\n");
    return 2;
}

static void help(void) {
    puts("echodashctl - Echo Nano NV3007 display controls\n\nCommands:\n  status | doctor                         Show hardware and sensor status\n  battery                                Show BQ27220 and input power details\n  templates                              List installed templates\n  select NAME                            Select a template\n  new-template NAME                      Create a template from minimal\n  add-widget NAME ID X Y W H             Add a widget in panel pixels\n  remove-widget NAME INDEX               Remove a 1-based widget index\n  carousel SECONDS                       Rotate through templates\n  module NAME                            Select the Dashboard module data file\n  rotate 180 | 0                         Rotate the panel and wait for the daemon to confirm it\n  rotate status                          Last confirmed panel angle, state and message\n  dark 0 | 1                             Switch the LVGL theme\n  settings [get]                         Local refresh, default page, time/date format, units\n  settings set KEY VALUE                 Change one validated local setting\n  screen status                          Show the active declarative screen\n  screen info                            Protocol version and last applied screen\n  screen apply FILE                      Validate, install and apply a .screen file\n  screen revert                          Restore the previous applied screen\n  lvgl                                   Switch to the LVGL dashboard\n  page ID                                Select the LVGL page (dashboard/apps/settings/system/imu/network/weather/clock/calendar/todo/log/font/classic)\n  legacy                                 Switch back to the legacy renderer\n  sample                                 Print one dashboard data snapshot\n  weather [status|refresh|auto]          Weather provider state and location\n  weather set LAT LON [PLACE]            Use a manual weather location\n  weather token [VALUE|-|clear]          Legacy key storage (unused by Open-Meteo)\n  weather provider [open-meteo]          Show or set the weather provider\n  weather coord [auto|wgs84|gcj02]       Legacy datum setting (Open-Meteo is WGS-84)\n  weather test                           Query Open-Meteo once with the saved settings\n  calendar [status|view YYYY-MM]         Month shown by the calendar page\n  calendar select DAY | reset            Select a date or return to today\n  imu [status]                           IMU device and calibration state\n  imu calibrate [gyro|accel|all|six] [s] Calibrate and save to the state dir\n  imu reset-calibration                  Move the calibration file to a backup\n  te                                     Show TE configuration, IRQ and runtime counters\n  off | on                               Turn panel off/on\n  video FILE                             Loop a local video (requires ffmpeg)\n  editor [TEMPLATE]                      Edit layout in terminal\n\nVisual interface: launch Echo Nano Studio from the desktop menu or run echonano-studio.\nHardware config: /etc/echo-nano/display.conf\nUser state: /var/lib/echo-nano/\nSPI3 and GPIO chip offsets were verified on the user's Orange Pi image.");
}
/* The panel has no input device.  Month switching and date selection are
 * therefore exposed to the device through calendar.view, which the sampler
 * reads when it builds the page snapshot.  Studio demonstrates the same
 * interaction directly in its preview. */
static int calendar_write_view(int year, int month, int day)
{
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", ECHO_CALENDAR_VIEW_PATH,
             (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "Cannot write %s: %s\n", ECHO_CALENDAR_VIEW_PATH,
                strerror(errno));
        return -1;
    }
    if (year > 0)
        fprintf(f, "year=%d\n", year);
    if (month > 0)
        fprintf(f, "month=%d\n", month);
    if (day > 0)
        fprintf(f, "day=%d\n", day);
    fclose(f);
    if (rename(tmp, ECHO_CALENDAR_VIEW_PATH) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static void calendar_read_view(int *year, int *month, int *day)
{
    *year = *month = *day = 0;
    FILE *f = fopen(ECHO_CALENDAR_VIEW_PATH, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf(line, "year=%d", &v) == 1)
            *year = v;
        else if (sscanf(line, "month=%d", &v) == 1)
            *month = v;
        else if (sscanf(line, "day=%d", &v) == 1)
            *day = v;
    }
    fclose(f);
    if (*year < 1970 || *year > 2100 || *month < 1 || *month > 12)
        *year = *month = *day = 0;
}

static int calendar_cmd(int argc, char **argv)
{
    const char *sub = argc > 2 ? argv[2] : "status";
    if (!strcmp(sub, "status")) {
        int y, m, d;
        calendar_read_view(&y, &m, &d);
        if (!y)
            printf("CALENDAR_VIEW=current\n");
        else
            printf("CALENDAR_VIEW=%04d-%02d%s\n", y, m,
                   d ? "" : " (day=auto)");
        return 0;
    }
    if (!strcmp(sub, "view") && argc > 3) {
        int y = 0, m = 0;
        if (sscanf(argv[3], "%d-%d", &y, &m) != 2 || y < 1970 || y > 2100 ||
            m < 1 || m > 12) {
            fprintf(stderr, "Usage: echodashctl calendar view YYYY-MM\n");
            return 2;
        }
        if (calendar_write_view(y, m, 0) != 0)
            return 1;
        printf("Calendar showing %04d-%02d.\n", y, m);
        return 0;
    }
    if (!strcmp(sub, "select") && argc > 3) {
        char *end = NULL;
        long d = strtol(argv[3], &end, 10);
        if (end == argv[3] || *end || d < 1 || d > 31) {
            fprintf(stderr, "Usage: echodashctl calendar select DAY (1-31)\n");
            return 2;
        }
        int y, m, old;
        calendar_read_view(&y, &m, &old);
        if (!y) {
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            y = tm.tm_year + 1900;
            m = tm.tm_mon + 1;
        }
        if (calendar_write_view(y, m, (int)d) != 0)
            return 1;
        printf("Calendar selected %04d-%02d-%02ld.\n", y, m, d);
        return 0;
    }
    if (!strcmp(sub, "reset")) {
        unlink(ECHO_CALENDAR_VIEW_PATH);
        printf("Calendar view reset to current month and today.\n");
        return 0;
    }
    fprintf(stderr, "Usage: echodashctl calendar "
                    "[status|view YYYY-MM|select DAY|reset]\n");
    return 2;
}

int main(int argc,char **argv) {
    const char *cmd=argc>1?argv[1]:"help";
    if(!strcmp(cmd,"daemon")) { daemon_main(); return 0; }
    if(!strcmp(cmd,"help")||!strcmp(cmd,"--help")||!strcmp(cmd,"-h")) { help(); return 0; }
    if(!strcmp(cmd,"status")||!strcmp(cmd,"doctor")) { status_cmd(); return 0; }
    if(!strcmp(cmd,"battery")) { battery_cmd(); return 0; }
    if(!strcmp(cmd,"sample")) { sample_cmd(); return 0; }
    if(!strcmp(cmd,"weather")) return weather_cmd(argc,argv);
    if(!strcmp(cmd,"calendar")) return calendar_cmd(argc,argv);
    if(!strcmp(cmd,"settings")) return settings_cmd(argc,argv);
    if(!strcmp(cmd,"te")) { te_cmd(); return 0; }
    if(!strcmp(cmd,"templates")) { templates_cmd(); return 0; }
    if(!strcmp(cmd,"test")) { write_state("mode","test");write_state("enabled","yes");return 0; }
    if(!strcmp(cmd,"lvgl")) { write_state("renderer","lvgl");write_state("mode","lvgl");write_state("enabled","yes");return 0; }
    if(!strcmp(cmd,"legacy")) { write_state("renderer","legacy");write_state("mode","template");write_state("enabled","yes");return 0; }
    if(!strcmp(cmd,"imu")) {
        if(argc==2||!strcmp(argv[2],"status")) { imu_status_cmd(); return 0; }
        if(!strcmp(argv[2],"calibrate")) {
            const char *mode="all"; unsigned sec=0;
            if(argc>3) { if(argv[3][0]>='0'&&argv[3][0]<='9') sec=(unsigned)atoi(argv[3]); else mode=argv[3]; }
            if(argc>4) sec=(unsigned)atoi(argv[4]);
            return imu_calibrate_cmd(mode,sec);
        }
        if(!strcmp(argv[2],"reset-calibration")) return imu_reset_cmd();
        fprintf(stderr,"Usage: echodashctl imu [status|calibrate [gyro|accel|all|six] [seconds]|reset-calibration]\n");
        return 2;
    }
    if(!strcmp(cmd,"screen")) {
        if(argc==2||!strcmp(argv[2],"status")) { screen_status_cmd(); return 0; }
        if(!strcmp(argv[2],"info")) { screen_info_cmd(); return 0; }
        if(!strcmp(argv[2],"apply")&&argc>3) return screen_apply_cmd(argv[3]);
        if(!strcmp(argv[2],"revert")) return screen_revert_cmd();
        fprintf(stderr,"Usage: echodashctl screen [status|info|apply FILE|revert]\n");
        return 2;
    }
    if(!strcmp(cmd,"dark")&&argc>2) {
        if(!strcmp(argv[2],"0")||!strcmp(argv[2],"1")) { write_state("dark_mode",argv[2]); return 0; }
        return 2;
    }
    if(!strcmp(cmd,"page")&&argc>2) {
        size_t n=strlen(argv[2]);
        if(n<1||n>31) return 2;
        for(size_t i=0;i<n;i++) {
            char ch=argv[2][i];
            if(!((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='-')) return 2;
        }
        write_state("page",argv[2]); write_state("mode","lvgl"); write_state("enabled","yes"); return 0;
    }
    if(!strcmp(cmd,"select")&&argc>2) { if(!valid_template(argv[2])) return 2; write_state("renderer","lvgl");write_state("active_template",argv[2]);write_state("mode","lvgl");write_state("enabled","yes");return 0; }
    if(!strcmp(cmd,"new-template")&&argc>2) return create_template(argv[2])==0?0:1;
    if(!strcmp(cmd,"add-widget")&&argc==8) return add_widget(argv[2],argv[3],atoi(argv[4]),atoi(argv[5]),atoi(argv[6]),atoi(argv[7]))==0?0:1;
    if(!strcmp(cmd,"remove-widget")&&argc==4) return remove_widget(argv[2],atoi(argv[3]))==0?0:1;
    if(!strcmp(cmd,"off")) { write_state("mode","off");write_state("enabled","no");return 0; }
    if(!strcmp(cmd,"on")) { write_state("enabled","yes");write_state("mode","lvgl");write_state("renderer","lvgl");return 0; }
    if(!strcmp(cmd,"video")&&argc>2) { write_state("video_file",argv[2]);write_state("mode","video");write_state("enabled","yes");return 0; }
    if(!strcmp(cmd,"carousel")&&argc>2) { write_state("carousel_seconds",argv[2]);return 0; }
    if(!strcmp(cmd,"module")&&argc>2) {
        size_t n=strlen(argv[2]);
        if(n>39) return 2;
        for(size_t i=0;i<n;i++) { char ch=argv[2][i]; if(!((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='-')) return 2; }
        write_state("module",argv[2]); return 0;
    }
    if(!strcmp(cmd,"rotate")&&argc>2&&!strcmp(argv[2],"status")) { rotation_status_cmd(); return 0; }
    if(!strcmp(cmd,"rotate")&&argc>2&&(!strcmp(argv[2],"180")||!strcmp(argv[2],"0"))) return rotate_request_cmd(atoi(argv[2]));
    if(!strcmp(cmd,"editor")) { Config c; read_config(&c); const char *name=argc>2?argv[2]:c.active; if(!valid_template(name))return 2; editor_cmd(name);return 0; }
    help(); return 2;
}
