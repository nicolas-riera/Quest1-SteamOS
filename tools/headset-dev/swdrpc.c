/* swdrpc.c - Cortex-M debug over bit-banged SWD for the SyncBoss MCU (nRF52832),
 * the foundation of the Touch Plus pairing harness (issue #78,
 * docs/controllers-native.md section 10, "the SWD-RPC harness").
 *
 * This EXTENDS the read-only probe swdprobe.c: the SWD bit-bang core (GPIO,
 * line protocol, DP/AP, MEM-AP read) is the same, proven code, copied here;
 * what is new is MEM-AP *write* and the ARMv7-M debug primitives built on it
 * (halt / run / status, and core-register read/write). These are defined by
 * the ARM debug architecture, not by any firmware guess, so they can be
 * written before the live session. They have NOT run on the device yet; the
 * first session brings them up incrementally (halt -> read registers ->
 * resume) to confirm the debug layer before anything calls an MCU function.
 *
 * SAFETY (AGENTS.md section 2): halting the MCU pauses the IMU/tracking, so run
 * this only in a bench window with the maintainer's explicit go. It never
 * drives reset (gpio126) and never writes flash. Usage requires an explicit
 * verb; with none it only reads IDCODE and prints help. Procedure around it:
 * unbind oculus_swd, run, then re-bind and restart the stack. Every verb that
 * halts resumes again unless 'hold' is given.
 *
 * Build on the headset: gcc -O2 -o swdrpc swdrpc.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

/* ---- GPIO + SWD bit-bang core (from swdprobe.c; keep the two in step) ---- */
#define GPIO_CLK 58
#define GPIO_IO  59

static int clk_fd, io_fd, io_dir_fd, io_is_out = -1;

static void gexport(int g){char b[8];int n=snprintf(b,sizeof b,"%d",g);int f=open("/sys/class/gpio/export",O_WRONLY);if(f>=0){(void)!write(f,b,n);close(f);}}
static void gunexport(int g){char b[8];int n=snprintf(b,sizeof b,"%d",g);int f=open("/sys/class/gpio/unexport",O_WRONLY);if(f>=0){(void)!write(f,b,n);close(f);}}
static int gopen(int g,const char*a,int fl){char p[80];snprintf(p,sizeof p,"/sys/class/gpio/gpio%d/%s",g,a);return open(p,fl);}
static void gdir(int g,const char*d){int f=gopen(g,"direction",O_WRONLY); if(f>=0){(void)!write(f,d,strlen(d));close(f);} }

static inline void wv(int fd,int v){ lseek(fd,0,SEEK_SET); (void)!write(fd, v?"1":"0", 1); }
static inline int rv(int fd){ char c='0'; lseek(fd,0,SEEK_SET); (void)!read(fd,&c,1); return c=='1'; }

static inline void clk_pulse(void){ wv(clk_fd,1); wv(clk_fd,0); }
static inline void set_io_out(void){ if(io_is_out!=1){ lseek(io_dir_fd,0,SEEK_SET); (void)!write(io_dir_fd,"out",3); io_is_out=1; } }
static inline void set_io_in(void){ if(io_is_out!=0){ lseek(io_dir_fd,0,SEEK_SET); (void)!write(io_dir_fd,"in",2); io_is_out=0; } }

static void wire_write(int bit){ set_io_out(); wv(io_fd,bit); clk_pulse(); }
static void wire_write_len(int bit,int len){ set_io_out(); wv(io_fd,bit); for(int i=0;i<len;i++) clk_pulse(); }
static int  wire_read(void){ set_io_in(); int v=rv(io_fd); clk_pulse(); return v; }
static void turnaround(void){ (void)wire_read(); }

#define RD 1
#define WR 0
#define DP 0
#define AP 1

/* SWD request header; returns 1 if the target acked OK. */
static int wire_header(int read,int apndp,uint8_t reg){
    int a2=(reg>>2)&1, a3=(reg>>3)&1;
    int parity=apndp^read^a2^a3;
    wire_write(1);           /* start */
    wire_write(apndp);
    wire_write(read);
    wire_write(a2);
    wire_write(a3);
    wire_write(parity);
    wire_write(0);           /* stop */
    wire_write(1);           /* park */
    turnaround();
    int ack0=wire_read(), ack1=wire_read(), ack2=wire_read();
    return (ack0==1 && ack1==0 && ack2==0); /* OK = 0b001, LSB first */
}

static void dpap_write(int apndp,uint8_t reg,uint32_t data){
    wire_header(WR,apndp,reg);
    turnaround();
    int par=0;
    for(int i=0;i<32;i++){ int b=(data>>i)&1; par^=b; wire_write(b); }
    wire_write(par);
}
static uint32_t dpap_read(int apndp,uint8_t reg,int*ok){
    wire_header(RD,apndp,reg);
    uint32_t d=0; int par=0;
    for(int i=0;i<32;i++){ int b=wire_read(); d|=((uint32_t)b)<<i; par^=b; }
    int p=wire_read();
    turnaround();
    if(ok)*ok=(p==par);
    return d;
}
static void dp_write(uint8_t r,uint32_t d){dpap_write(DP,r,d);}
static uint32_t dp_read(uint8_t r,int*ok){return dpap_read(DP,r,ok);}
static void ap_write(uint8_t r,uint32_t d){dpap_write(AP,r,d);}
static uint32_t ap_read(uint8_t r,int*ok){return dpap_read(AP,r,ok);}

