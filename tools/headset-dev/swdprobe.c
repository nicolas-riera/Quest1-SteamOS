/* SPDX-License-Identifier: GPL-2.0
 *
 * swdprobe.c — READ-ONLY SWD/DAP probe of the Quest 1 SyncBoss nRF52832,
 * bit-banged over sysfs GPIO. The DAP/SWD wire sequence is a userspace port of
 * drivers/staging/oculus/mcu/swd/swd.c from the public GPL-2.0 kernel
 * facebookincubator/oculus-linux-kernel (the commit tools/build-boot.sh pins);
 * that file is itself GPL-2.0 and this port inherits it. Local changes: sysfs
 * GPIO back-end instead of the kernel gpiolib, read-only subset only (IDCODE,
 * CTRL-AP APPROTECTSTATUS, FICR, MEM-AP memory reads), no halt/reset/writes.
 *
 * Drives ONLY swdclk (gpio 58) and swdio (gpio 59).
 * It NEVER touches the reset pin (gpio 126), NEVER halts the core, and NEVER
 * writes target memory — the only writes are to DAP debug registers
 * (power-up, AP select, CSW), which are required to read and do not disturb
 * the running MCU (IMU keeps streaming over the separate SPI bus).
 *
 * Run only after `oculus_swd` is unbound (so the GPIOs are free). Rebind after.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <errno.h>

#define GPIO_CLK 58
#define GPIO_IO  59
/* reset is gpio 126 — intentionally never referenced */

/* ---- sysfs gpio ---- */
static int clk_fd, io_fd, io_dir_fd;
static int io_is_out = -1;

static void gexport(int g){char b[8];int n=snprintf(b,sizeof b,"%d",g);
    int f=open("/sys/class/gpio/export",O_WRONLY); if(f>=0){(void)!write(f,b,n);close(f);} }
static void gunexport(int g){char b[8];int n=snprintf(b,sizeof b,"%d",g);
    int f=open("/sys/class/gpio/unexport",O_WRONLY); if(f>=0){(void)!write(f,b,n);close(f);} }
static int gopen(int g,const char*a,int fl){char p[80];snprintf(p,sizeof p,"/sys/class/gpio/gpio%d/%s",g,a);return open(p,fl);}
static void gdir(int g,const char*d){int f=gopen(g,"direction",O_WRONLY); if(f>=0){(void)!write(f,d,strlen(d));close(f);} }

static inline void wv(int fd,int v){ lseek(fd,0,SEEK_SET); (void)!write(fd, v?"1":"0", 1); }
static inline int rv(int fd){ char c='0'; lseek(fd,0,SEEK_SET); (void)!read(fd,&c,1); return c=='1'; }

/* ---- SWD wire layer (port of swd.c) ---- */
static inline void clk_pulse(void){ wv(clk_fd,1); wv(clk_fd,0); }

static inline void set_io_out(void){ if(io_is_out!=1){ lseek(io_dir_fd,0,SEEK_SET); (void)!write(io_dir_fd,"out",3); io_is_out=1; } }
static inline void set_io_in(void){ if(io_is_out!=0){ lseek(io_dir_fd,0,SEEK_SET); (void)!write(io_dir_fd,"in",2); io_is_out=0; } }

static void wire_write(int bit){ set_io_out(); wv(io_fd,bit); clk_pulse(); }
static void wire_write_len(int bit,int len){ set_io_out(); wv(io_fd,bit); for(int i=0;i<len;i++) clk_pulse(); }
static int  wire_read(void){ set_io_in(); int v=rv(io_fd); clk_pulse(); return v; }
static void turnaround(void){ (void)wire_read(); }

#define AP 1
#define DP 0
#define RD 1
#define WR 0

static int wire_header(int read,int apndp,uint8_t reg){
    int a2=!!(reg&(1<<2)), a3=!!(reg&(1<<3));
    int parity=(apndp+read+a2+a3)&1;
    for(int tries=0;tries<40;tries++){
        wire_write(1);        /* START */
        wire_write(apndp);
        wire_write(read);
        wire_write(a2);
        wire_write(a3);
        wire_write(parity);
        wire_write(0);        /* STOP */
        wire_write(1);        /* PARK */
        turnaround();
        int ack=0; ack|=wire_read()<<0; ack|=wire_read()<<1; ack|=wire_read()<<2;
        if(ack==0x1) return 1;          /* OK */
        turnaround();
        if(ack==0x2) continue;          /* WAIT */
        return 0;                       /* FAULT / unknown */
    }
    return 0;
}

static void dpap_write(int apndp,uint8_t reg,uint32_t data){
    if(!wire_header(WR,apndp,reg)){ fprintf(stderr,"hdr-w fail ap=%d reg=0x%x\n",apndp,reg); return; }
    turnaround();
    int bc=0;
    for(int i=0;i<32;i++){ int v=!!(data&(1u<<i)); bc+=v; wire_write(v); }
    wire_write(bc&1);
}
static uint32_t dpap_read(int apndp,uint8_t reg,int*ok){
    if(!wire_header(RD,apndp,reg)){ if(ok)*ok=0; return 0; }
    uint32_t data=0; int bc=0;
    for(int i=0;i<32;i++){ int v=wire_read(); bc+=v; data|=((uint32_t)v<<i); }
    int parity=bc&1, check=wire_read();
    turnaround();
    if(ok)*ok=(check==parity);
    return data;
}
static void dp_write(uint8_t r,uint32_t d){dpap_write(DP,r,d);}
static uint32_t dp_read(uint8_t r,int*ok){return dpap_read(DP,r,ok);}
static void ap_write(uint8_t r,uint32_t d){dpap_write(AP,r,d);}
static uint32_t ap_read(uint8_t r,int*ok){return dpap_read(AP,r,ok);}

