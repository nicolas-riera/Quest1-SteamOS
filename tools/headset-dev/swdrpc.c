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
#include <signal.h>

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

/* SWD request header; returns 1 on OK ack. Retries on WAIT and realigns with a
 * turnaround on a non-OK ack (exactly swdprobe.c — the nRF52 DP WAITs often, and
 * skipping the retry/turnaround desyncs the bit framing: every later read then
 * returns 0xffffffff with a parity error). */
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

#define DP_IDCODE 0x0
#define DP_ABORT  0x0
#define DP_CTRLSTAT 0x4
#define DP_SELECT 0x8
#define DP_RDBUFF 0xC
#define ABORT_CLEAR 0x1E
#define CSW_INC32 0x23000012u    /* 32-bit (SIZE=word), auto-increment */
#define CSW_OFF32 0x23000002u    /* 32-bit (SIZE=word), no auto-increment (single word).
                                  * NOTE: the old value 0x23000010 had SIZE=0 (BYTE), so writes to
                                  * SRAM only stored one byte (PPB regs are word-forced, so those
                                  * still worked); fixed to SIZE=word on 2026-12-30. */
#define SEL(ap) (((uint32_t)(ap))<<24)

static void select_ap(uint8_t apsel){ dp_write(DP_SELECT, SEL(apsel)); }

/* Single 32-bit MEM-AP read (exactly swdprobe.c's proven method). */
static uint32_t mem_read(uint32_t addr,int*ok){
    ap_write(0x4, addr);         /* TAR */
    ap_read(0xC, NULL);          /* DRW: posted, discard */
    return ap_read(0xC, ok);     /* DRW: value */
}

static void clear_sticky(void){ dp_write(DP_ABORT, ABORT_CLEAR); }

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

/* Set when SIGALRM/SIGTERM asks us to stop; polled by the wait loops so we always
 * return through the normal path (which detaches) instead of being killed halted. */
static volatile sig_atomic_t g_abort = 0;

/* wait until (dhcsr & mask) == mask, up to ~tries polls; 1 on success. */
static int wait_dhcsr(uint32_t mask,int tries){
    for(int i=0;i<tries;i++){ if(g_abort) return 0; if((dhcsr()&mask)==mask) return 1; }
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

/* ---- FPB (Flash Patch and Breakpoint), FPBv1 on Cortex-M4 ---------------- */
#define FP_CTRL  0xE0002000u
#define FP_COMP0 0xE0002008u

static void fpb_enable(void){ mem_write(FP_CTRL, (1u<<1)|(1u<<0)); } /* KEY|ENABLE */
static void fpb_disable(void){ mem_write(FP_CTRL, (1u<<1)); }        /* KEY, ENABLE=0 */
/* Break when PC reaches a flash address (0x00000000..0x1FFFFFFF). */
static void fpb_set(uint32_t idx,uint32_t addr){
    uint32_t replace = (addr & 2u) ? 2u : 1u;   /* upper / lower halfword */
    uint32_t comp = (addr & 0x1FFFFFFCu) | (replace<<30) | 1u;
    mem_write(FP_COMP0 + 4u*idx, comp);
}
static void fpb_clear(uint32_t idx){ mem_write(FP_COMP0 + 4u*idx, 0); }

/* ---- Call an MCU function over SWD --------------------------------------- */
/* Halt, save r0-r15+xPSR, set the arguments, point LR at a flash 'trap'
 * address (FPB breakpoint) and PC at the function, resume, catch the return,
 * read R0, then restore the full context. The core's mode (IPSR) is left as it
 * was -- the function runs in the interrupted context and the restore resumes
 * it cleanly; SP is reused (the real stack has ample headroom). 'trap' must be
 * a flash code address the function will reach only on return. Returns 1 if the
 * trap was hit; *ret = R0. On timeout the core is forced halted and restored. */
/* Full form: up to 4 register args, optional stack args (AAPCS: the 5th
 * argument and beyond at [SP], [SP+4]...), and an explicit SP (sp_set != 0,
 * used when there are stack args or staged buffers; it must point into free
 * stack below the saved SP). */
/* Max DHCSR polls a called function may take before the return trap. Default
 * suits quick functions; a blocking worker (e.g. the DM connect retry loop)
 * needs more wall-clock time, so it is raised around that call. */
static int g_call_polls = 4000;
/* When set, the exit path leaves the Flash Patch unit (FP_CTRL/FP_COMP/FP_REMAP) ENABLED and
 * only drops halting-debug (C_DEBUGEN) so the MCU can still sleep -- used by `fpatch` to keep a
 * flash-patch remap live after we detach. */
static int g_keep_fpb = 0;
#define FP_REMAP 0xE0002004u

static int cm_call_full(uint32_t func,uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3,
                        const uint32_t*stk,int nstk,uint32_t sp_set,
                        uint32_t trap,uint32_t*ret){
    if(!cm_halt()) return 0;
    uint32_t save[17];
    for(uint32_t n=0;n<=16;n++){ if(!cm_reg_read(n,&save[n])) return 0; }
    uint32_t sp = sp_set ? (sp_set & ~7u) : save[13];
    for(int i=0;i<nstk;i++) mem_write(sp + 4u*(uint32_t)i, stk[i]);
    cm_reg_write(0,r0); cm_reg_write(1,r1); cm_reg_write(2,r2); cm_reg_write(3,r3);
    cm_reg_write(13, sp);
    cm_reg_write(14, trap|1u);   /* LR -> trap (Thumb) */
    cm_reg_write(15, func|1u);   /* PC -> function entry (Thumb) */
    /* xPSR left as saved (Thumb bit already set, IPSR preserved) */
    fpb_enable(); fpb_set(0, trap);
    cm_run();
    int ok = wait_dhcsr(S_HALT, g_call_polls);
    if(!ok) cm_halt();           /* force halt if it did not return in time */
    fpb_clear(0); fpb_disable();
    uint32_t pc=0,rr=0;
    cm_reg_read(15,&pc); cm_reg_read(0,&rr);
    int hit = ok && ((pc & ~1u)==(trap & ~1u));
    for(uint32_t n=0;n<=16;n++) cm_reg_write(n, save[n]);  /* restore context */
    if(ret)*ret=rr;
    return hit;
}
static int cm_call(uint32_t func,uint32_t a0,uint32_t a1,uint32_t a2,uint32_t a3,
                   uint32_t trap,uint32_t*ret){
    return cm_call_full(func,a0,a1,a2,a3,NULL,0,0,trap,ret);
}

/* Fully release the core: clear breakpoints and vector catches, resume, DISABLE
 * halting debug, and drop the DAP power request. Leaving C_DEBUGEN set keeps the
 * nRF52 from sleeping, which hangs the SyncBoss driver's sleep wait. Every run
 * must end with this. */
/* Single-step one instruction, interrupts masked (C_STEP|C_MASKINTS). Core must
 * be halted. Used to move PC off an FPB breakpoint before re-arming it. */
static int cm_step(void){
    mem_write(DHCSR, DBGKEY | C_DEBUGEN | (1u<<2) | (1u<<3));
    return wait_dhcsr(S_HALT, 2000);
}

static void cm_detach(void){
    fpb_clear(0); fpb_disable();
    mem_write(DEMCR, 0);                 /* clear DWT/vector-catch/monitor */
    mem_write(DHCSR, DBGKEY|C_DEBUGEN);  /* resume first: C_HALT=0, debug still on */
    mem_write(DHCSR, DBGKEY);            /* then C_DEBUGEN=0: leave halting-debug mode
                                          * (clearing C_DEBUGEN while still halted does
                                          * not resume, which is why a one-shot write failed) */
}

/* Breakpoint two functions for up to maxk windows; at each hit dump r0-r3 and a few
 * words at the pointer args, to see what the firmware does. Generic (works for the
 * host-push functions FUN_00013324/FUN_000133d4 and the DM RX handlers). Core must be
 * halted on entry; left halted on return. Returns the number of hits. */
/* The firmware has an anti-debug trap: a `bkpt #0` at 0x0000ca30, taken only when
 * DHCSR.C_DEBUGEN is set (i.e. a debugger is attached). It sits in the DM critical
 * section, so the asynchronous DM transmit hits it and the core halts there whenever
 * we are attached -- which stalls the very transmit we are trying to make. Stepping
 * the PC past the halfword (to 0xca32 = `bx lr`) and resuming lets the transmit (and
 * everything else) complete normally; the check only ever wanted to catch a debugger. */
#define ANTIDEBUG_BKPT 0x0000ca30u
static int rx_capture(uint32_t ha, uint32_t hb, int maxk, const char*phase){
    int quiet=0, hits=0, adskips=0;
    fpb_set(1,ha); fpb_set(2,hb); fpb_enable();
    for(int k=0;k<maxk && !g_abort;k++){
        cm_run();
        if(!wait_dhcsr(S_HALT, 40000)){ if(++quiet>=2) break; else continue; }
        quiet=0;
        uint32_t pc=0; cm_reg_read(15,&pc); uint32_t pcm=pc&~1u;
        if(pcm==ANTIDEBUG_BKPT){ adskips++; cm_reg_write(15,(ANTIDEBUG_BKPT+2)|1u); continue; } /* skip anti-debug trap (DM-TX critical section: proof the transmit path ran) */
        int ea=(pcm==(ha&~1u)), eb=(pcm==(hb&~1u));
        if(!ea && !eb){ printf("  [%s] halted elsewhere pc=0x%08x\n",phase,pc); break; }
        uint32_t r0=0,r1=0,r2=0,r3=0;
        cm_reg_read(0,&r0); cm_reg_read(1,&r1); cm_reg_read(2,&r2); cm_reg_read(3,&r3);
        printf("  [%s] @%s r0=%08x r1=%08x r2=%08x r3=%08x", phase, ea?"A":"B", r0,r1,r2,r3);
        /* dump words at whichever of r1/r2/r3 looks like a RAM data pointer */
        uint32_t dp = (r2>=0x20000000&&r2<0x20010000)?r2 : (r1>=0x20000000&&r1<0x20010000)?r1 : 0;
        if(dp){ printf("  [%08x]:",dp); ap_write(0x0,CSW_INC32);
                for(int i=0;i<12;i++){ int oo; uint32_t w=mem_read(dp+4u*i,&oo); printf(" %08x",w); } }
        printf("\n"); hits++;
        fpb_clear(1); fpb_clear(2); fpb_disable(); cm_step(); fpb_set(1,ha); fpb_set(2,hb); fpb_enable();
    }
    fpb_clear(1); fpb_clear(2); fpb_disable();
    printf("  [%s] hits=%d, DM-TX anti-debug trap skipped %d× (%s)\n",
           phase, hits, adskips, adskips?"transmit path ran -- packet went on-air":"NO TX seen in this window");
    return hits;
}

/* Non-halting RAM watch: the AHB-AP reads physical memory while the core keeps
 * running, so (unlike rx_capture, which halts on FPB hits and thereby stalls the
 * radio RX timing) this lets the MCU actually receive the controller's reply.
 * Snapshots a set of RAM windows, then polls them for ~duration_ms with the core
 * free, printing every word that changes (addr: old -> new). This is how we catch
 * the controller's pubkey reply to the ecdh_public_key request. */
struct watchwin { uint32_t base; int nwords; const char*name; };
static void nonhalt_watch(const struct watchwin*w,int nw,int iters,int step_ms){
    /* allocate snapshot */
    int total=0; for(int i=0;i<nw;i++) total+=w[i].nwords;
    uint32_t *snap=(uint32_t*)calloc((size_t)total,sizeof(uint32_t));
    uint32_t *cur =(uint32_t*)calloc((size_t)total,sizeof(uint32_t));
    if(!snap||!cur){ free(snap); free(cur); return; }
    cm_run();                       /* make sure the core is running (free) */
    /* baseline */
    { int idx=0; for(int i=0;i<nw;i++){ ap_write(0x0,CSW_INC32);
        for(int j=0;j<w[i].nwords;j++){ int o; snap[idx++]=mem_read(w[i].base+4u*(uint32_t)j,&o); } } }
    printf("-- non-halting watch (core running), %d iters x %dms --\n", iters, step_ms);
    int any=0;
    for(int k=0;k<iters && !g_abort;k++){
        usleep((useconds_t)step_ms*1000);
        int idx=0;
        for(int i=0;i<nw;i++){ ap_write(0x0,CSW_INC32);
            for(int j=0;j<w[i].nwords;j++){ int o; cur[idx]=mem_read(w[i].base+4u*(uint32_t)j,&o);
                if(cur[idx]!=snap[idx]){
                    printf("  t+%4dms %s %08x: %08x -> %08x\n",(k+1)*step_ms,w[i].name,
                           w[i].base+4u*(uint32_t)j, snap[idx], cur[idx]);
                    snap[idx]=cur[idx]; any++;
                }
                idx++;
            } }
    }
    if(!any) printf("  (no RAM changes observed in watched windows)\n");
    free(snap); free(cur);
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
      "  memw ADDR VAL     write one word (DANGEROUS; RAM/registers only)\n"
      "  selftest          call a `bx lr` with a sentinel in R0: proves the call mechanism, no side effects\n"
      "  call FUNC [a0 a1 a2 a3] [--trap T]  call an MCU function, print R0 (resumes after)\n");
}