#define DP_IDCODE 0x0
#define DP_ABORT  0x0
#define DP_CTRLSTAT 0x4
#define DP_SELECT 0x8
#define DP_RDBUFF 0xC
#define ABORT_CLEAR 0x1E
#define CSW_INC32 0x23000012u    /* 32-bit, auto-increment */
#define CSW_OFF32 0x23000010u    /* 32-bit, no auto-increment (single word) */
#define SEL(ap) (((uint32_t)(ap))<<24)

static void select_ap(uint8_t apsel){ dp_write(DP_SELECT, SEL(apsel)); }

static uint32_t mem_read(uint32_t addr,int*ok){
    ap_write(0x4, addr);         /* TAR */
    ap_read(0xC, NULL);          /* DRW: posted, discard */
    return ap_read(0xC, ok);     /* DRW: value */
}

/* NEW: single 32-bit MEM-AP write. */
static void mem_write(uint32_t addr,uint32_t val){
    ap_write(0x4, addr);         /* TAR */
    ap_write(0xC, val);          /* DRW */
    (void)dp_read(DP_RDBUFF,NULL); /* flush the posted write */
}

static int swd_bringup(uint32_t*idcode_out){
    wv(clk_fd,0); set_io_out(); wv(io_fd,0);
    wire_write_len(1,200);
    wire_write_len(1,100);
    const uint16_t j2s=0xE79E;
    for(int i=0;i<16;i++) wire_write(!!(j2s&(1<<i)));
    wire_write_len(1,100);
    wire_write_len(0,20);
    int st=wire_header(RD,DP,DP_IDCODE);
    for(int i=0;i<34;i++) wire_read();
    if(!st){ fprintf(stderr,"IDCODE header: no OK ack\n"); return 0; }
    int ok=0; uint32_t idcode=dp_read(DP_IDCODE,&ok);
    *idcode_out=idcode;
    dp_write(DP_ABORT, ABORT_CLEAR);
    select_ap(0);
    uint32_t want=(1u<<31)|(1u<<29), req=(1u<<30)|(1u<<28);
    for(int i=0;i<50;i++){ int o; uint32_t cs=dp_read(DP_CTRLSTAT,&o); if((cs&want)==want) break; dp_write(DP_CTRLSTAT,req); }
    dp_write(DP_ABORT, ABORT_CLEAR);
    ap_write(0x0, CSW_INC32);
    return 1;
}

/* ---- ARMv7-M debug (new) ------------------------------------------------- */
/* All through the MEM-AP, which the probe already proved open. */
#define DHCSR 0xE000EDF0u   /* Debug Halting Control/Status */
#define DCRSR 0xE000EDF4u   /* Debug Core Register Selector */
#define DCRDR 0xE000EDF8u   /* Debug Core Register Data */
#define DEMCR 0xE000EDFCu   /* Debug Exception and Monitor Control */
#define DBGKEY 0xA05F0000u
#define C_DEBUGEN (1u<<0)
#define C_HALT    (1u<<1)
#define S_REGRDY  (1u<<16)
#define S_HALT    (1u<<17)

static uint32_t dhcsr(void){ int o; return mem_read(DHCSR,&o); }

/* wait until (dhcsr & mask) == mask, up to ~tries polls; 1 on success. */
static int wait_dhcsr(uint32_t mask,int tries){
    for(int i=0;i<tries;i++){ if((dhcsr()&mask)==mask) return 1; }
    return 0;
}

static int cm_halt(void){
    mem_write(DHCSR, DBGKEY | C_DEBUGEN | C_HALT);
    return wait_dhcsr(S_HALT, 100);
}
static void cm_run(void){
    mem_write(DHCSR, DBGKEY | C_DEBUGEN);   /* clear C_HALT, keep debug enabled */
}
static int cm_is_halted(void){ return (dhcsr()&S_HALT)!=0; }

/* ARMv7-M core-register numbers: 0..12 = R0..R12, 13 = SP, 14 = LR,
 * 15 = Debug Return Address (PC), 16 = xPSR, 17 = MSP, 18 = PSP. */
static int cm_reg_read(uint32_t n,uint32_t*out){
    mem_write(DCRSR, n & 0x7f);           /* REGWnR = 0 (read) */
    if(!wait_dhcsr(S_REGRDY,100)) return 0;
    int o; *out = mem_read(DCRDR,&o);
    return o;
}
static int cm_reg_write(uint32_t n,uint32_t val){
    mem_write(DCRDR, val);
    mem_write(DCRSR, (n & 0x7f) | (1u<<16)); /* REGWnR = 1 (write) */
    return wait_dhcsr(S_REGRDY,100);
}

/* ---- CLI ---------------------------------------------------------------- */
static const char *REGNAME[] = {
    "r0","r1","r2","r3","r4","r5","r6","r7","r8","r9","r10","r11","r12",
    "sp","lr","pc","xpsr","msp","psp"
};