/* DP regs */
#define DP_IDCODE 0x0
#define DP_ABORT  0x0
#define DP_CTRLSTAT 0x4
#define DP_SELECT 0x8
#define DP_RDBUFF 0xC
#define ABORT_CLEAR 0x1E
#define CSW_INC32 0x23000012u
#define SEL(ap) (((uint32_t)(ap))<<24)

static void select_ap(uint8_t apsel){ dp_write(DP_SELECT, SEL(apsel)); }

/* MEM-AP (apsel 0) 32-bit read with auto-inc CSW already set */
static uint32_t mem_read(uint32_t addr,int*ok){
    ap_write(0x4, addr);         /* TAR */
    ap_read(0xC, NULL);          /* DRW: posted, discard */
    return ap_read(0xC, ok);     /* DRW: value */
}

static int swd_bringup(uint32_t*idcode_out){
    /* swd_init: both low, 200 clocks high (line reset) */
    wv(clk_fd,0); set_io_out(); wv(io_fd,0);
    wire_write_len(1,200);
    /* mode switch: JTAG->SWD */
    wire_write_len(1,100);
    const uint16_t j2s=0xE79E;
    for(int i=0;i<16;i++) wire_write(!!(j2s&(1<<i)));
    wire_write_len(1,100);
    wire_write_len(0,20);
    /* read IDCODE (quirky sequence from swd.c) */
    int st=wire_header(RD,DP,DP_IDCODE);
    for(int i=0;i<34;i++) wire_read();
    if(!st){ fprintf(stderr,"IDCODE header: no OK ack\n"); return 0; }
    int ok=0; uint32_t idcode=dp_read(DP_IDCODE,&ok);
    *idcode_out=idcode;
    /* power up debug domain */
    dp_write(DP_ABORT, ABORT_CLEAR);
    select_ap(0);                      /* MEM-AP */
    uint32_t want=(1u<<31)|(1u<<29), req=(1u<<30)|(1u<<28);
    for(int i=0;i<50;i++){ int o; uint32_t cs=dp_read(DP_CTRLSTAT,&o); if((cs&want)==want) break; dp_write(DP_CTRLSTAT,req); }
    dp_write(DP_ABORT, ABORT_CLEAR);
    ap_write(0x0, CSW_INC32);          /* MEM-AP CSW: 32-bit, auto-increment */
    return 1;
}

int main(void){
    gexport(GPIO_CLK); gexport(GPIO_IO);
    gdir(GPIO_CLK,"out");
    clk_fd=gopen(GPIO_CLK,"value",O_RDWR);
    io_dir_fd=gopen(GPIO_IO,"direction",O_RDWR);
    io_fd=gopen(GPIO_IO,"value",O_RDWR);
    if(clk_fd<0||io_fd<0||io_dir_fd<0){ fprintf(stderr,"gpio open failed (driver still bound?): %s\n",strerror(errno)); return 2; }
    gdir(GPIO_CLK,"out"); set_io_out();

    uint32_t idcode=0;
    if(!swd_bringup(&idcode)){ fprintf(stderr,"bringup failed\n"); }
    printf("IDCODE          = 0x%08x  (nRF52 SW-DP expected 0x2ba01477)\n", idcode);

    /* CTRL-AP (apsel 1) APPROTECTSTATUS = reg 0x00C; 1 = Disabled (MEM-AP open) */
    select_ap(1);
    ap_read(0x0C,NULL); int ok1=0; uint32_t aps=ap_read(0x0C,&ok1);
    printf("APPROTECTSTATUS = 0x%08x  (%s%s)\n", aps, (aps&1)?"MEM-AP OPEN":"locked", ok1?"":" [parity?]");
    /* back to MEM-AP */
    select_ap(0); ap_write(0x0, CSW_INC32);

    struct { const char*name; uint32_t a; } ficr[] = {
        {"FICR.PART   ",0x10000100},{"FICR.VARIANT",0x10000104},
        {"CODEPAGESIZE",0x10000010},{"CODESIZE    ",0x10000014},
        {"INFO.RAM    ",0x1000010C},{"INFO.FLASH  ",0x10000110},
    };
    for(unsigned i=0;i<sizeof ficr/sizeof*ficr;i++){ int o=0; uint32_t v=mem_read(ficr[i].a,&o); printf("%s = 0x%08x%s\n",ficr[i].name,v,o?"":" [parity?]"); }

    printf("flash[0x00000000..0x1C] (compare to syncboss.bin SP=0x2000f000 reset=0x00018589):\n");
    for(uint32_t a=0;a<0x20;a+=4){ int o=0; uint32_t v=mem_read(a,&o); printf("  0x%08x: 0x%08x%s\n",a,v,o?"":" [parity?]"); }

    /* cleanup: float lines, release gpios */
    set_io_in(); gdir(GPIO_CLK,"in");
    close(clk_fd); close(io_fd); close(io_dir_fd);
    gunexport(GPIO_CLK); gunexport(GPIO_IO);
    return 0;
}