static void on_abort(int sig){ (void)sig; g_abort = 1; }

int main(int argc,char**argv){
    setvbuf(stdout, NULL, _IOLBF, 0);   /* line-buffered: output survives a signal */
    /* On a stop request, set g_abort so the wait loops bail and we exit through the
     * normal path (cm_detach), never leaving the MCU halted. alarm() self-limits the
     * run so a stuck session can't hang the tracking stack. */
    struct sigaction sa; memset(&sa,0,sizeof sa); sa.sa_handler = on_abort;
    sigaction(SIGTERM,&sa,NULL); sigaction(SIGINT,&sa,NULL); sigaction(SIGALRM,&sa,NULL);
    alarm(280);   /* self-limit under the harness `timeout`; a pkt_id sweep + slow bit-banged
                  * SWD needs more than the original 35 s */

    gexport(GPIO_CLK); gexport(GPIO_IO);
    gdir(GPIO_CLK,"out");
    clk_fd=gopen(GPIO_CLK,"value",O_RDWR);
    io_dir_fd=gopen(GPIO_IO,"direction",O_RDWR);
    io_fd=gopen(GPIO_IO,"value",O_RDWR);
    if(clk_fd<0||io_fd<0||io_dir_fd<0){ fprintf(stderr,"gpio open failed (oculus_swd still bound?): %s\n",strerror(errno)); return 2; }
    gdir(GPIO_CLK,"out"); set_io_out();

    int rc=0, brought_up=0;
    uint32_t idcode=0;
    if(!swd_bringup(&idcode)){ fprintf(stderr,"bringup failed\n"); rc=1; goto done; }
    brought_up=1;
    printf("IDCODE = 0x%08x\n", idcode);   /* no PPB access here: a PPB fault would wedge the DP */

    const char*verb = argc>1 ? argv[1] : "";
    if(!strcmp(verb,"dbg")){
        /* Localise the PPB/debug-register access: read a few known registers
         * (robust RDBUFF method) and report the DP sticky-error state. */
        struct { const char*n; uint32_t a; } r[] = {
            {"FICR.PART   ",0x10000100},{"RAM@20000000",0x20000000},{"CPUID       ",0xE000ED00},
            {"FICR(again) ",0x10000100},{"DHCSR       ",DHCSR},{"FICR(again2)",0x10000100},
        };
        for(unsigned i=0;i<sizeof r/sizeof*r;i++){
            clear_sticky();
            int o=0; uint32_t v=mem_read(r[i].a,&o);
            int oc=0; uint32_t cs=dp_read(DP_CTRLSTAT,&oc);
            printf("  %s = 0x%08x%s  (CTRL/STAT=0x%08x STICKYERR=%d)\n",
                   r[i].n, v, o?"":" [parity]", cs, (cs>>5)&1);
        }
    }
    else if(!*verb){ usage(); }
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
    else if(!strcmp(verb,"selftest")){
        /* Call a `bx lr` (flash 0x004b6) with a sentinel in R0, trapping the
         * return at another `bx lr` (0x004be). Proves set-args/run/trap/read-R0
         * with zero side effects, then restores and resumes. */
        uint32_t sentinel=0x51a4b0adu, r0=0;
        int hit=cm_call(0x004b6, sentinel,0,0,0, 0x004be, &r0);
        printf("selftest: hit_trap=%d  R0=0x%08x (expected 0x%08x) -> %s\n",
               hit, r0, sentinel, (hit && r0==sentinel)?"PASS":"FAIL");
        cm_run(); printf("resumed\n");
        if(!(hit && r0==sentinel)) rc=1;
    }
    else if(!strcmp(verb,"stagetest")){
        /* Validate staging buffers in free stack + a real 3-arg call with
         * pointer args: write a pattern to 'src', memcpy it to 'dst' via the
         * Quest 1 memcpy (FUN_00018884(dst,src,len)), read 'dst' back. */
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t src=(sp-0x80)&~3u, dst=(sp-0x40)&~3u, spc=(sp-0x200)&~7u;
        uint32_t pat[4]={0x11223344,0x55667788,0x99aabbcc,0xddeeff00};
        for(int i=0;i<4;i++) mem_write(src+4u*i, pat[i]);
        for(int i=0;i<4;i++) mem_write(dst+4u*i, 0);
        uint32_t r0=0;
        int hit=cm_call_full(0x18884, dst, src, 16, 0, NULL,0, spc, 0x004be, &r0);
        int okcmp=1; for(int i=0;i<4;i++){ int o=0; uint32_t v=mem_read(dst+4u*i,&o); if(v!=pat[i]||!o) okcmp=0; }
        printf("stagetest: sp=0x%08x src=0x%08x dst=0x%08x hit=%d memcpy_ok=%d -> %s\n",
               sp,src,dst,hit,okcmp,(hit&&okcmp)?"PASS":"FAIL");
        cm_run(); printf("resumed\n");
        if(!(hit&&okcmp)) rc=1;
    }
    else if(!strcmp(verb,"call")){
        if(argc<3){ usage(); rc=2; goto done; }
        uint32_t func=parse_u32(argv[2]);
        uint32_t a[4]={0,0,0,0};
        for(int i=0;i<4 && 3+i<argc;i++) a[i]=parse_u32(argv[3+i]);
        uint32_t trap = argc>7 ? parse_u32(argv[7]) : 0x004be; /* default: a flash `bx lr` */
        uint32_t r0=0;
        int hit=cm_call(func, a[0],a[1],a[2],a[3], trap, &r0);
        printf("call 0x%08x(0x%x,0x%x,0x%x,0x%x) -> hit_trap=%d R0=0x%08x\n",
               func, a[0],a[1],a[2],a[3], hit, r0);
        cm_run(); printf("resumed\n");
        if(!hit) rc=1;
    }
    else if(!strcmp(verb,"dmconnect")){
        /* Live probe (issue #78, Step 3): over SWD, in ONE session, enter DM
         * mode (FUN_000123f8), DM-connect the controller (FUN_00012b50(dev_lo,
         * dev_hi, retries)), and -- if connected -- send our public key
         * (FUN_00012440, tag 0x12) and diff a RAM window to locate the reply.
         * The address is one 64-bit hex (as q1-pair-hal scan prints it); word
         * order is natural (lo = low 32). No key is injected and no flash is
         * written; detaches on exit. The caller must restart the tracking stack
         * afterwards (the HAL re-init exits DM mode so the MCU can sleep again).
         *   usage: swdrpc dmconnect <addr64hex> [retries] [dev] [setver] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc dmconnect <addr64hex> [retries] [dev] [setver]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries = argc>3 ? parse_u32(argv[3]) : 400;
        uint32_t devid   = argc>4 ? parse_u32(argv[4]) : 0;
        /* setver (optional): temporarily write the advertised Pulsar CL version source
         * 0x20008b68 (prepare_beacon_handler FUN_0000d2b4 reads it; byte[1] low nibble of
         * the beacon = version; live value is 7). 0 = leave it alone. Restored on exit. */
        uint32_t setver  = argc>5 ? parse_u32(argv[5]) : 0;
        const uint32_t VERADDR=0x20008b68;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, SEND=0x12440, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t ver_orig=0; int vo=0;
        if(setver){
            ver_orig=mem_read(VERADDR,&vo);
            mem_write(VERADDR, setver);
            int vc=0; uint32_t vrb=mem_read(VERADDR,&vc);
            printf("version bump: 0x%08x <- 0x%08x (orig 0x%08x, readback 0x%08x)\n",
                   VERADDR, setver, ver_orig, vrb);
        }
        uint32_t r_enter=0;
        int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        /* retries==0 => SKIP the connect: the pairing packet (ring FUN_00012440) does not
         * need a connection, and the Q1/Q3 pair paths do NOT dmm_connect. Test sending the
         * pubkey request straight to the advertising controller (dev = devid arg). */
        int skipc = (retries==0);
        uint32_t r_con=0; int h1=0;
        if(!skipc){
            g_call_polls = 200000;
            h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
            g_call_polls = 4000;
            printf("connect FUN_00012b50(0x%08x,0x%08x,%u): hit=%d R0=0x%08x (%d)\n",
                   lo,hi,retries,h1,r_con,(int32_t)r_con);
        } else {
            printf("SKIP connect (retries=0): sending pubkey to advertising dev=0x%02x\n", devid);
        }
        if(skipc || (h1 && r_con==0)){
            printf("*** DM-CONNECTED ***\n");
            const uint32_t RXH=0x13324;    /* FUN_00013324(reg,flag,data,len) host push (0x90/0x7d...) */
            const uint32_t RXH2=0x133d4;   /* FUN_000133d4(reg,data,len) host push (0x8f DM data)      */
            cm_halt();
            int o; uint32_t st=mem_read(0x2000a1b0,&o);   /* ==0x10989/0x1077d when connected */
            uint32_t hw=mem_read(0x2000b084,&o)&0xffu;    /* DAT_00011fb0(0x2000af7c)+0x108 = handle */
            uint32_t send_dev = skipc ? devid : (devid ? devid : hw);
            printf("conn-state@2000a1b0=0x%08x  handle@2000b084=0x%02x  -> send dev=0x%02x\n", st, hw, send_dev);
            /* dump the connection / device region to locate the real device handle */
            printf("-- conn/device region --\n");
            for(uint32_t a=0x2000b060;a<0x2000b0a8;a+=16){ int o0,o1,o2,o3;
                printf("  %08x: %08x %08x %08x %08x\n", a,
                    mem_read(a,&o0),mem_read(a+4,&o1),mem_read(a+8,&o2),mem_read(a+12,&o3)); }
            for(uint32_t a=0x2000a1a8;a<0x2000a1f0;a+=16){ int o0,o1,o2,o3;
                printf("  %08x: %08x %08x %08x %08x\n", a,
                    mem_read(a,&o0),mem_read(a+4,&o1),mem_read(a+8,&o2),mem_read(a+12,&o3)); }
            /* Phase A: what the controller sends on its own after connect (negotiation) */
            printf("-- pre-send capture --\n");
            rx_capture(RXH, RXH2, 3, "pre");
            cm_halt();
            /* Build the pubkey request in the Q1-NATIVE framing. The Q1 legacy pair
             * (FUN_00001ffc) calls FUN_00012440(req_type=1, dev, hdr, data[20], 0x20) with
             * the tag at hdr[0x12] (=0x14 for legacy) and the Touch Plus DOES answer it (-1,
             * declining legacy) -- so the Q1's wire layout and the req_type=1 pairing channel
             * reach the controller's pairing handler. We mirror it exactly but swap in the
             * ECDH content: tag 0x12 (pubkey) at hdr[0x12], 32-byte pubkey as the data, and
             * hdr[0x10..0x11]=2000 so the stack waits for a reply. req_type is the SEND env
             * (default 1 = the legacy/pairing channel; set SWDRPC_REQT to try 0). */
            uint32_t reqt=0; { const char*e=getenv("SWDRPC_REQT"); if(e) reqt=(uint32_t)strtoul(e,0,0); }
            uint32_t tag=0x12; { const char*e=getenv("SWDRPC_TAG"); if(e) tag=(uint32_t)strtoul(e,0,0); }
            int listen = getenv("SWDRPC_LISTEN")!=NULL;
            uint32_t sp=0; cm_reg_read(13,&sp);
            uint32_t hdrp=(sp-0x80)&~3u, datp=(sp-0x60)&~3u, spc=(sp-0x300)&~7u;
            /* FAITHFUL replication of the Q3 ecdh_public_key send (q3-syncboss FUN_0004800c),
             * which is proven against a real Touch Plus. The Q3 calls its request/reply primitive
             * FUN_00045eec(req_type=0, dev, header, data=pubkey, len=0x20) with header[0x10..0x11]=
             * 2000 (reply timeout) and the tag 0x12 in the header (at header[0x13] in the Q3's
             * 20-byte header). The Q1's twin primitive FUN_00012440 has the IDENTICAL signature
             * but reads the tag from header[0x12] (its header is one byte shorter), so the same
             * logical request maps to: req_type=0, header[0x10..0x11]=2000, header[0x12]=tag,
             * data = the PURE 32-byte public key, len=0x20. (Earlier attempts used req_type=1,
             * prepended the tag to the data and len 0x21 -- none matched the Q3; the elk pkt_id-0
             * dispatch also treats 0x12 as a no-op, so the reply must come via this req/reply
             * channel, not a raw send.) SWDRPC_REQT / SWDRPC_TAG override for sweeping. */
            uint8_t hb[20]; memset(hb,0,sizeof hb);
            hb[0x10]=0xD0; hb[0x11]=0x07;   /* reply timeout 2000 (LE) */
            hb[0x12]=(uint8_t)tag;          /* tag in the Q1-native header position */
            for(int i=0;i<5;i++){ uint32_t w; memcpy(&w,hb+4*i,4); mem_write(hdrp+4u*i,w); }
            uint8_t pl[32]; for(int i=0;i<32;i++) pl[i]=(uint8_t)(0xB0+i); /* pure 32B pubkey */
            for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i, w); }
            uint32_t stk[1]={0x20};                      /* data length = 32 (pure pubkey) */
            /* SWDRPC_MODE2: force the request transport to mode 2 (the reply-EXPECTING
             * transmit FUN_0000d130/FUN_0000d644, which sets up a reply slot + timeout)
             * instead of mode 1 (FUN_00010f44, fire-and-forget). The drain FUN_00012604
             * picks the path from *0x2000a800 (DAT_00012940): ==2 -> mode 2, ==1 -> mode 1.
             * If the Touch Plus only answers a request sent on the reply channel, this is
             * what makes its ECDH responder reply. Reset by the SYSRESETREQ at cleanup. */
            if(getenv("SWDRPC_MODE2")){ int om=0; uint32_t mo=mem_read(0x2000a800,&om);
                mem_write(0x2000a800,2); int mc=0; uint32_t mr=mem_read(0x2000a800,&mc);
                printf("force mode2: *0x2000a800 0x%08x -> 0x%08x\n", mo, mr); }
            uint32_t r_send=0;
            int hs=cm_call_full(SEND, reqt, send_dev, hdrp, datp, stk,1, spc, TRAP, &r_send);
            printf("send-pubkey FUN_00012440(req=%u,dev=0x%02x,tag=0x%02x@hdr0x12,pubkey@data,len0x20): hit=%d R0=0x%08x (%d)\n",
                   reqt,send_dev,tag,hs,r_send,(int32_t)r_send);
            if(listen){
                /* Push the pubkey on the DM link via the direct active-link send FUN_00010f44. */
                /* GROUND TRUTH from the Q1 RX handler FUN_00011ec0: the on-air DM app payload
                 * is [tag][data] with the TAG AT OFFSET 0 (the RX side copies the received app
                 * bytes to +0x13 after a locally-built 0x13-byte addr header, and the host reads
                 * resp[0x13] = that first app byte = the tag). So the pubkey request app payload =
                 * [0x12][32-byte pubkey], 33 bytes, tag at [0]. (Earlier tag@0x12/0x13 put it deep
                 * in the data = wrong; the Q3 20-byte "header" was its internal request queue, not
                 * the on-air layout.) pkt_id 0 = the pubkey DM channel (req_type). */
                /* pkt_id SWEEP: the controller routes DM packets by pkt_id to different handlers
                 * (pkt_id 0 = pairing-packet handler where opcode 0x12 is a no-op; pkt_id 1 = IMU
                 * register access). The ECDH responder must be on another pkt_id. Send the pubkey
                 * request ([0x12][32B pubkey], tag at [0] per the RX-handler ground truth) on
                 * pkt_id 0..7 and breakpoint the Q1 RX handlers after each to catch which pkt_id
                 * makes the controller reply. SWDRPC_PIDS=N restricts to a single pkt_id. */
                const uint32_t SEND2=0x10f44;
                int pid_lo=0, pid_hi=7; { const char*e=getenv("SWDRPC_PIDS"); if(e){ pid_lo=pid_hi=(int)strtoul(e,0,0);} }
                for(int pid=pid_lo; pid<=pid_hi && !g_abort; pid++){
                    cm_halt();
                    uint32_t sp2=0; cm_reg_read(13,&sp2);
                    uint32_t dp=(sp2-0x120)&~3u;
                    uint8_t fp[33]; fp[0]=0x12; for(int i=0;i<32;i++) fp[1+i]=(uint8_t)(0xB0+i); /* [tag][pubkey] */
                    for(int i=0;i<9;i++){ uint32_t w=0; memcpy(&w,fp+4*i,(4*i+4<=33)?4:(33-4*i)); mem_write(dp+4u*i,w); }
                    uint32_t r2=0;
                    int h2=cm_call(SEND2, send_dev, (uint32_t)pid, 33, dp, TRAP, &r2);
                    printf("send pkt_id=%d: hit=%d R0=0x%08x -> rx:\n", pid, h2, r2);
                    cm_halt();
                    rx_capture(0x11ec0, 0x11f0c, 6, "rx");   /* catch any controller DM reply */
                    cm_run(); usleep(50000);
                }
                /* now let the core run FREE (no FPB halting that breaks radio RX) and watch RAM
                 * for the controller's reply over the Q3-confirmed ~3s window. */
                static const struct watchwin ww[]={
                    {0x20000c00, 160, "buf"},   /* host-push/DM scratch buffers      */
                    {0x2000a180,  32, "a1x"},   /* conn-state / negotiation          */
                    {0x2000b000,  48, "dev"},   /* device / handle region            */
                };
                nonhalt_watch(ww, 3, 30, 100);  /* 30 x 100ms = 3s, core free */
                cm_run();
                goto dm_done;
            }
            /* Phase B: catch the controller's reply (its public key) */
            printf("-- post-send capture --\n");
            cm_halt();
            rx_capture(RXH, RXH2, 90, "post");
            /* Phase B2: the ring send (FUN_00012440) may not drain on an active DM link.
             * Try the DIRECT DM data send FUN_00010f44(dev, pkt_id, len, data) with the
             * full 52-byte app payload built inline: 20-byte header (bytes 0x10-0x11 =
             * 2000 LE, byte 0x13 = tag 0x12) + 32-byte public key. */
            {
                const uint32_t SEND2=0x10f44;
                cm_halt();
                uint32_t sp2=0; cm_reg_read(13,&sp2);
                uint32_t dp=(sp2-0x120)&~3u;
                uint8_t fp[51]; memset(fp,0,sizeof fp);  /* 19-byte hdr + 32-byte pubkey, Q1-native */
                fp[0x10]=0xD0; fp[0x11]=0x07;   /* reply timeout 2000 (LE) */
                fp[0x12]=0x12;                  /* tag = pubkey, Q1-native position */
                for(int i=0;i<32;i++) fp[0x13+i]=(uint8_t)(0xB0+i); /* dummy pubkey */
                for(int i=0;i<13;i++){ uint32_t w; memcpy(&w,fp+4*i,4); mem_write(dp+4u*i,w); }
                uint32_t r2=0;
                int h2=cm_call(SEND2, send_dev, 1 /*pkt_id=pairing*/, 51, dp, TRAP, &r2);
                printf("send-direct FUN_00010f44(dev=0x%02x,pkt_id=1,len=51,hdr[0x12]=0x12): hit=%d R0=0x%08x\n",
                       send_dev,h2,r2);
                printf("-- post-direct capture --\n");
                cm_halt();
                rx_capture(RXH, RXH2, 90, "pdir");
            }
            /* Phase C: does the link survive the request, or did the controller reject it?
             * Poll the connection state a few times; a drop from 0x10989/0x1077d to another
             * value means the controller tore the connection down (a rejection signal). */
            printf("-- conn-state after send --\n");
            for(int k=0;k<8 && !g_abort;k++){
                cm_run(); usleep(60000); cm_halt();
                int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
                printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*60,cs,ok?"":" [?]");
            }
        }
    dm_done:
        cm_run();
        if(setver){ mem_write(VERADDR, ver_orig);
            printf("version restored: 0x%08x <- 0x%08x\n", VERADDR, ver_orig); }
    }
    else if(!strcmp(verb,"nativepair")){
        /* Invoke the Q1's OWN pair-by-address routine on the advertising controller and let
         * the native firmware drive the WHOLE sequence (connect + connection negotiation
         * [legacy nonce, tag 0x14, req_type 1, FUN_00001ffc] + whitelist add) exactly as it
         * pairs a Quest 2 controller -- instead of us hand-crafting ECDH packets the old-fw
         * Touch Plus never answers. FUN_000040d8(addr_lo, addr_hi) queues the pairing work
         * item (FUN_00012f64) and kicks the task; we then let the core run and breakpoint:
         *   NEG   = FUN_00001ffc  -> the negotiation ran; its param_2 (r1) struct holds the
         *                            device's "secure required" flag at byte +8. If byte+8 != 0
         *                            the device demands secure/ECDH (legacy is refused);
         *   ASSERT= FUN_00011a58  -> the "Secure pairing not supported" panic (caught here so
         *                            the MCU does not actually reset).
         * No flash is written; detaches on exit; the caller restarts tracking.
         *   usage: swdrpc nativepair <addr64hex> [retries] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc nativepair <addr64hex> [retries]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries = argc>3 ? parse_u32(argv[3]) : 800;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, PAIR=0x40d8;
        const uint32_t NEG=0x1ffc, ASSERT=0x11a58, RXH=0x13324, RXH2=0x133d4, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        /* connect first (so the device is a live DM connection the pairing task can negotiate) */
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50(0x%08x,0x%08x,%u): hit=%d R0=0x%08x (%d)\n",
               lo,hi,retries,h1,r_con,(int32_t)r_con);
        /* queue the native pairing for this address */
        uint32_t r_pair=0; int hp=cm_call(PAIR, lo, hi, 0, 0, TRAP, &r_pair);
        printf("native-pair FUN_000040d8(0x%08x,0x%08x): hit=%d R0=0x%08x\n", lo,hi,hp,r_pair);
        /* let the task run; catch the negotiation and the secure-not-supported assert */
        printf("-- negotiation / assert watch --\n");
        cm_halt();
        rx_capture(NEG, ASSERT, 120, "neg");
        /* then watch the host RX handlers for the controller's negotiation reply */
        printf("-- controller reply watch --\n");
        cm_halt();
        rx_capture(RXH, RXH2, 60, "rx");
        /* conn-state: did the link survive (paired) or drop (rejected)? */
        printf("-- conn-state --\n");
        for(int k=0;k<10 && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
            printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*80,cs,ok?"":" [?]");
        }
        cm_run();
    }
    else if(!strcmp(verb,"legacyneg")){
        /* Call the Q1's OWN connection-negotiation + pair handler FUN_00001ffc directly, with
         * the device's "secure required" flag forced to 0. FUN_00001ffc then (a) sends the
         * legacy nonce connection negotiation -- FUN_00012440(req_type=1, dev, hdr, data[20]=
         * host nonce/key from DAT_00012cc4/ccc, tag 0x14 @ hdr[0x12]) -- and (b) whitelist-pairs
         * the device (FUN_00012c04 -> FUN_00012f64), exactly as it pairs a Quest 2 controller.
         * It asserts "Secure pairing not supported" only when param_2 byte[8] != 0, so we zero
         * it. We hand-build param_1 (byte[1]=dev handle) and param_2 ([0]=addr_lo,[4]=addr_hi,
         * [8]=0) in RAM below SP, then watch the controller's reply (FUN_00011ec0 DM-data in)
         * and the conn-state. No flash is written; detaches on exit.
         *   usage: swdrpc legacyneg <addr64hex> [retries] [dev] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc legacyneg <addr64hex> [retries] [dev]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries = argc>3 ? parse_u32(argv[3]) : 800;
        uint32_t dev     = argc>4 ? parse_u32(argv[4]) : 0;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, NEG=0x1ffc;
        const uint32_t RXH=0x13324, RXH2=0x133d4, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50(0x%08x,0x%08x,%u): hit=%d R0=0x%08x (%d)\n",
               lo,hi,retries,h1,r_con,(int32_t)r_con);
        if(!(h1 && r_con==0) ){ printf("connect failed -- aborting legacyneg\n"); goto ln_done; }
        printf("*** DM-CONNECTED ***\n");
        cm_halt();
        /* locate the live device handle (0 works for connect; also read b084) */
        int o; uint32_t hw=mem_read(0x2000b084,&o)&0xffu;
        uint32_t dh = dev ? dev : hw;
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u;
        mem_write(p1, (dh&0xffu)<<8);          /* param_1 byte[1] = dev handle */
        mem_write(p2+0, lo); mem_write(p2+4, hi);
        mem_write(p2+8, 0); mem_write(p2+12, 0);  /* byte[8]=0 -> no secure-required assert */
        printf("calling FUN_00001ffc(p1=%08x[dev=0x%02x], p2=%08x[addr,secure=0])\n", p1, dh, p2);
        uint32_t r_neg=0; int hn=cm_call(NEG, p1, p2, 0, 0, TRAP, &r_neg);
        printf("legacy-neg FUN_00001ffc: hit=%d R0=0x%08x\n", hn, r_neg);
        /* Phase 1: controller's reply to the tag-0x14 negotiation (DM data in) */
        printf("-- controller DM-in watch (reply to negotiation) --\n");
        cm_halt();
        rx_capture(0x11ec0, 0x11f0c, 60, "dm");
        /* Phase 2: anything the MCU forwards up to the HAL (reg 0x51 controller reports etc.) */
        printf("-- MCU->HAL push watch --\n");
        cm_halt();
        rx_capture(RXH, RXH2, 40, "push");
        /* Phase 3: conn-state -- survived (paired) or dropped (rejected)? */
        printf("-- conn-state --\n");
        for(int k=0;k<10 && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
            printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*80,cs,ok?"":" [?]");
        }
    ln_done:
        cm_run();
    }
    else if(!strcmp(verb,"secpair")){
        /* THE SEQUENCING TEST (issue #78, 2026-12-30). Every cold pubkey send (dmconnect, mode-1
         * and mode-2) drew NO reply from the Touch Plus; legacyneg (connect + CONN_NEG tag 0x14)
         * made the TP engage (one reg-0x51 IMU frame) then drop. Decompiling the Quest 3 secure
         * pairing (q3-syncboss FUN_0004835c/FUN_0004800c/FUN_00048404) shows the pubkey (tag 0x12)
         * is the FIRST pairing packet -- but only on a connection the controller has ENGAGED, which
         * the connection negotiation (tag 0x14) does. The Q1's own neg handler FUN_00001ffc sends
         * that exact CONN_NEG (tag 0x14, req_type 1, 20-byte nonce from the host identity block at
         * 0x2000a804/0x2000a814) and then does only a LOCAL legacy whitelist add (FUN_00012c04 ->
         * FUN_00012f64, no on-air packet). So the TP's drop in legacyneg is its own timeout waiting
         * for the secure ECDH the Q1 never sends.
         *
         * secpair closes that gap WITHOUT flash: connect, call FUN_00001ffc (secure flag forced 0
         * so it sends the real CONN_NEG and engages the TP; the harmless local whitelist add fires
         * too), then IMMEDIATELY send the ECDH pubkey (tag 0x12, req_type 0, 32-byte key) on the
         * now-engaged link and watch for the controller's pubkey reply (FUN_00011ec0/0x11f0c DM-in).
         * The pubkey here is a dummy: the TP cannot validate a raw X25519 point, so it replies with
         * its own public key regardless -- which is all this test needs to prove the sequencing.
         * A real pairing then does the X25519 on the host (libsyncboss has no crypto and the Q1
         * nRF52832 has no CryptoCell) and injects the derived key into the whitelist. No flash is
         * written; detaches on exit; the caller restarts tracking.
         *   usage: swdrpc secpair <addr64hex> [retries] [dev] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc secpair <addr64hex> [retries] [dev]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries = argc>3 ? parse_u32(argv[3]) : 800;
        uint32_t dev     = argc>4 ? parse_u32(argv[4]) : 0;
        uint32_t witers = argc>5 ? parse_u32(argv[5]) : 10;   /* conn-state watch iterations (×80ms); default 0.8s */
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, NEG=0x1ffc, SEND=0x12440;
        const uint32_t RXH=0x13324, RXH2=0x133d4, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50(0x%08x,0x%08x,%u): hit=%d R0=0x%08x (%d)\n",
               lo,hi,retries,h1,r_con,(int32_t)r_con);
        if(!(h1 && r_con==0)){ printf("connect failed -- aborting secpair\n"); goto sp_done; }
        printf("*** DM-CONNECTED ***\n");
        cm_halt();
        int o; uint32_t hw=mem_read(0x2000b084,&o)&0xffu;
        uint32_t dh = dev ? dev : hw;
        uint32_t sp=0; cm_reg_read(13,&sp);
        /* stage CONN_NEG args (as legacyneg), the pubkey header+data, and a call stack, all in
         * distinct free regions below SP so one setup serves both calls back-to-back. */
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u;
        uint32_t hdrp=(sp-0x280)&~3u, datp=(sp-0x260)&~3u, spc=(sp-0x240)&~7u;
        mem_write(p1, (dh&0xffu)<<8);              /* param_1 byte[1] = dev handle */
        mem_write(p2+0, lo); mem_write(p2+4, hi);
        mem_write(p2+8, 0); mem_write(p2+12, 0);   /* byte[8]=0 -> no secure-required assert */
        /* pubkey request: Q1-native header (tag 0x12 @0x12, reply timeout 2000), 32-byte key */
        uint8_t hb[20]; memset(hb,0,sizeof hb);
        hb[0x10]=0xD0; hb[0x11]=0x07; hb[0x12]=0x12;
        for(int i=0;i<5;i++){ uint32_t w; memcpy(&w,hb+4*i,4); mem_write(hdrp+4u*i,w); }
        uint8_t pl[32]; for(int i=0;i<32;i++) pl[i]=(uint8_t)(0xB0+i);
        for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        uint32_t stk[1]={0x20};
        /* 1) CONN_NEG (tag 0x14) -- engage the controller */
        printf("1) CONN_NEG: FUN_00001ffc(p1[dev=0x%02x], p2[secure=0])\n", dh);
        uint32_t r_neg=0; int hn=cm_call(NEG, p1, p2, 0, 0, TRAP, &r_neg);
        printf("   legacy-neg hit=%d R0=0x%08x\n", hn, r_neg);
        /* 2) pubkey (tag 0x12) -- send AT ONCE on the engaged link, before the TP times out */
        uint32_t send_dev = dev ? dev : (hw ? hw : dh);
        printf("2) pubkey: FUN_00012440(req=0,dev=0x%02x,tag=0x12,pubkey@data,len0x20)\n", send_dev);
        uint32_t r_send=0;
        int hs=cm_call_full(SEND, 0, send_dev, hdrp, datp, stk,1, spc, TRAP, &r_send);
        printf("   send-pubkey hit=%d R0=0x%08x (%d)\n", hs, r_send, (int32_t)r_send);
        /* 3) watch the controller's DM-in for its pubkey reply */
        printf("-- controller DM-in watch (reply to pubkey) --\n");
        cm_halt();
        rx_capture(0x11ec0, 0x11f0c, 60, "dm");
        printf("-- MCU->HAL push watch --\n");
        cm_halt();
        rx_capture(RXH, RXH2, 40, "push");
        /* 4) conn-state: did the link survive the pubkey (progressing) or drop (rejected)? */
        printf("-- conn-state after pubkey --\n");
        for(int k=0;k<(int)witers && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
            printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*80,cs,ok?"":" [?]");
        }
    sp_done:
        cm_run();
    }
    else if(!strcmp(verb,"getpub")){
        /* DECISIVE get_public_key test (issue #78, 2026-12-30). The controller's SPL dispatch
         * (FUN_0000822c) serves get_public_key in its READ-WITH-REPLY branch, case pkt_id 0x12 ->
         * on-air header byte (0x12<<1)|1 = 0x25. Every prior live send used the wrong header: the
         * pkt_id sweep tried 0..7 (headers 0x01..0x0f) and the FUN_00012440 sends set req_type 0
         * whose transmitted pkt_id was not 0x12. This verb removes all ambiguity by calling
         * FUN_00010f44(framing, pkt_id, len, payload) DIRECTLY with pkt_id=0x12 -- it hardcodes
         * class 1 and sets the on-air header to 0x25, bypassing the request ring and its uncertain
         * pkt_id header offset. If the SPL replies, its 32-byte public key comes up as DM-in
         * (FUN_00011ec0 reg 0x8f / FUN_00011f0c reg 0x90 -> host op 0x90). The host pubkey here is a
         * dummy (0x40..0x5f): the SPL stores it and replies with its own key regardless, which is
         * all this test needs. Connect first; CONN_NEG (secure 0) to engage unless [neg]=0. No
         * flash; clean detach on exit; the caller restarts tracking.
         *   usage: swdrpc getpub <addr64hex> [retries=800] [dev=0] [neg=1] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc getpub <addr64hex> [retries] [dev] [neg]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries = argc>3 ? parse_u32(argv[3]) : 800;
        uint32_t dev     = argc>4 ? parse_u32(argv[4]) : 0;
        uint32_t do_neg  = argc>5 ? parse_u32(argv[5]) : 1;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, NEG=0x1ffc, SENDD=0x10f44, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50(0x%08x,0x%08x,%u): hit=%d R0=0x%08x (%d)\n",
               lo,hi,retries,h1,r_con,(int32_t)r_con);
        if(!(h1 && r_con==0)){ printf("connect failed -- aborting getpub\n"); goto gp_done; }
        printf("*** DM-CONNECTED ***\n");
        cm_halt();
        int o; uint32_t hw=mem_read(0x2000b084,&o)&0xffu;
        uint32_t dh = dev ? dev : hw;
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u, datp=(sp-0x260)&~3u;
        /* stage the 32-byte host pubkey (dummy, 0x40..0x5f) */
        uint8_t pl[32]; for(int i=0;i<32;i++) pl[i]=(uint8_t)(0x40+i);
        for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        if(do_neg){
            mem_write(p1, (dh&0xffu)<<8);              /* param_1 byte[1] = dev handle */
            mem_write(p2+0, lo); mem_write(p2+4, hi);
            mem_write(p2+8, 0); mem_write(p2+12, 0);   /* byte[8]=0 -> no secure-required assert */
            printf("1) CONN_NEG: FUN_00001ffc(p1[dev=0x%02x], p2[secure=0])\n", dh);
            uint32_t r_neg=0; int hn=cm_call(NEG, p1, p2, 0, 0, TRAP, &r_neg);
            printf("   legacy-neg hit=%d R0=0x%08x\n", hn, r_neg);
        }
        /* 2) get_public_key via the DIRECT class-1 send -> on-air header 0x25 */
        printf("2) get_public_key: FUN_00010f44(framing=0, pkt_id=0x12 -> header 0x25, len=32, pubkey@data)\n");
        uint32_t r_send=0;
        int hs=cm_call(SENDD, 0, 0x12, 32, datp, TRAP, &r_send);
        printf("   send hit=%d R0=0x%08x (%d)\n", hs, r_send, (int32_t)r_send);
        /* 3) watch the controller's DM-in for its pubkey reply (reg 0x8f / 0x90) */
        printf("-- controller DM-in watch (reply to get_public_key) --\n");
        cm_halt();
        rx_capture(0x11ec0, 0x11f0c, 80, "dm");
        printf("-- conn-state after send --\n");
        for(int k=0;k<10 && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
            printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*80,cs,ok?"":" [?]");
        }
    gp_done:
        cm_run();
    }
    else if(!strcmp(verb,"hgetpub")){
        /* HAL-style connect (host op 0xc8 path) + get_public_key (issue #78, 2026-12-30). The
         * directed-page connect FUN_00012b50 (used by getpub/dmconnect/secpair) times out -116 against
         * a controller that is advertising for pairing, even while the HAL's scan sees it: a directed
         * page does not catch an advertiser. The HAL reaches the controller through host command 0xc8
         * -> FUN_00001f38, which posts opcode 5 to the pulsar "central" task (FUN_00000bd0) -- the same
         * task the scan (op 0xcb -> FUN_00002a38) uses -- i.e. the scan-initiated connect. This verb
         * drives THAT path over SWD: stage the target address in the global the handler reads
         * (0x20000b84), clear the in-progress guard byte (0x20000b80) so FUN_00001f38 does not reject,
         * call it, then poll FUN_00010f18 (connected?) while the central task runs between halts; on
         * connect, send get_public_key (FUN_00010f44, pkt_id 0x12 -> on-air header 0x25) with a dummy
         * host pubkey and watch the DM-in (FUN_00011ec0/FUN_00011f0c) for the controller's 32-byte
         * reply. No flash; clean detach on exit; the caller restarts tracking. Needs the controller held
         * in pairing mode (it does not self-advertise unbonded) and the HAL pairing radio armed.
         *   usage: swdrpc hgetpub <addr64hex> [polls=160] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc hgetpub <addr64hex> [polls] [neg]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t polls = argc>3 ? parse_u32(argv[3]) : 160;
        uint32_t do_neg = argc>4 ? parse_u32(argv[4]) : 0;
        const uint32_t ENTER=0x123f8, HCON=0x1f38, ISCONN=0x10f18, SENDD=0x10f44, NEG=0x1ffc, TRAP=0x004be;
        const uint32_t G_GUARD=0x20000b80, CONNSTATE=0x2000a1b0;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        cm_halt();
        /* clear the connect in-progress guard byte (low byte of the word at 0x20000b80) */
        int go; uint32_t gw=mem_read(G_GUARD,&go); mem_write(G_GUARD, gw & 0xffffff00u);
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u, datp=(sp-0x260)&~3u;
        mem_write(p1, 0xff00u);                 /* param_1 byte[1] = connect retries hint (0xff) */
        mem_write(p2+0, lo); mem_write(p2+4, hi); mem_write(p2+8, 0);  /* 3-word address */
        uint8_t pl[32]; for(int i=0;i<32;i++) pl[i]=(uint8_t)(0x40+i);
        for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        printf("1) HAL connect (op-0xc8 path): FUN_00001f38(p1,p2[addr=0x%08x%08x])\n", hi, lo);
        uint32_t r_hc=0; int hc=cm_call(HCON, p1, p2, 0, 0, TRAP, &r_hc);
        printf("   hcon hit=%d R0=0x%08x\n", hc, r_hc);
        int connected=0;
        for(int k=0;k<(int)polls && !g_abort;k++){
            cm_run(); usleep(50000); cm_halt();
            uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c);
            if(k%10==0 || (r_c&1)){ int ok; uint32_t cs=mem_read(CONNSTATE,&ok);
                printf("   t+%dms isconn=%u conn-state=0x%08x\n",(k+1)*50,r_c,cs); }
            if(r_c&1){ connected=1; break; }
        }
        if(!connected){ printf("HAL connect: never reached connected -- aborting hgetpub\n"); goto hg_done; }
        printf("*** DM-CONNECTED (HAL op-0xc8 path) ***\n");
        if(do_neg){
            /* CONN_NEG (FUN_00001ffc, secure forced 0): the Q1 connection-negotiation that
             * demonstrably engages the TP (pushes an IMU frame) -- may transition it into the
             * state where the ECDH responder is armed. dev handle from 0x2000b084 (0 on a fresh
             * connect). p2 already holds the address; set p2[8..12]=0 (no secure-required assert). */
            int oo; uint32_t dh=mem_read(0x2000b084,&oo)&0xffu;
            mem_write(p1, (dh&0xffu)<<8);
            mem_write(p2+8, 0); mem_write(p2+12, 0);
            uint32_t r_neg=0; int hn=cm_call(NEG, p1, p2, 0, 0, TRAP, &r_neg);
            printf("1b) CONN_NEG FUN_00001ffc(dev=0x%02x, secure=0): hit=%d R0=0x%08x\n", dh, hn, r_neg);
            cm_run(); usleep(60000); cm_halt();
            /* re-stage the pubkey at datp (CONN_NEG may have reused staging) */
            for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        }
        printf("2) get_public_key: FUN_00010f44(framing=0, pkt_id=0x12 -> header 0x25, len=32)\n");
        uint32_t r_send=0; int hs=cm_call(SENDD, 0, 0x12, 32, datp, TRAP, &r_send);
        printf("   send hit=%d R0=0x%08x (%d)\n", hs, r_send, (int32_t)r_send);
        printf("-- controller DM-in watch (reply to get_public_key) --\n");
        cm_halt();
        rx_capture(0x11ec0, 0x11f0c, 80, "dm");
        for(int k=0;k<10 && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok; uint32_t cs=mem_read(CONNSTATE,&ok);
            printf("   t+%dms conn-state=0x%08x\n",(k+1)*80,cs);
        }
    hg_done:
        cm_run();
    }
    else if(!strcmp(verb,"hpairdm")){
        /* Full reset-to-DM -> get_public_key in ONE continuous SWD session (issue #78, 2026-12-30),
         * avoiding the second-process enter-DM that returned hit=0. Sequence: enter-DM once; HAL-connect
         * (op-0xc8); send reset-to-DM (pkt_id 0x16 class 0 -> header 0x2c, payload [0x16]) which reboots
         * the controller into its SPL bootloader DM responder; watch for the link drop (reboot); wait;
         * re-connect (no second enter-DM -- still in DM); send get_public_key (header 0x25) and watch the
         * DM-in for the 32-byte pubkey. The SPL (FUN_0000822c) serves get_public_key on a plain DM link,
         * unlike elk-app. A pubkey reply = the whole ECDH path is open. No flash; clean detach on exit.
         *   usage: swdrpc hpairdm <addr64hex> [resetpid=0x16] [waitms=2500] [polls=200] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc hpairdm <addr64hex> [resetpid] [waitms] [polls]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t rpid  = argc>3 ? parse_u32(argv[3]) : 0x16;
        uint32_t waitms= argc>4 ? parse_u32(argv[4]) : 2500;
        uint32_t polls = argc>5 ? parse_u32(argv[5]) : 200;
        const uint32_t ENTER=0x123f8, HCON=0x1f38, ISCONN=0x10f18, SENDC=0x10fbc, SENDD=0x10f44, TRAP=0x004be;
        const uint32_t G_GUARD=0x20000b80, CONNSTATE=0x2000a1b0;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000); cm_halt();
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u, datp=(sp-0x260)&~3u, rstp=(sp-0x240)&~3u;
        uint8_t pl[32]; for(int i=0;i<32;i++) pl[i]=(uint8_t)(0x40+i);
        for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        mem_write(rstp, 0x16);  /* reset-to-DM payload byte0 */
        /* ---- connect #1 (elk-app) ---- */
        int gf; uint32_t gw=mem_read(G_GUARD,&gf); mem_write(G_GUARD, gw & 0xffffff00u);
        mem_write(p1, 0xff00u); mem_write(p2+0, lo); mem_write(p2+4, hi); mem_write(p2+8, 0);
        printf("1) connect #1: FUN_00001f38(addr=0x%08x%08x)\n", hi, lo);
        uint32_t r_hc=0; cm_call(HCON, p1, p2, 0, 0, TRAP, &r_hc);
        int connected=0;
        for(int k=0;k<(int)polls && !g_abort;k++){ cm_run(); usleep(50000); cm_halt();
            uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c); if(r_c&1){connected=1;printf("   connected t+%dms\n",(k+1)*50);break;} }
        if(!connected){ printf("connect #1 failed -- aborting\n"); goto hp_done; }
        /* ---- reset-to-DM ---- */
        uint32_t hdr=((rpid&0x3f)<<1);
        printf("2) reset-to-DM FUN_00010fbc(pkt_id=0x%02x -> header 0x%02x, [0x16])\n", rpid, hdr);
        uint32_t r_s=0; int hs=cm_call(SENDC, 0, rpid, 1, rstp, TRAP, &r_s);
        printf("   send hit=%d R0=0x%08x\n", hs, r_s);
        (void)waitms;
        /* wait for the reboot: the link drops (isconn 1->0). The deferred reset timing varies (LED:
         * 3 blinks, then solid = the short SPL DM window, then back to elk-app pairing), so watch up
         * to 10s. */
        int dropped=0, rebooted=0;
        for(int k=0;k<100 && !g_abort;k++){ cm_run(); usleep(100000); cm_halt();
            uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c);
            if(!(r_c&1)){ if(++dropped>=2){ printf("   *** LINK DROPPED t+%dms -- rebooting ***\n",(k+1)*100); rebooted=1; break; } } else dropped=0; }
        if(!rebooted){ printf("   link HELD 10s -- no reboot on pkt_id 0x%02x; aborting\n", rpid); goto hp_done; }
        /* catch the SHORT SPL DM window: re-issue connect repeatedly while polling (the controller is
         * booting SPL DM ~now and advertises only briefly before reverting to elk-app pairing). */
        printf("3) catching SPL DM window (connect-retry)...\n");
        int conn2=0;
        for(int a=0; a<8 && !conn2 && !g_abort; a++){
            gw=mem_read(G_GUARD,&gf); mem_write(G_GUARD, gw & 0xffffff00u);
            mem_write(p1, 0xff00u); mem_write(p2+0, lo); mem_write(p2+4, hi); mem_write(p2+8, 0);
            cm_call(HCON, p1, p2, 0, 0, TRAP, &r_hc);
            for(int k=0;k<24 && !g_abort;k++){ cm_run(); usleep(50000); cm_halt();
                uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c);
                if(r_c&1){ conn2=1; int ok; uint32_t cs=mem_read(CONNSTATE,&ok);
                    printf("   connected (attempt %d, t+%dms) conn=0x%08x\n",a+1,(k+1)*50,cs); break; } }
        }
        if(!conn2){ printf("connect #2 failed (missed SPL DM window / booted back to elk-app) -- aborting\n"); goto hp_done; }
        for(int i=0;i<8;i++){ uint32_t w; memcpy(&w,pl+4*i,4); mem_write(datp+4u*i,w); }
        printf("*** RECONNECTED in SPL DM ***\n");
        printf("5) get_public_key FUN_00010f44(pkt_id=0x12 -> header 0x25, len=32)\n");
        uint32_t r_gp=0; int hg=cm_call(SENDD, 0, 0x12, 32, datp, TRAP, &r_gp);
        printf("   send hit=%d R0=0x%08x\n", hg, r_gp);
        cm_halt(); rx_capture(0x11ec0, 0x11f0c, 90, "dm");
        for(int k=0;k<10 && !g_abort;k++){ cm_run(); usleep(80000); cm_halt();
            int ok; uint32_t cs=mem_read(CONNSTATE,&ok); printf("   t+%dms conn=0x%08x\n",(k+1)*80,cs); }
    hp_done:
        cm_run();
    }
    else if(!strcmp(verb,"hresetdm")){
        /* reset-to-DM over the WORKING HAL connect (op-0xc8), to reboot the controller into its SPL
         * bootloader DM responder (where get_public_key is served on a plain DM connection -- elk-app
         * has no get_public_key responder). The command id is 0x16: SPL FUN_0000822c dispatches
         * pkt_id=(byte0&0x7f)>>1, and case pkt_id 0x16 class 0 (on-air header 0x2c) -> FUN_00002a34 =
         * reset-to-DM (case 0x15 -> reset-to-main); elk-app FUN_00028500 (app TL, switches on payload
         * opcode) has opcode 0x16 = reset-to-DM. Default pkt_id 0x16 class 0 payload [0x16] covers the
         * SPL-flat form (FUN_00002a34 ignores the payload) and, if pkt_id routes to elk's TL, opcode
         * 0x16. Watches conn-state/isconn for the reboot (link leaves the connected set). No flash --
         * the controller resets itself, its own documented path. Follow with hgetpub to reconnect +
         * get_public_key once a reboot is seen.
         *   usage: swdrpc hresetdm <addr64hex> [pkt_id=0x16] [payload=0x16] [class=0] [polls=160] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc hresetdm <addr64hex> [pkt_id] [payload] [class] [polls]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t pid   = argc>3 ? parse_u32(argv[3]) : 0x16;
        uint32_t opc   = argc>4 ? parse_u32(argv[4]) : 0x16;
        uint32_t cls   = argc>5 ? parse_u32(argv[5]) : 0;
        uint32_t polls = argc>6 ? parse_u32(argv[6]) : 160;
        const uint32_t ENTER=0x123f8, HCON=0x1f38, ISCONN=0x10f18, SENDC=0x10fbc, SENDR=0x10f44, TRAP=0x004be;
        const uint32_t G_GUARD=0x20000b80, CONNSTATE=0x2000a1b0;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000); cm_halt();
        int go; uint32_t gw=mem_read(G_GUARD,&go); mem_write(G_GUARD, gw & 0xffffff00u);
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t p1=(sp-0x300)&~7u, p2=(sp-0x2e0)&~7u, datp=(sp-0x260)&~3u;
        mem_write(p1, 0xff00u);
        mem_write(p2+0, lo); mem_write(p2+4, hi); mem_write(p2+8, 0);
        mem_write(datp, opc & 0xffu);   /* payload byte0 = opcode */
        printf("1) HAL connect (op-0xc8): FUN_00001f38(addr=0x%08x%08x)\n", hi, lo);
        uint32_t r_hc=0; cm_call(HCON, p1, p2, 0, 0, TRAP, &r_hc);
        int connected=0;
        for(int k=0;k<(int)polls && !g_abort;k++){
            cm_run(); usleep(50000); cm_halt();
            uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c);
            if(r_c&1){ connected=1; printf("   connected at t+%dms\n",(k+1)*50); break; }
        }
        if(!connected){ printf("HAL connect: never reached connected -- aborting hresetdm\n"); goto hr_done; }
        printf("*** DM-CONNECTED ***\n");
        uint32_t SEND = cls ? SENDR : SENDC;
        uint32_t hdr = ((pid&0x3f)<<1)|(cls&1);
        printf("2) reset-to-DM: %s(framing=0, pkt_id=0x%02x -> header 0x%02x, len=1, payload=[0x%02x])\n",
               cls?"FUN_00010f44(class1)":"FUN_00010fbc(class0)", pid, hdr, opc);
        uint32_t r_send=0; int hs=cm_call(SEND, 0, pid, 1, datp, TRAP, &r_send);
        printf("   send hit=%d R0=0x%08x\n", hs, r_send);
        printf("-- reboot watch (isconn->0 / link leaves connected set = reboot to DM) --\n");
        int dropped=0;
        for(int k=0;k<24 && !g_abort;k++){
            cm_run(); usleep(100000); cm_halt();
            uint32_t r_c=0; cm_call(ISCONN,0,0,0,0,TRAP,&r_c);
            int ok; uint32_t cs=mem_read(CONNSTATE,&ok);
            printf("   t+%dms isconn=%u conn-state=0x%08x\n",(k+1)*100,r_c,cs);
            if(!(r_c&1)){ dropped++; if(dropped>=3){ printf("   *** LINK DROPPED -- possible reboot to DM ***\n"); break; } }
            else dropped=0;
        }
        if(dropped<3) printf("   link HELD (no reboot) on pkt_id 0x%02x opcode 0x%02x\n", pid, opc);
    hr_done:
        cm_run();
    }
    else if(!strcmp(verb,"resetdm")){
        /* reset-to-DM test (issue #78, 2026-12-30). The controller's ECDH responder lives only in
         * its SPL (DM-boot), not in elk-app which it runs normally. elk-app app-command 0x16 writes
         * the retained "enter DM" reason (ctx+0x88) and deferred-resets -> the controller reboots
         * into the SPL DM responder. This verb connects and sends that app command as a DM packet,
         * then watches the link for the reboot (conn-state leaves the connected values). The on-air
         * header is (pkt_id<<1)|class via FUN_00010f44 (class 1) / FUN_00010fbc (class 0); the pkt_id
         * that routes to elk-app's app dispatch FUN_00028500 (registered at device-obj+0x2c) is the
         * variable to pin -- pass it as [pkt_id]. opcode defaults to 0x16 (reset-to-DM); payload is
         * the single opcode byte (case 0x16 reads no args). class defaults to 0 (command). No flash;
         * the controller resets ITSELF (its own documented path), clean detach on exit.
         *   usage: swdrpc resetdm <addr64hex> [pkt_id] [opcode=0x16] [class=0] [retries=800] */
        if(argc<4){ fprintf(stderr,"usage: swdrpc resetdm <addr64hex> <pkt_id> [opcode=0x16] [class=0] [retries]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t pkt_id = parse_u32(argv[3]);
        uint32_t opcode = argc>4 ? parse_u32(argv[4]) : 0x16;
        uint32_t cls    = argc>5 ? parse_u32(argv[5]) : 0;
        uint32_t retries= argc>6 ? parse_u32(argv[6]) : 800;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, SENDC1=0x10f44, SENDC0=0x10fbc, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50: hit=%d R0=0x%08x (%d)\n", h1, r_con, (int32_t)r_con);
        if(!(h1 && r_con==0)){ printf("connect failed -- aborting resetdm\n"); goto rd_done; }
        printf("*** DM-CONNECTED ***\n");
        cm_halt();
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t datp=(sp-0x260)&~3u;
        mem_write(datp, opcode & 0xffu);   /* payload byte0 = opcode (0x16 = reset-to-DM) */
        uint32_t SEND = cls ? SENDC0 : SENDC1;
        printf("send app-cmd: FUN_%05x(framing=0, pkt_id=0x%02x -> header 0x%02x, len=1, payload=[0x%02x])\n",
               SEND, pkt_id, ((pkt_id&0x3f)<<1)|(cls&1), opcode);
        uint32_t r_send=0; int hs=cm_call(SEND, 0, pkt_id, 1, datp, TRAP, &r_send);
        printf("   send hit=%d R0=0x%08x (%d)\n", hs, r_send, (int32_t)r_send);
        /* watch for the reboot: conn-state should leave the connected values (0x1077d/0x10989) */
        printf("-- conn-state watch (reboot = link drops) --\n");
        for(int k=0;k<25 && !g_abort;k++){
            cm_run(); usleep(80000); cm_halt();
            int ok=0; uint32_t cs=mem_read(0x2000a1b0,&ok);
            printf("   t+%dms conn-state=0x%08x%s\n",(k+1)*80,cs,ok?"":" [?]");
        }
        printf("-- DM-in watch --\n"); cm_halt();
        rx_capture(0x11ec0, 0x11f0c, 30, "dm");
    rd_done:
        cm_run();
    }
    else if(!strcmp(verb,"rdsweep")){
        /* Find elk-app's app-command endpoint pkt_id (issue #78, 2026-12-30). reset-to-DM is
         * app opcode 0x16, a COMMAND/WRITE -> class bit 0 -> FUN_00010fbc (FUN_00010f44 hardcodes
         * class 1 = the READ dispatch, which has no 0x16 handler). The TL demux pkt_id dissolves
         * into the RTOS layer, so sweep class-0 pkt_ids sending [0x16] on ONE connection and watch
         * for the controller to reboot (deferred reset type 7 -> DM link drops: conn-state leaves
         * 0x1077d/0x10989). The rebooting pkt_id IS the app-command endpoint, and the controller
         * lands in SPL DM. Payload is the single byte 0x16 (case 0x16 reads no args). No flash --
         * the controller resets itself. Clean detach on exit.
         *   usage: swdrpc rdsweep <addr64hex> [retries=800] [startpid=0] [endpid=0x3f] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc rdsweep <addr64hex> [retries] [startpid] [endpid]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t retries= argc>3 ? parse_u32(argv[3]) : 800;
        uint32_t startp = argc>4 ? parse_u32(argv[4]) : 0;
        uint32_t endp   = argc>5 ? parse_u32(argv[5]) : 0x3f;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, SENDC0=0x10fbc, TRAP=0x004be;
        if(endp>0x3f) endp=0x3f;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        g_call_polls = 200000;
        uint32_t r_con=0; int h1=cm_call(CONNECT, lo, hi, retries, 0, TRAP, &r_con);
        g_call_polls = 4000;
        printf("connect FUN_00012b50: hit=%d R0=0x%08x (%d)\n", h1, r_con, (int32_t)r_con);
        if(!(h1 && r_con==0)){ printf("connect failed -- aborting rdsweep\n"); goto rs_done; }
        printf("*** DM-CONNECTED *** sweeping class-0 pkt_id 0x%02x..0x%02x with opcode 0x16\n", startp, endp);
        cm_halt();
        uint32_t sp=0; cm_reg_read(13,&sp);
        uint32_t datp=(sp-0x260)&~3u;
        mem_write(datp, 0x16);   /* payload = single byte 0x16 (reset-to-DM) */
        int o;
        for(uint32_t pid=startp; pid<=endp && !g_abort; pid++){
            uint32_t r_send=0; cm_call(SENDC0, 0, pid, 1, datp, TRAP, &r_send);
            cm_run(); usleep(120000); cm_halt();
            uint32_t cs1=mem_read(0x2000a1b0,&o);
            cm_run(); usleep(120000); cm_halt();
            uint32_t cs2=mem_read(0x2000a1b0,&o);
            int connected=(cs1==0x1077d||cs1==0x10989)||(cs2==0x1077d||cs2==0x10989);
            printf("  pid=0x%02x (hdr 0x%02x) R0=0x%08x conn=0x%08x/0x%08x%s\n",
                   pid, (pid<<1)&0x7f, r_send, cs1, cs2, connected?"":"  <-- LINK DROPPED");
            if(!connected){
                printf("*** pkt_id 0x%02x REBOOTED the controller (app-command endpoint) -> it should now be in SPL DM ***\n", pid);
                break;
            }
        }
    rs_done:
        cm_run();
    }
    else if(!strcmp(verb,"connprobe")){
        /* DIAGNOSE the DM-connect -116 at the radio level: enter DM, then repeatedly kick the
         * connect FUN_00012b50 with a SMALL per-call retry budget and sample the connection state
         * @0x2000a1b0 (+ handle @0x2000b084 + two conn-struct words) between kicks, so we see the
         * state TRAJECTORY while the TP is in pairing: does it ever leave idle toward connected
         * (0x10989/0x1077d), stall mid-handshake, or flip to a reject code? No flash; detaches on exit.
         *   usage: swdrpc connprobe <addr64hex> [iters=30] [per_retries=40] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc connprobe <addr64hex> [iters] [retries]\n"); rc=2; goto done; }
        unsigned long long dev64=strtoull(argv[2],NULL,16);
        uint32_t lo=(uint32_t)dev64, hi=(uint32_t)(dev64>>32);
        uint32_t iters = argc>3 ? parse_u32(argv[3]) : 30;
        uint32_t pr    = argc>4 ? parse_u32(argv[4]) : 40;
        const uint32_t ENTER=0x123f8, CONNECT=0x12b50, TRAP=0x004be;
        if(!cm_halt()){ fprintf(stderr,"halt failed\n"); rc=1; goto done; }
        cm_run(); usleep(5000);
        uint32_t r_enter=0; int h0=cm_call(ENTER,0,0,0,0,TRAP,&r_enter);
        printf("enter-DM FUN_000123f8(): hit=%d R0=0x%08x\n", h0, r_enter);
        cm_run(); usleep(50000);
        int o;
        printf("initial conn-state@2000a1b0=0x%08x handle@2000b084=0x%02x\n",
               mem_read(0x2000a1b0,&o), mem_read(0x2000b084,&o)&0xffu);
        for(uint32_t k=0;k<iters && !g_abort;k++){
            g_call_polls=200000;
            uint32_t r=0; int h=cm_call(CONNECT,lo,hi,pr,0,TRAP,&r);
            g_call_polls=4000;
            cm_halt();
            uint32_t cs=mem_read(0x2000a1b0,&o);
            uint32_t hw=mem_read(0x2000b084,&o)&0xffu;
            uint32_t w1=mem_read(0x2000a1b4,&o), w2=mem_read(0x2000a1b8,&o);
            printf("k=%2u connect R0=%d hit=%d | conn-state=0x%08x handle=0x%02x [+4=%08x +8=%08x]\n",
                   k, (int32_t)r, h, cs, hw, w1, w2);
            cm_run(); usleep(300000);
        }
        cm_run();
    }
    else if(!strcmp(verb,"watch")){
        /* Arm an FPB breakpoint on one or two functions and wait (long budget) for hits,
         * dumping r0-r3 + the first two stack words each time. Use it to capture the args
         * a firmware-issued call uses (e.g. the dev handle FUN_00012440 gets during a real
         * `q1-pair-hal pair`, run in parallel on the oculus_syncboss SPI channel).
         *   usage: swdrpc watch <a1> [a2] [maxpolls] */
        if(argc<3){ fprintf(stderr,"usage: swdrpc watch <a1> [a2] [maxpolls]\n"); rc=2; goto done; }
        uint32_t a1=parse_u32(argv[2]);
        uint32_t a2=argc>3?parse_u32(argv[3]):a1;
        uint32_t budget=argc>4?parse_u32(argv[4]):4000000u;
        /* Enable debug WITHOUT halting (a cm_halt tends to land in the BM critical section
         * ~0xca30 and that confuses the resume); arm FPB on the fly while the core runs. */
        mem_write(DHCSR, DBGKEY | C_DEBUGEN);
        mem_write(DEMCR, 0);                           /* no vector-catch / DWT trace */
        { uint32_t dwtf[4]={0xE0001028u,0xE0001038u,0xE0001048u,0xE0001058u};
          for(int c=0;c<4;c++) mem_write(dwtf[c],0); } /* clear DWT comparators */
        for(int c=0;c<6;c++) fpb_clear(c);            /* drop any stale code comparators */
        fpb_set(1,a1); fpb_set(2,a2); fpb_enable();
        printf("watching 0x%08x / 0x%08x (budget %u polls)\n", a1,a2,budget);
        uint32_t used=0; int hits=0, elsewhere=0;
        while(used<budget && !g_abort){
            cm_run();
            if(!wait_dhcsr(S_HALT, 40000)){ used+=40000; continue; }
            uint32_t pc=0; cm_reg_read(15,&pc); uint32_t pcm=pc&~1u;
            int ea=(pcm==(a1&~1u)), eb=(pcm==(a2&~1u));
            if(!ea && !eb){
                /* a stray halt (not our comparator): step past and carry on */
                if(++elsewhere<=3) printf("  (halted elsewhere pc=0x%08x, stepping)\n",pc);
                fpb_clear(1);fpb_clear(2);fpb_disable();cm_step();fpb_set(1,a1);fpb_set(2,a2);fpb_enable();
                used+=20000; continue;
            }
            uint32_t r0=0,r1=0,r2=0,r3=0,sp=0; int o;
            cm_reg_read(0,&r0);cm_reg_read(1,&r1);cm_reg_read(2,&r2);cm_reg_read(3,&r3);cm_reg_read(13,&sp);
            printf("  HIT @%s r0=%08x r1=%08x r2=%08x r3=%08x", ea?"A":"B", r0,r1,r2,r3);
            uint32_t dp=(r3>=0x20000000&&r3<0x20010000)?r3:(r2>=0x20000000&&r2<0x20010000)?r2:
                        (r1>=0x20000000&&r1<0x20010000)?r1:0;
            if(dp){ printf("  [%08x]:",dp); for(int i=0;i<14;i++){ uint32_t w=mem_read(dp+4u*i,&o); printf(" %08x",w);} }
            printf("\n"); hits++;
            fpb_clear(1);fpb_clear(2);fpb_disable();cm_step();fpb_set(1,a1);fpb_set(2,a2);fpb_enable();
        }
        for(int c=0;c<6;c++) fpb_clear(c); fpb_disable();
        cm_run();
        printf("watch done, hits=%d\n",hits);
    }
    else if(!strcmp(verb,"fpatch")){
        /* Persistently (until the next MCU reset) neutralise the "Secure pairing not supported"
         * panic so the host's OWN auto-reconnect negotiates legacy for a Touch Plus, exactly as
         * it does for a Quest 2 controller -- WITHOUT writing flash. The guard is at flash
         * 0x2020: `cbnz r3,#0x2030` (r3 = the connection packet's secure-required byte); taken,
         * it reaches FUN_00011a58, a non-returning assert that resets the MCU. We use the
         * Cortex-M FPBv1 flash-patch REMAP (FP_REMAP is writable here) to substitute the flash
         * word at 0x2020 with a copy that NOPs the cbnz and keeps the following `ldr r2,[r4,#4]`:
         *   flash  0x2020 = 0x6862b933  (cbnz r3,#0x2030 ; ldr r2,[r4,#4])
         *   remap  0x2020 = 0x6862bf00  (nop            ; ldr r2,[r4,#4])
         * The remap table lives in otherwise-unused SRAM (a 0xffffffff run found by `srammap`);
         * FP_COMP<idx> in remap mode (REPLACE=00) points the fetch of 0x2020 at REMAP+idx*4.
         * Remapping works with halting-debug OFF, so we leave C_DEBUGEN cleared (MCU can sleep)
         * but FP_CTRL enabled. `fpatch off` tears it down. This only forces secure-capable
         * controllers onto the legacy path (Quest 2 already uses legacy); flash is never touched.
         *   usage: swdrpc fpatch [on|off] [remap_base_hex] [comp_idx] */
        const char*mode = argc>2 ? argv[2] : "on";
        /* remap-table base: 32-byte aligned, in a large stable free run FAR from the connection
         * structs (0x2000a1xx..0x2000c7xx are written during a connect, the moment the remap must
         * hold). 0x20000d60 is inside a 129-word zero run in low SRAM. sramtest confirms it is
         * writable and firmware-untouched. */
        uint32_t rbase = argc>3 ? parse_u32(argv[3]) : 0x20000d60u;
        uint32_t cidx  = argc>4 ? parse_u32(argv[4]) : 1;             /* FP_COMP1 (comp0 is used by cm_call) */
        const uint32_t TARGET=0x00002020u, ORIG=0x6862b933u, PATCH=0x6862bf00u;
        if(rbase & 0x1fu){ fprintf(stderr,"remap base must be 32-byte aligned\n"); rc=2; goto done; }
        ap_write(0x0, CSW_OFF32);
        if(!strcmp(mode,"off")){
            mem_write(FP_CTRL, (1u<<1));          /* KEY, ENABLE=0 */
            mem_write(FP_COMP0 + 4u*cidx, 0);     /* clear the remap comparator */
            int o=0; uint32_t c=mem_read(FP_CTRL,&o);
            printf("fpatch off: FP_CTRL=0x%08x (ENABLE=%u)\n", c, c&1u);
            goto done;
        }
        /* sanity: the flash word must be the cbnz guard we expect */
        ap_write(0x0, CSW_INC32);
        int oo=0; uint32_t cur=mem_read(TARGET,&oo);
        ap_write(0x0, CSW_OFF32);
        if(cur != ORIG){
            fprintf(stderr,"flash 0x%08x = 0x%08x, expected 0x%08x -- aborting (wrong firmware?)\n",
                    TARGET, cur, ORIG); rc=1; goto done;
        }
        uint32_t slot = rbase + 4u*cidx;
        mem_write(slot, PATCH);                                   /* patched instruction word */
        mem_write(FP_REMAP, rbase);                               /* remap table base (32B aligned) */
        uint32_t comp = (TARGET & 0x1FFFFFFCu) | (0u<<30) | 1u;   /* REPLACE=00 (remap), ENABLE */
        mem_write(FP_COMP0 + 4u*cidx, comp);
        mem_write(FP_CTRL, (1u<<1)|(1u<<0));                      /* KEY|ENABLE */
        /* verify */
        ap_write(0x0, CSW_INC32);
        int o1=0,o2=0,o3=0,o4=0;
        uint32_t vctrl=mem_read(FP_CTRL,&o1), vcomp=mem_read(FP_COMP0+4u*cidx,&o2),
                 vrem=mem_read(FP_REMAP,&o3), vslot=mem_read(slot,&o4);
        printf("fpatch on:\n");
        printf("  remap slot 0x%08x = 0x%08x (want 0x%08x)%s\n", slot, vslot, PATCH, vslot==PATCH?"":"  MISMATCH");
        printf("  FP_REMAP   = 0x%08x (base 0x%08x)\n", vrem, rbase);
        printf("  FP_COMP%u   = 0x%08x (want 0x%08x, REPLACE=remap)%s\n", cidx, vcomp, comp, vcomp==comp?"":"  MISMATCH");
        printf("  FP_CTRL    = 0x%08x (ENABLE=%u)\n", vctrl, vctrl&1u);
        printf("  flash 0x%08x stays 0x%08x (unwritten); core now fetches 0x%08x there\n", TARGET, ORIG, PATCH);
        /* Functional self-test: single-step the core at 0x2020 with r3=1 (secure set, which WOULD
         * branch to the assert without the patch). If the remap works, the core fetches the NOP
         * and advances to 0x2022; if it still fetches the cbnz it branches to 0x2030. We save and
         * restore the full context, so this one-instruction detour has no lasting effect. If it
         * fails we tear the patch down rather than risk breaking Quest 2 controllers. */
        if(cm_halt()){
            uint32_t save[17]; int okregs=1;
            for(uint32_t n=0;n<=16;n++){ if(!cm_reg_read(n,&save[n])) okregs=0; }
            cm_reg_write(3, 1u);             /* r3 = secure flag set */
            cm_reg_write(4, 0x20000000u);    /* r4 = valid RAM (harmless for the following ldr) */
            cm_reg_write(15, TARGET | 1u);   /* PC -> 0x2020 (Thumb) */
            cm_step();
            uint32_t npc=0; cm_reg_read(15,&npc);
            int works = ((npc & ~1u) == (TARGET+2u));
            printf("  self-test: stepped 0x%08x with r3=1 -> PC=0x%08x  => %s\n",
                   TARGET, npc, works?"NOP (patch WORKS)":"cbnz taken (patch FAILED)");
            if(okregs) for(uint32_t n=0;n<=16;n++) cm_reg_write(n, save[n]);  /* restore context */
            if(works){ g_keep_fpb = 1; }
            else {
                mem_write(FP_CTRL,(1u<<1)); mem_write(FP_COMP0+4u*cidx,0);    /* tear down */
                printf("  patch torn down (FPB disabled) to avoid breaking other controllers\n");
                rc=1;
            }
            cm_run();
        } else {
            printf("  could not halt for self-test; leaving patch enabled unverified\n");
            g_keep_fpb = 1;
        }
    }
    else if(!strcmp(verb,"sramtest")){
        /* Find SRAM the firmware never writes (a safe home for the FPB remap table): write a
         * sentinel to each given address, read it back immediately, let the core run a few
         * seconds, then read again. A word that keeps the sentinel after the run is untouched by
         * the firmware. (A connect still has to be tested separately, but this rejects hot words.)
         *   usage: swdrpc sramtest <addr> [addr...]   (word-aligned) */
        if(argc<3){ fprintf(stderr,"usage: swdrpc sramtest <addr> [addr...]\n"); rc=2; goto done; }
        int n = argc-2;
        uint32_t *addr=(uint32_t*)calloc((size_t)n,4), *orig=(uint32_t*)calloc((size_t)n,4),
                 *imm=(uint32_t*)calloc((size_t)n,4), *late=(uint32_t*)calloc((size_t)n,4);
        if(!addr||!orig||!imm||!late){ free(addr);free(orig);free(imm);free(late); rc=1; goto done; }
        for(int i=0;i<n;i++) addr[i]=parse_u32(argv[2+i]);
        ap_write(0x0, CSW_INC32);
        for(int i=0;i<n;i++){ int o; orig[i]=mem_read(addr[i],&o); }
        ap_write(0x0, CSW_OFF32);
        for(int i=0;i<n;i++){ uint32_t s=0x5EED0000u | (uint32_t)i; mem_write(addr[i], s); }
        ap_write(0x0, CSW_INC32);
        for(int i=0;i<n;i++){ int o; imm[i]=mem_read(addr[i],&o); }
        printf("sramtest: wrote sentinels, letting the core run 4s...\n");
        cm_run();
        for(int k=0;k<40 && !g_abort;k++) usleep(100000);
        ap_write(0x0, CSW_INC32);
        for(int i=0;i<n;i++){ int o; late[i]=mem_read(addr[i],&o); }
        /* restore originals */
        ap_write(0x0, CSW_OFF32);
        for(int i=0;i<n;i++) mem_write(addr[i], orig[i]);
        for(int i=0;i<n;i++){
            uint32_t want=0x5EED0000u|(uint32_t)i;
            int wrote = (imm[i]==want), kept = (late[i]==want);
            printf("  0x%08x orig=0x%08x imm=0x%08x late=0x%08x  %s%s\n",
                   addr[i], orig[i], imm[i], late[i],
                   wrote?"writable ":"WRITE-FAILED ", wrote?(kept?"SURVIVED (safe)":"overwritten (hot)"):"");
        }
        free(addr);free(orig);free(imm);free(late);
    }
    else if(!strcmp(verb,"srammap")){
        /* Scan the 64 KiB SRAM for runs of all-zero and all-ones (0xffffffff) words, to find a
         * region the firmware does not use -- a safe home for the FPB remap table (a 4-byte
         * patched instruction that the flash-patch unit substitutes for the one at 0x2020).
         *   usage: swdrpc srammap [minwords]  (default 8 = 32 bytes) */
        uint32_t minw = argc>2 ? parse_u32(argv[2]) : 8;
        const uint32_t base=0x20000000u, end=0x20010000u;
        ap_write(0x0, CSW_INC32);
        uint32_t runstart=0; int inrun=0; uint32_t runval=0; uint32_t nrun=0;
        for(uint32_t a=base; a<end && !g_abort; a+=4){
            int o=0; uint32_t v=mem_read(a,&o);
            int freeish = (v==0u || v==0xffffffffu);
            if(freeish && (!inrun || v==runval)){
                if(!inrun){ inrun=1; runstart=a; runval=v; nrun=0; }
                nrun++;
            } else {
                if(inrun && nrun>=minw)
                    printf("  free-run 0x%08x..0x%08x  %u words (%u bytes)  val=0x%08x\n",
                           runstart, a-4, nrun, nrun*4u, runval);
                inrun=0;
                if(freeish){ inrun=1; runstart=a; runval=v; nrun=1; }
            }
        }
        if(inrun && nrun>=minw)
            printf("  free-run 0x%08x..0x%08x  %u words (%u bytes)  val=0x%08x\n",
                   runstart, end-4, nrun, nrun*4u, runval);
        printf("srammap done (MSP grows down from the top; prefer a run far below it)\n");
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
    else if(!strcmp(verb,"detach")){
        /* Explicit full release (also done automatically on every exit). */
        cm_detach();
        int o=0; uint32_t d=mem_read(DHCSR,&o);
        printf("detached: DHCSR=0x%08x (S_HALT=%d, C_DEBUGEN=%d)\n", d, (d>>17)&1, d&1);
    }
    else { usage(); rc=2; }

done:
    /* Always leave halting-debug disabled and the DAP released, so the MCU can
     * sleep (a left-on C_DEBUGEN hangs the SyncBoss driver's sleep wait). With a
     * flash-patch remap installed (fpatch), keep the FPB enabled -- only drop
     * C_DEBUGEN -- so the patch stays live while the MCU still sleeps. */
    if(brought_up){
        if(g_keep_fpb){
            mem_write(DEMCR, 0);                 /* no vector-catch/DWT */
            mem_write(DHCSR, DBGKEY|C_DEBUGEN);  /* resume (C_HALT=0) */
            mem_write(DHCSR, DBGKEY);            /* C_DEBUGEN=0; FP_CTRL left enabled */
        } else {
            cm_detach();
        }
    }
    set_io_in(); gdir(GPIO_CLK,"in");
    if(clk_fd>=0) close(clk_fd);
    if(io_fd>=0) close(io_fd);
    if(io_dir_fd>=0) close(io_dir_fd);
    gunexport(GPIO_CLK); gunexport(GPIO_IO);
    return rc;
}