static void dump_regs(void){
    for(uint32_t n=0;n<=18;n++){
        uint32_t v=0;
        if(cm_reg_read(n,&v)) printf("  %-4s = 0x%08x\n", REGNAME[n], v);
        else                  printf("  %-4s = <read failed>\n", REGNAME[n]);
    }
}

static uint32_t parse_u32(const char*s){ return (uint32_t)strtoul(s,NULL,0); }

static void usage(void){
    fprintf(stderr,
      "swdrpc - Cortex-M debug over SWD for the SyncBoss MCU (issue #78)\n"
      "  Run only in a bench window, with the oculus_swd driver unbound.\n"
      "Verbs:\n"
      "  (none)            bring up SWD, print IDCODE and halt status\n"
      "  regs              halt, dump r0-r15/xpsr/msp/psp, then resume\n"
      "  halt [hold]       halt (and stay halted if 'hold' given, else resume)\n"
      "  run               resume the core\n"
      "  regw N VAL        halt, write core register N (0-12 r0-r12,13 sp,14 lr,15 pc), resume\n"
      "  mem ADDR [N]      read N (default 1) words from ADDR\n"
      "  memw ADDR VAL     write one word (DANGEROUS; RAM/registers only)\n");
}

int main(int argc,char**argv){
    gexport(GPIO_CLK); gexport(GPIO_IO);
    gdir(GPIO_CLK,"out");
    clk_fd=gopen(GPIO_CLK,"value",O_RDWR);
    io_dir_fd=gopen(GPIO_IO,"direction",O_RDWR);
    io_fd=gopen(GPIO_IO,"value",O_RDWR);
    if(clk_fd<0||io_fd<0||io_dir_fd<0){ fprintf(stderr,"gpio open failed (oculus_swd still bound?): %s\n",strerror(errno)); return 2; }
    gdir(GPIO_CLK,"out"); set_io_out();

    int rc=0;
    uint32_t idcode=0;
    if(!swd_bringup(&idcode)){ fprintf(stderr,"bringup failed\n"); rc=1; goto done; }
    printf("IDCODE = 0x%08x  halted=%d\n", idcode, cm_is_halted());

    const char*verb = argc>1 ? argv[1] : "";
    if(!*verb){ usage(); }
    else if(!strcmp(verb,"run")){ cm_run(); printf("resumed; halted=%d\n", cm_is_halted()); }
    else if(!strcmp(verb,"halt")){
        if(!cm_halt()){ fprintf(stderr,"halt timed out\n"); rc=1; }
        else { printf("halted\n"); dump_regs(); }
        int hold = argc>2 && !strcmp(argv[2],"hold");
        if(!hold){ cm_run(); printf("resumed\n"); }
        else printf("left HALTED (tracking is paused until 'swdrpc run')\n");
    }
    else if(!strcmp(verb,"regs")){
        if(!cm_halt()){ fprintf(stderr,"halt timed out\n"); rc=1; }
        else { dump_regs(); cm_run(); printf("resumed\n"); }
    }
    else if(!strcmp(verb,"regw")){
        if(argc<4){ usage(); rc=2; goto done; }
        uint32_t n=parse_u32(argv[2]), v=parse_u32(argv[3]);
        if(!cm_halt()){ fprintf(stderr,"halt timed out\n"); rc=1; }
        else {
            int w=cm_reg_write(n,v);
            uint32_t rb=0; int r=cm_reg_read(n,&rb);
            printf("  reg %u <- 0x%08x (%s); readback 0x%08x%s\n",
                   n, v, w?"ok":"timeout", rb, r?"":" <read failed>");
            cm_run(); printf("resumed\n");
        }
    }
    else if(!strcmp(verb,"mem")){
        if(argc<3){ usage(); rc=2; goto done; }
        uint32_t a=parse_u32(argv[2]);
        uint32_t n=argc>3?parse_u32(argv[3]):1;
        ap_write(0x0, CSW_INC32);
        for(uint32_t i=0;i<n;i++){ int o=0; uint32_t v=mem_read(a+4*i,&o); printf("  0x%08x: 0x%08x%s\n",a+4*i,v,o?"":" [parity?]"); }
    }
    else if(!strcmp(verb,"memw")){
        if(argc<4){ usage(); rc=2; goto done; }
        uint32_t a=parse_u32(argv[2]), v=parse_u32(argv[3]);
        ap_write(0x0, CSW_OFF32);
        mem_write(a,v);
        int o=0; uint32_t rb=mem_read(a,&o);
        printf("  wrote 0x%08x to 0x%08x; readback 0x%08x%s\n", v, a, rb, o?"":" [parity?]");
        ap_write(0x0, CSW_INC32);
    }
    else { usage(); rc=2; }

done:
    set_io_in(); gdir(GPIO_CLK,"in");
    if(clk_fd>=0) close(clk_fd);
    if(io_fd>=0) close(io_fd);
    if(io_dir_fd>=0) close(io_dir_fd);
    gunexport(GPIO_CLK); gunexport(GPIO_IO);
    return rc;
}
